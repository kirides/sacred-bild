# Ground zones and sentries (`gear.zones`)

A **zone** is a circle on the ground that lasts a while and hurts the creatures standing in it (burning ground, a poison pool). A **sentry** is a post,
optionally with a creature of the game as its body, that picks targets among the enemies in range and hits them every so often. Their pictures are
`gear.pfx` emitters ([GearPfx.md](GearPfx.md)); the calls are in [GearApi.md](GearApi.md), section "Ground zones and sentries".

```lua
gear.pfx.emitter({id = 7, texture = 'PARTICLE_GLOW01.TGA', duration = 8, rate = 40, life = 1.2, size = {12, 20}, radius = 140, height = 4,
    color_start = 0xFF8020, color_end = 0xC01000, alpha = 0.8})
-- burning ground under the hero's feet: 12 to 16 damage a second to enemies in 130 units, for 8 seconds
local zone = gear.zones.create{at = hero, radius = 130, duration = 8, interval = 1, damage = {12, 16}, owner = hero, emitter = 7}

-- a totem that hits the two weakest enemies within 450 units every 1.5 s, for 15 s; its body is a creature of the game (it stands, takes the hero's allegiance)
local sentry, body = gear.zones.sentry{type = 'WOLF.GRN', at = hero, owner = hero, range = 450, interval = 1.5, damage = 20, targets = 2,
    pick = 'weakest', duration = 15, shot_emitter = 8}
```

The Sacred Class Editor has a **Zones** screen for art copies and the custom-classes mod starts them from an art file (`zones` and `sentries` lists, described in `docs/Formats.md` of the Sacred Class Editor).

## How it runs: no timers, no polling

The engine runs every creature through its own update function once a game tick (ENG `0x005375C0`, thiscall `(creature, dt)`, slot 1 of the creature vtable at
`0x891184`; about ten times a second per creature). Gear detours it, and **only while a zone or sentry exists** the detour asks, for the creature that is being updated anyway:

* **zone**: is this creature inside the circle, and is its next tick due (a per-creature time kept by the zone)? Then it takes the damage. It enters: the first tick is at once; it leaves: its time is forgotten.
* **sentry**: is this creature an enemy within range, and is the sentry ready (its fire rate)? Then the sentry picks its targets among the creatures within range
  (`World::creaturesNear`, once per volley), hits them, and starts the shot emitters. Nothing runs while no enemy is near; the scan happens once per volley, not per frame.
* a zone or sentry whose time is up is dropped by the first update after that; a sentry whose body died or is gone likewise.

Nothing runs when no zone or sentry exists (one atomic flag read per creature update). A zone nobody stands in and a sentry no enemy comes near cost nothing.

## Damage and death

`World::hurt` takes the health: `health -= damage`; at 0 it writes the state the engine's own update turns into the death handler: health 0, the state word `+0xFC` = 9 and stage `+0xFE` = 0
(the dispatch at `0x00539833` goes to `0x0053E7C0`: dying animation, blood, corpse; the same words the engine's own cheat detection writes, `0x0057FD80`). Verified in game on a wolf: it
falls and bleeds like a creature killed by an arrow. Before the health is taken, the hit goes through the mods' `damage` handlers (`site` 1 for a zone, 2 for a sentry), so boss modifiers
(`taken`, `deflect`, `reflect`) apply. A killed creature's experience (its `+0x3B4` word, what a monster gives) goes to the owner through the engine's own experience gain (so the party sharing
of `gear.party` applies).

## Limits

* Single player (`gear.world.can_change()`): the health is changed locally.
* Heroes and companions are not hurt: their update is another function than the creature class's, and a zone or sentry never kills a hero anyway (a hero keeps 1 health).
* No `kill` events, no hit reaction (no flinch), no loot beyond what the engine's death handler rolls itself. The damage is not a hit of the engine: abilities that react to hits (thorns, `ability.hit`) do not fire.
* The pictures are local (emitters); at most 64 zones and 32 sentries; they end with a savegame load. A zone ends with the first creature update after its time, so a zone in an empty world lingers until something updates.
* Spawned creatures (`gear.world.spawn`) are passive until the engine wakes them (no sight, no target of their own): a sentry body does not attack by itself, it only stands; the sentry does the shooting.

## Test

`src/gear/examples/zonetest` (`Sacred.exe -gear-auto -gear-load=N -gear-mods=zonetest`, any savegame in the open with a hostile creature on the map): 36 checks: bad arguments, a tick a second counted
and taken, a creature that dies in a zone, a creature that enters and leaves, the end of a zone, cancel, an `all` zone, sentries with and without a body, targets per volley, the weakest pick, a
body that dies, a sentry that ends by its time. Run on Direct3D 9, NVRHI Direct3D 12 and NVRHI Vulkan. The custom-classes mod has `custom-classes-zones_selftest` (an art file with a zone, a sentry and
their emitters cast by a hero: 11 checks).
