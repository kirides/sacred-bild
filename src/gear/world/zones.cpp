#include "zones.h"
#include "gameclock.h"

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

    struct Sentry
    {
        uint32_t id = 0;
        Zones::SentryDef def;
        double until = 0;
        double nextShot = 0;
        uint64_t volleys = 0, hits = 0, kills = 0;
        int64_t damage = 0;
    };

    std::vector<Zone> g_zones;
    std::vector<Zones::HitIntent> g_hitIntents;
    std::vector<Zones::FxIntent> g_fxIntents;
    std::vector<uint32_t> g_endedSentries;
    std::vector<Sentry> g_sentries;
    std::atomic<bool> g_any{false};
    uint32_t g_nextId = 1;
    uint64_t g_updates = 0, g_ticksTotal = 0, g_killsTotal = 0, g_volleysTotal = 0, g_hitsTotal = 0;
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

    struct Strike
    {
        bool hit = false;
        bool killed = false;
        int dealt = 0;
    };

    // One hit of a zone or a sentry on creature `victim`: the mods' `damage` handlers first (boss modifiers: taken, deflect, reflect; `site` 1
    // marks a zone or sentry hit), then the engine's own health and death (World::hurt), then the owner's experience for a kill.
    Strike strike(uint32_t owner, uint32_t victim, int amount, bool experience, int site)
    {
        Strike out;
        World::Object v, a;
        if (!World::object(victim, v))
        {
            return out;
        }
        const bool haveAttacker = World::object(owner, a);
        int answered = 0;
        if (LuaHost::damage(amount, static_cast<int>(v.type), haveAttacker ? static_cast<int>(a.type) : -1, site, static_cast<int>(victim),
                            static_cast<int>(owner), answered) == LuaHost::Answer::Value)
        {
            amount = answered;
        }
        if (amount <= 0)
        {
            return out;
        }
        World::Hurt hurt;
        const char* error = "";
        if (!World::hurt(victim, amount, hurt, error, true))
        {
            return out;
        }
        out.hit = true;
        out.dealt = hurt.dealt;
        out.killed = hurt.killed;
        if (hurt.killed && experience && hurt.experience && hurt.experience < 0x7FFFFFFF && haveAttacker)
        {
            callAddExperience(World::objectAddress(owner), hurt.experience);
        }
        return out;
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
            if (enemy < 0 || (enemy == 1) != (z.def.affects == Zones::Affects::Enemies))
            {
                return;
            }
        }
        z.next[id] = now + std::max(z.def.interval, 0.05);
        const int amount = z.def.damageMin >= z.def.damageMax ? z.def.damageMin
                                                              : z.def.damageMin + std::rand() % (z.def.damageMax - z.def.damageMin + 1);
        if (g_hitIntents.size() < 512)
        {
            g_hitIntents.push_back({owner, id, amount, z.def.experience, 1});
        }
        ++z.ticks;
        ++g_ticksTotal;
        z.damage += amount;
    }

    // Whether creature `victim` (an object address) is one the owner's zone or sentry may hit.
    bool eligible(uint32_t owner, uintptr_t victim, Zones::Affects affects)
    {
        if (affects == Zones::Affects::All)
        {
            return true;
        }
        const uintptr_t ownerObject = World::objectAddress(owner);
        if (!ownerObject)
        {
            return false;
        }
        const int enemy = callIsEnemy(ownerObject, victim);
        return enemy >= 0 && (enemy == 1) == (affects == Zones::Affects::Enemies);
    }

    // The volley of a ready sentry: picks the targets among the creatures in range and hits them.
    void fire(Sentry& s, const World::Position& post, uint32_t owner, double now)
    {
        struct Candidate
        {
            uint32_t id;
            double distance;
            int health;
        };
        std::vector<Candidate> found;
        for (const uint32_t cid : World::creaturesNear(post, s.def.range, 64))
        {
            World::Object c;
            if (cid == owner || cid == s.def.body || !World::object(cid, c) || !c.creature || c.health <= 0 ||
                !eligible(owner, World::objectAddress(cid), s.def.affects))
            {
                continue;
            }
            const double dx = static_cast<double>(c.position.x) - post.x, dy = static_cast<double>(c.position.y) - post.y;
            found.push_back({cid, dx * dx + dy * dy, c.health});
        }
        if (found.empty())
        {
            return;
        }
        // creaturesNear is nearest first; the other picks reorder (stable: ties stay nearest first)
        if (s.def.pick == Zones::Pick::Weakest)
        {
            std::stable_sort(found.begin(), found.end(), [](const Candidate& a, const Candidate& b) { return a.health < b.health; });
        }
        else if (s.def.pick == Zones::Pick::Strongest)
        {
            std::stable_sort(found.begin(), found.end(), [](const Candidate& a, const Candidate& b) { return a.health > b.health; });
        }
        s.nextShot = now + std::max(s.def.interval, 0.05);
        ++s.volleys;
        ++g_volleysTotal;
        if (s.def.emitterMuzzle && g_fxIntents.size() < 512)
        {
            g_fxIntents.push_back({s.def.emitterMuzzle, post, s.def.muzzleHeight, s.def.emitterScale, 0});
        }
        const size_t n = std::min<size_t>(found.size(), static_cast<size_t>(std::max(s.def.targets, 1)));
        for (size_t k = 0; k < n; ++k)
        {
            const int amount = s.def.damageMin >= s.def.damageMax ? s.def.damageMin
                                                                  : s.def.damageMin + std::rand() % (s.def.damageMax - s.def.damageMin + 1);
            if (g_hitIntents.size() < 512)
            {
                g_hitIntents.push_back({owner, found[k].id, amount, s.def.experience, 2});
            }
            if (s.def.emitterShot && g_fxIntents.size() < 512)
            {
                g_fxIntents.push_back({s.def.emitterShot, World::Position{}, s.def.shotHeight, s.def.emitterScale, found[k].id});
            }
            ++s.hits;
            ++g_hitsTotal;
            s.damage += amount;
        }
    }

    void processSentries(uintptr_t self, uint32_t id, const World::Position& at, double now)
    {
        for (size_t i = 0; i < g_sentries.size();)
        {
            Sentry& s = g_sentries[i];
            World::Position post = s.def.at;
            bool gone = s.until && now >= s.until;
            if (!gone && s.def.body && s.def.detect)
            {
                // only the computer that found for the sentry follows its body (the others get the body a moment after the packet, and the end by a packet)
                World::Object b;
                gone = !World::object(s.def.body, b) || b.health <= 0;
                post = b.position;
            }
            else if (s.def.body)
            {
                World::Object b;
                if (World::object(s.def.body, b))
                {
                    post = b.position;
                }
            }
            if (gone)
            {
                if (s.def.detect && g_endedSentries.size() < 64)
                {
                    g_endedSentries.push_back(s.id);
                }
                g_sentries.erase(g_sentries.begin() + static_cast<std::ptrdiff_t>(i));
                continue;
            }
            ++i;
            const uint32_t owner = s.def.owner ? s.def.owner : World::hero();
            if (!s.def.detect || now < s.nextShot || at.layer != post.layer || id == owner || id == s.def.body)
            {
                continue;
            }
            const double dx = static_cast<double>(at.x) - post.x, dy = static_cast<double>(at.y) - post.y;
            if (dx * dx + dy * dy > static_cast<double>(s.def.range) * s.def.range || !eligible(owner, self, s.def.affects))
            {
                continue;       // this creature is no target: nothing happens
            }
            fire(s, post, owner, now);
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
            if (z.def.detect)
            {
                tick(z, self, id, now);
            }
        }
        if (!g_sentries.empty())
        {
            processSentries(self, id, at, now);
        }
        g_any.store(!g_zones.empty() || !g_sentries.empty(), std::memory_order_relaxed);
    }

    uint64_t g_calls = 0;
    void* __fastcall hookMessage(void* self, void* edx, float dt)
    {
        ++g_calls;
        GameClock::creatureUpdate(self, dt);
        GameClock::creatureUpdate(self, dt);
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
    if (!Patch::hook(g_origMessage, Addr::creatureUpdate, hookMessage, "creatureUpdate"))
    {
        return false;
    }
    GameClock::hooked();
    return true;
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
    z.id = def.id ? def.id : g_nextId++;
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
            g_any.store(!g_zones.empty() || !g_sentries.empty(), std::memory_order_relaxed);
            return true;
        }
    }
    return false;
}

void Zones::clear()
{
    g_zones.clear();
    g_sentries.clear();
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

uint32_t Zones::createSentry(const SentryDef& def, const char*& error)
{
    if (!available() || !g_origMessage)
    {
        error = "sentries are not available (the addresses were not found)";
        return 0;
    }
    if (!(def.range > 0) || def.range > 5000 || def.duration < 0 || def.damageMax < def.damageMin || def.damageMin < 0 || def.targets < 1 ||
        def.targets > 8 || !(def.interval > 0))
    {
        error = "a sentry needs a range above 0 (at most 5000), a duration of 0 or more, an interval above 0, 1 to 8 targets and 0 <= min <= max damage";
        return 0;
    }
    if (g_sentries.size() >= 32)
    {
        error = "at most 32 sentries at once";
        return 0;
    }
    Sentry s;
    s.id = def.id ? def.id : g_nextId++;
    s.def = def;
    s.until = def.duration > 0 ? nowSeconds() + def.duration : 0;
    g_sentries.push_back(std::move(s));
    g_any.store(true, std::memory_order_relaxed);
    return g_sentries.back().id;
}

bool Zones::cancelSentry(uint32_t id)
{
    for (size_t i = 0; i < g_sentries.size(); ++i)
    {
        if (g_sentries[i].id == id)
        {
            g_sentries.erase(g_sentries.begin() + static_cast<std::ptrdiff_t>(i));
            g_any.store(!g_zones.empty() || !g_sentries.empty(), std::memory_order_relaxed);
            return true;
        }
    }
    return false;
}

std::vector<Zones::SentryInfo> Zones::sentries()
{
    std::vector<SentryInfo> out;
    const double now = nowSeconds();
    for (const Sentry& s : g_sentries)
    {
        SentryInfo i;
        i.id = s.id;
        i.def = s.def;
        i.remaining = s.until ? std::max(0.0, s.until - now) : 0;
        i.volleys = s.volleys;
        i.hits = s.hits;
        i.kills = s.kills;
        i.damage = s.damage;
        out.push_back(i);
    }
    return out;
}

uint64_t Zones::volleysTotal() { return g_volleysTotal; }
uint64_t Zones::hitsTotal() { return g_hitsTotal; }

uint64_t Zones::updatesSeen() { return g_calls * 1000000 + g_updates; }
uint64_t Zones::ticksTotal() { return g_ticksTotal; }
uint64_t Zones::killsTotal() { return g_killsTotal; }

bool Zones::pending()
{
    return !g_hitIntents.empty() || !g_fxIntents.empty() || !g_endedSentries.empty();
}

void Zones::takeIntents(std::vector<HitIntent>& hits, std::vector<FxIntent>& fx, std::vector<uint32_t>& ended)
{
    hits.swap(g_hitIntents);
    fx.swap(g_fxIntents);
    ended.swap(g_endedSentries);
    g_hitIntents.clear();
    g_fxIntents.clear();
    g_endedSentries.clear();
}

Zones::Applied Zones::applyHit(uint32_t owner, uint32_t victim, int amount, bool experience, int site)
{
    Applied out;
    const Strike r = strike(owner, victim, amount, experience, site);
    out.hit = r.hit;
    out.killed = r.killed;
    out.dealt = r.dealt;
    if (r.killed)
    {
        ++g_killsTotal;
    }
    return out;
}
