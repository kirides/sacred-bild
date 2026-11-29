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

## Multiplayer: every change is a packet

In a network game (LAN, open net) a change is never made by the call that asks for it. `gear.zones.create`, `sentry`, `cancel`, a zone's tick on a creature, a sentry's volley and the
emitters they start each build a small **packet** on the channel `gear.zones` (the mod channel of `gear.mp`, kernel `kernel_net.lua` hands them to the zones layer):

| packet | meaning |
|---|---|
| `zc` / `sc` | a zone / a sentry is made (id `slot * 100000 + n`, every number of its definition) |
| `zx` / `sx` | it is cancelled |
| `h` | a hit: owner, victim, amount, whether the owner gets the experience, site (1 zone, 2 sentry) |
| `bd` | set up a sentry body: owner's allegiance and level, standing behavior |
| `fx` | start a `gear.pfx` emitter (at a position or on a creature) |

The **local handler** applies a packet on the computer that made it (in single player that is all: the local handler is the host). In a network game the packet is also sent to the host;
the host applies it and relays it to every player except the sender. A handler is the only code that creates a zone, takes health (`World::hurt`, with the engine's own death) or starts an
emitter, and it does so only because a packet arrived. Which computer finds the creatures: the one that made the zone or sentry (its `src`); the others keep the zone for its emitters and its
list but find nothing, so there is one detector, no double damage, and a zone does not depend on who owns a creature. Its hits go out as `h` packets, so every computer takes the same health
from its copy of the creature (the engine does not sync a health value that was written directly: the experiment in `src/gear/examples/mpzexp` showed that), including the other players'
heroes, which are hit by the packet like any creature (a hero never goes below 1 health). Experience goes to the owner's hero on the owner's computer only.

Needs the mods on every computer (the packets are `gear.mp` frames, which the original game server relays as private chat). A sentry's body (`type`) is made with the engine's own create (announced to the other players: message 0x16F), then a `bd` packet gives every computer's copy the owner's allegiance, level
and the standing behavior; only the computer that found for the sentry follows its body, and when the sentry is over (time up, body dead) it sends `sx` so the others drop it too.
`gear.zones.emit(id, ...)` starts an emitter on every computer (a `fx` packet; `gear.pfx.emit` stays local). The custom-classes mod uses both, and only the computer of the caster's own hero
starts anything for a cast. Limits in a network game: a zone is found by the creature updates of the computer that made it, so creatures far from that player move on the host
or another client only as far as the engine mirrors them; heroes are still never *found* by a zone (they are hit when a sentry picks them, or by a `h` packet).

**Test:** `src/gear/examples/mpzones` (start the joiner first, then the host, each in its own copy of the game folder: a second game opening the LAN screen kills a running
`GameServer.exe`): the host's zone and the joiner's sentry change the health of the town's creatures and of the host's hero identically on both computers.

## Limits

* In single player the local handler applies everything; in a network game see above (LAN and open net; Closed Net runs without Gear).
* Heroes and companions are not hurt: their update is another function than the creature class's, and a zone or sentry never kills a hero anyway (a hero keeps 1 health).
* No `kill` events, no hit reaction (no flinch), no loot beyond what the engine's death handler rolls itself. The damage is not a hit of the engine: abilities that react to hits (thorns, `ability.hit`) do not fire.
* The pictures are local (emitters); at most 64 zones and 32 sentries; they end with a savegame load. A zone ends with the first creature update after its time, so a zone in an empty world lingers until something updates.
* Spawned creatures (`gear.world.spawn`) are passive until the engine wakes them (no sight, no target of their own): a sentry body does not attack by itself, it only stands; the sentry does the shooting.

## Test

`src/gear/examples/zonetest` (`Sacred.exe -gear-auto -gear-load=N -gear-mods=zonetest`, any savegame in the open with a hostile creature on the map): 36 checks: bad arguments, a tick a second counted
and taken, a creature that dies in a zone, a creature that enters and leaves, the end of a zone, cancel, an `all` zone, sentries with and without a body, targets per volley, the weakest pick, a
body that dies, a sentry that ends by its time. Run on Direct3D 9, NVRHI Direct3D 12 and NVRHI Vulkan. The custom-classes mod has `custom-classes-zones_selftest` (an art file with a zone, a sentry and
their emitters cast by a hero: 11 checks).
