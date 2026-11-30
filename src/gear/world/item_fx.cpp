#include "item_fx.h"

#include "engine/gear_addr.h"
#include "log.h"
#include "patch.h"
#include "pfx_emit.h"

#include <windows.h>

#include <atomic>
#include <memory>
#include <cstdio>
#include <mutex>
#include <string>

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

    // Note on the orientation (flag 2, floats 11..19): it is a real, changing rotation, but it is not the way the item is held (tried against a gladiator's swinging hammer, read by rows and by columns,
    // from the item's own bone and from the carrier's Bone_weapon_01: none stays on the hammer through a swing). Models with authored bones (weapon_fx01..03) need no direction.
    bool boneFrame(void* item, const char* bone, float pos[3], float rot[9])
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
            getState(a, b, index, 3, state);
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
            // `offset` is added in the world's axes (z up): the engine gives the position of a bone, but not the direction the item is held in (see the note at boneFrame)
            const float px = b[0] + fx.offset[0];
            const float py = b[1] + fx.offset[1];
            const float pz = b[2] + fx.offset[2];
            const float wx = px, wy = py, wz = pz;
            if (g_debug.load() > 0)
            {
                g_debug.fetch_sub(1);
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
    g_debug.store(on ? 12 : 0);
}
