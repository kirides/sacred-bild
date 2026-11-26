#include "diag/layout_check.h"
#include "zoom.h"
#include "settings/config/camera.h"
#include "settings/config/debug.h"
#include "focus.h"
#include "ui/ui_state.h"
#include "log.h"
#include "patch.h"
#include "sacred/engine.h"
#include "sacred/mouse.h"
#include "sacred/world.h"
#include "display/resolution.h"

#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cmath>

namespace
{
    using namespace Sacred;
    using Config::Camera;

    decltype(Addr::cEngine_handleZoomInput)::Ptr g_orig = nullptr;     // the game's own function, not detoured

    constexpr float kHoldRate = 1.1f;       // a held key changes the zoom by this factor's exponent per second (2 -> 0.5 in ~1.3 s)
    constexpr float kNotch = 0.86f;         // a wheel notch scales the zoom by this
    constexpr float kEase = 16.0f;          // the shown zoom closes on the target by 1 - exp(-kEase * dt) per frame (~60 ms)
    constexpr float kRepeat = 0.35f;        // Steps: a held key steps again after this many seconds

    std::atomic<int> g_wheelDelta{0};       // from the window thread, in WM_MOUSEWHEEL units (120 = one notch)

    // The game thread's.
    bool g_known = false;
    float g_target = 1.0f;
    float g_shown = 1.0f;       // what we last gave the view
    bool g_keyIn = false, g_keyOut = false;
    float g_keyTime = 0.0f;
    bool g_startApplied = false;

    // Zoom=Original on a screen above 1080p: the game's three steps, scaled closer (see Camera::originalScale), run by
    // the Steps code here instead of the game's own.
    float originalScale()
    {
        const Camera& c = Config::camera;
        if (c.zoom != Camera::Zoom::Original)
        {
            return 1.0f;
        }
        const float s = c.originalScale > 0.0f ? c.originalScale
                                               : static_cast<float>(1080) / static_cast<float>(std::max(1, Resolution::height()));
        return std::clamp(s, 0.4f, 1.0f);   // the closest the zoom goes is 0.2
    }

    bool scaledOriginal()
    {
        return originalScale() < 0.999f;
    }

    bool stepsMode()
    {
        return Config::camera.zoom == Camera::Zoom::Steps || scaledOriginal();
    }

    // The Steps list and limits: the configured ones, or the scaled original's.
    float limitMin() { return scaledOriginal() ? 0.5f * originalScale() : Config::camera.zoomMin; }
    float limitMax() { return scaledOriginal() ? 2.0f * originalScale() : Config::camera.zoomMax; }

    // The first step beyond `zoom` in the direction (-1 = closer, +1 = farther), within the limits; the limit itself
    // when no step is left.
    float nextStep(float zoom, int direction)
    {
        const Camera& c = Config::camera;
        float best = direction < 0 ? limitMin() : limitMax();
        const std::vector<float> original{0.5f * originalScale(), originalScale(), 2.0f * originalScale()};
        for (float s : scaledOriginal() ? original : c.steps)
        {
            if (direction < 0 && s < zoom - 0.005f)
            {
                best = std::max(best, s);   // the steps are sorted, the limit is the floor
            }
            else if (direction > 0 && s > zoom + 0.005f)
            {
                best = std::min(best, s);
            }
        }
        return best;
    }

    bool keyDown(int vk)
    {
        return Focus::keyDown(vk);
    }

    void __fastcall hookHandleZoom(cEngine* engine, void* edx, float dt)
    {
        const Camera& c = Config::camera;
        if (c.zoom == Camera::Zoom::Original && !scaledOriginal())
        {
            g_orig(engine, edx, dt);
            return;
        }
        cWorldView* view = engine->worldView();
        if (!view)
        {
            g_orig(engine, edx, dt);
            return;
        }
        // Something else set the zoom between the frames (a game start, a script): follow it.
        if (!g_known || std::abs(view->zoom - g_shown) > 1e-4f)
        {
            g_target = g_shown = view->zoom;
            g_known = true;
            g_startApplied = false;
        }
        // The game's function also carries Sacred Gear's per-frame tick (Gear hooks it), so it always runs, with the
        // real dt. Its own zoom is undone below: a zoom between its steps would glide on to one, so the zoom it
        // saw last is set to where the glide has nothing to do (below 1 a zoom above it only snaps from 1 up; from 1 up
        // a zoom below it only snaps at 1 or below), and what the numpad keys add is overwritten by ours.
        *Addr::g_zoomPrevStep = view->zoom < 1.0f ? 0.0f : 3.0f;
        g_orig(engine, edx, dt);
        view = engine->worldView();
        if (!view)
        {
            return;
        }
        dt = std::clamp(dt, 0.0f, 0.1f);
        const float speed = c.zoomSpeed / 100.0f;
        if (!g_startApplied && c.startZoom > 0.0f)
        {
            g_target = c.startZoom;
        }
        else if (!g_startApplied && scaledOriginal())
        {
            g_target = originalScale();     // the game starts at 1, its middle step
        }
        g_startApplied = true;

        const int wheelDelta = g_wheelDelta.exchange(0);
        const float notches = static_cast<float>(wheelDelta) / 120.0f;
        const bool blocked = *Addr::getPauseState() != 0 || *Addr::g_textInputActive != 0 || keyDown(VK_SHIFT);
        const bool in = !blocked && keyDown(VK_ADD);    // numpad +: closer
        const bool out = !blocked && keyDown(VK_SUBTRACT);

        if (!stepsMode())
        {
            const float hold = (in ? -1.0f : 0.0f) + (out ? 1.0f : 0.0f);
            g_target *= std::exp(hold * kHoldRate * speed * dt);
            g_target *= std::pow(kNotch, notches * speed);
        }
        else
        {
            g_keyTime += dt;
            const bool press = (in && !g_keyIn) || (out && !g_keyOut);
            const bool repeat = (in || out) && g_keyTime >= kRepeat;
            if (press || repeat)
            {
                g_keyTime = 0.0f;
                g_target = nextStep(g_target, in ? -1 : 1);
            }
            if (notches != 0.0f)
            {
                const int count = std::max(1, static_cast<int>(std::lround(std::abs(notches))));
                for (int i = 0; i < count; ++i)
                {
                    g_target = nextStep(g_target, notches > 0 ? -1 : 1);
                }
            }
        }
        if (Config::debug.uiTrace && (in || out || wheelDelta))
        {
            LOG("Zoom: in {} out {} wheel {} blocked {} (pause {} text {}), target {:.3f} shown {:.3f}", in, out, wheelDelta, blocked,
                static_cast<int>(*Addr::getPauseState()), static_cast<int>(*Addr::g_textInputActive), g_target, view->zoom);
        }
        g_keyIn = in;
        g_keyOut = out;
        g_target = std::clamp(g_target, limitMin(), limitMax());

        const float diff = g_target - g_shown;
        float next = g_shown + diff * (1.0f - std::exp(-kEase * dt));
        if (std::abs(g_target - next) < 0.0005f)
        {
            next = g_target;
        }
        if (next != view->zoom)
        {
            Addr::cWorldView_setZoom(view, next);
            g_shown = view->zoom;
        }
    }
}

void Zoom::install()
{
    if ((Config::camera.zoom == Camera::Zoom::Original && !scaledOriginal()) || !Addr::cEngine_handleZoomInput || !Addr::zoomInputCall || !Addr::cWorldView_setZoom ||
        !Addr::getPauseState || !Addr::g_textInputActive || !Addr::g_zoomPrevStep)
    {
        return;
    }
    if (!Sacred::Layout::worldZoom())
    {
        LOG("Zoom: off, the world view is laid out differently in this exe");
        return;
    }
    g_orig = Addr::cEngine_handleZoomInput.ptr();
    const bool ok = Patch::redirectCall(Addr::zoomInputCall, reinterpret_cast<const void*>(&hookHandleZoom));
    LOG("Zoom: {} mode, {:.2f} .. {:.2f}, call site {}", stepsMode() ? (scaledOriginal() ? "original (scaled)" : "steps") : "smooth", limitMin(), limitMax(), ok ? "retargeted" : "not found");
}

bool Zoom::wheel(int delta)
{
    if (!g_orig || !Config::camera.zoomWheel || delta == 0 || UiState::mode() != UiState::Mode::Game ||
        UiState::exclusiveWindow() || UiState::typing() || UiState::inputBlocked())
    {
        return false;
    }
    cUI_Manager* manager = UiState::manager();
    cMouse* mouse = cMouse::instance();
    if (!manager || !mouse || manager->isCursorOverUi(mouse->x, mouse->y))
    {
        return false;
    }
    g_wheelDelta.fetch_add(delta);
    return true;
}
