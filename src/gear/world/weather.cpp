#include "weather.h"

#include "patch.h"
#include "engine/gear_addr.h"
#include "log.h"
#include "prof.h"

namespace
{
    decltype(Gear::Addr::weatherUpdate)::Ptr g_orig = nullptr;

    // 1/60 s less a 5 % tolerance, so a steady 60 fps (frames of 16.7 ms give or take) updates every frame and never every other one.
    constexpr float kStep = (1.0f / 60.0f) * 0.95f;
    float g_pending = 0;    // dt of the frames that did not call the game's update yet
    uint64_t g_frames = 0, g_calls = 0;     // for SACREDGEAR_PROF
    double g_lastLog = 0;

    void __fastcall hookWeather(void* self, void* edx, float dt)
    {
        g_pending += dt;
        ++g_frames;
        if (GearProf::g_on)
        {
            const double t = GearProf::now();
            if (t - g_lastLog >= 5.0)
            {
                g_lastLog = t;
                LOG("PROFC|{:.3f}|weather.frames|{}|{}|0", t, g_frames, g_calls);   // frames seen, the game's updates made
            }
        }
        // A pause, a long frame or a huge dt is passed on as it is; only the short frames are summed.
        if (g_pending < kStep && dt > 0)
        {
            return;
        }
        ++g_calls;
        const float total = g_pending;
        g_pending = 0;
        g_orig(self, edx, total);
    }
}

bool Weather::install()
{
    if (!Gear::Addr::weatherUpdate)
    {
        LOG("Weather: the weather update was not found: it runs every frame");
        return false;
    }
    LOG("Weather: update at {:08x}, at most one call per 1/60 s", static_cast<uintptr_t>(Gear::Addr::weatherUpdate.address));
    return Patch::hook(g_orig, Gear::Addr::weatherUpdate, hookWeather, "weatherUpdate");
}
