#pragma once

// The game's own time in seconds: it runs while the world is simulated and stands still while it does not (pause, the
// game's menu in single player, loading, the main menu). The engine's creature updates carry the step, ten a second; the
// local hero's are added up. Between two of them the real time since the last one is added, at most one step of it, so
// what is drawn from it moves every frame. It never runs backwards.
namespace GameClock
{
    // The creature update is hooked: without it the clock is the real time (GearClock).
    void hooked();

    // Each creature's update (ENG 0x005375C0, from the zones' hook).
    void creatureUpdate(const void* creature, float dt);

    // Once a game frame, game thread: whose updates count.
    void frame();

    double seconds();
}
