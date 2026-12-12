---@meta _
-- Sacred Gear: the `gear` global every mod gets, its events and the mod manifest.
-- LuaLS definitions, generated into docs/GearApi.md by tools/gearapi/gen_gear_api_docs.py and checked against
-- src/gear/lua/kernel.lua by tools/gearapi/check_gear_api.py. Format: docs/GearApi.md, "Maintaining the annotations".

-- ## The gear global

---@alias GearEventName
---| 'load' # All mods are loaded.
---| 'frame' # Every in-game frame (the UI tick: input, windows, drawing; hundreds a second at a very high fps).
---| 'simulation.tick' # The game's world, 10 times a second of real time whatever the frame rate: `(dt)`, the seconds since the last one (0.1 or more after a long frame). Poll the world here (creatures, items, health) instead of in `frame`. Not run in the menus.
---| 'draw' # After the frame handlers, to draw the UI.
---| 'idle' # Automation only: every 50 ms in the menus.
---| 'unload' # The player switched this mod off in the mod manager: clean up (handlers, timers and the rest are dropped after it).
---| 'settings.changed' # A setting of this mod changed: `(id, value)`.
---| 'session.start' # A game with a hero runs.
---| 'session.stop' # That hero is gone.
---| 'game.saved' # A save `gear.game.save` asked for is written.
---| 'savegame.changed' # The game loaded a savegame or hero file, or started a new game: `(kind, scope, number)` (see `gear.savegame`).
---| 'savegame.leaving' # Another savegame is loading (or a new game starts) and the running one ends: `(scope, kind)`; the data kept for `scope` can still be written with `gear.savegame.write_saved`. Fires before `savegame.changed`.
---| 'savegame.saving' # A savegame was written and the data of the running game is about to be kept for it: `(scope)`; write what changed now.
---| 'game.save_failed' # It could not be written.
---| 'game.saved_other' # A save the game or the player made: the quicksave, the savegame window, the game's own Auto-Save.
---| 'game.hero_saved' # The game wrote the hero file (`Save\HeroNN.pax`): `(slot, network)`. A network game does this every 5 minutes, when the player leaves and at merchants; the moment an item or gold that changed hands is safe in the player's own save.
---| 'kill' # A kill the local computer sent to the game (a hero's kill: `(kill)`, see `GearKill`).
---| 'mp_message' # A message of the mod channel (`gear.mp.send`) arrived: `(from, channel, payload)`.
---| 'net_caps' # The custom net messages became available, or the list of players who can use them changed (gear.net): `(caps)`, see `GearNetCaps`.
---| 'chat.line' # The game added a chat or message line: `(line)`, see `GearChatLine` (gear.chat).
---| 'party.control' # `gear.party.control` gave the player another hero: `(from, to)` (creatures).
---| 'buff.applied' # A mod gave a creature a Gear buff: `(creature, key, id, strength)`.
---| 'buff.ended' # A Gear buff ended (its time ran out, it was removed, a savegame was loaded): `(creature, key, id)`.
---| 'realm.changed' # `gear.realm.use` switched the online play server: `(realm)`.
---| 'combat.constant' # The engine loads a pooled float constant inside its own code (hit handlers, difficulty factors ...); a handler may return another number for it.
---| 'skillslot.key' # A character key reached the skill slot window; a handler routes it to a slot (`slot` or `{slot, 'select'}`), `false` ignores it.
---| 'combat.branch' # A conditional jump in the hit handlers and a few other functions (the combo master's `master.select`, `master.ready` and `master.gold`: the rune selector, the exchange button without runes, the price at 0 gold): a handler may decide whether it is taken (`name`, `vanilla`, `index`, the compared `eax`).
---| 'skillslot.select' # A digit key selected a skill slot of the HUD (`index`: which of the five places in the key handler).
---| 'bonus.constant' # A number the item bonus code pushes as the argument of a random roll or a text lookup; a handler may return another.
---| 'drops.roll' # A creature's loot function is about to run; a handler may change the rarity bonus or return false to cancel the roll.
---| 'drops.select' # The loot function asks the equipment type picker for an item; a handler may change the category, level or quality, or name the item type.
---| 'effect.add' # The engine adds a value to a creature's effect entry; a handler may decide what is stored (see `GearEffectAdd`).
---| 'damage' # The final damage of a hit, before the engine applies it; a handler may return another damage (0 to 20,000,000).
---| 'ability.hit' # A hit of a creature that has a combat art or spell (or a copy, ids from 100) in flight: `(attacker, victim, art, damage)`; `art` is the id the hero used (a copy's own id).
---| 'ability.route' # A hero has a combat art in flight and the engine asks which class's code runs it: `(type, art, vanilla, action, id)`; return a hero type 1 to 9 or nil.
---| 'motion.speed' # A hero is about to play a motion (an attack, a cast, a transformation); a handler may return a factor on its playback speed (see `GearMotion`). The action gets shorter or longer with it.
---| 'effect.start' # The engine puts a timed entry (a buff, debuff or transformation timer) in a creature's effect list; a handler may change its `value` and `seconds` (see `GearEffectStart`).
---| 'motion.select' # A hero is about to play a motion slot: `(type, slot, id)`; return another slot (0 to 255) or nil.
---| 'master.price' # The combo master's rune exchange page asks the gold the exchange costs: `(rune, ability, count)` (the chosen rune's item type, the ability it teaches, the runes in the slots); return an integer (0 hides the price) or nil for the engine's own table.
---| 'master.layout' # The rune exchange page lays out its controls: return true to take the runes away (the four slots get no size).
---| 'master.exchange' # The player pressed the exchange button (the engine has taken the price): `(rune, ability, count)`; return true when the mod did the exchange, so the engine's own (runes in, chosen rune out) is skipped.
---| 'master.describe' # The rune exchange page is drawn: `(rune, ability, count)` for the shown rune's art or spell; return a level to have the page write the engine's own "name - Level n" for it at the left of the page, nil or false for no text.
---| 'master.maximum' # The rune exchange page is drawn: `(rune, ability, count)`; return true to have it write the red "Maximum Level Attained" under the result box.
---| 'kill.recorded' # The engine recorded a kill of the local hero or of a creature it owns (minion, summon), in single player also of a party hero or its minion: `(e)`, see `GearKillRecorded`. Fires for every such kill, also those that give no experience; runs inside the engine's death handling.
---| 'shop.stock' # The game stocked a page of the merchant window (another merchant, a refresh, or a swap of some wares): `(e)`, see `GearShopStock`; add and remove wares with `gear.shop`. Fires once per page and only when the game itself changed it, so what a mod adds stays until the game resets that page.
---| 'potion.pick' # The engine picks the item type of a random potion (a merchant's stock, a creature's drop): `(e)`, see `GearPotionPick`; return an item type to use that one, or nil for the engine's pick.
---| 'rune.usable' # A hero type is checked for the class mask of an ability (reading a rune): `(type, ability, vanilla)`; return true or false, or nil to leave it.
---| 'pfx.select' # An art or spell is making an effect (the engine sets up an effect object of type `fx`): `(ctx)`, see `GearPfxContext`; return the id of a `gear.pfx` variant to use, or nil for the engine's own look. Asked for every effect while a handler exists, so keep it short.
---| 'item.use' # A potion is drunk: `(e)`, see `GearItemUse`; return `'consume'` (no effect, the potion is used up as ever), `'keep'` (no effect, the potion stays; the drinking sound plays) or nil (the engine's effect). Not asked while Lua code itself runs, so a drink a mod starts (`creature:drink_potion`) has the engine's effect.
---| 'portal.list' # The game's portal list ("Transferportal") is about to open: a portal was stepped on (the script command Teleporter, after it marked the portal known) or the game opened it otherwise: `(e)`, see `GearPortalList`; return true when the mod shows its own list instead, and the game's does not open. Not asked for `gear.world.open_teleporter`, nor while Lua code itself runs (a script function a mod calls with `gear.script.call`).
---| 'item.equip' # A creature put an item on (any hero, mercenary or monster: the equipment window, a double click, the weapon keys, the engine giving a creature its gear): `(e)`, see `GearEquipChange`. Delivered on the next simulation tick (within 0.1 s), in the order it happened; equipping over a worn item raises `item.unequip` for the old one first.
---| 'item.unequip' # A creature took an item off (it goes to the backpack, the cursor or the ground, or is replaced): `(e)`, see `GearEquipChange`.
---| 'creature.stats' # The engine worked out a creature's combat values anew (a change of items, a level, a buff, a loaded savegame that restored its equipment): `(e)`, see `GearCreatureStats`. Delivered on the next simulation tick (within 0.1 s), once per creature however often it happened.
---| 'creature.created' # The engine's own code created a creature (a sector filled with its spawn table, a script, a respawn): `(e)`, see `GearCreatureCreated`. Delivered on the next simulation tick (within 0.1 s), so the creature is complete. Not for creatures `gear.world.spawn` makes, nor for those a savegame loads.
---| 'creature.ability' # The creature AI picks the ability (skill or spell id) a creature uses; a handler may return another id.
---| 'level.factor' # The engine asks for the integer factor of a level (a hook inside its own code; the first handler that returns a number answers).

--- A handler registered with `gear.on`; pass it to `gear.off` to remove it.
--- What the `item.use` event gets: a potion is drunk.
---@class GearItemUse
---@field item integer The potion's object id.
---@field type integer The potion's item type.
---@field creature integer The id of the creature that drinks it.
--- What the `portal.list` event gets: the game's portal list is about to open.
---@class GearPortalList
---@field list integer The game's list: 5 the main game's portals, 6 the Underworld's (the game picks it from the portal's number).
---@field mask integer The hero's portal word (`gear.world.portals`): bit n set for each portal it knows.
--- What the `kill.recorded` event gets.
---@class GearKillRecorded
---@field id integer The engine's record id of the kill (the first word of its statistics record).
--- What the `potion.pick` event gets: the arguments of the engine's potion picker and who called it.
---@class GearPotionPick
---@field mode integer The size rule: 0 small, 1 small or medium, 2 medium or large, other values large (callers pass the game's difficulty).
---@field flag integer Non-zero: the tier is drawn from 2 to 4 only (no mentor potions, tiers 0 and 1); 0: from 0 to 4.
---@field tier integer -1, or 0 to 5 to force the tier (5 healing, 4 concentration, 3 antidote, 2 hell's blood, 1 and 0 mentor in the game's table).
---@field address integer The caller's return address (English Sacred.exe).
---@field site string? The caller's name: 'merchant.first' (the stock of a merchant the window did not show last), 'merchant.reopen', 'merchant.refresh', 'merchant.wrapper', 'merchant.helper', 'death.drop', 'loot', 'loot.other'; nil for another caller.

--- What the `item.equip` and `item.unequip` events get.
---@class GearEquipChange
---@field creature Creature Who wears or wore it.
---@field id integer Its object id.
---@field slot integer The equipment slot 0 to 18 (`gear.world.ENUMS.equipment_slot`).
---@field item GearItem? The item as it is now (nil when it is already gone).
---@field item_id integer The item's object id.
---@field type integer The item's object type id (also when the item is gone).

--- What the `creature.stats` event gets.
---@class GearCreatureStats
---@field creature Creature
---@field id integer Its object id.

--- What the `creature.created` event gets.
---@class GearCreatureCreated
---@field creature Creature The new creature.
---@field id integer Its object id.
---@field type integer Its object type id.
---@field x integer Where the engine placed it.
---@field y integer
---@field layer integer

--- What the `damage` event gets.
---@class GearHit
---@field damage integer The damage the engine computed (after the resistances, before it is applied).
---@field victim_type integer Creature type of the one that is hit (-1: unknown).
---@field attacker_type integer Creature type of the attacker (-1: none, e.g. a trap or an effect).
---@field site integer Which damage hook site (0: the damage resolution of the hit handlers).
---@field victim integer Object id of the one that is hit (0: unknown).
---@field attacker integer Object id of the attacker (0: none). With `gear.world.object(id)` this tells which creature took part.

--- What the `effect.add` event gets: the engine is adding to one entry of a creature's effect list.
---@class GearEffectAdd
---@field creature integer The creature's id.
---@field ability integer The ability the creature is using (its current skill or spell id).
---@field effect integer The effect id of the entry the engine is at.
---@field flags integer The creature's flag word (bits 0x4000000 and 0x20000000 mark stacking effects).
---@field counter integer The creature's effect counter.
---@field value number The new sum (the entry's value plus what is added).
---@field max number The entry's maximum.
---@field current number The entry's value now.

--- What a handler of `effect.add` answers; nil means the engine does its own store and clamps.
---@class GearEffectAnswer
---@field value? number Store this in the entry; without it nothing is stored.
---@field effect? integer Change the next entry (from this one on) with this effect id instead of the engine's.
---@field clamp? boolean Apply the engine's clamps (default true): above the maximum becomes the maximum, below its floor becomes 0.
---@field finish? boolean Leave the function after this entry (default false: go on with the next).
---@field stack? 'set'|'inc' The creature's effect counter becomes 1 / grows by one.

---@class GearMotion
---@field id integer The hero's id.
---@field type integer Its creature type.
---@field slot integer The motion slot about to play.
---@field speed number The engine's own playback factor (cast or attack speed / 100, or the art's constant).
---@field art? integer The art or spell the hero has in flight; it stays after the cast until the next one, so check `creature:action()` where that matters.

---@class GearEffectStart
---@field creature integer The creature's id.
---@field effect integer The entry's kind (as in `creature:effects()`).
---@field source integer The art or spell that puts it there (some are engine numbers, not ability ids).
---@field value number The entry's value; may be changed. Handlers of several mods change it one after another.
---@field seconds number How long it lasts; may be changed. A damage over time deals `value` per second, so this also changes its total.

---@class GearHandler
---@field event string The event the handler listens to.
---@field fn function The handler.

--- A timer started with `gear.after` or `gear.every`; pass it to `gear.cancel`. Opaque.
---@class GearTimer

--- What `gear.mod` tells a mod about itself.
---@class GearModInfo
---@field id string The manifest's `id`.
---@field name string The manifest's `name` (default: the id).
---@field version string The manifest's `version` (default `'0'`).
---@field dir string The mod's folder name under `mods`.

-- path gear
--- The `gear` global: Sacred Gear's API, one copy per mod (each mod has its own globals).
---
--- All mod code runs on the engine thread, between the game's update and the drawing of the frame, one handler at a
--- time, so handlers see a consistent state and need no locks.
--- The two clocks, in seconds. Only differences mean something.
---@class GearClock
local GearClock = {}

--- The same as `gear.time()`: it never stops.
---@return number
function GearClock.real() end

--- The game's own time: it stands still while the game does (pause, the game's menu in single player, loading, the main
--- menu). Buff durations and `'game'` cooldowns run on it.
---@return number
function GearClock.game() end

--- The files of the mod's folder as the game sees them: on disk, or else in the layers of `vfs` in mod.lua (packs).
---@class GearVfs
local GearVfs = {}

--- The bytes of a file of the mod (a path relative to its folder, forward slashes).
---@param path string
---@return string? bytes nil if there is no such file.
function GearVfs.read(path) end

--- Whether the file exists, on disk or in a layer.
---@param path string
---@return boolean
function GearVfs.exists(path) end

--- The files below a folder that the layers provide (not the loose files on disk), as paths relative to the mod's folder, lower case, in order.
---@param prefix? string A folder of the mod (`ui/maps`); default all.
---@return string[]
function GearVfs.list(prefix) end

---@class Gear
---@field version string Sacred Gear's version.
---@field mod GearModInfo This mod's identity.
---@field config table<string, any> This mod's settings: the manifest's `config`, overridden by `config.lua`.
---@field data GearData The engine's data tables (read only, except the abilities and regions).
---@field text GearText The game's texts by id.
---@field files GearFiles The mod's file overlay.
---@field hooks GearHooks The engine hooks that ask mods for values.
---@field json GearJson JSON encoding and decoding.
---@field pipe GearPipeModule Named pipe clients.
---@field world GearWorld The world: hero, creatures, items, spawning, pickup rules.
---@field drops GearDrops Item drops: chance, rarity weights, the generator, the roll and select events.
---@field inv GearInv Inventories: containers, items, export and import of items.
---@field shop GearShop Merchants' stock: the pages of the merchant window, `shop.stock`, adding and removing wares.
---@field game GearGame The game itself: difficulty and saving.
---@field chat GearChat The game's chat and message lines: who sent them, the session's history, the game's overlay.
---@field clipboard GearClipboard The Windows clipboard: copy text out of the game.
---@field script GearScript The game's script variables (quest and dialog state): read, and set in single player.
---@field realm GearRealmApi The online play server (realms): list, switch, add.
---@field party GearParty Companion heroes in single player: recruit, switch control, orders.
---@field buffs GearBuffs Buffs, debuffs and auras on any creature: combat values for a while, with the game's spell overlays.
---@field pfx GearPfx Skill particle effects: variants of the engine's effects (textures, colours, speed) and rules that pick one when an art or spell makes its effect.
---@field zones GearZones Ground zones (a circle on the ground that hurts the creatures in it) and sentries (a post that shoots the enemies in range), run from the game's own creature updates, without timers.
---@field classes GearClasses Custom hero classes: the tier of each art for each body, ability copies, hero skills.
---@field models GearModels The models' motion slots (which clips a body has, giving it another's).
---@field lookup GearLookup Finding things of the game (items, creatures, abilities, a mod's own kinds) by a few letters, with a picker window.
---@field fmt GearFmt Numbers, times and texts made ready to show (thousands, clocks, cut to a length, markup removed).
---@field kit GearKit The core widgets of RmlUi screens as markup (window, tabs, buttons, check boxes, sliders, rows, bars, lists, a confirm dialog); the same classes work in Gear's plain look and in the theme mods.
---@field sets GearSets Item sets: bonuses for two, three, four ... worn pieces of a set of items, with the set's pieces and bonuses listed beside the item tooltip.
---@field npc GearNpc Custom NPCs made of the game's own models: a name, dialog pages whose buttons mods react to, a daily routine.
---@field toast GearToast Short messages that stack up on the screen and fade; the layout editor moves them.
---@field events GearEvents Hooks between mods: declare the custom events the mod emits, list what is declared.
---@field savegame GearSavegame The savegame being played: its scope, and the mod's files that belong to it.
---@field store GearStore The mod's own data in JSON files of its folder: load with defaults, save, save when changed.
---@field mp GearMp Players of a network game, the host, the mod channel and the `kill` event.
---@field net GearNet Custom net messages: named channels between computers and the game server.
---@field settings GearSettings This mod's settings (declared in `mod.lua`, changed by the player in the mod manager).
---@field keys GearKeys This mod's declared key binds.
---@field input GearInput The game's own keys, remapped.
---@field mods GearMods The installed mods; a page of this mod's own in the mod manager.
---@field menu GearMenu Menus mods add items to (the game menu) and the mod that draws them.
---@field ui GearUi Drawing on top of the game, widgets, panels and the layout.
---@field clock GearClock The two clocks: real time and the game's own.
---@field vfs GearVfs The files of the mod's folder, from the disk or the layers of its `vfs` packs.
---@field auto? GearAuto Automation (only with `-gear-auto` and `automation = true` in `mod.lua`).
gear = {}

--- Calls `fn` for `event`; returns a handle for `gear.off`. Built-in events: see `GearEventName`. Any other name is a
--- custom event that `gear.emit` fires (it has a dot: `twitch.command`).
---@overload fun(event: 'load', fn: fun()): GearHandler
---@overload fun(event: 'frame', fn: fun(dt: number)): GearHandler
---@overload fun(event: 'simulation.tick', fn: fun(dt: number)): GearHandler
---@overload fun(event: 'draw', fn: fun(state: GearUiState)): GearHandler
---@overload fun(event: 'idle', fn: fun()): GearHandler
---@overload fun(event: 'unload', fn: fun()): GearHandler
---@overload fun(event: 'settings.changed', fn: fun(id: string, value: boolean|number|string)): GearHandler
---@overload fun(event: 'session.start', fn: fun(hero: Creature)): GearHandler
---@overload fun(event: 'session.stop', fn: fun()): GearHandler
---@overload fun(event: 'game.saved', fn: fun(slot: integer, info: GearSaveInfo)): GearHandler
---@overload fun(event: 'game.save_failed', fn: fun(slot: integer, message: string)): GearHandler
---@overload fun(event: 'game.saved_other', fn: fun(slot: integer)): GearHandler
---@overload fun(event: 'savegame.changed', fn: fun(kind: 'load'|'hero'|'new', scope: string?, number: integer)): GearHandler
---@overload fun(event: 'savegame.leaving', fn: fun(scope: string?, kind: 'load'|'hero'|'new')): GearHandler
---@overload fun(event: 'savegame.saving', fn: fun(scope: string)): GearHandler
---@overload fun(event: 'game.hero_saved', fn: fun(slot: integer, network: boolean)): GearHandler
---@overload fun(event: 'kill', fn: fun(kill: GearKill)): GearHandler
---@overload fun(event: 'mp_message', fn: fun(from: GearPlayer, channel: string, payload: table|string)): GearHandler
---@overload fun(event: 'net_caps', fn: fun(caps: GearNetCaps)): GearHandler
---@overload fun(event: 'chat.line', fn: fun(line: GearChatLine)): GearHandler
---@overload fun(event: 'party.control', fn: fun(from: Creature, to: Creature)): GearHandler
---@overload fun(event: 'buff.applied', fn: fun(creature: Creature?, key: string, id: string, strength: number)): GearHandler
---@overload fun(event: 'buff.ended', fn: fun(creature: Creature?, key: string, id: string)): GearHandler
---@overload fun(event: 'realm.changed', fn: fun(realm: GearRealm)): GearHandler
---@overload fun(event: 'combat.constant', fn: fun(name: string, vanilla: number, index: integer): number?): GearHandler
---@overload fun(event: 'skillslot.key', fn: fun(character: integer): (integer|false|{[1]: integer, [2]: 'full'|'select'})?): GearHandler
---@overload fun(event: 'combat.branch', fn: fun(name: string, vanilla: boolean, index: integer, eax: integer): boolean?): GearHandler
---@overload fun(event: 'skillslot.select', fn: fun(index: integer)): GearHandler
---@overload fun(event: 'bonus.constant', fn: fun(index: integer, vanilla: number, address: integer): number?): GearHandler
---@overload fun(event: 'drops.roll', fn: fun(ev: GearDropRoll): boolean?): GearHandler
---@overload fun(event: 'drops.select', fn: fun(ev: GearDropSelect)): GearHandler
---@overload fun(event: 'effect.add', fn: fun(e: GearEffectAdd): GearEffectAnswer?): GearHandler
---@overload fun(event: 'damage', fn: fun(hit: GearHit): integer?): GearHandler
---@overload fun(event: 'ability.hit', fn: fun(attacker: Creature, victim: Creature, art: integer, damage: integer)): GearHandler
---@overload fun(event: 'ability.route', fn: fun(type: integer, art: integer, vanilla: integer, action: integer, id: integer): integer?): GearHandler
---@overload fun(event: 'motion.speed', fn: fun(m: GearMotion): number?): GearHandler
---@overload fun(event: 'effect.start', fn: fun(e: GearEffectStart)): GearHandler
---@overload fun(event: 'motion.select', fn: fun(type: integer, slot: integer, id: integer): integer?): GearHandler
---@overload fun(event: 'master.price', fn: fun(rune: integer, ability: integer, count: integer): integer?): GearHandler
---@overload fun(event: 'master.layout', fn: fun(): boolean?): GearHandler
---@overload fun(event: 'master.exchange', fn: fun(rune: integer, ability: integer, count: integer): boolean?): GearHandler
---@overload fun(event: 'master.describe', fn: fun(rune: integer, ability: integer, count: integer): integer|false?): GearHandler
---@overload fun(event: 'master.maximum', fn: fun(rune: integer, ability: integer, count: integer): boolean?): GearHandler
---@overload fun(event: 'kill.recorded', fn: fun(e: GearKillRecorded)): GearHandler
---@overload fun(event: 'potion.pick', fn: fun(e: GearPotionPick): integer?): GearHandler
---@overload fun(event: 'shop.stock', fn: fun(e: GearShopStock)): GearHandler
---@overload fun(event: 'rune.usable', fn: fun(type: integer, ability: integer, vanilla: boolean): boolean?): GearHandler
---@overload fun(event: 'pfx.select', fn: fun(ctx: GearPfxContext): integer?): GearHandler
---@overload fun(event: 'item.use', fn: fun(e: GearItemUse): ('consume'|'keep')?): GearHandler
---@overload fun(event: 'portal.list', fn: fun(e: GearPortalList): boolean?): GearHandler
---@overload fun(event: 'item.equip', fn: fun(e: GearEquipChange)): GearHandler
---@overload fun(event: 'item.unequip', fn: fun(e: GearEquipChange)): GearHandler
---@overload fun(event: 'creature.stats', fn: fun(e: GearCreatureStats)): GearHandler
---@overload fun(event: 'creature.created', fn: fun(e: GearCreatureCreated)): GearHandler
---@overload fun(event: 'creature.ability', fn: fun(type: integer, vanilla: integer, index: integer, address: integer): integer?): GearHandler
---@overload fun(event: 'level.factor', fn: fun(level: number, site: integer): number?): GearHandler
---@param event string
---@param fn fun(...: any)
---@return GearHandler
function gear.on(event, fn) end

--- Removes a handler.
---@param handle GearHandler
function gear.off(handle) end

--- Calls every handler of a custom event now. Custom names have a dot (`twitch.command`); the built-in events and the
--- prefixes `session.`, `gear.`, `pipe.`, `game.`, `chat.` and `settings.` are reserved. Handlers may emit events too, up to 8 levels deep.
--- Handlers of `prefix.*` (`gear.on('bounty.*', fn)`) also get every custom event below the prefix, with the event name first. See `gear.events` for publishing hooks.
---@param event string
---@param ... any
function gear.emit(event, ...) end

--- Runs `fn` once after `seconds` (real seconds while the game runs frames, not in menus or loading screens).
---@param seconds number
---@param fn fun()
---@return GearTimer
function gear.after(seconds, fn) end

--- Runs `fn` every `seconds`. A timer whose function raised an error stops. At most 1000 timers per mod.
---@param seconds number Greater than 0.
---@param fn fun()
---@return GearTimer
function gear.every(seconds, fn) end

--- Stops a timer.
---@param timer GearTimer
function gear.cancel(timer) end

--- Runs `fn` as a task: a coroutine that may wait with `gear.wait` and `gear.wait_until` without holding up the frame.
--- It is resumed every tick (in game every frame; with automation in the menus too).
---@param fn fun()
function gear.task(fn) end

--- Inside a task: waits `seconds`.
---@param seconds number
function gear.wait(seconds) end

--- Inside a task: waits until `test()` returns true, at most `timeout` seconds.
---@param test fun(): boolean
---@param timeout? number Default 30.
---@return boolean satisfied True when `test()` returned true, false after the timeout.
function gear.wait_until(test, timeout) end

--- A function that calls `fn` with its arguments and catches its errors: the first error of each `where` is logged with its
--- traceback, later ones are not, and none of them counts against the mod (a mod is switched off after many errors). Use it
--- for handlers that run every frame: `gear.on('draw', gear.guard('draw', draw))`. Returns fn's first result, nil after an error.
---@generic F: function
---@param where string A name for the log line, e.g. `'draw'`.
---@param fn F
---@return F
function gear.guard(where, fn) end

--- A line in `SacredGear.log`, prefixed with the mod's id. Same as `print`.
---@param ... any
function gear.log(...) end

--- Seconds, high resolution, from an arbitrary start.
---@return number
function gear.time() end

--- Reads a file of the mod's own folder (directly in it, no subfolders).
---@param name string
---@return string? text
---@return string? error
function gear.read(name) end

--- Writes a file in the mod's folder, for settings a mod's own UI changes: `*.json`, `*.txt` or `*.lua` other than
--- `mod.lua` and `main.lua`, at most 8 MB. The write is atomic: the text goes to `<name>.tmp`, is flushed
--- and then replaces the file, so a crash leaves the old file or the new one, never part of one.
---@param name string
---@param text string
---@return boolean? ok
---@return string? error
function gear.save(name, text) end

-- ## The manifest (mod.lua)

--- The table `mod.lua` returns. It runs without any globals, so it can only hold values. Annotate it with
--- `---@type GearModManifest` above the `return`.
--- One pack of a mod's `vfs` list.
---@class GearVfsLayer
---@field file string The pack, a path inside the mod's folder (`resources/data01.pak`): a ZIP, files stored or deflated, no encryption, no ZIP64.
---@field mount? string Where its files appear inside the mod's folder: `/` (default) the pack's `ui/a.jpg` is the mod's `ui/a.jpg`, `ui/maps` it is `ui/maps/ui/a.jpg`.

---@class GearModManifest
---@field id string Required: letters, digits, `_` and `-`; unique among the installed mods.
---@field name? string Shown in the mod manager and the log (default: the id).
---@field description? string One or two lines for the mod manager.
---@field author? string Shown in the mod manager.
---@field version? string Part of the mod set (default `'0'`).
---@field priority? number Lower loads first (default 0); ties load by id.
---@field requires? string[] Ids that must load first; the mod is skipped if one is missing.
---@field recommended? string[] Ids of mods that go well with this one (`'id'` or `'id>=version'`). Sacred Gear ignores it; the external mod manager shows it and offers the missing ones on install.
---@field enabled? boolean `false`: off until the player switches it on in the mod manager (the default, not a lock).
---@field settings? GearSettingDef[] Declared settings: the mod manager builds their page; read them with `gear.settings`.
---@field keys? GearKeyDef[] Declared key binds: the player rebinds them in the mod manager; use them with `gear.keys`.
---@field config? table<string, any> Default settings: `gear.config` starts as a copy and `config.lua` overrides them.
---@field pipes? string[] Names of the named pipes the mod may open (`gear.pipe.open`).
---@field theme? string The `.rcss` file (path inside the mod) that Gear puts in front of every RmlUi document of every mod while this mod runs (the shared theme).
---@field theme_dp? string The same stylesheet for documents laid out in screen pixels (`dp = true`; lengths in `dp`); Gear uses it for those documents instead of `theme`.
---@field theme_sprites? string A second `.rcss` file of the theme (path inside the mod) that Gear links in after `theme` only into documents whose markup mentions `sprite-` (or that load with `sprites = true`): for a stylesheet with a rule per picture, which RmlUi keeps a copy of in every document that links it.
---@field theme_sprites_dp? string The same sheet for `dp = true` documents (instead of `theme_sprites`).
---@field vfs? GearVfsLayer[] Packs (ZIP archives) the mod's resources come from, in order; a later layer wins over an earlier one, and a file in the mod's folder wins over every layer. Without it every `*.gpak` in the mod's folder is one layer mounted at `/`. Documents, style sheets, templates and images read through the layers; `gear.vfs` reads any file. At most 32.
---@field exports? string[] Files of the mod that the RmlUi documents of other mods may use while this mod runs, as `@<mod id>/<path>` in a link (`<link type="text/template" href="@sacred-theme/templates/window.rml"/>`, `<link type="text/rcss" ...>`), an image (`src`, `image(...)`) or `rml.load_font('@id/fonts/x.ttf')`: `'templates/'` (a folder and below), `'styles/*.rcss'` (the files of one folder with that ending), `'images/logo.png'` (one file), `'*'` (everything). Nothing else of the mod can be reached, and no path leaves its folder.
---@field automation? boolean `true`: the mod gets `gear.auto` when the game runs with `-gear-auto`.

-- ## The standard library a mod gets

-- path os
--- A mod gets `string`, `table`, `math`, `bit`, `coroutine` and the basic functions below, and from `os` only `clock`,
--- `time`, `date` and `difftime`. Each mod has its own globals.
---@class GearOs
---@field clock fun(): number
---@field time fun(t?: table): integer
---@field date fun(format?: string, time?: integer): string|table
---@field difftime fun(t2: integer, t1: integer): number
os = {}

--- Runs `name.lua` of this mod's folder once (`a.b` is `a\b.lua`) and returns its result (`true` if it returns
--- nothing). Only the mod's own files.
---@param name string
---@return any
function require(name) end

--- A line in `SacredGear.log`, prefixed with the mod's id. Same as `gear.log`.
---@param ... any
function print(...) end

-- The rest of LuaJIT's standard library is not in a mod's environment. Set runtime.builtin as in
-- meta/luarc.template.json to hide the libraries (io, debug, package, jit, ffi, ...); these basic functions cannot be
-- hidden by a setting, so they are marked here.

---@deprecated Not available to Sacred Gear mods.
function load(chunk, chunkname, mode, env) end
---@deprecated Not available to Sacred Gear mods.
function loadstring(text, chunkname) end
---@deprecated Not available to Sacred Gear mods.
function loadfile(filename) end
---@deprecated Not available to Sacred Gear mods.
function dofile(filename) end
---@deprecated Not available to Sacred Gear mods.
function collectgarbage(opt, arg) end
---@deprecated Not available to Sacred Gear mods.
function getfenv(f) end
---@deprecated Not available to Sacred Gear mods.
function setfenv(f, table) end
---@deprecated Not available to Sacred Gear mods.
function newproxy(arg) end
---@deprecated Not available to Sacred Gear mods.
function gcinfo() end
