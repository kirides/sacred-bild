#include "radial.h"
#include "gamepad.h"
#include "prompts.h"

#include <windows.h>
#include <cmath>
#include <iterator>

namespace
{
    using Bindings::Action;

    constexpr DWORD kHoldMs = 180;      // LT held this long opens the wheel: quicker combinations never show it
    constexpr float kPick = 0.5f;       // stick deflection that picks a slice
    constexpr float kTau = 6.2831853f;

    struct Slot
    {
        Action action;
        const char* label;
    };
    constexpr Slot kPotions[] = {{Action::Heal, "Healing"}, {Action::UndeadDeath, "Undead"}, {Action::Mentor, "Mentor"},
        {Action::Antidote, "Antidote"}, {Action::Concentration, "Focus"}, {Action::HealHirelings, "Hirelings"}};
    constexpr Slot kWeapons[] = {{Action::Weapon1, "Weapon 1"}, {Action::Weapon2, "Weapon 2"},
        {Action::Weapon3, "Weapon 3"}, {Action::Weapon4, "Weapon 4"}, {Action::Weapon5, "Weapon 5"}};
    constexpr Slot kArts[] = {{Action::Art1, "Art 1"}, {Action::Art2, "Art 2"}, {Action::Art3, "Art 3"},
        {Action::Art4, "Art 4"}, {Action::Art5, "Art 5"}};
    constexpr Slot kMenus[] = {{Action::ModMenu, "Mods"}, {Action::WorldMap, "World map"}, {Action::Options, "Options"},
        {Action::Minimap, "Overview"}, {Action::Cursor, "Cursor"}, {Action::PickUpAll, "Collect"},
        {Action::Inventory, "Inventory"}, {Action::LogBook, "Log book"}, {Action::ControlLayout, "Controls"}};

    struct Page
    {
        const char* title;
        const Slot* slots;
        int count;
    };
    constexpr Page kPages[] = {{"Potions", kPotions, static_cast<int>(std::size(kPotions))},
        {"Weapons", kWeapons, static_cast<int>(std::size(kWeapons))},
        {"Combat arts", kArts, static_cast<int>(std::size(kArts))},
        {"Menus", kMenus, static_cast<int>(std::size(kMenus))}};
    constexpr int kPageCount = static_cast<int>(std::size(kPages));

    int g_page = 0;             // remembered
    int g_slice = -1;
    bool g_open = false;
    bool g_spent = false;       // this hold of LT is over with: a combination, a cancel
    bool g_down = false;
    DWORD g_since = 0;
}

Radial::Result Radial::update(uint32_t buttons, uint32_t pressed, bool chorded, float lx, float ly, float rx, float ry)
{
    Result result;
    if (!(buttons & Gamepad::LT))
    {
        if (g_open && g_slice >= 0)
        {
            result.chosen = true;
            result.action = kPages[g_page].slots[g_slice].action;
        }
        g_open = g_spent = g_down = false;
        return result;
    }
    if (!g_down)
    {
        g_down = true;
        g_since = GetTickCount();
    }
    if (chorded)
    {
        g_spent = true;
        g_open = false;
    }
    if (g_spent)
    {
        return result;
    }
    if (!g_open)
    {
        if (GetTickCount() - g_since < kHoldMs)
        {
            return result;
        }
        g_open = true;
        g_slice = -1;
        result.opened = true;
    }
    else if (pressed & Gamepad::B)
    {
        g_open = false;
        g_spent = true;
        return result;
    }
    else if (pressed & (Gamepad::LB | Gamepad::RB))
    {
        g_page = (g_page + ((pressed & Gamepad::RB) ? 1 : kPageCount - 1)) % kPageCount;
        g_slice = -1;
    }
    // The right stick picks, else the left; a stick let go keeps the slice. Slice 0 is at the top, then clockwise.
    float x = rx, y = ry;
    if (x * x + y * y < kPick * kPick)
    {
        x = lx;
        y = ly;
    }
    if (x * x + y * y >= kPick * kPick)
    {
        const int count = kPages[g_page].count;
        const float turn = std::atan2(x, y) / kTau;     // y up: clockwise from the top
        g_slice = static_cast<int>(std::lround((turn < 0.0f ? turn + 1.0f : turn) * count)) % count;
    }
    result.open = true;
    result.masked = Gamepad::B | Gamepad::LB | Gamepad::RB;
    return result;
}

void Radial::close()
{
    g_open = false;
    g_spent = g_down;
}

void Radial::draw(float cx, float cy, float scale)
{
    if (!g_open)
    {
        return;
    }
    const Page& page = kPages[g_page];
    const float inner = 62.0f * scale, outer = 170.0f * scale;
    const float width = kTau / page.count;
    constexpr int kSteps = 12;
    for (int i = 0; i < page.count; ++i)
    {
        const uint32_t color = i == g_slice ? 0xE8A07828u : 0xC0181410u;
        const float from = (i - 0.5f) * width + 0.012f, span = width - 0.024f;
        for (int k = 0; k < kSteps; ++k)
        {
            const float a = from + span * k / kSteps, b = from + span * (k + 1) / kSteps;
            const float ax = std::sin(a), ay = -std::cos(a), bx = std::sin(b), by = -std::cos(b);
            Prompts::triangle(cx + ax * inner, cy + ay * inner, cx + ax * outer, cy + ay * outer,
                cx + bx * inner, cy + by * inner, color);
            Prompts::triangle(cx + bx * inner, cy + by * inner, cx + ax * outer, cy + ay * outer,
                cx + bx * outer, cy + by * outer, color);
        }
        const float middle = i * width, r = (inner + outer) * 0.5f;
        Prompts::text(page.slots[i].label, cx + std::sin(middle) * r, cy - std::cos(middle) * r, 19.0f * scale,
            i == g_slice ? 0xFFFFFFFFu : 0xFFD8CCB0u);
    }
    Prompts::text(page.title, cx, cy, 20.0f * scale, 0xFFFFD878u);
    // LB / RB turn the pages, B closes.
    const float size = 30.0f * scale;
    Prompts::add({Gamepad::LB, 0}, cx - outer - 10.0f * scale, cy, size, 1.0f, 0.5f);
    Prompts::add({Gamepad::RB, 0}, cx + outer + 10.0f * scale, cy, size, 0.0f, 0.5f);
    Prompts::add({Gamepad::B, 0}, cx, cy + outer + 8.0f * scale, size, 0.5f, 0.0f);
}
