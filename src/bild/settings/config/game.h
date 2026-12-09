#pragma once

// [Game] in SacredBild.ini (read by config.cpp): fixes of the game's own behaviour.
namespace Config
{
    struct Game
    {
        // The game's area collector (combat arts like Multi-Hit, area attacks, creature searches) looks into the sectors around a
        // spot only when the spot is within 80 units of them, so an area with a larger radius misses creatures next door. On: the
        // eight neighbour sectors are always searched (every creature is still tested against the radius).
        bool areaSectors = true;
    };
    inline Game game;
}
