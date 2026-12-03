#include "targeting.h"
#include "settings/config.h"
#include "settings/config/controller.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace
{
    using AimAssist::Kind;
    using AimAssist::Target;
    using AimAssist::TargetState;

    constexpr float kLockRange = 1.5f;      // a locked enemy stays this far beyond AimRange

    uint32_t g_id = 0;          // the current target
    float g_x = 0.0f, g_y = 0.0f;
    bool g_locked = false;
    bool g_picked = false;      // a soft target the right stick chose: kept while it lasts
    float g_pickWalkX = 0.0f, g_pickWalkY = 0.0f;   // the walking direction then
    bool g_armed = true;        // the right stick came back since the last flick

    void publish()
    {
        const TargetState state = !g_id ? TargetState::None : g_locked ? TargetState::Locked : TargetState::Soft;
        AimAssist::select({g_id, state});
    }

    void set(const Target& t)
    {
        g_id = t.id;
        g_x = t.x;
        g_y = t.y;
    }

    bool inRange(const Target& t, float range)
    {
        float hx, hy;
        AimAssist::hero(hx, hy);
        return (t.x - hx) * (t.x - hx) + (t.y - hy) * (t.y - hy) <= range * range;
    }

    // The enemy nearest to (x, y), whatever the direction.
    bool nearest(float x, float y, float range, Target& out)
    {
        std::vector<Target> all;
        AimAssist::list(Kind::Enemy, range, all);
        float best = -1.0f;
        for (const Target& t : all)
        {
            const float d = (t.x - x) * (t.x - x) + (t.y - y) * (t.y - y);
            if (best < 0.0f || d < best)
            {
                best = d;
                out = t;
            }
        }
        return best >= 0.0f;
    }

    // The next enemy from the current one (else the hero) toward (dx, dy): within 70 degrees, near and straight first.
    bool step(float dx, float dy, float range, Target& out)
    {
        float fx = g_x, fy = g_y;
        if (!g_id)
        {
            AimAssist::hero(fx, fy);
        }
        std::vector<Target> all;
        AimAssist::list(Kind::Enemy, range, all);
        const float length = std::sqrt(dx * dx + dy * dy);
        float best = -1.0f;
        for (const Target& t : all)
        {
            const float vx = t.x - fx, vy = t.y - fy;
            const float d = std::sqrt(vx * vx + vy * vy);
            if (t.id == g_id || d < 1.0f)
            {
                continue;
            }
            const float cosine = (vx * dx + vy * dy) / (d * length);
            if (cosine < 0.342f)
            {
                continue;
            }
            const float s = d * (2.0f - cosine);
            if (best < 0.0f || s < best)
            {
                best = s;
                out = t;
            }
        }
        return best >= 0.0f;
    }
}

void Targeting::update(float ax, float ay, bool directed, float rx, float ry, bool flicks, float walkX, float walkY)
{
    const Config::Controller& c = Config::controller;
    const float range = static_cast<float>(c.aimRange);

    // Is the current one still there?
    if (g_id)
    {
        Target t;
        if (AimAssist::locate(g_id, Kind::Enemy, t) && inRange(t, range * (g_locked ? kLockRange : 1.0f)))
        {
            set(t);
        }
        else
        {
            // Dead or gone. A kept lock goes on to the enemy nearest where this one was.
            g_id = 0;
            g_picked = false;
            if (g_locked && c.keepLock && nearest(g_x, g_y, range, t))
            {
                set(t);
            }
            else
            {
                g_locked = false;
            }
        }
    }

    const float push = std::sqrt(rx * rx + ry * ry);
    const float threshold = std::clamp(1.0f - c.targetSwitchSensitivity / 100.0f, 0.15f, 0.95f);
    if (push < threshold * 0.6f)
    {
        g_armed = true;
    }
    else if (flicks && g_armed && push >= threshold)
    {
        g_armed = false;
        Target t;
        if (step(rx, ry, range, t))
        {
            set(t);
            g_picked = true;
            g_pickWalkX = walkX;
            g_pickWalkY = walkY;
        }
    }
    else if (!flicks)
    {
        g_armed = false;    // pushed for something else: no flick until it came back
    }

    // A chosen soft target gives way once the hero heads another way (more than 90 degrees).
    if (g_picked && (walkX != 0.0f || walkY != 0.0f))
    {
        if (g_pickWalkX == 0.0f && g_pickWalkY == 0.0f)
        {
            g_pickWalkX = walkX;
            g_pickWalkY = walkY;
        }
        else if (walkX * g_pickWalkX + walkY * g_pickWalkY < 0.0f)
        {
            g_picked = false;
        }
    }

    if (!g_locked && !g_picked)
    {
        Target t;
        if (c.autoAim && AimAssist::find(Kind::Enemy, directed ? ax : 0.0f, directed ? ay : 0.0f, range,
                static_cast<float>(c.aimCone), t))
        {
            set(t);
        }
        else
        {
            g_id = 0;
        }
    }
    publish();
}

void Targeting::toggleLock()
{
    if (g_locked)
    {
        g_locked = false;
        g_picked = false;
    }
    else if (g_id)
    {
        g_locked = true;
    }
    publish();
}

bool Targeting::current(Target& out)
{
    if (!g_id)
    {
        return false;
    }
    out = {g_id, g_x, g_y};
    return true;
}

bool Targeting::locked()
{
    return g_locked;
}

void Targeting::reset()
{
    g_id = 0;
    g_locked = g_picked = false;
    g_armed = false;
    publish();
}
