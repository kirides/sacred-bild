#include "zones.h"

#include "clock.h"
#include "patch.h"
#include "engine/gear_addr.h"
#include "log.h"
#include "lua_host.h"
#include "pfx_emit.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <unordered_map>

using namespace Gear;

namespace
{
    struct Zone
    {
        uint32_t id = 0;
        Zones::Def def;
        double until = 0;                           // GearClock seconds, 0: no end
        double nextEmit = 0;                        // when the emitter has run out and starts again
        std::unordered_map<uint32_t, double> next;  // per creature: when it takes its next tick
        uint64_t ticks = 0, kills = 0;
        int64_t damage = 0;
    };

    std::vector<Zone> g_zones;
    std::atomic<bool> g_any{false};
    uint32_t g_nextId = 1;
    uint64_t g_updates = 0, g_ticksTotal = 0, g_killsTotal = 0;
    bool g_inProcess = false;
    decltype(Addr::creatureUpdate)::Ptr g_origMessage = nullptr;

    double nowSeconds()
    {
        return GearClock::seconds();
    }

    int callIsEnemy(uintptr_t a, uintptr_t b)
    {
        __try
        {
            return Addr::cCreature_isEnemy(reinterpret_cast<void*>(a), reinterpret_cast<void*>(b)) & 0xFF ? 1 : 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return -1;
        }
    }

    bool callAddExperience(uintptr_t hero, uint32_t amount)
    {
        if (!Addr::cStats_addExperience)
        {
            return false;
        }
        __try
        {
            Addr::cStats_addExperience(reinterpret_cast<void*>(hero + 0x3A8), amount);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    // The tick of one creature in one zone (called from the creature's own update).
    void tick(Zone& z, uintptr_t self, uint32_t id, double now)
    {
        auto it = z.next.find(id);
        if (it != z.next.end() && now < it->second)
        {
            return;
        }
        const uint32_t owner = z.def.owner ? z.def.owner : World::hero();
        if (id == owner)
        {
            return;     // the owner's own zone does not hurt the owner
        }
        if (z.def.affects != Zones::Affects::All)
        {
            const uintptr_t ownerObject = World::objectAddress(owner);
            if (!ownerObject)
            {
                return;
            }
            const int enemy = callIsEnemy(ownerObject, self);
            static int shown = 0;
            if (shown++ < 12)
            {
                LOG("Zones: creature {} owner {} isEnemy {}", id, owner, enemy);
            }
            if (enemy < 0 || (enemy == 1) != (z.def.affects == Zones::Affects::Enemies))
            {
                return;
            }
        }
        z.next[id] = now + std::max(z.def.interval, 0.05);
        int amount = z.def.damageMin >= z.def.damageMax ? z.def.damageMin
                                                        : z.def.damageMin + std::rand() % (z.def.damageMax - z.def.damageMin + 1);
        World::Object victim, attacker;
        World::object(id, victim);
        const bool haveAttacker = World::object(owner, attacker);
        int answered = 0;
        if (LuaHost::damage(amount, static_cast<int>(victim.type), haveAttacker ? static_cast<int>(attacker.type) : -1, 1, static_cast<int>(id),
                            static_cast<int>(owner), answered) == LuaHost::Answer::Value)
        {
            amount = answered;      // the mods' `damage` handlers (boss modifiers: taken, deflect, reflect)
        }
        if (amount <= 0)
        {
            return;
        }
        World::Hurt hurt;
        const char* error = "";
        if (!World::hurt(id, amount, hurt, error))
        {
            return;
        }
        ++z.ticks;
        ++g_ticksTotal;
        z.damage += hurt.dealt;
        if (hurt.killed)
        {
            ++z.kills;
            ++g_killsTotal;
            if (z.def.experience && hurt.experience && hurt.experience < 0x7FFFFFFF && haveAttacker)
            {
                callAddExperience(World::objectAddress(owner), hurt.experience);
            }
        }
    }

    void process(uintptr_t self)
    {
        uint32_t id = 0;
        World::Position at;
        int32_t health = 0;
        if (!World::creatureState(self, id, at, health) || health <= 0)
        {
            return;
        }
        const double now = nowSeconds();
        ++g_updates;
        for (size_t i = 0; i < g_zones.size();)
        {
            Zone& z = g_zones[i];
            if (z.until && now >= z.until)
            {
                g_zones.erase(g_zones.begin() + static_cast<std::ptrdiff_t>(i));
                continue;
            }
            ++i;
            if (z.nextEmit && now >= z.nextEmit && z.def.emitter)
            {
                const PfxEmit::Def* e = PfxEmit::find(z.def.emitter);
                const char* error = "";
                PfxEmit::emit(z.def.emitter, z.def.at, z.def.emitterHeight, z.def.emitterScale, 0, error);
                z.nextEmit = e && e->duration > 0.2 ? now + e->duration : 0;
            }
            if (at.layer != z.def.at.layer)
            {
                continue;
            }
            const double dx = static_cast<double>(at.x) - z.def.at.x, dy = static_cast<double>(at.y) - z.def.at.y;
            if (dx * dx + dy * dy > static_cast<double>(z.def.radius) * z.def.radius)
            {
                z.next.erase(id);   // it left: coming back ticks at once
                continue;
            }
            tick(z, self, id, now);
        }
        g_any.store(!g_zones.empty(), std::memory_order_relaxed);
    }

    uint64_t g_calls = 0;
    void* __fastcall hookMessage(void* self, void* edx, float dt)
    {
        ++g_calls;
        if (g_any.load(std::memory_order_relaxed) && !g_inProcess)
        {
            g_inProcess = true;
            process(reinterpret_cast<uintptr_t>(self));
            g_inProcess = false;
        }
        return g_origMessage(self, edx, dt);
    }
}

bool Zones::install()
{
    if (!Addr::creatureUpdate)
    {
        LOG("Zones: the creature update was not found: no ground zones");
        return false;
    }
    LOG("Zones: creature update at {:08x}", static_cast<uintptr_t>(Addr::creatureUpdate.address));
    return Patch::hook(g_origMessage, Addr::creatureUpdate, hookMessage, "creatureUpdate");
}

bool Zones::available()
{
    return Addr::creatureUpdate && Addr::cCreature_isEnemy && World::available();
}

uint32_t Zones::create(const Def& def, const char*& error)
{
    if (!available() || !g_origMessage)
    {
        error = "ground zones are not available (the addresses were not found)";
        return 0;
    }
    if (!World::changesAllowed())
    {
        error = "ground zones need a single player game";
        return 0;
    }
    if (!(def.radius > 0) || def.radius > 5000 || def.duration < 0 || def.damageMax < def.damageMin || def.damageMin < 0)
    {
        error = "a zone needs a radius above 0 (at most 5000), a duration of 0 or more and 0 <= min <= max damage";
        return 0;
    }
    if (g_zones.size() >= 64)
    {
        error = "at most 64 zones at once";
        return 0;
    }
    Zone z;
    z.id = g_nextId++;
    z.def = def;
    const double now = nowSeconds();
    z.until = def.duration > 0 ? now + def.duration : 0;
    if (def.emitter)
    {
        const char* e = "";
        if (!PfxEmit::emit(def.emitter, def.at, def.emitterHeight, def.emitterScale, 0, e))
        {
            LOG("Zones: emitter {} did not start: {}", def.emitter, e);
        }
        const PfxEmit::Def* d = PfxEmit::find(def.emitter);
        z.nextEmit = d && d->duration > 0.2 ? now + d->duration : 0;
    }
    g_zones.push_back(std::move(z));
    g_any.store(true, std::memory_order_relaxed);
    return g_zones.back().id;
}

bool Zones::cancel(uint32_t id)
{
    for (size_t i = 0; i < g_zones.size(); ++i)
    {
        if (g_zones[i].id == id)
        {
            g_zones.erase(g_zones.begin() + static_cast<std::ptrdiff_t>(i));
            g_any.store(!g_zones.empty(), std::memory_order_relaxed);
            return true;
        }
    }
    return false;
}

void Zones::clear()
{
    g_zones.clear();
    g_any.store(false, std::memory_order_relaxed);
}

std::vector<Zones::Info> Zones::list()
{
    std::vector<Info> out;
    const double now = nowSeconds();
    for (const Zone& z : g_zones)
    {
        Info i;
        i.id = z.id;
        i.def = z.def;
        i.remaining = z.until ? std::max(0.0, z.until - now) : 0;
        i.ticks = z.ticks;
        i.kills = z.kills;
        i.damage = z.damage;
        out.push_back(i);
    }
    return out;
}

uint64_t Zones::updatesSeen() { return g_calls * 1000000 + g_updates; }
uint64_t Zones::ticksTotal() { return g_ticksTotal; }
uint64_t Zones::killsTotal() { return g_killsTotal; }
