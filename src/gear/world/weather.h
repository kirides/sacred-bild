#pragma once

// The game's weather and day/night update (ENG 0041A4F0, thiscall (environment, dt), ret 4, called once per rendered frame by the in-game
// loop): the time of day's light, the sound fades and up to 3000 rain / snow particles, each moved with a cosine.
// Everything in it is integrated over dt, so at a very high frame rate Gear calls it only once the frames since its last call add up to
// a step of 1/60 s, with their summed dt: the same weather, at most about 64 updates a second instead of one per frame.
namespace Weather
{
    bool install();     // before Patch::commit
}
