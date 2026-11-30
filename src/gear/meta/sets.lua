---@meta _
-- Sacred Gear: item sets with bonuses for several worn pieces (gear.sets).

-- ## Item sets (gear.sets)
--: A set is a list of item types (the game's own, or your own made with `gear.inv.define_type`) with bonuses for two, three, four
--: ... worn pieces, like the game's own set items. The game's bonuses are code that no mod can extend, so Gear does it: when the engine works a creature's
--: values out anew (`creature.stats`: items put on or taken off, a savegame that restores a hero's equipment, a level) and when a set is
--: defined, it counts the pieces of each set the creature wears and keeps one Gear buff (`gear.buffs`) for each tier reached (nothing polls); the bonuses of the lower tiers stay while a higher one is reached. Bonuses are what a buff can do: resistances,
--: damage, factors, speeds, an overlay. A panel beside the game's item tooltip names the set and lists its pieces (the worn ones
--: green) and its bonuses (the reached ones green); `gear.sets.panel(false)` turns it off. Only different piece types count: two worn
--: rings of one type are one piece. The library is shipped in the DLL (`src/gear/lua/sets.lua`) and runs once per mod, the first
--: time the mod uses `gear.sets`. Test: `src/gear/examples/settest`.

--- A piece of a set: an item type, or a table that also gives the name the panel shows for it.
---@alias GearSetPiece integer|{type: integer, name: string?}

--- What a set bonus does: a buff body (see `gear.buffs.define`) and an optional text for the panel.
---@class GearSetBonus
---@field stats? table<string|integer, number>
---@field factors? table<string|integer, number>
---@field speeds? table<string|integer, number>
---@field speed_factors? table<string|integer, number>
---@field overlay? string|integer
---@field pfx? {emitter: integer, height: number?, scale: number?} An emitter of `gear.pfx.emitter` that follows the wearer while the tier is reached (an aura), see `gear.pfx.bind`. It is drawn on every computer of a network game and comes back after a savegame load.
---@field text? string|string[] The panel's words for it (default: one generated line per value, "+40 fire resistance").

--- The definition `define` takes.
---@class GearSetDef
---@field id string Yours alone, kept stable.
---@field name? string The set's name in the panel.
---@field pieces GearSetPiece[]
---@field bonuses table<integer, GearSetBonus> By the number of worn pieces (1 to the number of pieces).
---@field color? integer The name's colour in the panel (0xAARRGGBB).

--- A set as defined.
---@class GearSet
---@field id string
---@field name string
---@field pieces integer[] The item types.
---@field names table<integer, string?> The panel's names of the pieces.
---@field tiers {count: integer, lines: string[], buff: string}[] In ascending order of `count`.

--- A set a hero wears pieces of.
---@class GearSetWorn
---@field set GearSet
---@field count integer
---@field pieces integer[] The item types worn.

-- path gear.sets
--- Item sets.
---@class GearSets
local GearSets = {}

--- Defines (or redefines) a set. A piece belongs to one set: a later set that lists it takes it over. Also defines the Gear buffs
--- of the tiers (`set_<id>_<count>`). Define sets every time the mod starts.
---@param def GearSetDef
---@return GearSet
function GearSets.define(def) end

--- The set an item type belongs to, or nil.
---@param type integer
---@return GearSet?
function GearSets.of(type) end

--- The sets that are defined (by every mod), in the order they were defined.
---@return GearSet[]
function GearSets.definitions() end

--- How many pieces of a set a creature wears (as of now), and which (item types).
---@param creature Creature
---@param set string|GearSet
---@return integer count
---@return integer[] pieces
function GearSets.count(creature, set) end

--- The sets a hero wears at least one piece of, as of the last poll.
---@param creature Creature
---@return GearSetWorn[]
function GearSets.active(creature) end

--- Puts the bonuses of `creature` (or, without one, of the player's heroes and mercenaries) in line with what it wears now. Everything
--- that changes worn items through the engine does this by itself; call it for a creature given gear with `creature:carry`, which
--- raises no event.
---@param creature? Creature
function GearSets.refresh(creature) end

--- Turns the panel beside the item tooltip on or off (default on).
---@param on boolean
function GearSets.panel(on) end


