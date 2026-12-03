#pragma once
#include "aim_assist.h"

// Which enemy the controller means, in and outside of attacks: a soft target (the best in the stick's direction, or the
// one a flick of the right stick went to) or a locked one, which stays whatever the sticks point at. The presenting
// thread's; the result is published through AimAssist::selected.
namespace Targeting
{
    // Once per game frame, before anything attacks: drops targets that died or left, follows `aim` (screen, y down)
    // with the soft target, and moves to the next enemy on a flick of the right stick (`rx, ry` screen, y down;
    // `flicks` false while the stick has another job). `walkX, walkY`: the left stick, 0,0 when released.
    void update(float ax, float ay, bool directed, float rx, float ry, bool flicks, float walkX, float walkY);
    // Locks the current target, or unlocks.
    void toggleLock();
    // The target (soft or locked); false if there is none.
    bool current(AimAssist::Target& out);
    bool locked();
    // Forgets everything (the context changed).
    void reset();
}
