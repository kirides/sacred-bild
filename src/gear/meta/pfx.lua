---@meta _
-- Sacred Gear: skill particle effects.

-- ## Skill effects (gear.pfx)
--: The game has no effect table a mod can add to. Every skill effect is an object type (0x300 to 0x49D) that the game's effect setup
--: turns into one of about 180 particle system classes, each with its colours, textures and timings in its own code. Sacred Gear
--: leaves those classes alone and gives a mod two things on top: a **variant**, which is an engine effect that looks and runs
--: differently, and **rules** that pick a variant while an art or spell makes its effect.
--:
--: A variant is a set of changes to an engine effect: other textures (names from the game's own texture list, e.g.
--: `PARTICLE_GLOW01.TGA`), a colour change of every sprite (`hue` turns the hue, `colorize` makes it that colour with its own brightness,
--: `multiply` multiplies, `alpha` fades) and a `speed` (0.5: the effect lasts twice as long). The id is the mod's own number (1 and up,
--: shared by every mod like ability aliases: pick a range that is yours) and is what rules and the `pfx.select` handlers name.
--:
--: A rule says when: `fx` (an effect type or list; without it every effect), `ability` (the art or spell in flight, an alias too), and
--: the cast level (`min_level`, `max_level`), then `use` a variant, or
--: `select` a function that gets the context and returns one. A handler of `gear.on('pfx.select', function(ctx) ... end)` does the same
--: in code. The context: `fx`, `creature` (the creature whose art or spell state machine makes the effect, nil for an effect the engine
--: made on its own), `ability`, `level` (the cast level), `parent` (the variant of the effect that made this one).
--:
--: Limits: a variant is chosen when the effect's first frame runs, so a rule decides per effect. An effect made by a variant's effect takes the parent's variant.
--: Effects the engine made on its own have no `creature`. The look is local: in a network game other players
--: see the engine's own effect. The textures are the ones already in the game's texture list (`docs/GearPfx.md` has the names).

--: **Emitters** (`gear.pfx.emitter`) are effects of a mod's own design: a texture (one of the game's, or an image file of the mod: PNG, TGA, JPG or DDS), the
--: size, count, life and motion of the particles, their colour and fading, an atlas of frames. An emitter is started where the mod says (`gear.pfx.emit` at a
--: map position or on a creature) and is drawn by the game's own particle sprite drawing, so it looks the same on every renderer (Direct3D 9 and NVRHI).
--: Limits: at most 300 particles at once per emitter; the particles fly free (no collision, no lighting, no shadows); the effect is local (peers see nothing).

--: **Attached emitters** (`gear.pfx.attach`) follow a creature until detached: a glow around the hero's weapon hand, an aura while a set bonus holds. `gear.pfx.bind`
--: keeps one on a creature while a condition holds (an item type worn, or your own test), event driven: it looks at a creature when the engine works its values out
--: anew (items on and off, a loaded savegame, a level), so the aura comes back by itself after a load and goes with the item or the set bonus. In a network game
--: the computer that simulates the creature decides and the others draw the emitter on their copy of it (packets, see `docs/GearPfx.md`). The emitter is a point at the
--: creature's position, `height` above it (an aura around a hero). An effect on an item's own model is another call, `gear.pfx.item_effect`: it sits at a bone of the item's model and follows it.

-- path gear.pfx
---@class GearPfx
local GearPfx = {}

--- A variant.
---@class GearPfxDef
---@field id integer The mod's number for it (1 and up, whole).
---@field name? string Shown in lists.
---@field textures? table<string, string>|string[][] Replacement texture names for the sprites of its effect: `{['PARTICLE_GLOW01.TGA'] = 'PARTICLE_SMOKE01.TGA'}` or `{{from, to}, ...}`. Names of the game's own texture list (`docs/GearPfx.md`); a name the effect does not use changes nothing (the log says so).
---@field hue? number Degrees added to the hue of every sprite's colour (-120: green turns red).
---@field colorize? integer 0xRRGGBB: every sprite takes this colour at its own brightness (white stays white).
---@field multiply? integer 0xAARRGGBB multiplied into every sprite colour.
---@field alpha? number Multiplies the alpha (0 to 4).
---@field speed? number The effect runs this much faster (0.01 to 100; 0.5: twice as long).

--- A rule: when an effect gets a variant.
---@class GearPfxRule
---@field fx? integer|integer[] The engine effect types it applies to (default: all).
---@field ability? integer|integer[] The art or spell (or alias) in flight, for casts.
---@field min_level? integer The cast level (the effect object's level word), at least.
---@field max_level? integer At most.
---@field use? integer The variant to take.
---@field select? fun(ctx: GearPfxContext): integer? Instead of `use`: the variant to take, or nil to go on with the next rule.
---@field priority? integer Higher first (default 0).

--- What `pfx.select` handlers and `select` functions are given.
---@class GearPfxContext
---@field fx integer The engine effect type being set up.
---@field creature? Creature The creature whose art or spell makes it (nil: the engine's own, e.g. a projectile's hit).
---@field ability? integer The art or spell it has in flight.
---@field level? integer The level the effect was cast at (the effect object's level word, or the creature's level of the ability for the first effects of a cast, which come before it is set); nil if unknown.
---@field parent? integer The variant of the effect that made this one (it is taken when no rule picks another).
---@field object? Creature The effect's own object (the handle every world object has): `position()` is where the effect is, e.g. a patch of ground fire. nil when the engine gave it no id.

--- Defines (or replaces) a variant. Returns its id. Raises an error for a bad definition.
---@param def GearPfxDef
---@return integer id
function GearPfx.define(def) end

--- Removes a variant (systems that carry it go back to the engine's look).
---@param id integer
---@return boolean found
function GearPfx.undefine(id) end

--- Every defined variant, by id.
---@return GearPfxDef[]
function GearPfx.definitions() end

--- Adds a rule; the handle is for `remove_rule`.
---@param rule GearPfxRule
---@return table handle
function GearPfx.rule(rule) end

--- Removes a rule.
---@param rule table|integer
function GearPfx.remove_rule(rule) end

--- An emitter of a mod's own design (all numbers optional).
---@class GearPfxEmitterDef
---@field id integer The mod's number for it (1 and up, whole; shares the numbers of variants only by convention: it is a separate table).
---@field name? string Shown in lists.
---@field texture? string A texture of the game's list (`PARTICLE_GLOW01.TGA`, `docs/GearPfxTypes.md`).
---@field file? string Or a path inside the mod (PNG, TGA, JPG or DDS, up to 4096 pixels a side).
---@field atlas? integer The texture holds atlas x atlas frames, row by row (1 to 8, default 1).
---@field animate? boolean The frames follow the particle's life (default true; false: a random frame each).
---@field additive? boolean Glow (adds light, default true) or ordinary alpha blending.
---@field duration? number Seconds the emitter makes particles (0: only the burst). Default 1.
---@field rate? number Particles a second (default 20).
---@field burst? integer Particles made at once at the start.
---@field life? number|number[] Seconds a particle lives, or `{min, max}` (default 0.8 to 1.2).
---@field size? number|number[] Half the sprite's edge at birth in world units, or `{min, max}` (default 10).
---@field size_end? number The size at death as a multiple of the start size (default 1).
---@field speed? number|number[] World units a second at birth, or `{min, max}` (default 20 to 40).
---@field elevation? number Degrees above the ground the particles start (90 up, 0 outwards, default 90).
---@field spread? number Degrees of random cone around that direction (180 or more: any direction, default 20).
---@field gravity? number Downwards acceleration in world units a second squared (negative rises).
---@field drag? number Fraction of the speed lost a second.
---@field radius? number Particles start inside a circle of this radius on the ground.
---@field height? number Particles start this much above the emitter.
---@field color_start? integer 0xRRGGBB at birth (default white).
---@field color_end? integer 0xRRGGBB at death.
---@field alpha? number Highest opacity 0 to 1 (default 1).
---@field fade_in? number Fraction of the life to reach it (default 0.1).
---@field fade_out? number Fraction of the life it fades out in at the end (default 0.5).
---@field rotation? number|number[] Start angle in degrees, or `{min, max}`.
---@field spin? number Degrees a second up to this, in a random direction.
---@field max? integer Particles alive at once (1 to 300, default 150).

--- Defines (or replaces) an emitter. Returns its id. Raises an error for a bad definition or an unreadable file.
---@param def GearPfxEmitterDef
---@return integer id
function GearPfx.emitter(def) end

--- Removes an emitter definition (emitters already running finish).
---@param id integer
---@return boolean found
function GearPfx.remove_emitter(id) end

--- Starts an emitter at a map position (`x`, `y`) or on a creature (its model's position). `opts`: `layer`, `height` (the emitter sits this far above the
--- ground, default 0) and `scale` (multiplies sizes and speeds). Returns the effect object's id, or nil and a message.
---@param id integer
---@param a number|Creature
---@param b? number|{layer: integer?, height: number?, scale: number?}
---@param c? {layer: integer?, height: number?, scale: number?}
---@return integer? object
---@return string? error
function GearPfx.emit(id, a, b, c) end

--- Options of `attach`.
---@class GearPfxAttachOpts
---@field key string The attachment's name on the creature, 1 to 64 characters, `'mymod:aura'`. The same key again replaces it (nothing changes when the emitter, height and scale are the same).
---@field height? number How far above the creature's position the emitter sits (default 0; a hero's weapon hand is about 40 to 60).
---@field scale? number Multiplies the emitter's sizes and speeds (default 1).

--- Starts an emitter that follows `creature` until `detach`, the creature's end or a savegame load (which ends every emitter). On every computer of a network game (a packet on
--- the channel `gear.fx`: applied here, sent to the host, relayed; a player who joins later is sent what is attached). The emitter keeps making particles while the creature
--- lives and stops while it is dead. Returns true, or nil and a message (no such creature or emitter).
---@param creature Creature
---@param emitter integer A `gear.pfx.emitter` id.
---@param opts GearPfxAttachOpts
---@return boolean? ok
---@return string? error
function GearPfx.attach(creature, emitter, opts) end

--- Stops an attached emitter (its last particles fade out), on every computer. Returns whether there was one here.
---@param creature Creature
---@param key string
---@return boolean found
function GearPfx.detach(creature, key) end

--- The attachments alive on a creature on this computer (those other computers made and sent too).
---@param creature Creature
---@return {key: string, emitter: integer, height: number, scale: number, creature: integer}[]
function GearPfx.attached(creature) end

--- A bind: an emitter that stays on a creature while a condition holds.
---@class GearPfxBind
---@field id string The bind's name in this mod (1 to 40 characters); its attachment's key is made from it and the mod's id.
---@field emitter integer A `gear.pfx.emitter` id.
---@field height? number Above the creature's position (default 0).
---@field scale? number Default 1.
---@field item? integer|integer[] An item type (or a list: any of them): the emitter is there while the creature wears one (the game's own types and `gear.inv.define_type` ones).
---@field slot? integer With `item`: only while it is in this slot as `creature:equipment()` (heroes) or `creature:carried()` (others) report it; a monster's `carried()` slots are not the heroes' numbers (a weapon given to slot 12 shows as 13), so leave `slot` out for binds with `who = 'all'`.
---@field when? fun(creature: Creature): boolean Instead of `item`: your own condition, looked at whenever the creature's values change.
---@field who? 'heroes'|'all' `'heroes'` (default): the heroes this computer simulates, mercenaries included. `'all'`: any creature it simulates (a boss that carries a unique weapon).

--- Binds an emitter to a condition (see the section's text). Replaces a bind with the same id. (A shipped library,
--- `src/gear/lua/fxbind.lua`, run once per mod). Returns the definition.
---@param def GearPfxBind
---@return GearPfxBind
function GearPfx.bind(def) end

--- Removes a bind of this mod; its emitters are detached. Returns whether it was there.
---@param id string
---@return boolean found
function GearPfx.unbind(id) end

--- Looks at one creature (or, without an argument, the player's heroes and mercenaries) again and brings the attachments in line with the binds: for a creature that was given
--- gear with `creature:carry` (which raises no event). Everything else happens by itself.
---@param creature? Creature
function GearPfx.refresh(creature) end

--- An effect on an item's own model.
---@class GearPfxItemEffect
---@field id string The effect's name in this mod (1 to 40 characters).
---@field item integer|integer[] The item type, or a list of types, that carry it (the game's own and `gear.inv.define_type` ones).
---@field emitter integer A `gear.pfx.emitter` id.
---@field bone? string The bone of the item's model the emitter sits at (default `'__Root'`, which every model has, the origin of the model: a weapon's grip). Models made with effects (the game's fire weapons) also have `'weapon_fx01'` to `'weapon_fx03'`, `'weapon_gl01'` and `'weapon_gm01'`. A bone the model does not have shows nothing (`item_effect_stats().no_bone` counts it).
---@field offset? {x: number?, y: number?, z: number?}|number[] Added to the bone's position in the frame of the weapon bone the item is held by, so it turns with the item through a swing. Which axis runs along the blade depends on the model (the dwarf warhammer: +z from the grip to the end of the head, about 46 units): put a coloured emitter on each axis to find it.
---@field scale? number Multiplies the emitter's sizes and speeds (default 1).

--- Puts an emitter on the model of every item of some types, like the game's own fire weapons: it sits at a bone of the item's model and moves with it, in the hand of a hero
--- or monster, on the ground, in another player's hands. It exists only while the item is drawn, so there is nothing to keep, nothing in the savegame and no packets: every
--- computer that has the mod draws it where it draws the item. Replaces an effect with the same id. Returns the effect's key.
---@param def GearPfxItemEffect
---@return string key
function GearPfx.item_effect(def) end

--- Removes an item effect of this mod. Returns whether it was there.
---@param id string
---@return boolean found
function GearPfx.remove_item_effect(id) end

--- For tests: how often items with an effect were drawn (`draws`), the emitter placed (`placed`), made (`created`) and how often the model lacked the bone (`no_bone`).
---@return {draws: integer, placed: integer, created: integer, no_bone: integer}
function GearPfx.item_effect_stats() end

--- Logs the next placements (item, bone, position) to the Gear log.
---@param on boolean
function GearPfx.item_effect_debug(on) end

--- For tests: how many particle systems carry a variant now and how often a variant was applied.
---@return {live: integer, applied: integer, emitters: integer, emitters_started: integer}
function GearPfx.stats() end
