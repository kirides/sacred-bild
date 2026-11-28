# Skill effects (`gear.pfx`)

What a mod can do with the particle effects of combat arts and spells: give an effect another colour, other sprites or another speed, and
choose that per cast, for instance "from skill level 10 on, red instead of green". The calls are in [GearApi.md](GearApi.md), section
"Skill effects"; the effect types and the texture names are in [GearPfxTypes.md](GearPfxTypes.md) (generated). Which effect types each combat art and
spell makes in game is in [GearPfxArtEffects.json](GearPfxArtEffects.json) (from an automated cast run of `src/gear/examples/pfxtable`).

```lua
-- The green effects of Poison Mist (spell 12) turn red from level 10 on.
gear.pfx.define({id = 9001, hue = -120})                    -- or colorize = 0xFF2020, multiply, alpha, speed, textures
gear.pfx.rule({fx = {0x318}, ability = 12, min_level = 10, use = 9001})

-- The same with code: any effect a creature of this mod's class casts, by its own rules.
gear.on('pfx.select', function(ctx)
    if ctx.creature and ctx.creature:class() == 'myclass' and ctx.level and ctx.level >= 10 then return 9001 end
end)
```

![Spell 5 as the game makes it (top), with a rule that colorizes its effects red (middle), and with hue +120 at 0.4 speed (bottom); 0.6, 1.4 and 2.4 s after the cast](images/gear-pfx-recolor-speed.jpg)

![Spell 5 as the game makes it (top), with the fire sprites of its effects swapped for the smoke sprite (bottom)](images/gear-pfx-texture.jpg)

## What the game has

There is no effect table to add to. Every effect is an object of the class `cObjectFX` whose type is a number from 0x300 to 0x49D, and
`cObjectFX`'s setup (ENG `0x5A0C50`) turns the type into one of 182 hard-coded particle system classes (a byte table at `0x5A3570` picks a
switch case, which allocates and constructs the class). Each class holds its colours, textures, counts and timings in its own code; classes
that serve several types (the "ball", 0x419 to 0x41D) read the type in a switch for a colour. The arts and spells do not name an effect in their
records either: their handlers (`FUN_004FF0B0` for the arts, the spell handlers) create the effect objects with constant types. So a new
effect type or a new particle class cannot be made by data, and Gear does not try: it changes how one instance looks and runs.

The particle systems are kept by a manager (ENG `0x017EEBCC`, systems by a 16-bit handle that the effect object keeps at +0x6E); the manager updates
a system with the frame time (`0x7CC080`), and every class draws its sprites through one shared function (`0x761B00`) into a Direct3D 7 device.

## What a variant changes

| field | how | what it does |
|---|---|---|
| `speed` | the manager's update gets `dt * speed` | the particles, the fireball and the effect's whole duration run faster or slower (0.5 lasts twice as long). Everything that runs on the effect's own time follows; the cast animation of the hero does not. |
| `hue`, `colorize`, `multiply`, `alpha` | the colour of every vertex the system draws | `hue` turns the hue of every sprite colour by degrees (green +120 is blue, -120 is red); `colorize` makes saturated colours that colour at their own brightness (white cores stay white); `multiply` (0xAARRGGBB) multiplies; `alpha` fades. |
| `textures` | texture handles in the system's object | each name of the game's list can be replaced by another: `{PARTICLE_GLOW01.TGA = 'PARTICLE_SMOKE01.TGA'}`. The handle the engine's texture lookup gave the constructor is replaced inside the object (its size is known per type); a name the effect does not use changes nothing and the log says so. |

Colours are changed where the sprites are drawn, so what a texture has baked in stays (a green flame texture stays green under `multiply`; a grey
glow takes any colour). Two sprite functions are hooked: the batch drawing at 0x761B00 and the single-quad drawing at 0x7631E0 (ground discs and
magic circles, e.g. the cloud and circle of Poison Mist, type 0x318, class 0x17). The quads of the second one are mostly white and get their green from
the texture (FX_GROUNDPOISON.TGA), so `hue` and `colorize` leave that cloud green; recolour it with a `textures` swap or a `multiply` (which darkens it).
What a class draws by other code than the shared sprite function (not every class was checked; the hero's own spell overlays, models) is not touched.

## Emitters: effects of your own design

Variants change what the game's effects look like; an **emitter** is an effect a mod makes from scratch, with the numbers of a particle effect in its
own definition: a texture (one of the game's, or an image file of the mod), the count, life, size and motion of the particles, their colours and fading,
and an atlas of frames. It is started where the mod wants it, at a map position or on a creature.

```lua
gear.pfx.emitter({id = 1, file = 'fx/star_atlas.png', atlas = 4, duration = 2, rate = 14, life = 1.6, size = {16, 22},
    speed = {10, 25}, elevation = 90, spread = 10, size_end = 1.6, color_start = 0x80D0FF, color_end = 0xFFFFFF, spin = 90, rotation = {0, 360}})
gear.pfx.emit(1, hero, {height = 40})              -- on a creature
gear.pfx.emit(1, x, y, {height = 10, scale = 2})   -- at a map position
```

![The same three emitters (a fountain of the game's glow sprite, a ring and stars from the mod's own PNGs) on Direct3D 9, NVRHI on Direct3D 12 and NVRHI on Vulkan](images/gear-pfx-emitters.jpg)

How it works: the game cannot make a particle system without an effect object around it, so an emitter is carried by a real effect object of an ordinary type (0x308,
class 7: a pool of 300 sprites of the shared base class). Right after the engine's setup of that object, the system gets a vtable of Gear's own (a copy of the class's with
the update, draw, alive and start functions replaced). The update runs the emitter's simulation into the base class's particle array (position, size, a life number 255 to 0
that also picks the colour, a rotation, a frame); the draw sets the texture (a game texture by its handle, or a picture Gear made from the mod's file: `Ui.pictureCreate32`)
and calls the **game's own sprite drawing** (ENG `0x761B00`, the one every particle class uses) with a 256-entry colour table by life (colour from start to end, alpha fading in
and out), additive or alpha blended, rotated, with atlas frames. Nothing is drawn by Gear itself: the game's Direct3D 7 calls are the same as for its own effects, so every
backend (Direct3D 9, NVRHI on Direct3D 12 and Vulkan) shows them the same way.

The positions are in the game's 3D world: a creature's `+0x7C / +0x80` are its model's x and y, and a map position (x, y) is `X = 0.4668 (x - y) - 16.3`, `Y = 0.5208 (x + y) + 10.3`
(fit over nine creatures, error under half a unit); `height` is above the ground (the emitters do not follow slopes).

Limits: 300 particles alive at once per emitter; the particles fly free (no collision, lighting or shadows); an emitter does not follow its creature after it started; the effect is local
(peers see nothing); texture images are up to 4096 pixels (DDS also as compressed blocks); the carrier effect is of type 0x308 and its position is set at the start only.
`custom-classes` starts emitters from art files (`emitters` list, see the mod) and the Sacred Class Editor designs and previews them.

## When it is decided

At the first update of a new effect. The effect object has its owner by then (+0x30: the creature that cast it, or the effect that made it) and
the level of the cast (+0xE4): the rules and the `pfx.select` handlers are asked once per effect with `{fx, creature, ability, level, parent}`. The
`creature` is the caster, found through the owner chain (an impact made by a projectile made by a cast still names the caster); `ability` is the art
or spell it has in flight; `level` is the cast level (for the first effects of a cast, which come before it is set, the creature's own level of the
ability). An effect made by an effect that has a variant takes the same variant unless a rule picks another, so a recoloured fireball makes
recoloured impacts. Effects whose owner chain reaches no creature (the engine's own, such as ambient ones) have no `creature` and no `ability`.

The check is done only for the effect types a rule names (a rule without `fx` and a `pfx.select` handler ask for every effect, which is one Lua call per new effect).

## Limits

* The effects are local. In a network game the other players see the engine's own look.
* The textures of variants are the game's own (181 names, [GearPfxTypes.md](GearPfxTypes.md)): Gear cannot add a texture to the texture manager; an emitter can draw an image file of the mod instead.
  The five types 0x380 to 0x384 are built by code of their own, their objects' size is unknown and `textures` does not apply to them.
* A variant cannot give an engine effect a new shape, count or lifetime other than through `speed`: those numbers are in the classes' code. Use an emitter for an effect of your own.
* A variant does not spawn effects (an engine effect object needs the cast event the arts and spells hand it); emitters are made by Gear's own carrier (see Emitters above).
* The type, class and size tables are generated from the English GOG `Sacred.exe` (`tools/gearapi/gen_pfx_table.py`); the functions are found by signature as
  the rest of Gear's, and the signatures matched the German build too, but the effects were tested only in the English one.

## Tests

`src/gear/examples/pfxtest` (`Sacred.exe -gear-auto -gear-load=N -gear-mods=pfxtest`, a savegame with a Wood Elf, any level): the hero learns the spells 5 and
6 at level 5, casts them as the game does (the handler logs the effect types and owners), then with a colour rule, with a level rule that must and must not
match, with a `select` function and with a texture swap, taking screenshots 0.6, 1.4 and 2.4 s after each cast; 8 checks.

What the test found in game (Wood Elf, spells at level 5): spell 5 makes 0x317 and 0x30A (the glow in the hand; the fireball's effects), spell 6 0x317 and
0x30E, spell 12 0x318, spell 30 0x342, spell 2 (Steinhaut) 0x301, art 1005 0x35D. The orange ring on the ground is not a particle effect.

`src/gear/examples/pfxemit` (`-gear-mods=pfxemit`, any savegame): defines three emitters (the game's glow sprite, a PNG star atlas, an alpha-blended PNG ring), starts them at and next to the
hero, takes screenshots and checks that all three ran; run on Direct3D 9, NVRHI Direct3D 12 and NVRHI Vulkan (`[DDraw] Backend=nvrhi`, `[Render] Api=d3d12|vulkan`) with the same picture.
The custom-classes mod's `custom-classes-emit_selftest` does it through an art file.
