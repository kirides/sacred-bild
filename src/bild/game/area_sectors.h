#pragma once

// The game's area collector (cObjectManager's "creatures within a radius", 005FF7C0) puts the eight neighbour sectors of a spot
// on its list only when the spot is within 80 units of the neighbour (a cmp/jg on the distance). Every area bigger than that
// (Multi-Hit: 260 % of the weapon's reach) then misses the creatures in the next sector until the hero walks toward it. The patch
// removes that jump, the per-creature distance test stays. [Game] AreaSectors.
namespace AreaSectors
{
    void install();
}
