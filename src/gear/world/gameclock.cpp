#include "gameclock.h"

#include <algorithm>
#include <atomic>
#include <mutex>

#include "clock.h"
#include "world.h"

namespace
{
    std::atomic<bool> g_hooked = false;
    std::atomic<const void*> g_hero = nullptr;
    std::mutex g_lock;
    double g_total = 0, g_step = 0, g_at = 0, g_shown = 0;
}

void GameClock::hooked()
{
    g_hooked = true;
}

void GameClock::creatureUpdate(const void* creature, float dt)
{
    if (creature != g_hero.load(std::memory_order_relaxed) || !(dt > 0.0f && dt < 1.0f))
    {
        return;
    }
    std::scoped_lock lock(g_lock);
    const double now = GearClock::seconds();
    // The engine updates the hero twice in a row each step, with the same length: it counts once.
    if (dt == g_step && now - g_at < 0.03)
    {
        return;
    }
    g_total += dt;
    g_step = dt;
    g_at = now;
}

void GameClock::frame()
{
    const uint32_t id = World::hero();
    g_hero = id ? reinterpret_cast<const void*>(World::objectAddress(id)) : nullptr;
}

double GameClock::seconds()
{
    // A host with its own clock (the UI sandbox) has no game to take the time from.
    if (!g_hooked || GearClock::g_override)
    {
        return GearClock::seconds();
    }
    std::scoped_lock lock(g_lock);
    const double since = std::clamp(GearClock::seconds() - g_at, 0.0, g_step);
    g_shown = std::max(g_shown, g_total + since);
    return g_shown;
}
