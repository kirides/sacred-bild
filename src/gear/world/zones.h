#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "world.h"

// Ground zones (gear.zones in docs/GearZones.md): a circle on the ground that lasts a while and hurts the creatures standing in it.
//
// Nothing here runs on a timer or a loop of its own. The engine runs every creature through its own update function (the creature class's
// update, vtable slot 1 of the creature vtable at 0x891184: ENG 005375C0, thiscall (creature, dt)); Gear detours it, and while zones exist each creature's own
// update asks "am I in a zone?" (one distance test per zone) and, when it is and its next tick is due, takes the zone's damage through the
// engine's own death handling (World::hurt). A zone that nobody stands in costs nothing: no creature update reaches it. The zone ends the
// first time a creature update runs after its time is up, and its visuals are an emitter of gear.pfx (the zone only starts it, again when it
// ran out before the zone did).
//
// Single player only (the zone changes health locally; World::changesAllowed).
namespace Zones
{
    enum class Affects : uint8_t { Enemies, Allies, All };

    struct Def
    {
        uint32_t owner = 0;             // the creature that made it (its enemies are the zone's enemies, its experience the reward); 0: the local hero
        World::Position at;             // the centre (world units, the layer)
        float radius = 100;             // world units
        double duration = 5;            // seconds; 0: until cancelled
        double interval = 1;            // seconds between two ticks on the same creature (the first tick is when it enters)
        int damageMin = 10;
        int damageMax = 10;
        Affects affects = Affects::Enemies;
        bool experience = true;         // the owner gets the experience of the creatures the zone kills
        uint32_t emitter = 0;           // a gear.pfx emitter drawn at the centre while the zone lasts (0: none)
        float emitterScale = 1;
        float emitterHeight = 0;
    };

    struct Info
    {
        uint32_t id = 0;
        Def def;
        double remaining = 0;           // seconds left (0 for a zone without end)
        uint64_t ticks = 0;             // damage ticks dealt
        uint64_t kills = 0;
        int64_t damage = 0;             // health taken in total
    };

    // Queues the detour of the creature update (inside Patch::begin / commit like the other hooks); false when the address is missing.
    bool install();
    bool available();

    uint32_t create(const Def& def, const char*& error);
    bool cancel(uint32_t id);
    void clear();                       // a savegame loads or the game ends: every zone goes
    std::vector<Info> list();

    // For the tests: creature updates seen while a zone existed, and the ticks and kills of all zones ever made.
    uint64_t updatesSeen();
    uint64_t ticksTotal();
    uint64_t killsTotal();
}
