---@meta _
-- Sacred Gear: ground zones and sentries.

-- ## Ground zones and sentries (gear.zones)
--: A **zone** is a circle on the ground that lasts a while and hurts the creatures standing in it (a burning patch, a poison pool). A **sentry** is a post, with a creature of the
--: game as its body if the mod likes, that picks targets among the enemies in range (the nearest, the weakest or the strongest, one or several) and hits them every so often.
--: Both are drawn with `gear.pfx` emitters: the zone or sentry only starts the emitters, so what it looks like is the mod's own design.
--:
--: **No timers, no polling.** The game runs every creature through its own update function; Gear's hook of it asks, while a zone or sentry exists, "is this creature in a zone, or a
--: target in range of a sentry that is ready?" (one distance test each) and acts on the creature that is being updated anyway. A zone nobody stands in, and a sentry no enemy comes near,
--: cost nothing: no update reaches them. A zone ends the first creature update after its time is up.
--:
--: **The damage** is taken through the game's own health and death: the creature's health goes down and, at 0, the creature goes into the game's own dying state (animation, blood, corpse),
--: and the `damage` handlers of all mods see every hit first (`site` 1 for a zone, 2 for a sentry: boss modifiers apply, `taken`, `deflect`, `reflect`). The creature the zone or sentry kills
--: gives its experience to the owner (the creature that made it, default the local hero) unless `experience = false`. There is no kill recorded (`kill` events) and no hit reaction.
--:
--: **Multiplayer:** every change is a packet (`zc`, `sc`, `zx`, `sx`, `h`, `fx` on the channel `gear.zones`): the local handler applies it, a client sends it to the host, the host applies it and relays it to everyone but the sender; handlers are the only code that makes a zone, takes health or starts an emitter (`docs/GearZones.md`).
--: Limits: heroes and companions are not found by a zone (their update is another function; a sentry or a hit packet does hit them, and a zone never kills a hero); a sentry ends on the computer that found for it when its body dies, and by a packet on the others;
--: at most 64 zones and 32 sentries at once; a zone and a sentry end with a savegame load. Test: `src/gear/examples/zonetest`.

-- path gear.zones
---@class GearZones
local GearZones = {}

---@alias GearZoneAffects 'enemies'|'allies'|'all'

--- A zone.
---@class GearZoneOpts
---@field x? number Map position of the centre (or `at`).
---@field y? number
---@field layer? integer Default 0.
---@field at? Creature The centre is where this creature stands now.
---@field owner? Creature Who made it: its enemies are the zone's enemies, it gets the experience. Default the local hero.
---@field radius? number World units (a tile is about 54), 1 to 5000. Default 100.
---@field duration? number Seconds; 0: until `cancel` or a savegame load. Default 5.
---@field interval? number Seconds between two ticks on the same creature (the first tick is when it enters). Default 1.
---@field damage? number|number[] A number or `{min, max}` taken by one tick. Default 10.
---@field affects? GearZoneAffects Default 'enemies'. Never the owner.
---@field experience? boolean The owner gets the experience of what the zone kills (default true).
---@field emitter? integer A `gear.pfx` emitter id started at the centre (again when it ran out before the zone did): make its `duration` the zone's.
---@field emitter_scale? number
---@field emitter_height? number

--- A sentry.
---@class GearSentryOpts
---@field x? number Map position of the post (or `at`, or `body`).
---@field y? number
---@field layer? integer
---@field at? Creature The post is where this creature stands now.
---@field body? Creature A creature that stands for the sentry: the post follows it and the sentry ends when it dies.
---@field type? integer|string Make a body of this object type at the post (the engine's own create, announced to the other players, then a packet that gives every computer's copy the owner's allegiance and level and the standing behavior `FLAGS.behavior.STANDS_800`). The body is returned as the second value.
---@field owner? Creature Default the local hero.
---@field range? number World units around the post in which it picks targets. Default 400.
---@field duration? number Seconds; 0: until `cancel_sentry`, a savegame load, or its body dies. Default 0.
---@field interval? number Seconds between two volleys. Default 1.5.
---@field damage? number|number[] Taken by each target of a volley. Default `{20, 30}`.
---@field targets? integer Creatures one volley hits (1 to 8). Default 1.
---@field pick? 'nearest'|'weakest'|'strongest' Default 'nearest'.
---@field affects? GearZoneAffects Default 'enemies'.
---@field experience? boolean
---@field shot_emitter? integer A `gear.pfx` emitter started on each target (at its model).
---@field muzzle_emitter? integer A `gear.pfx` emitter started at the post on each volley.
---@field emitter_scale? number
---@field muzzle_height? number Default 40.
---@field shot_height? number Default 30.

--- Makes a zone. Returns its id, or nil and a message (a bad number, too many zones).
---@param opts GearZoneOpts
---@return integer? id
---@return string? error
function GearZones.create(opts) end

--- Removes a zone.
---@param id integer
---@return boolean found
function GearZones.cancel(id) end

--- The zones now: `{id, owner, x, y, layer, radius, remaining, ticks, kills, damage}` (`ticks` damage ticks dealt, `damage` the health taken).
---@return table[]
function GearZones.list() end

--- For tests: `{updates, ticks, kills, volleys, hits}`: creature updates seen (`updates` is calls * 1000000 + updates that reached a creature), and what all zones and sentries did.
---@return {updates: number, ticks: integer, kills: integer, volleys: integer, hits: integer}
function GearZones.stats() end

--- Starts a `gear.pfx` emitter on every computer of the game (a packet, like all changes here): at a map position (`x`, `y`, `opts.layer`) or on a creature, as `gear.pfx.emit`.
--- `opts`: `layer`, `height`, `scale`. In single player it is `gear.pfx.emit`.
---@param id integer
---@param a number|Creature
---@param b? number|{layer: integer?, height: number?, scale: number?}
---@param c? {layer: integer?, height: number?, scale: number?}
---@return integer? object
---@return string? error
function GearZones.emit(id, a, b, c) end

--- Makes a sentry. Returns its id (and the body creature when `type` made one), or nil and a message.
---@param opts GearSentryOpts
---@return integer? id
---@return Creature|string? body_or_error
function GearZones.sentry(opts) end

--- Removes a sentry (its body stays).
---@param id integer
---@return boolean found
function GearZones.cancel_sentry(id) end

--- The sentries now: `{id, owner, body, x, y, range, remaining, volleys, hits, kills, damage}`.
---@return table[]
function GearZones.sentries() end
