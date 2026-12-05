#include "controller.h"
#include "layout_screen.h"
#include "aim_assist.h"
#include "render/target_glow.h"
#include "display/focus.h"
#include "display/window_fit.h"
#include "render/frame_hooks.h"
#include "gear_nav.h"
#include "hero_move.h"
#include "display/resolution.h"
#include "ui/ui_canvas.h"
#include "ui_nav.h"
#include "ui/ui_state.h"
#include "bindings.h"
#include "targeting.h"
#include "gamepad.h"
#include "inject.h"
#include "input_mode.h"
#include "overlay/overlay.h"
#include "prompts.h"
#include "radial.h"
#include "settings/config.h"
#include "settings/config/controller.h"
#include "log.h"
#include "patch.h"
#include "sacred/engine.h"
#include "sacred/ui.h"

#include <intrin.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace
{
    using namespace Sacred;
    using Bindings::Action;

    // Read by the window's thread (getClientCursorPos) as well.
    std::atomic<bool> g_drive{false};           // the controller has the cursor
    std::atomic<int64_t> g_cursor{0};           // client pixels, x << 32 | y
    std::atomic<bool> g_hideCursor{false};
    std::atomic<int64_t> g_override{0};         // clickAt's position ...
    std::atomic<DWORD> g_overrideUntil{0};      // ... until this tick
    std::atomic<bool> g_overrideOn{false};
    uint32_t g_glowTarget = 0;                  // the enemy this frame's controller targets (TargetGlow)
    std::atomic<bool> g_focusCursor{false};     // the hover cursor of what the hero stands at is drawn

    // The presenting thread's.
    float g_x = 0.0f, g_y = 0.0f;
    int64_t g_lastQpc = 0;
    int64_t g_qpcFrequency = 1;

    enum class Context
    {
        None,       // loading, cinematics, outside the game's windows
        Ui,         // menus and windows: the sticks move the cursor
        Game,       // walking and fighting
        Dialog,     // an NPC dialog with answers: A is Enter (the first answer), B clicks the second (Esc opens the
                    // game menu over it)
        Book,       // the log book: tabs, pages and list entries on buttons and sticks, no cursor
    };
    Context g_context = Context::None;
    bool g_cursorMode = false;                  // the Cursor action: windows' controls in game too
    // Buttons held when the context changed (or SacredBild's screen closed): they act again only once released, so
    // the A that answered a message box doesn't click the next screen too.
    uint32_t g_suppressed = 0;
    uint32_t g_radialMasked = 0;    // buttons the radial menu has

    Bindings::Resolver g_resolver;
    Bindings::Set g_held;                       // actions held in the last frame
    struct TapUp
    {
        int vk;
        int64_t due;
    };
    std::vector<TapUp> g_tapUp;                 // tapped keys, released when due

    // Game
    float g_faceX = 0.0f, g_faceY = 1.0f;       // the hero's last walking direction (screen)
    bool g_moving = false;
    int64_t g_orderQpc = 0;                     // the last move order or check (HeroMove)

    struct Attack
    {
        bool active = false;
        Action action = Action::Primary;
        int button = VK_LBUTTON;
        uint32_t target = 0;
        AimAssist::Kind kind = AimAssist::Kind::Enemy;
        bool down = false;      // the mouse button is down
        bool ctrl = false;      // no target: attack in place (Ctrl)
        bool done = false;      // a click on something to use went out; nothing more until released
    };
    Attack g_attack;
    // Ground aim: a combat art button pressed with the right stick pushed places a reticle (from the target) that the
    // stick moves; letting go of the button casts there.
    struct GroundAim
    {
        bool active = false;
        Action action = Action::Secondary;
        float x = 0.0f, y = 0.0f;   // the reticle, screen pixels
        int cast = 0;               // frames of the click still to go (2: button down, 1: up)
    };
    GroundAim g_ground;
    uint32_t g_use = 0;         // the usable thing InteractNext / InteractPrevious chose; 0: none

    // Menus and windows
    uint32_t g_repeatButton = 0;
    DWORD g_clickTick = 0;                      // the last A click, for double clicks
    float g_clickX = 0.0f, g_clickY = 0.0f;
    int64_t g_repeatQpc = 0;
    float g_wheel = 0.0f;

    constexpr float kRepeatDelay = 0.4f;        // D-pad: first repeat, then every
    constexpr float kRepeatInterval = 0.12f;
    constexpr float kNudge = 24.0f;             // D-pad step without a control that way, 1024x768 pixels
    constexpr float kWheelRate = 10.0f;         // wheel notches per second at full deflection
    constexpr float kStallCheck = 0.2f;         // walking: whether the hero still moves, this often
    constexpr uint32_t kUiButtons = Gamepad::A | Gamepad::B | Gamepad::X | Gamepad::Up | Gamepad::Down |
        Gamepad::Left | Gamepad::Right;
    constexpr uint32_t kBookButtons = Gamepad::B | Gamepad::LB | Gamepad::RB | Gamepad::Up | Gamepad::Down;

    // A held direction (stick or D-pad) as presses: one when pushed, more while held.
    struct Repeat
    {
        int direction = 0;
        int64_t due = 0;

        // -1 / 1 on a press or a repeat, else 0.
        int update(int held, int64_t tick)
        {
            if (held != direction)
            {
                direction = held;
                due = tick + static_cast<int64_t>(kRepeatDelay * g_qpcFrequency);
                return held;
            }
            if (held && tick >= due)
            {
                due = tick + static_cast<int64_t>(kRepeatInterval * g_qpcFrequency);
                return held;
            }
            return 0;
        }
    };
    Repeat g_bookSection, g_bookLeftPage, g_bookEntry, g_bookRightPage;   // the log book

    int64_t qpc()
    {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        return now.QuadPart;
    }

    float seconds(int64_t ticks)
    {
        return static_cast<float>(ticks) / static_cast<float>(g_qpcFrequency);
    }

    int64_t pack(int x, int y)
    {
        return (static_cast<int64_t>(x) << 32) | static_cast<uint32_t>(y);
    }

    POINT unpack(int64_t v)
    {
        return {static_cast<LONG>(v >> 32), static_cast<LONG>(static_cast<int32_t>(v & 0xFFFFFFFF))};
    }

    float uiScale()
    {
        return Resolution::height() / 768.0f;
    }

    // Moves the controller's cursor; the game hears of it through a mouse move.
    void setCursor(float x, float y)
    {
        g_x = std::clamp(x, 0.0f, static_cast<float>(Resolution::width() - 1));
        g_y = std::clamp(y, 0.0f, static_cast<float>(Resolution::height() - 1));
        const int64_t p = pack(static_cast<int>(std::lround(g_x)), static_cast<int>(std::lround(g_y)));
        if (g_cursor.exchange(p) != p)
        {
            Inject::mouseMove();
        }
    }

    // Pressed now, released 80 ms later like a key press: the game polls some keys (Enter in NPC dialogs) at its own
    // pace and can miss a key that is down for a single frame.
    void tap(int vk)
    {
        Inject::key(vk, true);
        g_tapUp.push_back({vk, qpc() + g_qpcFrequency * 80 / 1000});
    }

    // An action's key for a frame: tapped on the press, held with the button, or its character on the press.
    void pressKey(const Bindings::Info& info, bool held, bool pressed)
    {
        switch (info.press)
        {
        case Bindings::Press::Hold:
            if (info.vk == VK_MENU)
            {
                Inject::hold(VK_MENU, held);    // its key message would open the window menu
            }
            else
            {
                Inject::key(info.vk, held);
            }
            break;
        case Bindings::Press::Toggle:
            if (pressed)
            {
                Inject::key(info.vk, !Inject::held(info.vk));
            }
            break;
        default:
            if (pressed)
            {
                tap(info.vk);
            }
            break;
        }
    }

    // Lets go of everything the controller holds in the game.
    void releaseAll()
    {
        g_suppressed = Gamepad::state().buttons;
        Inject::releaseAll();
        g_tapUp.clear();
        g_attack = {};
        g_ground = {};
        g_use = 0;
        if (g_moving)
        {
            HeroMove::stop();
            g_moving = false;
        }
        g_repeatButton = 0;
        g_wheel = 0.0f;
        g_bookSection = g_bookLeftPage = g_bookEntry = g_bookRightPage = {};
        g_focusCursor = false;
        AimAssist::pickGame();
        Radial::close();
    }

    // The savegame window the controller saw open last (snapToNewestSavegame).
    cUI_Savegame* g_savegames = nullptr;

    void start()
    {
        g_savegames = UiNav::savegames();   // what is open was the mouse's to pick from
        POINT p = {};
        GetCursorPos(&p);
        if (HWND window = Focus::window())
        {
            ScreenToClient(window, &p);
            p = WindowFit::clientToGame(p);     // a resized window
        }
        g_x = static_cast<float>(p.x);
        g_y = static_cast<float>(p.y);
        g_cursor = pack(p.x, p.y);
        g_drive = true;
    }

    void stop()
    {
        releaseAll();
        g_drive = false;
        g_hideCursor = false;
        g_context = Context::None;
        g_cursorMode = false;
    }

    bool shown(const cUI_Control2* window)
    {
        return window && window->visible();
    }

    // A modal window that just opened (message box, game menu) gets the cursor on its OK or first entry: A answers
    // it, B (Esc) cancels.
    cUI_Window2* g_modal = nullptr;

    bool g_gearModal = false;

    void snapToModal()
    {
        // A mod screen that just opened gets the cursor on its first widget.
        const bool gear = GearNav::modal();
        if (gear != g_gearModal)
        {
            g_gearModal = gear;
            float x, y;
            if (gear && GearNav::home(x, y))
            {
                setCursor(x, y);
                return;
            }
        }
        cUI_Window2* m = UiNav::modal();
        if (m == g_modal)
        {
            return;
        }
        g_modal = m;
        float x, y;
        if (m && UiNav::home(m, x, y))
        {
            setCursor(x, y);
        }
    }

    // The load screen that just opened selects its newest savegame, with the cursor on it. Its list is filled and
    // its rows are selected on the window's thread, so the newest one is looked for there.
    std::atomic<int> g_newestRow{-1};

    void selectNewest(void*)
    {
        g_newestRow = UiNav::selectNewestSavegame();
    }

    void snapToNewestSavegame()
    {
        cUI_Savegame* window = UiNav::savegames();
        if (window != g_savegames)
        {
            g_savegames = window;
            g_newestRow = -1;
            if (window)
            {
                Inject::call(&selectNewest, nullptr);
            }
        }
        float x, y;
        if (const int row = g_newestRow.exchange(-1); row >= 0 && window && UiNav::savegameRowPoint(row, x, y))
        {
            setCursor(x, y);
        }
    }

    // A window that takes the cursor is shown (not the HUD: taskbar, minimap, overview map, chat, party portraits).
    bool windowOpen()
    {
        return UiState::cursorWindowShown() || UiNav::modal() != nullptr || GearNav::windowOpen();
    }

    Context detect()
    {
        cUI_Manager* manager = cUI_Manager::instance();
        if (!manager)
        {
            return Context::None;
        }
        const uint32_t flags = manager->flags;
        if (flags & cUI_Manager::cinematic)
        {
            return Context::None;
        }
        if (cEngine* engine = FrameHooks::engine(); engine && (engine->flags & cEngine::loading))
        {
            return Context::None;   // loading
        }
        const bool inGame = (flags & cUI_Manager::inGame) && !(flags & cUI_Manager::inMenus);
        if (GearNav::modal())
        {
            return Context::Ui;     // a mod screen (the mod manager, the mod menu) has the pad
        }
        if (inGame && UiNav::npcDialogOpen() && !UiNav::modal())
        {
            return Context::Dialog;
        }
        if (inGame && !g_cursorMode && UiNav::logBook() && !UiNav::modal())
        {
            return Context::Book;
        }
        float hx, hy;
        if (!inGame || g_cursorMode || windowOpen() || !AimAssist::hero(hx, hy))
        {
            return Context::Ui;
        }
        return Context::Game;
    }

    // Diagnostics, the first changes of a session: what the UI manager shows (windows by slot and class, popups).
    void traceUi(cUI_Manager* manager)
    {
        static std::string last;
        static int lines = 0;
        if (lines >= 100)
        {
            return;
        }
        std::string seen;
        // Windows by their place in the manager.
        const auto add = [&](const cUI_Window2* window, const void* place) {
            if (shown(window))
            {
                seen += Fmt::format("{}@{:x} ", UiNav::className(window),
                    static_cast<const uint8_t*>(place) - reinterpret_cast<const uint8_t*>(manager));
            }
        };
        for (cUI_Window2*& window : manager->windows)
        {
            add(window, &window);
        }
        for (cUI_Window2*& menu : manager->menus)
        {
            add(menu, &menu);
        }
        add(manager->dialog, &manager->dialog);
        add(manager->textLines(), manager->textLines());
        if (cUI_BusyDlg* box = manager->dialog; shown(box))
        {
            seen += Fmt::format("[{} buttons] ", UiNav::buttonCount(box));
        }
        if (manager->popups.size() < 256)
        {
            for (cUI_Popup* popup : manager->popups)
            {
                if (shown(popup))
                {
                    seen += "popup:" + UiNav::className(popup) + "{" + UiNav::contents(popup) + "} ";
                }
            }
        }
        seen += Fmt::format("| flags {:x}", manager->flags);
        if (seen != last)
        {
            last = seen;
            ++lines;
            LOG("Controller: UI shows {}", seen);
        }
    }

    // ---- Menus and windows ----

    // Window keys bound to buttons that the context leaves free (Start: Esc, Back: inventory, ...).
    void windowKeys(const Bindings::Set& pressed, uint32_t taken)
    {
        for (int i = 0; i < Bindings::actionCount; ++i)
        {
            const Bindings::Info& info = Bindings::info(static_cast<Action>(i));
            const Bindings::Binding b = Bindings::get(static_cast<Action>(i));
            if (pressed[i] && info.vk && std::string_view(info.group) == "Windows" && !(b.button & taken))
            {
                pressKey(info, false, true);
            }
        }
    }

    void click(float x, float y)
    {
        Controller::clickAt(static_cast<int>(std::lround(x)), static_cast<int>(std::lround(y)));
    }

    // On the window's thread: scrolls the savegame list (high half, -1: not) and selects a row (low half).
    void selectSavegame(void* rowAndScroll)
    {
        const auto packed = static_cast<int32_t>(reinterpret_cast<intptr_t>(rowAndScroll));
        UiNav::selectSavegame(static_cast<int16_t>(packed >> 16), static_cast<int16_t>(packed & 0xFFFF));
    }

    void selectSavegame(int scrollTo, int row)
    {
        Inject::call(&selectSavegame, reinterpret_cast<void*>(static_cast<intptr_t>((scrollTo << 16) | (row & 0xFFFF))));
    }

    void dpadStep(uint32_t button)
    {
        const float dx = button == Gamepad::Left ? -1.0f : button == Gamepad::Right ? 1.0f : 0.0f;
        const float dy = button == Gamepad::Up ? -1.0f : button == Gamepad::Down ? 1.0f : 0.0f;
        float x, y;
        // Left / right on a mod's slider changes its value (the cursor stays).
        if (dx != 0.0f && GearNav::onSlider(g_x, g_y))
        {
            GearNav::postNudge(static_cast<int>(dx));
            return;
        }
        // Up / down in a mod's scroll area: to the next widget inside it, else it scrolls (Sacred Gear).
        GearNav::Stop area;
        if (dy != 0.0f && GearNav::scrollAreaAt(g_x, g_y, area))
        {
            // At the end of the list (its top for up, its bottom for down) there is nothing to scroll: the pad leaves it for the control beyond.
            const bool atEnd = (area.kind & (dy > 0.0f ? 8 : 4)) != 0;
            if (UiNav::next(g_x, g_y, dx, dy, x, y))
            {
                const bool inside = x >= area.left && x < area.right && y >= area.top && y < area.bottom;
                if (inside && !(x == area.x && y == area.y))
                {
                    setCursor(x, y);
                    return;
                }
                if (atEnd && !inside)
                {
                    setCursor(x, y);
                    return;
                }
            }
            if (!atEnd)
            {
                GearNav::postScroll(static_cast<int>(dy));
            }
            return;
        }
        // Up / down in the savegame list: row by row, scrolling it at its ends; the row is selected.
        int row, scrollTo;
        if (dy != 0.0f && UiNav::savegameStep(g_x, g_y, static_cast<int>(dy), row, scrollTo))
        {
            if (row >= 0 && UiNav::savegameRowPoint(row, x, y))
            {
                selectSavegame(scrollTo, row);
                setCursor(x, y);
            }
            return;
        }
        if (UiNav::next(g_x, g_y, dx, dy, x, y))
        {
            setCursor(x, y);
            if (const int onRow = UiNav::savegameRow(x, y); onRow >= 0)
            {
                selectSavegame(-1, onRow);
            }
        }
        else
        {
            setCursor(g_x + dx * kNudge * uiScale(), g_y + dy * kNudge * uiScale());
        }
    }

    void uiFrame(float dt, const Bindings::Set& pressed)
    {
        const Gamepad::State& s = Gamepad::state();
        // Left stick: the cursor, slow near the center for aiming at small things.
        const float magnitude = std::sqrt(s.lx * s.lx + s.ly * s.ly);
        if (magnitude > 0.0f)
        {
            const float speed = Config::controller.cursorSpeed * uiScale() * magnitude * dt;
            setCursor(g_x + s.lx * speed, g_y - s.ly * speed);
        }
        // D-pad: to the next control that way, repeating while held.
        const int64_t now = qpc();
        const uint32_t dpad = s.buttons & (Gamepad::Up | Gamepad::Down | Gamepad::Left | Gamepad::Right);
        const uint32_t dpadPressed = Gamepad::pressed() & dpad;
        if (dpadPressed)
        {
            g_repeatButton = dpadPressed & (~dpadPressed + 1);
            g_repeatQpc = now + static_cast<int64_t>(kRepeatDelay * g_qpcFrequency);
            dpadStep(g_repeatButton);
        }
        else if (g_repeatButton && (dpad & g_repeatButton))
        {
            if (now >= g_repeatQpc)
            {
                g_repeatQpc = now + static_cast<int64_t>(kRepeatInterval * g_qpcFrequency);
                dpadStep(g_repeatButton);
            }
        }
        else
        {
            g_repeatButton = 0;
        }
        // A / X: left / right mouse button (held: drag), B: Esc. A second A within the double-click time and
        // distance is a double click, as Windows makes of the mouse's (loading a savegame, ...); a third starts over.
        const uint32_t buttons = s.buttons & ~g_suppressed;
        const bool aDown = (buttons & Gamepad::A) != 0;
        if (aDown && !Inject::held(VK_LBUTTON))
        {
            const DWORD tick = GetTickCount();
            const bool doubleClick = tick - g_clickTick <= GetDoubleClickTime() &&
                std::fabs(g_x - g_clickX) * 2.0f <= GetSystemMetrics(SM_CXDOUBLECLK) &&
                std::fabs(g_y - g_clickY) * 2.0f <= GetSystemMetrics(SM_CYDOUBLECLK);
            Inject::button(VK_LBUTTON, true, doubleClick);
            g_clickTick = doubleClick ? tick - GetDoubleClickTime() - 1 : tick;
            g_clickX = g_x;
            g_clickY = g_y;
        }
        else if (!aDown)
        {
            Inject::button(VK_LBUTTON, false);
        }
        // X: a menu screen's second button ("Erstellen") if it has one, else the right mouse button.
        UiNav::Rect r;
        const bool secondary = UiNav::screenButton(UiNav::ScreenButton::Secondary, r);
        if (secondary && (Gamepad::pressed() & Gamepad::X))
        {
            click((r.left + r.right) * 0.5f, (r.top + r.bottom) * 0.5f);
        }
        Inject::button(VK_RBUTTON, !secondary && (buttons & Gamepad::X) != 0);
        // LB / RB: the inventory's previous / next page.
        if (const uint32_t shoulder = Gamepad::pressed() & (Gamepad::LB | Gamepad::RB); shoulder && GearNav::windowOpen())
        {
            // A mod's screen or window pages with them (the mod manager's tabs and list, ...).
            GearNav::postPage((shoulder & Gamepad::RB) ? 1 : -1);
        }
        else if (shoulder && !UiNav::modal())
        {
            float x, y;
            if (UiNav::inventoryTab((shoulder & Gamepad::RB) ? 1 : -1, x, y))
            {
                click(x, y);
            }
        }
        // Start / B on a menu screen with such buttons: "Weiter" / "Logout", "Beitreten" / "Zurück" (Esc doesn't
        // leave every one).
        uint32_t taken = kUiButtons;
        if ((Gamepad::pressed() & Gamepad::Start) && UiNav::screenButton(UiNav::ScreenButton::Accept, r))
        {
            click((r.left + r.right) * 0.5f, (r.top + r.bottom) * 0.5f);
            taken |= Gamepad::Start;
        }
        if (Gamepad::pressed() & Gamepad::B)
        {
            // A message box's Cancel (Esc cancels few of them), else Esc.
            float x, y;
            if (GearNav::windowOpen())
            {
                GearNav::postBack();    // a mod screen or window closes (or steps back)
            }
            else if (UiNav::cancelButton(x, y))
            {
                click(x, y);
            }
            else if (UiNav::screenButton(UiNav::ScreenButton::Back, r))
            {
                click((r.left + r.right) * 0.5f, (r.top + r.bottom) * 0.5f);
            }
            else
            {
                tap(VK_ESCAPE);
            }
        }
        // Right stick: the mouse wheel (lists, zoom).
        if (s.ry == 0.0f)
        {
            g_wheel = 0.0f;
        }
        g_wheel += s.ry * kWheelRate * dt;
        for (; g_wheel >= 1.0f; g_wheel -= 1.0f)
        {
            Inject::wheel(WHEEL_DELTA);
        }
        for (; g_wheel <= -1.0f; g_wheel += 1.0f)
        {
            Inject::wheel(-WHEEL_DELTA);
        }
        windowKeys(pressed, taken);
    }

    // ---- The log book ----

    int axis(float v)
    {
        return v >= 0.5f ? 1 : v <= -0.5f ? -1 : 0;
    }

    // On the window's thread: the list's hit test measures its texts as the game's own clicks do.
    void stepEntry(void* step)
    {
        float x, y;
        if (UiNav::bookEntry(static_cast<int>(reinterpret_cast<intptr_t>(step)), x, y))
        {
            click(x, y);
        }
    }

    // LB / RB: the tabs across the top; D-pad up / down: the tabs down the left edge; left stick up / down: the list's
    // entries, left / right: its pages; right stick: the right page's pages (right or down: the next); B: Esc. Each
    // clicks the game's own control.
    void bookFrame(const Bindings::Set& pressed)
    {
        const Gamepad::State& s = Gamepad::state();
        const uint32_t down = Gamepad::pressed();
        const int64_t now = qpc();
        const bool leftAcross = std::fabs(s.lx) >= std::fabs(s.ly);
        const int section = g_bookSection.update((s.buttons & Gamepad::Down) ? 1 : (s.buttons & Gamepad::Up) ? -1 : 0, now);
        const int leftPage = g_bookLeftPage.update(leftAcross ? axis(s.lx) : 0, now);
        const int entry = g_bookEntry.update(leftAcross ? 0 : -axis(s.ly), now);
        const int rightPage = g_bookRightPage.update(axis(std::fabs(s.rx) >= std::fabs(s.ry) ? s.rx : -s.ry), now);
        float x = 0.0f, y = 0.0f;
        bool found = false;
        if (down & (Gamepad::LB | Gamepad::RB))
        {
            found = UiNav::bookTab((down & Gamepad::RB) ? 1 : -1, x, y);
        }
        else if (section)
        {
            found = UiNav::bookSection(section, x, y);
        }
        else if (leftPage)
        {
            found = UiNav::bookPage(false, leftPage, x, y);
        }
        else if (rightPage)
        {
            found = UiNav::bookPage(true, rightPage, x, y);
        }
        else if (entry)
        {
            Inject::call(&stepEntry, reinterpret_cast<void*>(static_cast<intptr_t>(entry)));
        }
        if (found)
        {
            click(x, y);
        }
        if (down & Gamepad::B)
        {
            tap(VK_ESCAPE);
        }
        windowKeys(pressed, kBookButtons);
    }

    // Screen pixels per 1024x768 pixel.
    float canvasScale()
    {
        return (UiCanvas::toPhysicalY(768) - UiCanvas::toPhysicalY(0)) / 768.0f;
    }

    // ---- Walking and fighting ----

    // A hit at or below the low-health mark (the portrait pulses below a quarter) rumbles, the stronger the less
    // health is left.
    constexpr float kLowHealth = 0.25f;
    int g_lastHealth = -1;

    void lowHealthRumble()
    {
        int health = 0, maximum = 0;
        if (!AimAssist::heroHealth(health, maximum) || maximum <= 0)
        {
            g_lastHealth = -1;
            return;
        }
        const float ratio = static_cast<float>(health) / static_cast<float>(maximum);
        if (g_lastHealth >= 0 && health < g_lastHealth && health > 0 && ratio < kLowHealth)
        {
            Gamepad::rumble(0.35f + 0.65f * (1.0f - ratio / kLowHealth), 220);
        }
        g_lastHealth = health;
    }

    // Where the hero stands on the screen: the center minus twice the view's offset (the camera trails the hero), the
    // point the game's own hold-to-walk measures the cursor from.
    void heroGround(float& x, float& y)
    {
        int ox = 0, oy = 0;
        if (cEngine* engine = cEngine::instance())
        {
            engine->viewOffset(ox, oy);
        }
        x = Resolution::width() * 0.5f - 2.0f * ox;
        y = Resolution::height() * 0.5f - 2.0f * oy;
    }

    // Ends the walk: the hero would go on following the cursor, so he gets the order to stop that letting go of
    // hold-to-walk gives. `order` false: an attack takes over and gives its own.
    void stopMoving(bool order)
    {
        if (!g_moving)
        {
            return;
        }
        g_moving = false;
        Inject::key(VK_SHIFT, false);
        if (order)
        {
            HeroMove::stop();
        }
        else
        {
            HeroMove::release();
        }
        AimAssist::pickGame();
    }

    // The cursor goes `radius` ahead of the hero and the hero follows it (HeroMove), in any direction to the pixel.
    // One order starts the walk; a hero something stopped gets it again, so he walks on once the way is free.
    void walk(float mx, float my, float magnitude)
    {
        if (magnitude <= 0.0f)
        {
            stopMoving(true);
            return;
        }
        const float dx = mx / magnitude, dy = my / magnitude;
        const float radius = static_cast<float>(Config::controller.moveRadius);
        AimAssist::pickNothing();   // the cursor ahead never highlights what it passes over
        Inject::key(VK_SHIFT, Config::controller.walk && magnitude < 0.5f);
        float gx, gy;
        heroGround(gx, gy);
        setCursor(gx + dx * radius, gy + dy * radius);
        const int64_t now = qpc();
        const int x = static_cast<int>(std::lround(g_x)), y = static_cast<int>(std::lround(g_y));
        if (!g_moving)
        {
            g_moving = true;
            HeroMove::follow(x, y);
        }
        else if (seconds(now - g_orderQpc) >= kStallCheck)
        {
            HeroMove::keepWalking(x, y);
        }
        else
        {
            return;
        }
        g_orderQpc = now;
    }

    void endAttack()
    {
        if (g_attack.down)
        {
            Inject::button(g_attack.button, false);
        }
        g_attack = {};
        AimAssist::pickGame();
    }

    // The targeted enemy (Targeting), else (`interact`) the best thing to use nearby, toward `ax, ay` if `directed`.
    bool findTarget(bool interact, float ax, float ay, bool directed, AimAssist::Kind& kind, AimAssist::Target& t)
    {
        if (Targeting::current(t))
        {
            kind = AimAssist::Kind::Enemy;
            return true;
        }
        const float range = static_cast<float>(Config::controller.aimRange);
        const float cone = static_cast<float>(Config::controller.aimCone);
        if (interact && AimAssist::find(AimAssist::Kind::Interact, directed ? ax : 0.0f, directed ? ay : 0.0f,
                range * 0.5f, cone, t))
        {
            kind = AimAssist::Kind::Interact;
            return true;
        }
        return false;
    }

    float useRange()
    {
        return Config::controller.aimRange * 0.75f;
    }

    // The next (step 1: clockwise) or previous usable thing around the hero, the nearest one first.
    void cycleUse(int step, float hx, float hy)
    {
        std::vector<AimAssist::Target> all;
        AimAssist::list(AimAssist::Kind::Interact, useRange(), all);
        if (all.empty())
        {
            g_use = 0;
            return;
        }
        std::sort(all.begin(), all.end(), [&](const AimAssist::Target& a, const AimAssist::Target& b) {
            const float aa = std::atan2(a.y - hy, a.x - hx), ab = std::atan2(b.y - hy, b.x - hx);
            return aa != ab ? aa < ab : a.id < b.id;
        });
        const int count = static_cast<int>(all.size());
        const auto at = std::find_if(all.begin(), all.end(), [](const AimAssist::Target& t) { return t.id == g_use; });
        int index;
        if (at != all.end())
        {
            index = (static_cast<int>(at - all.begin()) + step + count) % count;
        }
        else
        {
            const auto distance = [&](const AimAssist::Target& t) { return std::hypot(t.x - hx, t.y - hy); };
            index = static_cast<int>(std::min_element(all.begin(), all.end(),
                [&](const AimAssist::Target& a, const AimAssist::Target& b) { return distance(a) < distance(b); }) -
                all.begin());
        }
        g_use = all[index].id;
    }

    // The chosen usable thing while it is there and near.
    bool chosenUse(AimAssist::Target& t)
    {
        float hx, hy;
        AimAssist::hero(hx, hy);
        if (g_use && AimAssist::locate(g_use, AimAssist::Kind::Interact, t) && std::hypot(t.x - hx, t.y - hy) <= useRange())
        {
            return true;
        }
        g_use = 0;
        return false;
    }

    // Aims the attack: the best enemy (for Primary, else something to use nearby), or in place toward `ax, ay`.
    void acquire(float ax, float ay, bool directed, float hx, float hy)
    {
        AimAssist::Target t;
        const bool first = g_attack.action == Action::Primary && !g_attack.target;
        if (first && chosenUse(t))
        {
            g_attack.kind = AimAssist::Kind::Interact;
            g_use = 0;
        }
        else if (!findTarget(first, ax, ay, directed, g_attack.kind, t))
        {
            g_attack.target = 0;
            g_attack.ctrl = g_attack.action == Action::Primary;
            AimAssist::pickNothing();
            const float reach = Config::controller.moveRadius * 0.6f;
            setCursor(hx + ax * reach, hy + ay * reach);
            return;
        }
        g_attack.target = t.id;
        g_attack.ctrl = false;
        AimAssist::pickTarget(t.id);
        setCursor(t.x, t.y);
    }

    void beginAttack(Action action, float ax, float ay, bool directed, float hx, float hy)
    {
        stopMoving(false);
        endAttack();
        g_attack.active = true;
        g_attack.action = action;
        g_attack.button = action == Action::Primary ? VK_LBUTTON : VK_RBUTTON;
        acquire(ax, ay, directed, hx, hy);
        // The button goes down next frame, once the cursor is on the target.
    }

    void updateAttack(float ax, float ay, bool directed, float hx, float hy)
    {
        if (g_attack.done)
        {
            return;
        }
        if (g_attack.target)
        {
            AimAssist::Target t;
            if (AimAssist::locate(g_attack.target, g_attack.kind, t))
            {
                setCursor(t.x, t.y);
            }
            else if (g_attack.kind == AimAssist::Kind::Interact)
            {
                // Picked up, opened, gone.
                if (g_attack.down)
                {
                    Inject::button(g_attack.button, false);
                    g_attack.down = false;
                }
                g_attack.done = true;
                return;
            }
            else
            {
                // Dead or gone: on to the next enemy.
                if (g_attack.down)
                {
                    Inject::button(g_attack.button, false);
                    g_attack.down = false;
                }
                // Targeting dropped it this frame already and holds the next one.
                acquire(ax, ay, directed, hx, hy);
                return;
            }
        }
        else
        {
            const float reach = Config::controller.moveRadius * 0.6f;
            setCursor(hx + ax * reach, hy + ay * reach);
        }
        if (!g_attack.down)
        {
            Inject::button(g_attack.button, true);
            g_attack.down = true;
        }
        else if (g_attack.kind == AimAssist::Kind::Interact && g_attack.target)
        {
            // Talking, opening and picking up take a click, not a held button.
            Inject::button(g_attack.button, false);
            g_attack.down = false;
            g_attack.done = true;
        }
    }

    // The hero stands: what Attack would hit or use is hovered as with the mouse (the world pick returns it, the
    // cursor is on it), so the game highlights it and picks its hover cursor (talk, trade, use), which is drawn.
    void focus(float ax, float ay, bool directed)
    {
        AimAssist::Kind kind;
        AimAssist::Target t;
        if (chosenUse(t))
        {
            kind = AimAssist::Kind::Interact;
        }
        else if (!findTarget(true, ax, ay, directed, kind, t))
        {
            g_focusCursor = false;
            AimAssist::pickNothing();
            return;
        }
        AimAssist::pickTarget(t.id);
        setCursor(t.x, t.y);
        g_focusCursor = kind == AimAssist::Kind::Interact;
    }

    // At 1024x768 UiCanvas is off and leaves the cursor alone; then the controller hooks it itself.
    decltype(Addr::getClientCursorPos)::Ptr g_origGetClientCursorPos = nullptr;
    decltype(Addr::cMouse_renderCursor)::Ptr g_origRenderCursor = nullptr;

    void __cdecl hookGetClientCursorPos(HWND window, POINT* pt)
    {
        POINT controller;
        if (pt && Controller::cursor(controller))
        {
            *pt = controller;
            return;
        }
        g_origGetClientCursorPos(window, pt);
    }

    void __fastcall hookRenderCursor(cMouse* self, void* edx, IDirect3DDevice7* device, int flag)
    {
        if (!Controller::hideGameCursor(reinterpret_cast<uintptr_t>(_ReturnAddress())))
        {
            g_origRenderCursor(self, edx, device, flag);
        }
    }

    constexpr float kReticleSpeed = 600.0f;     // at full deflection, 1024x768 pixels per second

    // Runs the ground aim; true while it has the controls.
    bool groundAim(const Bindings::Set& held, const Bindings::Set& pressed, float hx, float hy, float dt)
    {
        const Gamepad::State& s = Gamepad::state();
        if (g_ground.cast > 0)
        {
            setCursor(g_ground.x, g_ground.y);
            Inject::button(VK_RBUTTON, g_ground.cast == 2);
            if (--g_ground.cast == 0)
            {
                AimAssist::pickGame();
            }
            return true;
        }
        if (!g_ground.active)
        {
            return false;
        }
        if (pressed[static_cast<int>(Action::Primary)])
        {
            g_ground.active = false;    // cancelled
            AimAssist::pickGame();
            return true;
        }
        const float speed = kReticleSpeed * uiScale() * dt;
        float x = g_ground.x + s.rx * speed - hx, y = g_ground.y - s.ry * speed - hy;
        const float range = static_cast<float>(Config::controller.aimRange);
        if (const float distance = std::hypot(x, y); distance > range)
        {
            x *= range / distance;
            y *= range / distance;
        }
        g_ground.x = hx + x;
        g_ground.y = hy + y;
        AimAssist::pickNothing();   // the click goes to the ground under the reticle
        setCursor(g_ground.x, g_ground.y);
        if (!held[static_cast<int>(g_ground.action)])
        {
            g_ground.active = false;
            g_ground.cast = 2;
        }
        return true;
    }

    bool isArt(Action a)
    {
        return a == Action::Secondary || (a >= Action::Art1 && a <= Action::Art5);
    }

    void beginGroundAim(Action action, float hx, float hy)
    {
        stopMoving(true);
        endAttack();
        AimAssist::Target t;
        g_ground = {true, action, hx, hy, 0};
        if (Targeting::current(t))
        {
            g_ground.x = t.x;
            g_ground.y = t.y;
        }
    }

    void groundReticle()
    {
        if (!g_ground.active)
        {
            return;
        }
        const float scale = canvasScale();
        // Flattened as the ground is seen. No radius: the arts' areas of effect are not known to SacredBild.
        Prompts::ring(g_ground.x, g_ground.y, 26.0f * scale, 14.0f * scale, 3.0f * scale, 0xE0FFD060u);
        Prompts::ring(g_ground.x, g_ground.y, 5.0f * scale, 3.0f * scale, 3.0f * scale, 0xF0FFFFFFu);
    }

    // The radial menu holds the pad: the hero stops, nothing attacks.
    void radialOpened()
    {
        stopMoving(true);
        endAttack();
        g_ground = {};
        g_use = 0;
        g_focusCursor = false;
        AimAssist::pickNothing();
        Inject::key(VK_CONTROL, false);
    }

    // What a slice of the radial menu does: as the action's button, except that an art is only selected.
    void radialChosen(Action action)
    {
        if (action == Action::Cursor)
        {
            g_cursorMode = !g_cursorMode;
        }
        else if (action == Action::ModMenu)
        {
            GearNav::postMenu();
        }
        else if (action == Action::ControlLayout)
        {
            LayoutScreen::open();
        }
        else if (const Bindings::Info& info = Bindings::info(action); info.vk)
        {
            pressKey(info, false, true);
        }
    }

    // LT opens the radial menu unless the player gave it an action of its own.
    bool radialAvailable()
    {
        if (!Config::controller.radial)
        {
            return false;
        }
        for (int i = 0; i < Bindings::actionCount; ++i)
        {
            const Bindings::Binding b = Bindings::get(static_cast<Action>(i));
            if (b.button == Gamepad::LT && !b.modifier)
            {
                return false;
            }
        }
        return true;
    }

    bool isAttack(Action a)
    {
        return a == Action::Primary || a == Action::Secondary || (a >= Action::Art1 && a <= Action::Art5);
    }

    void gameFrame(const Bindings::Set& held, const Bindings::Set& pressed, float dt)
    {
        const Gamepad::State& s = Gamepad::state();
        float hx, hy;
        AimAssist::hero(hx, hy);
        const float mx = s.lx, my = -s.ly;
        const float magnitude = std::sqrt(mx * mx + my * my);
        if (magnitude > 0.0f)
        {
            g_faceX = mx / magnitude;
            g_faceY = my / magnitude;
        }
        // Aim: the right stick if pushed, else the walking direction.
        float ax = g_faceX, ay = g_faceY;
        const float rightMagnitude = std::sqrt(s.rx * s.rx + s.ry * s.ry);
        if (rightMagnitude > 0.3f)
        {
            ax = s.rx / rightMagnitude;
            ay = -s.ry / rightMagnitude;
        }
        const bool directed = magnitude > 0.0f || rightMagnitude > 0.3f;

        // Targets: the right stick switches them while no attack uses it for aiming.
        Targeting::update(ax, ay, directed, s.rx, -s.ry, !g_attack.active && !g_ground.active, mx, my);
        // TargetLock shares R3 with the overview map: it has the button while there is a target (and the map is shut).
        Bindings::Set taken;
        const auto claim = [&](Action action, bool applicable) {
            const int i = static_cast<int>(action);
            const bool both = Bindings::shared(action);
            if (!held[i] || (both && !applicable))
            {
                taken[i] = true;
                return false;
            }
            for (int other = 0; both && other < Bindings::actionCount; ++other)
            {
                if (other != i && Bindings::get(static_cast<Action>(other)) == Bindings::get(action))
                {
                    taken[other] = true;
                }
            }
            return pressed[i];
        };
        AimAssist::Target current;
        if (claim(Action::TargetLock, Targeting::current(current) && !Inject::held(VK_TAB)))
        {
            Targeting::toggleLock();
        }

        // Usable things: walking or aiming forgets the chosen one. By default on the D-pad's left / right, shared with
        // potions: they have the buttons while the radial menu holds those too and something is there.
        if (magnitude > 0.0f || rightMagnitude > 0.5f)
        {
            g_use = 0;
        }
        std::vector<AimAssist::Target> usable;
        AimAssist::list(AimAssist::Kind::Interact, useRange(), usable);
        for (const auto& [action, way] : {std::pair{Action::InteractNext, 1}, std::pair{Action::InteractPrevious, -1}})
        {
            if (claim(action, Config::controller.radial && !usable.empty()) && !g_attack.active)
            {
                cycleUse(way, hx, hy);
            }
        }

        // Keys: held ones follow their button, the others are tapped. Combat art slots select the art (6-0).
        for (int i = 0; i < Bindings::actionCount; ++i)
        {
            const auto action = static_cast<Action>(i);
            const Bindings::Info& info = Bindings::info(action);
            if (!info.vk || action == Action::StandStill || taken[i])
            {
                continue;
            }
            pressKey(info, held[i], pressed[i]);
        }

        const bool aiming = groundAim(held, pressed, hx, hy, dt);

        // Attacks: the newest button pressed wins; the attack lasts while its button is held.
        if (g_attack.active && !held[static_cast<int>(g_attack.action)])
        {
            endAttack();
        }
        for (int i = 0; i < Bindings::actionCount; ++i)
        {
            const auto action = static_cast<Action>(i);
            const bool art = action >= Action::Art1 && action <= Action::Art5;
            if (!aiming && !g_ground.active && pressed[i] && isArt(action) && rightMagnitude > 0.5f &&
                (!art || Config::controller.artClick))
            {
                beginGroundAim(action, hx, hy);
                continue;
            }
            if (!aiming && !g_ground.active && pressed[i] && isAttack(action) && (!art || Config::controller.artClick))
            {
                beginAttack(action, ax, ay, directed, hx, hy);
            }
        }
        if (aiming || g_ground.active)
        {
            g_focusCursor = false;
        }
        else if (g_attack.active)
        {
            g_focusCursor = false;
            updateAttack(ax, ay, directed, hx, hy);
        }
        else
        {
            walk(mx, my, magnitude);
            if (magnitude > 0.0f)
            {
                g_focusCursor = false;
            }
            else
            {
                focus(ax, ay, directed);
            }
        }
        // The highlight: what is being attacked, else the target.
        if (g_attack.active && g_attack.target && g_attack.kind == AimAssist::Kind::Enemy && !g_attack.done)
        {
            g_glowTarget = g_attack.target;
        }
        else if (Targeting::current(current) && !g_attack.active)
        {
            g_glowTarget = current.id;
        }
        Inject::key(VK_CONTROL, held[static_cast<int>(Action::StandStill)] || (g_attack.active && g_attack.ctrl));
    }
}

namespace
{
    // ---- Button prompts ----

    constexpr float kPromptSize = 20.0f;        // 1024x768 pixels, scaled like the UI
    constexpr float kPromptMargin = 4.0f;

    Bindings::Binding single(uint32_t button)
    {
        return {button, 0};
    }

    // `binding` left of `r` (right of it if there is no room), vertically centered; `skip` screen pixels further out
    // (past another prompt there). Returns the width it takes, margin included.
    float promptBeside(Bindings::Binding binding, const UiNav::Rect& r, float skip = 0.0f)
    {
        const float scale = canvasScale();
        const float size = kPromptSize * scale, margin = kPromptMargin * scale;
        const float y = (r.top + r.bottom) * 0.5f;
        const float width = Prompts::width(binding, size);
        if (r.left - skip - margin - width >= 0.0f)
        {
            Prompts::add(binding, r.left - skip - margin, y, size, 1.0f, 0.5f);
        }
        else
        {
            Prompts::add(binding, r.right + skip + margin, y, size, 0.0f, 0.5f);
        }
        return width + margin;
    }

    // `binding` centered above the point (a tab's center).
    void promptAbove(Bindings::Binding binding, float x, float y)
    {
        const float scale = canvasScale();
        Prompts::add(binding, x, y - 10.0f * scale, kPromptSize * scale, 0.5f, 1.0f);
    }

    void uiPrompts()
    {
        UiNav::Rect r, under{};
        float skip = 0.0f;  // beside the control under the cursor: A's width
        if (UiNav::controlAt(g_x, g_y, under) && !GearNav::nativePrompt(g_x, g_y))
        {
            skip = promptBeside(single(Gamepad::A), under);
        }
        const auto same = [&](const UiNav::Rect& a) {
            return std::fabs(a.left - under.left) <= 1.0f && std::fabs(a.top - under.top) <= 1.0f &&
                std::fabs(a.right - under.right) <= 1.0f && std::fabs(a.bottom - under.bottom) <= 1.0f;
        };
        float x, y;
        if (UiNav::cancelButton(x, y) && UiNav::controlAt(x, y, r))
        {
            promptBeside(single(Gamepad::B), r, same(r) ? skip : 0.0f);
        }
        // A menu screen's buttons that Start, B and X click (no D-pad stops, so A never shows beside them).
        for (const auto& [which, button] : {std::pair{UiNav::ScreenButton::Accept, Gamepad::Start},
                 std::pair{UiNav::ScreenButton::Back, Gamepad::B}, std::pair{UiNav::ScreenButton::Secondary, Gamepad::X}})
        {
            if (UiNav::screenButton(which, r))
            {
                promptBeside(single(button), r);
            }
        }
        if (!UiNav::modal())
        {
            if (UiNav::inventoryTab(-1, x, y))
            {
                promptAbove(single(Gamepad::LB), x, y);
            }
            if (UiNav::inventoryTab(1, x, y))
            {
                promptAbove(single(Gamepad::RB), x, y);
            }
        }
    }

    void dialogPrompts()
    {
        UiNav::Rect r;
        if (UiNav::npcAnswerRect(0, r))
        {
            promptBeside(single(Gamepad::A), r);
        }
        if (UiNav::npcAnswerRect(1, r))
        {
            promptBeside(single(Gamepad::B), r);
        }
    }

    void bookPrompts()
    {
        float x, y;
        if (UiNav::bookTab(-1, x, y))
        {
            promptAbove(single(Gamepad::LB), x, y);
        }
        if (UiNav::bookTab(1, x, y))
        {
            promptAbove(single(Gamepad::RB), x, y);
        }
        const float scale = canvasScale();
        const float size = kPromptSize * scale, margin = kPromptMargin * scale;
        if (UiNav::bookSection(-1, x, y))
        {
            Prompts::add(single(Gamepad::Up), x - 12.0f * scale - margin, y, size, 1.0f, 0.5f);
        }
        if (UiNav::bookSection(1, x, y))
        {
            Prompts::add(single(Gamepad::Down), x - 12.0f * scale - margin, y, size, 1.0f, 0.5f);
        }
    }

    // The bindings of the HUD's slots while Show names is held or the help screen is up.
    void hudPrompts(const Bindings::Set& held)
    {
        cUI_Manager* manager = cUI_Manager::instance();
        const bool help = manager && (manager->flags & cUI_Manager::helpScreen);
        if (!help && !held[static_cast<int>(Action::ShowItems)])
        {
            return;
        }
        cUI_Taskbar2* taskbar = manager ? manager->taskbar() : nullptr;
        if (!taskbar || !UiState::shown(cUI_Manager::Window::taskbar))
        {
            return;
        }
        const float scale = canvasScale();
        const float size = kPromptSize * scale, gap = 3.0f * scale;
        UiNav::Rect r;
        // Weapon and combat art slots: above each, side by side.
        for (int i = 0; i < cUI_Taskbar2::slotCount; ++i)
        {
            const auto weapon = static_cast<Action>(static_cast<int>(Action::Weapon1) + i);
            const auto art = static_cast<Action>(static_cast<int>(Action::Art1) + i);
            for (const auto& [slots, action] :
                {std::pair{taskbar->weaponSlots, weapon}, std::pair{taskbar->artSlots, art}})
            {
                cUI_Control2* slot = slots[i];
                if (slot && UiNav::controlRect(slot, taskbar, r))
                {
                    Prompts::add(Bindings::get(action), (r.left + r.right) * 0.5f, r.top - gap, size, 0.5f, 1.0f);
                }
            }
        }
        // Potions (Space Q W E R): the buttons stand close together, so their bindings stand upright.
        constexpr Action kPotions[] = {Action::Heal, Action::UndeadDeath, Action::Mentor, Action::Antidote,
            Action::Concentration};
        for (int i = 0; i < cUI_Taskbar2::slotCount; ++i)
        {
            if (UiNav::controlRect(&taskbar->potionButtons[i], taskbar, r) ||
                UiNav::controlRect(&taskbar->potionButtonsEmpty[i], taskbar, r))
            {
                Prompts::addStacked(Bindings::get(kPotions[i]), (r.left + r.right) * 0.5f, r.top - gap, size * 0.8f);
            }
        }
    }

    void showPrompts(Context context, const Bindings::Set& held)
    {
        switch (context)
        {
        case Context::Ui:
            uiPrompts();
            break;
        case Context::Dialog:
            dialogPrompts();
            break;
        case Context::Book:
            bookPrompts();
            break;
        case Context::Game:
            hudPrompts(held);
            break;
        default:
            break;
        }
    }
}

void Controller::install()
{
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_qpcFrequency = f.QuadPart;
    if (!Config::controller.enabled)
    {
        LOG("Controller: off ([Controller] Enabled=0)");
        return;
    }
    Bindings::load(ConfigFile::path());
    AimAssist::install();
    if (!UiCanvas::enabled())
    {
        Patch::hook(g_origGetClientCursorPos, Addr::getClientCursorPos, &hookGetClientCursorPos, "getClientCursorPos");
        Patch::hook(g_origRenderCursor, Addr::cMouse_renderCursor, &hookRenderCursor, "cMouse::renderCursor");
    }
    LOG("Controller: on (deadzone {}%, cursor {} px/s, walk radius {} px, aim {} px / {} degrees)",
        Config::controller.deadzone, Config::controller.cursorSpeed, Config::controller.moveRadius,
        Config::controller.aimRange, Config::controller.aimCone);
}

void Controller::onFrame()
{
    if (!Config::controller.enabled)
    {
        return;
    }
    // Menus present from the UI thread, the game from the render thread; around loading both may.
    static std::mutex frameLock;
    const std::unique_lock lock(frameLock, std::try_to_lock);
    if (!lock)
    {
        return;
    }
    // Published once, when the frame's outcome is known: none unless the game context names one below.
    g_glowTarget = 0;
    struct GlowDone
    {
        ~GlowDone() { TargetGlow::target = Config::controller.targetGlow ? g_glowTarget : 0; }
    } glowDone;
    Gamepad::setDeadzone(Config::controller.deadzone / 100.0f);
    Gamepad::poll();
    // This frame's prompts (none unless the controller drives), drawn into the next.
    Prompts::begin(Gamepad::state().style);
    struct PromptsDone
    {
        ~PromptsDone() { Prompts::end(); }
    } promptsDone;
    const int64_t now = qpc();
    const float dt = g_lastQpc ? std::clamp(seconds(now - g_lastQpc), 0.0f, 0.1f) : 0.0f;
    g_lastQpc = now;

    std::erase_if(g_tapUp, [&](const TapUp& t) {
        if (now < t.due)
        {
            return false;
        }
        Inject::key(t.vk, false);
        return true;
    });

    g_suppressed &= Gamepad::state().buttons;
    const uint32_t buttons = Focus::foreground() ? Gamepad::state().buttons & ~g_suppressed : 0;
    // The radial menu comes first: while it is open, B, LB and RB are its own, not combinations with LT.
    Radial::Result radial;
    if (g_context == Context::Game && !Overlay::isOpen() && InputMode::controller() && radialAvailable())
    {
        const Gamepad::State& s = Gamepad::state();
        bool chorded = false;
        for (int i = 0; i < Bindings::actionCount; ++i)
        {
            const Bindings::Binding b = Bindings::get(static_cast<Action>(i));
            if (b.modifier == Gamepad::LT && (buttons & b.button) && !(g_radialMasked & b.button))
            {
                chorded = true;
            }
        }
        radial = Radial::update(buttons, Gamepad::pressed(), chorded, s.lx, s.ly, s.rx, s.ry);
    }
    else
    {
        Radial::close();
    }
    // What the wheel had stays its own until released.
    g_suppressed |= g_radialMasked & ~radial.masked & Gamepad::state().buttons;
    g_radialMasked = radial.masked;
    const Bindings::Set held = g_resolver.update(buttons & ~radial.masked & ~g_suppressed);
    const Bindings::Set pressed = held & ~g_held;
    g_held = held;

    if (!Focus::foreground())
    {
        if (g_drive)
        {
            stop();
        }
        return;
    }
    if (Gamepad::active())
    {
        InputMode::controllerUsed();
    }
    if (!InputMode::controller())
    {
        if (g_drive)
        {
            stop();
        }
        return;
    }
    if (!g_drive)
    {
        start();
    }
    if (Overlay::isOpen())
    {
        // SacredBild's own screen has the pad.
        if (g_context != Context::None)
        {
            releaseAll();
            g_context = Context::None;
        }
        return;
    }
    if (pressed[static_cast<int>(Action::Cursor)])
    {
        g_cursorMode = !g_cursorMode;
    }
    if (pressed[static_cast<int>(Action::ModMenu)])
    {
        GearNav::postMenu();
    }
    if (pressed[static_cast<int>(Action::ControlLayout)])
    {
        LayoutScreen::open();
    }
    if (Gamepad::pressed() & Gamepad::Back)
    {
        GearNav::postSelect();      // Sacred Gear's Mods button of the escape menu answers it
    }
    if (cUI_Manager* manager = cUI_Manager::instance())
    {
        traceUi(manager);
    }
    const Context context = detect();
    if (context != g_context)
    {
        LOG("Controller: context {} -> {} (gear modal {} window {} | game window {} cursor mode {} | UiNav modal {})",
            static_cast<int>(g_context), static_cast<int>(context), GearNav::modal(), GearNav::windowOpen(),
            UiState::cursorWindowShown(), g_cursorMode, UiNav::modal() != nullptr);
        // Nothing acts in this frame: what is held now is the last context's.
        releaseAll();
        if (context == Context::None)
        {
            Targeting::reset();
        }
        g_context = context;
        return;
    }
    g_hideCursor = context == Context::Game || context == Context::Dialog || context == Context::Book;
    if (context != Context::None)
    {
        lowHealthRumble();
    }
    snapToNewestSavegame();
    if (context != Context::Game)
    {
        AimAssist::select({});     // kept (a lock lasts through a window), but not highlighted
    }
    if (context == Context::Ui)
    {
        snapToModal();
        uiFrame(dt, pressed);
    }
    else if (context == Context::Dialog)
    {
        if (Gamepad::pressed() & Gamepad::A)
        {
            tap(VK_RETURN);
        }
        float x, y;
        if ((Gamepad::pressed() & Gamepad::B) && UiNav::npcAnswer(1, x, y))
        {
            click(x, y);
        }
    }
    else if (context == Context::Book)
    {
        bookFrame(pressed);
    }
    else if (context == Context::Game)
    {
        if (radial.opened)
        {
            radialOpened();
        }
        if (radial.chosen)
        {
            radialChosen(radial.action);
        }
        if (!radial.open)
        {
            gameFrame(held, pressed, dt);
        }
    }
    if (context == Context::Game)
    {
        groundReticle();
        Radial::draw(Resolution::width() * 0.5f, Resolution::height() * 0.5f, canvasScale());
    }
    if (Config::controller.prompts && !radial.open)
    {
        showPrompts(context, held);
    }
}

bool Controller::cursor(POINT& client)
{
    if (g_overrideOn.load(std::memory_order_relaxed))
    {
        if (static_cast<int>(GetTickCount() - g_overrideUntil.load()) < 0)
        {
            client = unpack(g_override.load());
            return true;
        }
        g_overrideOn = false;
    }
    if (!g_drive.load(std::memory_order_relaxed))
    {
        return false;
    }
    client = unpack(g_cursor.load());
    return true;
}

bool Controller::ownsCursor()
{
    return g_drive.load(std::memory_order_relaxed) || g_overrideOn.load(std::memory_order_relaxed);
}

bool Controller::hideGameCursor(uintptr_t caller)
{
    if (Overlay::isOpen())
    {
        return true;
    }
    if (!g_drive.load(std::memory_order_relaxed) || !g_hideCursor.load(std::memory_order_relaxed))
    {
        return false;
    }
    return !(caller && caller == Addr::worldCursorSpecialRenderReturn && g_focusCursor.load(std::memory_order_relaxed));
}

void Controller::clickAt(int x, int y)
{
    g_override = pack(x, y);
    g_overrideUntil = GetTickCount() + 250;
    g_overrideOn = true;
    Inject::mouseMove();
    Inject::button(VK_LBUTTON, true);
    Inject::button(VK_LBUTTON, false);
}
