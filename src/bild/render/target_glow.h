#pragma once
// The creature the controller targets: its model gets a pulsing additive pass, as the game only marks it with a health
// bar (the pulsing light of a hovered object is for items, doors and chests). The controller names the object, the
// drawModel hook (game/pets.cpp) marks its model draws and DeviceProxy draws each of its meshes a second time.
#include <atomic>
#include <cstdint>

namespace TargetGlow
{
    inline std::atomic<uint32_t> target{0};    // object id, 0: none
    inline thread_local bool drawing = false;  // this thread draws the target's model now
}
