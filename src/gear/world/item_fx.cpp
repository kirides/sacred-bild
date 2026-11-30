#include "item_fx.h"

#include "engine/gear_addr.h"
#include "log.h"
#include "patch.h"
#include "pfx_emit.h"

#include <windows.h>

#include <atomic>
#include <memory>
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

    bool boneState(void* item, const char* bone, float out[3])
    {
        __try
        {
            return Addr::granny_boneState(item, bone, out, 0) != 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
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
            float raw[64] = {};
            float* b = raw;
            if (!boneState(item, fx.bone.c_str(), raw))
            {
                ++g_stats.noBone;
                continue;
            }
            const float px = b[0] + fx.offset[0], py = b[1] + fx.offset[1], pz = b[2] + fx.offset[2];
            // Granny's bone state is already in the 3D world the particles are drawn in (measured: the glow lines the engine draws take the camera matrix, not a model matrix)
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
    if (!Addr::itemDraw || !Addr::granny_boneState || !Addr::g_pApp)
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
