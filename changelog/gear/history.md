## v0.32.3 (2026-12-27)

- Fixed: keys a mod turns into the game's own (the Key bindings mod) now reach weapon slots and combat arts on French AZERTY and other layouts that type something else than digits or Latin letters

## v0.32.2 (2026-12-20)

- Fixed: a companion you play now has its own voice lines instead of the main hero's (the sound manager is told the new hero on a control switch).
- Fixed: companions ordered to cast an ability now get that ability's cooldown started (before, only the other abilities of its group did, so companions repeated the strongest art and never used traps, summons or arrows). The Companions mod keeps its own timer as backup.

## v0.32.1 (2026-12-16)

- Fixed: the energy bolts of a Seraphim companion (Energieblitze) come out of the companion's own hands, no longer out of the hero you play.
- Fixed: companions keep what they wear again when a heavy blow knocks them down (broken since v0.29.0).

## v0.32.0 (2026-12-12)

- New (mods): `gear.ui.cooldown` and `gear.ui.icon_slot` draw running cooldowns and buff slots that Gear animates by itself, `gear.ui.group` keeps drawing that rarely changes, `gear.ui.grid`, `gear.ui.row` and `gear.ui.style` help lay it out.
- New (mods): `gear.clock.game()` and `timer = 'game'` for cooldowns: a clock that stops while the game is paused, in its menu or loading.
- Fixed: buffs from mods no longer run out while the game is paused.
- Improved: mod HUDs and windows cost noticeably less frame time (rectangles, pictures and letters are drawn together; needs the matching SacredBild on Direct3D 9).
- Improved: mods cost less Lua time and create far less garbage (reading a creature no longer builds a table, the game's window frames of mod windows are kept between frames).
- Improved: newer UI library (RmlUi). Upper-case headings now also upper-case umlauts and accented letters, the mouse wheel scrolls the list that can move in that direction, and password fields show dots.
- Fixed: a few layout and crash issues of the UI library (column widths in tables, reloading fonts).
- Fixed: a renamed copy of the game, such as a `Sacred_LAA.exe` with the large address aware flag, loads Sacred Gear and its mods again. Every exe now does except the blocked third-party builds.
- New (mods): a mod can bring its own game data, merged over the game's when it loads: world objects and sectors (also new sectors), quests and script code, `Creature.pak`, `Balance.bin`, sprite groups, custom motions, sound profiles and sounds.
- New (mods): own item types can have their own values and be drawn with the mod's own Granny model.
- New (mods): `gear.script` reads and sets the game's script variables, starts quests and calls script functions (single player).
- New (mods): the `portal.list` event lets a mod show its own portal list.
- New (mods): merchants of a mod can stock fixed wares.
- Improved: a smaller `SacredGear.dll`.

## v0.31.1 (2026-12-11)

- Improved: less frame time for mods that ask every frame whether it is a network game (`gear.mp.active`) or for one of the game's windows (`gear.ui.window`), and for key bindings of mods.
- Improved: less frame time for events, key bindings and mods that use `gear.npc` without an NPC in the world.
- Improved: open mod windows make less Lua garbage per frame.

## v0.31.0 (2026-12-10)

- New: the portraits of a creature or hero with another model (`creature:set_model`) show that model's portrait, where the game has one.
- Fixed: after changing the model, a hero's equipment no longer floats where the hero stood, and only what it holds in its hands is shown on the new body.
- Fixed: such a creature keeps the new body's animations in repeated attacks and its normal stance in a fight.
- Fixed: switching the controlled hero no longer resets models, sizes and tints.

## v0.30.1 (2026-12-09)

- Fixed: a creature or hero with another body (`creature:set_model`) could freeze or be unable to walk after taking up another weapon, or play a walk while standing. Where the new body has no clip for the weapon style, it now plays the same action one-handed or bare-handed.
- Fixed: spells and combat arts of such a creature now play the new body's clips, not the hero's own.

## v0.30.0 (2026-12-09)

- New: `creature:set_model(type)` and `creature:model()`: a creature (a hero too) takes the mesh and the animations of another creature type, for example a hero that looks like an Ice Elf or an Orc. Its stats, class and abilities stay, and so do its hit box and its own attacks. Bodies that have no clip for an action stand still for it.
- New: `gear.ui.texture_names()` lists the textures of the game's Texture.pak, for skin pickers (`creature:set_texture` uses them).
- Improved: the search/choose dialog of `gear.lookup` is laid out with flex boxes in the game's thin tooltip frame, nothing clips outside it, and Up / Down / Enter / Escape work in it.

## v0.29.0 (2026-12-08)

- New: mods can make temporary creatures (`creature:set_temporary`, or `temporary = true` in `gear.world.spawn`). They and what they carry are never written into savegames, so saves do not grow with them; after a load they are gone.

## v0.28.1 (2026-12-08)

- Fixed: companions no longer lose everything they wear when a much stronger enemy knocks them down. The game destroyed the worn items of every hero except the one you play.

## v0.28.0 (2026-12-07)

- New: mods can save and load in LAN and Internet campaigns the way the game does it: the host saves through the savegame window and loads a network savegame from the create game screen (`gear.game.network_saves`).
- Fixed: the Paste button of a game text box no longer shows through a mod's screen that covers the box, and Ctrl+V no longer types into a box in a window a mod replaces.

## v0.27.0 (2026-12-07)

- Fixed: in LAN and Internet games a mod could still save a single player savegame, or load one into the running session. The check missed network games; mods can now do neither there, in the game or in the menus.
- Fixed: mods can tell network savegames apart, and cannot load one into a single player game.
- New: when a host refuses your join because of different data files (such as balance.bin), a note above the game's message names the mods on your computer that change each file, or says that none of them does. It cannot see which mods the host uses.

## v0.26.1 (2026-12-05)

- Fixed: a companion could vanish in a fight with everything they wore and carried. A fallen companion who got health back while still down, for example by gaining a level, looked alive, was never helped up, and the game removed them about 25 seconds later. Fallen companions now stay down until they are helped up.

## v0.26.0 (2026-12-04)

- New: mods can change how fast a hero plays an attack, cast or transformation, per combat art or spell (`motion.speed`).
- New: mods can change how long a buff, debuff or transformation timer lasts, and its strength, as the game creates it (`effect.start`).
- Not yet tested in network games or with ReBorn.

## v0.25.0 (2026-12-04)

- New: mods can take an effect off a creature (`creature:remove_effect`). Companions uses it to repair savegames where heroes were stuck with the Vampiress's daylight damage.

## v0.24.2 (2026-12-04)

- Fixed: a companion's death no longer sets the Survival Bonus back to 0%. Only the main hero's death does, also while you are playing a companion.

## v0.24.1 (2026-12-03)

- Fixed: a companion Daemon using Soaring Daemon now visibly flies; before, the flight ran but she stayed on the ground.

## v0.24.0 (2026-12-03)

- New: mods can see where a skill effect is: the `pfx.select` event now gives the effect object, e.g. a patch of dragon fire. Companions 0.7.0 uses it to dodge damaging areas.

## v0.23.3 (2026-12-03)

- Fixed: combat arts and spells taught by a mod (`hero:learn`, used by Custom Classes among others) were filed in each other's group, so using one put the wrong ones on cooldown and an art could get no cooldown at all.
- Fixed: heroes already saved this way are repaired automatically when they are loaded.

## v0.23.2 (2026-12-03)

- Fixed: with Sacred Gear a single hit was cut to 65,534 damage, so strong heroes (for example with Sacred ReBorn) stopped growing there. A hit can now do up to 20,000,000.
- Fixed: the `damage` event and the `damage` boss modifier can now go above 65,534 too, up to the same 20,000,000. Boosted monsters and bosses can therefore hit harder than before.
- In network games, the computer that works out a hit needs this version for the higher numbers.

## v0.23.1 (2026-12-03)

- Fixed: kills by party companions and their summons now count for the region's boss and the kill statistics, and raise `kill.recorded` (single player)
- Fixed: a companion that fell near an active Soul Catcher lost its body within seconds and was gone for good, with everything it carried. Party members now keep their body for the usual time, so they can get up again.

## v0.23.0 (2026-12-02)

- New: mods can change which item types besides runes and jewellery go into a socket (`gear.inv.replace_socketable`); the ReBorn mod uses it for the Glyph of Life.

## v0.22.1 (2026-12-02)

- Fixed: a companion you play who dies no longer comes back at the place it was recruited or brought from (another campaign's start), with the party following it there. Companions now share your hero's respawn point.

## v0.22.0 (2026-12-01)

- New: a mod's file patches can write long runs of one byte compactly: the data of a byte patch op may be a list of pieces, hex text and `{byte, count}` fills. Sacred ReBorn uses it to patch the 434 MB model file with a 13 MB patch instead of 20 MB.

## v0.21.1 (2026-12-01)

- Fixed: a savegame written while a companion was played (Companions mod) no longer loads with only the main hero. The game keeps everything owned by the played companion; after the load the other heroes belonged to nobody who runs them, so the party looked as if the companions had been deleted. Gear now gives them back to the hero you play.

## v0.21.0 (2026-11-30)

- New: `gear.zones`: ground zones that hurt creatures and sentries that pick and hit targets, driven by the engine's own creature update and death events (no timers). In network games zone, sentry, hit and emitter changes are sent as packets, so every player sees them.
- New: creature changes in network games go through packets (`gear.world`: spawn, level, pet, modifiers, allegiance, remove); orders work on own creatures and buffs are sent to the owner's computer. New creature fields `owner` and `owned_here`.
- New: `gear.on('simulation.tick', fn(dt))` runs the world side of the kernel (kills, created creatures, equipment, stats, boss and buff polls) 10 times a second instead of every frame; input, windows and drawing keep the frame tick.
- New: per-mod profiling with `SACREDGEAR_PROF`: windows of frame, draw, simulation tick, timers, tasks and network handlers per mod and the worst tick; `tools/gear_prof_report.py` summarizes them.
- Changed: the game's windows are placed only when the layout changed (37 us to 2.6 us a frame); the weather and day/night update runs at most 60 times a second.

- New: `gear.pfx.item_effect` puts an emitter on the model of every item of some types, at a bone of the model (like the game's fire weapons): in a hand, on the ground, in another player's hands. It is drawn with the item and follows it through swings (offsets are in the frame of the hand's weapon bone, so an effect can run along a blade through a swing), so nothing is saved and every player with the mod sees it.
- New: `gear.pfx.attach` makes an emitter follow a creature until `gear.pfx.detach`: a glow around a hero's weapon, an aura on a hero. In a network game every player sees it, also a player who joins later.
- New: `gear.pfx.bind` keeps such an emitter on a creature while a condition holds: an item type worn (`item`) or a test of the mod's own (`when`). The effect goes with the item and is back after loading a savegame, without polling.
- New: a tier of a `gear.sets` set can have `pfx = {emitter = ...}`: the aura appears when that many pieces are worn (a green mist for a 4/4 set bonus) and goes when one is taken off.
- Fixed: with Sacred ReBorn, clicking the arrows or the buy button on the combo master's Runen page crashed the game. Gear's hooks of the ability lookups left a stack slot ReBorn's own code reads with garbage; calls from ReBorn's appended code now go straight to the engine.

## v0.20.0 (2026-11-28)

- New: `gear.sets` makes item sets with bonuses for two, three, four ... worn pieces, like the game's own set items. A set lists item types (the game's or a mod's own made with `gear.inv.define_type`) and the bonuses by piece count (resistances, damage, factors, speeds, an overlay); the bonuses of the lower tiers stay while a higher one is reached. A panel beside the item tooltip names the set and lists its pieces (the worn ones green) and bonuses (the reached ones green). The bonuses hold through taking items off, savegames and reloads and never stack.
- New: the events `item.equip` and `item.unequip` tell a mod when any creature (hero, mercenary or monster) puts an item on or takes one off: the creature, the slot, the item.
- New: the event `creature.stats` tells a mod once per tick which creatures the engine worked out the combat values of anew (items, level, buffs, a loaded savegame); it is what keeps set bonuses right without any polling.
- New: `gear.pfx.emitter` makes particle effects of a mod's own design: a texture (one of the game's or the mod's own PNG, TGA, JPG or DDS), the count, life, size, motion, colours and frames of the particles, started at a map position or on a creature with `gear.pfx.emit`. Every renderer draws them (Direct3D 9, NVRHI on Direct3D 12 and Vulkan).

## v0.19.0 (2026-11-28)

- New: `creature:effects()` lists the entries of a creature's effect list (the timed effects arts and spells leave on it): `effect`, `value`, `scale` (the time left) and `source` (the ability that put it there).
- New: `creature:add_effect(effect, value, scale, source)` puts one entry in a creature's effect list with the game's own function, so a mod can give a creature the effect another one has (the Companions mod shares the Dwarf's War Cry with the heroes near the caster this way).

## v0.18.0 (2026-11-28)

- New: `gear.inv.define_type(type, base, name_text, {look = item_type, size = {w, h}, icon_scale = n})` gives an item type of a mod's own the look of another one (its model, inventory icon), and optionally another size in cells and icon scale. A potion can look like a scroll and take one cell (the Town Portal item does) and still be used through `item.use`.
- New: `gear.inv.type_record(type)` reads the raw item record of an item type (icon scale and angles, size in cells).
- New: `gear.inv.set_type_texture(type, texture)` draws the inventory icon of every item of a type with a texture of the mod's own (an image file of the mod, or a game texture); the backpack, the chest, merchants and `gear.ui.item_icon` use it. Needs SacredBild 0.5.0.

## v0.17.0 (2026-11-28)

- New: `gear.world.FLAGS` names the bits of a creature's object, behavior, state and rank words (the dialogue icon, boss and champion marks, townsfolk, animal and guard modes, the trader bits), and `gear.world.has_flag` tests one.
- New: `gear.world.ENUMS` names the AI states, actions, creature classes, item kinds and equipment slots.
- New: `creature:flags(word)` and `creature:set_flags(word, set, clear)` read and write those words in single player. Setting the boss or champion bit on an enemy draws the game's red ring under it.
- New: `creature:set_talk(on)` marks a creature as one that talks, so the game's talk cursor shows over it on hover. Every `gear.npc` NPC with a dialog now gets it (the Town Portal's portal included).
- Fixed: Sacred Gear no longer loads in a third-party exe (SacredClosedNet.exe), however the exe is renamed or re-stamped; SacredBild logs why.

## v0.16.0 (2026-11-28)

- New: `gear.inv.define_type(type, base, name_text)` makes an item type of a mod's own (ids 6150 to 6199) from a copy of a game item type, with a name of its own. A potion copy works with the `item.use` event; the Town Portal mod uses it.
- New: with SacredBild's NVRHI renderer, mod windows are drawn directly by SacredBild instead of through Direct3D 7 calls (needs SacredBild 0.4.0).
- Fixed: loading a savegame from the menu after leaving a game was refused with "a save or load is pending".
- Fixed: a refused load or delete now shows its real reason instead of always the slot message.

## v0.15.6 (2026-11-27)

- Fixed: items a companion picks up no longer vanish. After the inventory window was open while control changed hands, the companion's pickups went into the cursor's hand of a closed window instead of its backpack; they now land in the backpack.
- New: `creature:pickup(item)` makes a party hero pick up a world item at once, as the game does on arrival (no walking), for mods and tests.

## v0.15.5 (2026-11-27)

- Improved: mod windows open and update faster with a theme mod that has a big sprite sheet. The theme's picture styles (`.sprite-N`) are now loaded only into windows that use them, so every other window carries a fraction of the style rules it did before.
- New: a theme mod can name its sprite sheet in `mod.lua` (`theme_sprites`, `theme_sprites_dp` for pixel-sized windows). A window gets it when its markup uses a `sprite-` class, or when it is loaded with `sprites = true` (`sprites = false` never loads it).
- Under the hood: the UI sandbox has a deterministic test clock, so animations and the text caret can be tested frame by frame, and a new test covers the sprite sheet loading.

## v0.15.4 (2026-11-26)

- Fixed: text in mod windows could vanish or show garbled pixels for one frame when another mod window needed new letters in the same font (the font texture was thrown away while the frame still used it).
- Fixed: a mod window could keep an in-between layout after a hover effect changed an element's size, until the mouse moved again.
- Fixed: an element that slides under the resting mouse (scrolling, a window moving or resizing) now shows its hover look in the same frame instead of one frame later.
- Fixed: a mod window dragged by its title bar now sticks to the mouse instead of trailing it by a frame and jumping once more after you let go.
- Under the hood: the UI sandbox (`gear_sandbox.exe`, docs/Sandbox.md) runs Sacred Gear's mod UI outside the game with the game's own images and fonts, renders off-screen, takes snapshots and runs scripted UI tests; its fuzzer compares every mod window with an uncached twin to catch missed redraws.

## v0.15.3 (2026-11-25)

- Improved: mod windows written as HTML/CSS documents now cost almost nothing while they do not change. A document is laid out and drawn again only after a mouse move over it, a click or key, a change from its mod, or while an animation or a blinking text cursor runs; otherwise its last picture is reused and kept on the graphics card. With 38 mods loaded the idle frame time at 1600x900 went from 3.16 to about 2.1 ms (walking 3.41 -> 2.28 ms).
- Improved: a mod that sets the same value, text, class, style or position on its document every frame no longer makes the document redraw (the minimap and the world events bar profit without any change to them).
- Under the hood: `GEAR_RML_NOCACHE=1` in the environment turns this off for comparing; with `SACREDGEAR_PROF` the log shows per document how often it was updated and what changed it. Design and numbers: docs/RmlRetained.md.

## v0.15.2 (2026-11-25)

- Fixed: Steam. The previous update stopped Sacred Gear from finding the game's code in Steam's `Sacred.exe` (its code is encrypted on disk and only decoded in memory), so Sacred Gear and its mods did not start. It now searches the running code when the file differs from it. We are sorry for the inconvenience this caused Steam players.
- Improved: less time per frame with many mods loaded (idle frame time with 38 mods 3.79 -> 3.51 ms at 1600x900): mod documents with generated CSS content are walked more cheaply, the game's settings are read at most four times a second, mod meshes that follow each other are drawn with one call, the controller's list of mod documents is cheaper to build, and the list of the game's windows is built once per tick.
- New: opt-in frame profiler. With the environment variable `SACREDGEAR_PROF` set, `SacredGear.log` gets a time and allocation report every 5 seconds, per hook, UI layer, tick phase and mod (`nogc` also stops the Lua collector). Off by default.

## v0.15.1 (2026-11-25)

- Fixed: buttons inside a box scaled with CSS `transform: scale(...)` take their mouse clicks where they are drawn. Before, the click went to the place the unscaled layout would have them, so for example a click on a companion's portrait did nothing when the portraits were set smaller than 100 %.
- Under the hood: the self test `rmltest-transform` clicks three buttons in a scaled box.

## v0.15.0 (2026-11-25)

- New: windows of mods (RmlUi documents) that have a title bar and a `data-panel` can be moved by dragging the title bar with the mouse, not only in the layout editor. The place is kept in the layout like the editor's, and "Reset" in the editor puts it back.
- New: a dragged window stays on the screen; a plain click on the title bar moves nothing, and a close button in the bar still closes the window. `data-no-drag` on a window keeps it fixed.
- Improved: `kit.window` with a title and an `id` is a movable panel by default (`panel = false` keeps it fixed); the on-screen keyboard and the confirm dialog stay fixed.
- Improved: `gear.ui.panel` windows are kept on the screen while they are dragged.

## v0.14.1 (2026-11-25)

- Fixed: windows made with `gear.kit` that have no width of their own (the on-screen keyboard) shrank to nothing: a document's body is only as wide as its content, so an absolutely positioned window found a containing block 0 wide. `kit.page` now gives the body the full width, so such windows size themselves from their content.

## v0.14.0 (2026-11-25)

- New: `gear.npc`, custom NPCs for mods. A kind (`npc.define`) takes the model of any object type of the game, a name of its own, dialog pages, a daily routine and a tint; `npc.spawn` makes a friendly creature of it. The creature shows its name over its head, and the game keeps the name with the savegame, so the NPC is found again after a load (`npc.list`, `npc.of`).
- New: dialog pages like the game's: click an NPC and the hero walks up to it, then a wide frame in the game's own dialog style shows the NPC's portrait, name and text with a button per option along the bottom (green, yellow under the cursor). A mod reacts to a button with the option's `on`, the kind's `on_talk` or `npc.on('button')`, for example to open a window of its own ("buy a pet", "trade in rare materials"); `e.go(page)` and `e.close()` steer the dialog.
- New: routines. An NPC stands at a point from a time of the game's clock on; when the next point's time comes it walks there if the hero is near, is put there if something blocks it, and is put there at once when the hero is far away. `gear.world.clock()` reads the clock the day and night cycle runs on.
- New: `gear.text.key(key, text)` makes a text of Gear's own whose id comes from a key, the same in every session; `creature:set_name_text(id)`, `name_text()` and `name_key()` give any creature (not a hero) a name of its own, which the savegame keeps. `creature:display_name()` now returns it.
- New: `creature:set_tint(spec)` multiplies a colour over a creature's model, whole or per mesh (for example the cloth); needs SacredBild 0.3.4 or later.
- New: `creature:set_texture(spec)` draws a creature's model with other textures, whole or per mesh: an image file of the mod (PNG, TGA, JPG or DDS, sides a power of two) through `gear.ui.texture.load(path).picture`, or a texture of the game's Texture.pak (`gear.ui.texture_image`). NPC kinds take `texture = 'skin.png'` or `{pak = 'NAME.TGA'}` and apply it again after every load. `gear.ui.texture` handles have a `picture` field.
- New: hostile NPCs, for bosses. An NPC can be spawned `stance = 'neutral'` (an enemy of nobody) or `'friendly'` (default), and `npc.hostile(creature, opts)` or the `hostile` option of a dialog button turns it into an enemy of the hero that attacks (the library orders the attack: created creatures do not notice heroes). Options: `level` (health, damage and attributes follow from the type and the level), boss modifiers (`health`, `damage`, `taken`, `deflect`, `reflect`, `regen`), a `weapon` it wields (or `{main, off}`) and a `tint`; `npc.calm` takes it back, the `hostile` and `calm` events tell mods. Modifiers and tint are set again after a load.
- New: `creature:allegiance()` and `creature:set_allegiance{faction, aggressive}` read and change a creature's faction and aggression; `creature:carry(slot, item)` puts a spawned item into a creature's equipment slot (a weapon in slot 12 is wielded, as the model shows).
- Fixed: clicking an NPC far away walks the hero up again: the engine ends the hero's walk after the next waypoint without a held mouse button, so the order is sent again every few tenths of a second. An NPC on a routine whose first walk order the engine dropped gets it again (three orders over 4.5 seconds) before it is called blocked and put at its point.
- New: `gear/examples/npctest` and `npcsavetest`, in-game tests of the above.
- Under the hood: `World::setNameText` writes the creature's name text id (+0x3C), `gear.world.clock` reads the game's calendar (hour at +0x20, minute at +0x22 of the object 0x417560 returns).
- New: `gear.kit.osk`, an on-screen keyboard for mod screens, and `kit.ibtn` (the keyboard icon button). A small window of its own with bordered keys, a number pad (`digits`), a longest text (`max`), Paste with clean-up rules and the pad and the mouse on every key; `kit.field` makes a text input whose keyboard button shows only while the controller is in use (A on the field opens it); the same widget works in the plain base style and in the sacred-theme look. The mod manager's text settings use it, and `gear/examples/rmlosk` is a demo and in-game test.

## v0.13.0 (2026-11-25)

- New: `gear.shop` and the `shop.stock` event let a mod add wares to merchants and take them out again. The game fills a merchant's three stock pages when another merchant is opened and only swaps a few wares when the same one is opened again; the event fires right after the game did that (once per page, with the reason `new`, `refresh` or `restock`), so wares a mod adds stay until the game resets the page and a shop is never rerolled just because it was opened again.
- New: `gear.shop.add{category, quality, level}` stocks a ware through the game's own stocking code (the item picker for the category, room in the grid, the item's random properties for the level and quality you ask for); `type` stocks an exact item type. `gear.shop.info()`, `items()`, `container()`, `pick()` and `remove()` read and edit the pages.
- New: `gear.shop.CATEGORY` names the equipment categories (`WEAPON`, `CHEST_ARMOUR`, `RING`, `SHIELD`, `HELMET` and so on) so mods need no bare numbers for `gear.shop.add{category = ...}`.
- New: `gear/examples/shoptest`, an in-game test that opens a merchant, adds and removes wares and checks that a reopened merchant keeps its stock.
- Under the hood: `gear/shop.cpp` wraps the merchant window's event handler (0x6DAD90) and its clear, restock, one-item stocker and item generator, found by signature.

## v0.12.0 (2026-11-25)

- New: DDS images in mod documents (`<img src="x.dds">`, `image(x.dds)`): BC1, BC2 and BC3 (DXT1/3/5, also as DX10 files) go to the GPU as they are, with no decoding and a quarter to an eighth of the memory of a PNG; BC4, BC5, BC6H, BC7 and the usual uncompressed formats are decoded once on load. Only the top mip is read.
- New: packs and layers. A mod lists ZIP packs in `mod.lua` (`vfs = {{file = 'resources/data01.pak', mount = '/'}, ...}`); a later layer wins over an earlier one, a file on disk wins over all, and the layers are merged into one ordered index when the mod loads. Documents, style sheets, templates and images are read from it with no file open per file, and `gear.vfs.read/exists/list` give Lua the same view. Without `vfs`, every `*.gpak` in the mod's folder is mounted at `/`. One file to copy and download instead of thousands (the minimap's map tiles).
- New: `gear.ui.texture.load(path)`: an image file of the mod as a reference counted texture, shared by every mod that asks for the same file (`tex.src` is its image source in documents, `tex:release()` lets go; a stopped mod's textures are released). The last release frees the texture: RmlUi's copy is purged and the GPU resource is destroyed once the frames that may still draw it are done (`Ui::setFramesInFlight`, 2 by default).
- Fixed: image files of mod documents stayed in memory (and on the GPU) for as long as the game ran. One that no frame has drawn for 8 seconds is released and loaded again if it is needed later (the minimap's map tiles, which piled up as the hero walked).
- Under the hood: `gear/dds.cpp` (with bcdec, public domain) reads the files and `gear/tests/dds_test.cpp` checks every format against texconv output.

## v0.11.1 (2026-11-25)

- New: mod manifests can list `recommended` mods; Gear ignores them, the mod manager offers the missing ones on install

## v0.11.0 (2026-11-25)

- New: `creature:set_level(level)` sets a creature's level, stats and maximum health, keeping its share of health (not heroes).
- New: `creature:set_pet{scale, untargetable}` draws a creature larger and/or leaves it out of world clicks and hover; needs SacredBild 0.2.14 or newer.
- Improved: `creature:order_move` and `creature:order_stop` also work on any creature in single player, not only party heroes.
- Fixed: a companion you play no longer fights back or steps away on its own, also after loading a savegame.

## v0.10.0 (2026-11-25)

- New: `gear.buffs` `speeds` and `speed_factors` lift the engine's 220 cap on attack, cast and move speed; read them with `gear.buffs.speeds(target)`
- New: `gear.game.map_markers()` lists the world map's service symbols: merchant, blacksmith, combo master and horse trader
- Fixed: the Paste button shows only over an editable box of an open window, not on the savegame quicksave box or while loading

## v0.9.0 (2026-11-25)

- New: `creature:copy_stats(source)` gives a creature the level, stats and health share of another creature
- New: `gear.world.spawn` option `like` also copies the source's level, stats and health share, not only its allegiance
- New: RmlUi text fields take Ctrl+C, Ctrl+X, Ctrl+V and Ctrl+A, mouse selection, Shift+arrows and double-click word selection
- New: Ctrl+V pastes the clipboard into the game's own text boxes, as the Paste button does
- Fixed: an RmlUi document that stops being drawn gives up its focus and keyboard capture, so typing reaches the game again
- Under the hood: new `clipboardtest` example; kernel tests for `spawn { like }`; engine signatures for setting a creature's level

## v0.8.0 (2026-11-24)

- New: icon font in every RmlUi document, `<span class="icon icon-refresh">` with 85 icons, and `gear.kit.icon(name)`
- New: `gear.kit.dropdown(id, label)` builds a drop-down button in the game's look; the list it opens is the mod's
- New: `data-close-key="<key>"` on a document button closes its window through `gear.keys.trigger(id)`; the pad's B does too
- New: `?rot=90`, `?rot=180` and `?rot=270` on game image sources turn the picture
- Improved: Mods screen choice settings are drop-downs with a list of the options, not an arrow stepper
- Improved: the plain base style gets compact and icon buttons, drop-down classes and small utility classes
- Improved: the Paste button over the game's text boxes is a grey paste icon
- Fixed: CSS transforms in documents (hover scale, turned arrows) were placed off by the document's origin
- Fixed: plain-style drop-downs and the Mods screen slider, check box and drop-down edges line up
- Under the hood: `gear.auto.rml_docs(mod_id)` lists open documents so tests can walk another mod's pages

## v0.7.0 (2026-11-24)

- New: `gear.party.experience_scale(factor)` multiplies the experience heroes gain from kills and quests (2 = double, single player)
- New: `Creature:casting()` returns the art or spell a creature has in flight, nil when none
- New: `xptune` example mod: scales experience and creature health and damage from its config
- Fixed: RmlUi screen text left of or above the 1024x768 layout (on wide or tall screens) no longer disappears

## v0.6.0 (2026-11-24)

- New: RmlUi screens accept web-style CSS: `@font-face` with `url()` fonts, and `::before { content: ... }` for icons
- New: `gear.kit`, ready-made RmlUi markup for windows, tabs, buttons, check boxes, sliders, rows, lists and confirm dialogs
- New: RmlUi documents share templates, styles, images and fonts between mods via `exports` in mod.lua and `@mod/path` links
- New: hot reload of RmlUi documents for developers (an empty `mods\.rml-hot` file or `GEAR_RML_HOT`), with an `on_reload` callback
- Improved: first start without `gear_mods.json` switches on only sacred-theme, key-bindings and better-saveload
- Under the hood: new examples rmlcss, rmlkit, rmlshare and rmlshare-lib; kernel tests for the kit and shared resources

## v0.5.0 (2026-11-24)

- New: Paste button on the game's focused text boxes (savegame and character names, chat, search) types the clipboard
- Fixed: `creature:use_weapon_slot` refuses while the hero wears weapons outside the active slot instead of losing them
- Fixed: importing a hero from a file no longer moves other heroes, or the one you play, to the file's saved spot
- Under the hood: native UI hooks for the focused text field and typing into it, used by the Paste button

## v0.4.4 (2026-11-24)

- Fixed: Mods screen sliders no longer treat the screen's own value updates as the player's changes
- New: slider change events in mod UI carry user = true only for the player's own moves (mouse, drag, D-pad)
- Under the hood: slidertest automation example, and mods.query attr and text lookups for slider values

## v0.4.3 (2026-11-23)

- Fixed: Mods screen slider settings were reset on every show of the screen; they keep their values now

## v0.4.2 (2026-11-22)

- Fixed: SacredGear.dll's file properties showed version 0.1.0; they now show the release and git revision
- Under the hood: the DLL's version resource is generated from the version file and the git revision

## v0.4.1 (2026-11-22)

- New: text fields in the Mods screen's settings are pill-shaped with a blinking underscore cursor
- New: theme_dp manifest key gives screen-pixel mod UI its own stylesheet with dp lengths
- New: `?dp` picture sources take image sizes in layout units for documents laid out in screen pixels
- New: caret-style property (block or underscore) for RmlUi text carets, with the patched RmlUi
- Improved: mod UI text is rasterized at the exact scaled font size; SACRED_FONT_HINT=0 turns hinting off
- Improved: gear.pfx colour changes also apply to ground discs and magic circles
- Fixed: skill effects made by another effect now find their caster, so per-caster rules apply
- Under the hood: fxframes automation example and a GEAR_PFXTRACE=1 research trace for gear.pfx

## v0.4.0 (2026-11-22)

- New: gear.classes.art_icon(id, state) returns the disabled, cooldown or available icon of an art or spell
- New: mod UI documents can use origin = 'screen' to start at the screen's top left corner, not the layout's
- Fixed: a bad pointer read during the game's UI or object walks no longer kills the game
- Improved: icon_frame fields in the ability data are documented as the disabled, cooldown and available icons
- Under the hood: shared memory-fault filter used by the speculative reads in ui, tables and classes

## v0.3.0 (2026-11-22)

- New: gear.pfx recolours, retextures and speeds up the particle effects of arts and spells
- New: gear.pfx rules pick an effect variant by art or spell, effect type and cast level
- New: pfx.select event lets a mod choose the effect variant for each effect in code
- New: gear.classes.define_rune makes rune items for ability copies that can be spawned, traded and read
- New: gear.classes.rune_art_of_type and rune_type_of look up the art a rune teaches and a copy's rune
- New: creature:use_item(item) makes a creature drink a potion or read a rune or scroll from its backpack
- New: pfxtest example mod and a skill effects guide with screenshots
- Under the hood: effect setup and particle manager hooks for gear.pfx

## v0.2.8 (2026-11-21)

- New: `master.price`, `master.layout`, `master.exchange`, `master.describe` and `master.maximum` events change the combo master's rune exchange page.
- New: `item.use` event: return `'consume'` or `'keep'` to change what a drunk potion does; drinks a mod starts keep the engine's effect.
- New: `potion.pick` event lets a mod choose the item type of random potions, such as merchant stock and loot.
- New: `kill.recorded` event fires for every kill by the hero or its minions and summons, also kills that give no experience.
- New: `gear.world.open_teleporter(sub)`, `gear.world.portals(mask)` and `gear.world.show_text(text_id, color)` for portals and HUD text.
- New: `creature:raise(ability, levels)` raises the level of a known art or spell with the game's own function.
- New: `creature:set_combo_charge(slot, charge)`, `creature:in_combat()` and `creature:apply_effect(effect, value)`.
- Improved: RmlUi documents are as large as the screen when it is bigger than 1024x768, so elements at the edge keep their text.
- Improved: the Mods window is centred on the whole screen, and the escape-menu Mods button sits under the menu window.
- Under the hood: engine addresses and signatures for the new hooks, the combo master page and the teleporter list; merge repairs in the Lua host and kernel.

## v0.2.7 (2026-11-21)

- Improved: a button's controller prompt takes room only while the pad is on it, so idle buttons have no gap in the theme and base style.

## v0.2.6 (2026-11-21)

- Fixed: controller prompts showed on every element that contains the focused button; now only on the button or link the pad is on.
- Improved: the D-pad leaves a scrolling list at its top or bottom end and moves on to the next control.
- Under the hood: `gear.auto.nav_kinds()` reports the kind of each controller stop (button, slider, scroll area, list end).

## v0.2.5 (2026-11-21)

- New: every RmlUi box that scrolls is a controller scroll area, not only lists marked `data-nav-scroll`.
- New: `data-nav-home` on a control sets where the controller cursor starts when a document opens, such as the top savegame.
- Under the hood: `gear.auto.nav_first()` reports the first controller stop; the mod manager self test checks that the D-pad scrolls its list.

## v0.2.4 (2026-11-21)

- New: `gear:image/<id>?point` in RmlUi documents samples a picture by the nearest texel, so pictures scaled up stay crisp.
- Fixed: scroll bars of RmlUi lists did not take the mouse; the knob, the groove and the arrows respond now.
- Fixed: the arrows of the theme's scroll bars pointed sideways; they point up and down now.
- Fixed: mod code on the main menu ran only four times a second; it now ticks every frame there.
- Improved: every RmlUi button gets its own controller prompt (A on the focused one); `data-no-padkey` opts out.
- Improved: controller stops follow stacking order, so a dropdown list over rows takes the pad and the mouse first.
- Under the hood: the main-menu tick is split out of the idle tick in the Lua host.

## v0.2.3 (2026-11-21)

- New: the Mods screen (F11 or Mods in the escape menu) is an RmlUi document with check orbs, tabs and on-screen keys for a controller.
- New: controller LB / RB switch a mod's Settings, Keys and More tabs and page the Mods list; Select / "-" opens the screen.
- New: `gear.ui.page_pressed()` and `gear.ui.select_pressed()` let a mod read the LB / RB and Select presses.
- New: `gear.emit('mods.open', {mod = 'id', tab = 'settings' | 'keys' | 'page'})` opens the Mods screen on a mod's own tab.
- New: the D-pad walks RmlUi lists marked `data-nav-scroll` card by card and scrolls each card into view.
- New: RmlUi documents get a plain built-in base style when no theme mod runs; `{theme = false}` still opts out.
- New: theme class `arrow` (`<a class="arrow next">`) for steppers of values and pages, with the game's white arrows.
- Fixed: a built-in mod's RmlUi documents failed without the theme mod; they now draw with the base style.
- Improved: the savegame list checks each save's thumbnail once a second instead of every frame.
- Under the hood: the mod manager self test clicks through the RmlUi screen and reads its element positions from a query event.

## v0.2.2 (2026-11-21)

- Fixed: controller messages were lost after a game started, because the key block took over SacredBild's window procedure.
- Fixed: RmlUi text was blurry on screens larger than 1024x768; glyphs are now rasterized at the size they are shown.

## v0.2.1 (2026-11-21)

- New: `creature:copy_allegiance(source)` gives a creature the faction and aggression of another one (single player).
- New: `gear.world.spawn` takes `like = creature` to copy that creature's allegiance; the new creature is removed if the copy fails.
- New: `gear.auto.object_bytes(id, offset, size)` returns an object's raw bytes as hex, for self tests and reverse engineering.
- Improved: `creature:order_attack` works on any creature, such as a monster, in single player, not only on party heroes.
- Under the hood: kernel tests cover the allegiance copy and the `like` option of `gear.world.spawn`.

## v0.2.0 (2026-11-21)

- New: gear.ui.rml loads HTML/CSS documents (.rml) from a mod folder, with rml.load, rml.load_string and rml.load_font.
- New: RmlUi document API: doc:on for events, doc:query and query_all for element handles, doc:draw() each frame.
- New: data binding for RmlUi documents: opts.model, doc.model and data-event-* callbacks.
- New: gear.ui.drag_source, drop_target and world_drop: drag and drop between mods, with drop hints and world drops.
- New: gear.menu API (add_item, remove_item, items, host) lets mods add items to the game's Esc menu or draw it.
- New: gear.ui.menu_entries and menu_click read and click the game menu's entries; page_rml opens a mod page as RmlUi.
- New: the game's own fonts, thick frame style, game-button and game-slider classes for RmlUi documents.
- New: gear.party.shared_purse, give_gold and class_portrait: per-hero gold and gold transfers in single player.
- New: mods load in the player's order from gear_mods.json, and a theme mod's stylesheet applies to every RmlUi document.
- Improved: modal RmlUi documents take the mouse and controller alone, and Esc cancels a drag without opening the game menu.
- Fixed: the thick frame's fill and pieces no longer leave gaps at any UI scale, and RmlUi images load from file URLs.
- Under the hood: per-tick UI tables and RmlUi paths reuse their tables, and RmlUi listeners are delegated.

## v0.1.1 (2026-11-19)

- New: creature.created event for creatures the engine spawns itself (sector fills, spawn tables, scripts, respawns).
- Under the hood: kernel test checks creature.created delivery: once per creature, with its type and position.

## v0.1.0 (2026-11-19)

- New: Sacred Gear, a Lua mod kit (SacredGear.dll): mods are folders with a mod.lua that react to events and timers.
- New: World API (gear.world): spawn, move and read objects, heroes and creatures, plus items and pickup rules.
- New: Mod UI (gear.ui): drawn rectangles, game-font text, images, widgets, scroll areas and controller support.
- New: Layout editor: every mod's panels can be moved, and their place is kept between sessions.
- New: Mod manager (Mods screen) with declared settings, key binds, and switching mods on and off live.
- New: File overlay: mods replace game files and patch its text and word tables from mods/<id>/overlay.txt.
- New: Inventories (gear.inv) and the savegame API (gear.game save, can_save, save_info) with game.saved events.
- New: Combat and creature events (damage, creature.ability, combat.branch, bonus.constant) through site hooks.
- New: Party, buffs, classes, drops and loot filter APIs (gear.party, gear.buffs, gear.classes, gear.drops).
- New: Multiplayer: gear.mp players and kill events, realm choice for online play, parallel -gear-instance runs.
