#pragma once
#include "bindings.h"

#include <cstdint>

// The radial menu ([Controller] Radial): holding LT shows a wheel of potions, weapon slots, combat arts or menus
// (LB / RB turn the pages); a stick picks a slice, letting go of LT does it, B closes the wheel. An LT + button
// combination pressed before the wheel shows (or while it does, other than B, LB and RB) works as without it.
// The presenting thread's.
namespace Radial
{
    struct Result
    {
        bool open = false;          // the wheel has the pad
        bool opened = false;        // ... since this frame
        uint32_t masked = 0;        // buttons the combinations must not see while it is open
        bool chosen = false;        // let go on a slice: do `action`
        Bindings::Action action = Bindings::Action::Heal;
    };

    // Once per frame in game. `buttons`: held; `pressed`: went down this frame; `chorded`: an LT + button
    // combination is held (other than with the masked buttons).
    Result update(uint32_t buttons, uint32_t pressed, bool chorded, float lx, float ly, float rx, float ry);
    // Closes without doing anything (the context changed); LT opens it again once it was released.
    void close();
    // Adds the wheel to this frame's prompts: centered on (x, y), `scale` screen pixels per 1024x768 pixel.
    void draw(float x, float y, float scale);
}
