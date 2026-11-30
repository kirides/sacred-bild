#include "item_fx.h"

#include "engine/gear_addr.h"
#include "log.h"
#include "patch.h"
#include "pfx_emit.h"
#include "world.h"

#include <windows.h>

#include <atomic>
#include <cmath>
#include <memory>
#include <cstdio>
#include <mutex>
#include <string>
#include <unordered_map>

namespace
{
    using namespace Gear;
    using ItemFx::Effect;

    constexpr uintptr_t kId = 0x0C, kType = 0x10;
    constexpr size_t kMaxPending = 64;

    using Table = std::map<uint32_t, std::vector<Effect>>;
    std::mutex g_mutex;
    std::shared_ptr<const Table> g_table = std::make_shared<const Table>();
    std::atomic<bool> g_active{false};
    std::atomic<int> g_debug{0};

    struct Pending
    {
        uint64_t key;
        uint32_t emitter;
        float x, y, z, scale;
    };
    std::vector<Pending> g_pending;

    ItemFx::Stats g_stats;
    void(__fastcall* g_origDraw)(void* self, void* edx, void* a, void* b) = nullptr;

    template <class T>
    bool readAt(const void* base, uintptr_t offset, T& out)
    {
        __try
        {
            out = *reinterpret_cast<const T*>(reinterpret_cast<uintptr_t>(base) + offset);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    // Granny's bone state (granny.dll, ENG import 0x8904xx; the engine's 0x44CA30 asks it for the position only): `flags` selects what is written, 1 the position (state
    // floats 8..10, in the 3D world), 2 the orientation as a 3x3 matrix (floats 11..19: the bone's axes in the world, one per column), 4 a quaternion, 8 the scale; 0x100 asks
    // for the pose relative to the parent. The bone index comes from GrannyGetBoneIndexFromName (a, b, name, int* out), which returns 0 when the bone exists.
    using GetBoneIndexFn = int(__stdcall*)(uint32_t a, uint32_t b, const char* name, int* out);
    using GetBoneStateFn = int(__stdcall*)(uint32_t a, uint32_t b, int index, int flags, float* out);

    // Orientation (flag 2, floats 11..19): the bone's own matrix is not how a held weapon is oriented (it stays yaw-like through a swing), so the direction comes from the carrier's weapon bone
    // (heldOrientation below). Models with authored bones (weapon_fx01..03) need no direction.
    bool boneFrame(void* item, const char* bone, float pos[3], float rot[9], int flags = 3)
    {
        static const HMODULE granny = GetModuleHandleA("granny.dll");
        static const auto findBone = granny ? reinterpret_cast<GetBoneIndexFn>(GetProcAddress(granny, "_GrannyGetBoneIndexFromName@16")) : nullptr;
        static const auto getState = granny ? reinterpret_cast<GetBoneStateFn>(GetProcAddress(granny, "_GrannyGetBoneState@20")) : nullptr;
        uint32_t a = 0, b = 0;
        if (!findBone || !getState || !readAt(item, 0x40, a) || !readAt(item, 0x44, b))
        {
            return false;
        }
        float state[64] = {};
        __try
        {
            int index = -1;
            if (findBone(a, b, bone, &index) != 0)
            {
                return false;
            }
            getState(a, b, index, flags, state);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
        for (int k = 0; k < 3; ++k)
        {
            pos[k] = state[8 + k];
        }
        for (int k = 0; k < 9; ++k)
        {
            rot[k] = state[11 + k];
        }
        return true;
    }

    // The creature that carries an item. The engine attaches the item's model to a bone of the carrier's skeleton (GrannyAttachSequence, ENG 0x44C670, called from 0x555300: the
    // creature's weapon bone `Bone_weapon_01`, or `Bone_weapon_02` in the carrying state), and the item's own Granny state does not follow that attachment in its orientation, so
    // the direction a weapon is held in is the orientation of that bone of the carrier. The carrier is searched among the creatures near the item's 3D position (the inverse of the fit
    // in pfx_emit.cpp) and remembered; the creature's equipment words (+0x1A4, 19 item ids) name the item.
    std::unordered_map<uint32_t, uint32_t> g_carrier;
    bool carries(uint32_t creature, uint32_t itemId)
    {
        uint32_t slots[19];
        if (!World::carried(creature, slots))
        {
            return false;
        }
        for (uint32_t s : slots)
        {
            if (s == itemId)
            {
                return true;
            }
        }
        return false;
    }
    uint32_t carrierOf(uint32_t itemId, float x3, float y3)
    {
        if (const auto known = g_carrier.find(itemId); known != g_carrier.end())
        {
            if (carries(known->second, itemId))
            {
                return known->second;
            }
            g_carrier.erase(known);
        }
        const double sum = (static_cast<double>(y3) - 10.32) / 0.52081;
        const double diff = (static_cast<double>(x3) + 16.29) / 0.46680;
        World::Position at;
        at.x = static_cast<int32_t>((sum + diff) / 2);
        at.y = static_cast<int32_t>((sum - diff) / 2);
        for (uint32_t c : World::creaturesNear(at, 400, 48))
        {
            if (carries(c, itemId))
            {
                g_carrier[itemId] = c;
                return c;
            }
        }
        return 0;
    }

    // The orientation the item is held in: the matrix of the carrier's weapon bone that is nearest to the item's grip. False when the item has no carrier (lying on the ground: its own matrix stays).
    bool heldOrientation(uint32_t itemId, const float grip[3], float rot[9], float hand[3])
    {
        const uint32_t carrier = carrierOf(itemId, grip[0], grip[1]);
        const uintptr_t creature = carrier ? World::objectAddress(carrier) : 0;
        if (!creature)
        {
            return false;
        }
        float best = 1e30f;
        bool found = false;
        for (const char* name : {"Bone_weapon_01", "Bone_weapon_02"})
        {
            float p[3], r[9];
            if (!boneFrame(reinterpret_cast<void*>(creature), name, p, r))
            {
                continue;
            }
            const float d = (p[0] - grip[0]) * (p[0] - grip[0]) + (p[1] - grip[1]) * (p[1] - grip[1]) + (p[2] - grip[2]) * (p[2] - grip[2]);
            if (d < best)
            {
                best = d;
                found = true;
                for (int k = 0; k < 9; ++k)
                {
                    rot[k] = r[k];
                }
                for (int k = 0; k < 3; ++k)
                {
                    hand[k] = p[k];
                }
            }
        }
        return found && best < 25 * 25;
    }

    void place(void* item)
    {
        uint32_t type = 0, id = 0;
        if (!readAt(item, kType, type) || !readAt(item, kId, id))
        {
            return;
        }
        std::shared_ptr<const Table> table;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            table = g_table;
        }
        const auto effects = table->find(type);
        if (effects == table->end())
        {
            return;
        }
        ++g_stats.draws;
        for (size_t i = 0; i < effects->second.size(); ++i)
        {
            const Effect& fx = effects->second[i];
            float b[3] = {0, 0, 0};
            float rot[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
            if (!boneFrame(item, fx.bone.c_str(), b, rot))
            {
                ++g_stats.noBone;
                continue;
            }
            // `offset` is in the frame of the weapon bone the item is held by: the matrix's rows are that bone's axes in the world, so the offset is a sum of rows. It turns with the item through a swing
            // (checked on a gladiator's swinging hammer). An item with no carrier (lying on the ground) uses its own bone's matrix.
            float hand[3] = {0, 0, 0};
            const bool held = heldOrientation(id, b, rot, hand);
            if (held && fx.bone == "__Root")
            {
                // the item's root is not where the hand holds it (a spear's model origin lies 20 units off): the offsets start at the carrier's weapon bone, which is the grip
                for (int k = 0; k < 3; ++k)
                {
                    b[k] = hand[k];
                }
            }
            const float ox = fx.offset[0], oy = fx.offset[1], oz = fx.offset[2];
            const float px = b[0] + ox * rot[0] + oy * rot[3] + oz * rot[6];
            const float py = b[1] + ox * rot[1] + oy * rot[4] + oz * rot[7];
            const float pz = b[2] + ox * rot[2] + oy * rot[5] + oz * rot[8];
            const float wx = px, wy = py, wz = pz;
            if (g_debug.load() > 0)
            {
                LOG("ItemFx: item {} type {} bone {} at {} {} {}", id, type, fx.bone, wx, wy, wz);
            }
            const uint64_t key = (static_cast<uint64_t>(id) << 8) | static_cast<uint64_t>(i & 0xFF);
            ++g_stats.placed;
            if (!PfxEmit::pinMove(key, wx, wy, wz))
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                bool known = false;
                for (auto& p : g_pending)
                {
                    if (p.key == key)
                    {
                        p.x = wx;
                        p.y = wy;
                        p.z = wz;
                        known = true;
                    }
                }
                if (!known && g_pending.size() < kMaxPending)
                {
                    g_pending.push_back({key, fx.emitter, wx, wy, wz, fx.scale});
                }
            }
        }
    }

    void __fastcall hookItemDraw(void* self, void* edx, void* a, void* b)
    {
        g_origDraw(self, edx, a, b);
        if (g_active.load(std::memory_order_relaxed))
        {
            place(self);
        }
    }
}

bool ItemFx::install()
{
    if (!Addr::itemDraw)
    {
        LOG("ItemFx: addresses missing, gear.pfx.item_effect shows nothing");
        return false;
    }
    g_origDraw = reinterpret_cast<decltype(g_origDraw)>(Addr::itemDraw.address);
    const bool ok = Patch::hook(reinterpret_cast<void**>(&g_origDraw), reinterpret_cast<void*>(hookItemDraw), "item_draw");
    LOG("ItemFx: item draw hook queued");
    return ok;
}

void ItemFx::set(std::map<uint32_t, std::vector<Effect>> byType)
{
    const bool any = !byType.empty();
    auto table = std::make_shared<const Table>(std::move(byType));
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_table = std::move(table);
        g_pending.clear();
    }
    g_active.store(any);
}

void ItemFx::pump()
{
    std::vector<Pending> list;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_pending.empty())
        {
            return;
        }
        list.swap(g_pending);
    }
    for (const auto& p : list)
    {
        const char* error = nullptr;
        if (PfxEmit::pinCreate(p.key, p.emitter, p.x, p.y, p.z, p.scale, error))
        {
            ++g_stats.created;
        }
        else
        {
            LOG("ItemFx: emitter {} was not made: {}", p.emitter, error ? error : "?");
        }
    }
}

ItemFx::Stats ItemFx::stats()
{
    return g_stats;
}

void ItemFx::setDebug(bool on)
{
    g_debug.store(on ? 1000000 : 0);
}
