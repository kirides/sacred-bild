# Controller

Sacred played with a gamepad, in the manner of Diablo 2 Resurrected: the left stick walks, the attack and combat
art buttons hit the nearest enemy in the stick's direction, potions, weapon slots and windows are buttons, and the
menus and windows get a cursor the sticks move and the D-pad jumps from button to button (with the game's own hover
effect).

Pads are read through [SDL3](https://www.libsdl.org): Xbox, PlayStation and Switch pads; under Wine / Proton through
Wine's own controller support. With `[Controller] Enabled=1` (the default) a controller plays the game; the first
input from it takes over from the keyboard and mouse, moving the mouse a few pixels or pressing a key hands it back.

## In game

- **Left stick**: walk (pushed less than halfway: walk instead of run, `Walk`). The hero walks straight in the
  stick's direction, to the pixel, as the game's own hold-to-walk does: SacredBild gives him the game's
  follow-the-cursor move order directly, without the click that would first path-find to the center of a ground
  cell. If something blocks his way, he walks on as soon as the stick points somewhere free. Walking never attacks,
  talks or picks something up on the way.
- **Attack** (A): attacks the nearest enemy in the left stick's direction (the right stick aims instead when
  pushed), as long as the button is held, and moves on to the next one when it dies. Without an enemy it talks to,
  opens or picks up what is nearest; with nothing there it attacks in place (Ctrl).
- **Combat art** (X): right click at the nearest enemy (the active combat art). The **art slot** buttons select
  slot 1-5 (keys 6-0) and do the same (`ArtClick`).
- **Target**: outside of attacks too there is a targeted enemy: the best one in the left stick's direction (the
  nearest while standing). A flick of the right stick (while no attack is held) switches to the next enemy that way;
  that choice holds until the enemy is gone or you walk the opposite way. **R3** locks it: attacks then go to it
  whatever the sticks say, until R3 again, it dies or it is far off screen (`KeepLock=1`: after a kill the lock moves
  to the next enemy). R3 is shared with the overview map: it locks while there is a target (and the map is shut), else
  it shows the map.
- **Ground aim**: hold the right stick and then press a combat art button (X or an art slot): a reticle appears at
  the target, the right stick moves it (within `AimRange`), and letting go of the button casts there; A cancels.
  Without the stick the art goes at the target as before. The reticle shows no radius: SacredBild does not know the
  arts' areas of effect. (Direct3D 9 and NVRHI backends draw it.)
- **Target highlight**: the target (during an attack: the enemy attacked) pulses brighter
  (`[Controller] TargetGlow=1`, also a check box in the Options). The game itself only shows its health bar.
- **Usable things**: D-pad right / left go clockwise / back through what can be used around the hero (items, chests,
  doors, people), the nearest first, each hovered with the game's highlight and name; **A** then uses that one even
  with enemies around. Walking or pushing the right stick forgets it. The two buttons are shared with the antidote and
  concentration potions: they cycle while the radial menu is on and something is near, else they drink (the potions
  are on the radial menu too).
- **Standing still**: what Attack would hit or use is hovered as with the mouse: the game highlights it (an enemy's
  name and health, a chest, door or item lit up) and shows its cursor at it for someone to talk to, trade with or
  something to use (the talk bubble, ...).
- Everything else presses the game's key: weapon slots 1-5, the potions, windows, quick save / load, zoom.

Default layout ("LT+" = with LT held; D-pad left / right also cycle usable things, see above, and holding LT opens
the radial menu, see below):

| Button | Action | With LT |
|---|---|---|
| A | Attack / interact | Combat art slot 5 |
| X | Combat art (right click) | Weapon slot 1 |
| Y, B, RB, RT | Combat art slots 1, 2, 3, 4 | Weapon slots 2, 3, 4, 5 |
| LB | Stand still (Ctrl) | |
| D-pad up / down / left / right | Healing potion / heal hirelings / antidote / concentration | Undead Death / Mentor / zoom out / zoom in |
| Start / Back | Game menu (Esc) / inventory | Options / world map |
| L3 / R3 | Show names (Alt) / lock target, overview map (Tab) | Collect all / cursor mode on and off |
| LB | Stand still (Ctrl) | Mod menu (Sacred Gear) |

Unbound by default (give them a button on the Options' Controller page): *Next party hero* / *Previous party hero*
(PageDown / PageUp: the Companions mod switches the hero you play), and a few window keys.

## Controller layout

An overlay with a drawing of the pad and, at every button, what it does with your current bindings: one page for the
plain buttons and one for each modifier (**LB** / **RB** turn the pages, holding the modifier shows its page too). It
uses the labels of your pad (Xbox, PlayStation or Switch), lights up what you hold, and **B** closes it.

Open it from the radial menu (hold **LT**, page *Menus*, **Controls**), from the Options' Controller page
(**Y**, or **Show controller layout**; it shows the bindings as edited there), or give *Controller layout* a button of its own
there. The game goes on while it is open from the radial menu. (Direct3D 9 and NVRHI backends.)

## Radial menu

`[Controller] Radial=1` (the default): hold **LT** and a wheel shows in the middle of the screen; the hero stops. The
right stick (or the left) picks a slice, letting go of LT does it, **B** closes the wheel without doing anything and
**LB** / **RB** turn its pages (it remembers the last): potions; weapon slots; combat art slots (selects the art);
menus (mod menu, world map, options, overview map, cursor mode, collect all, inventory, log book, controller layout).

The LT + button combinations of the table still work: press the button right after LT (the wheel shows after about a
fifth of a second), or while the wheel is open for every button but B, LB and RB (their combinations, the mod menu on
LT + LB among them, are on the wheel's pages then). `Radial=0` leaves LT as the combinations' modifier only; so does
binding an action to LT alone. The wheel is drawn by SacredBild's Direct3D 9 and NVRHI backends.

## Menus and windows

In menus and windows (and in game in cursor mode, e.g. for a conversation the game shows as a window SacredBild
doesn't recognize): the left stick moves the cursor, the D-pad jumps to the next button, menu entry, list or check
box that way, A and X are the left and right mouse button (A twice quickly: a double click, e.g. to load a
savegame), B is Esc, the right stick scrolls; Start and Back keep their window keys; LB / RB switch the inventory's
pages (backpack, combat arts, combos). While a message box or the game menu is open, the D-pad stays in it and the
cursor starts on its OK or first entry; in a message box B is its Cancel (or its only button). In an NPC dialog with
answers, A is Enter (the first answer) and B clicks the second one. R3 shows or hides the overview map (one press
each, where Tab on the keyboard shows it while held).

The log book (L) has no cursor: LB / RB switch the tabs across the top, the D-pad (up / down) the tabs down the
left edge; the left stick picks an entry of the list (up / down) and turns the list's pages (left / right), the
right stick turns the right page's (right or down: the next); B closes it. In cursor mode it works with the cursor
instead.

## Sacred Gear mods

Sacred Gear's mod UI (buttons, check boxes, radio buttons, dropdowns, sliders, panels) works with the pad the same
way: its widgets are D-pad stops next to the game's controls, A clicks, the cursor shows the hover.

- **Mod menu** (LT + LB): a list of what the mods offer, as buttons: the Mod manager, every hotkey a mod declares
  (e.g. the loot filter settings) and the mods' own tools (e.g. Edit layout, which the keyboard reaches by holding
  Alt). A runs one, B closes the menu.
- A mod screen (the mod manager, the mod menu, the layout editor) takes the pad alone while it is open: the D-pad
  stays among its widgets, the cursor starts on the first, B steps back (out of a mod's page, then closes it).
- A mod window (a panel with an X, e.g. the shared stash) switches the pad to the cursor as a game window does; B
  closes the topmost one.
- On a slider, D-pad left / right changes the value (a fiftieth of its range a step); up / down move on. An open
  dropdown keeps the D-pad in its list, B closes it.
- Text settings and key binds in the mod manager have a **Kbd** / **Pick** button: an on-screen keyboard to type
  with, or a list of keys (with Ctrl / Shift / Alt) to bind.
- The layout editor: the D-pad goes between the frames and the toolbar, A held with the left stick drags the frame
  under the cursor, B is Done.

## Button prompts

`[Controller] Prompts=1` (the default; Direct3D 9 backend): icons of the pad's buttons, in the labels of its maker
(Xbox, PlayStation or Switch, as SDL reports the pad), next to what they do:

- in menus and windows, A left of the control under the cursor (of a centered menu entry's text itself), B at a message box's Cancel, LB / RB above the
  inventory tabs they switch to;
- in the log book, LB / RB above the neighbouring tabs, the D-pad beside the side tabs;
- in an NPC dialog, A and B beside the first and second answer;
- in game, while Show names (L3) is held or the help screen (H) is open, each HUD slot's binding: above the weapon
  slots (1-5), the combat art slots (6-0) and the potion buttons (Space, Q, W, E, R; shown by the game's "show
  potions" option), two-button bindings as e.g. LT + X.

All prompts are drawn in one draw call from one small texture atlas. The images are the
[Input Prompts](https://github.com/meritite-union/input-prompts) by the Meritite Union (CC0);
`tools/re/gen_prompts.py` builds the atlas (`src/bild/controller/prompts.png`) from them.

## Options screen

Opening the Options with the controller shows SacredBild's own screen (Direct3D 9 backend): the game's settings
(with the game's own texts), and a Controller page with the settings below and every action's button: select one
and press a button, or hold one and press another for a two-button binding; X clears one. LB / RB switch pages,
Start accepts (the game saves and applies its settings as from its own window; the controller's go to
`SacredBild.ini`), B cancels. With the keyboard or mouse the game's own Options window opens.

## Settings

| Section | Key | Default | Meaning |
|---|---|---|---|
| Controller | Enabled | 1 | Play with a controller. |
| Controller | Deadzone | 24 | Percent of a stick's travel ignored around its center. |
| Controller | CursorSpeed | 900 | Cursor speed in menus and windows at full deflection, in 1024x768 pixels per second. |
| Controller | MoveRadius | 160 | How far ahead of the hero (screen pixels) the cursor the hero follows goes while walking. |
| Controller | AimRange | 450 | Aim assist: enemies within this many pixels of the hero. |
| Controller | AimCone | 90 | Aim assist: enemies within this angle (degrees) around the stick's direction come first. |
| Controller | ArtClick | 1 | Combat art slot buttons select the art (keys 6-0) and right-click the target; 0 = select only. |
| Controller | Walk | 1 | The left stick pushed less than halfway walks (Shift) instead of running. |
| Controller | TargetGlow | 1 | The targeted enemy pulses brighter. |
| Controller | AutoAim | 1 | Aim assist: enemies are targeted by themselves. 0: only an enemy chosen with the right stick is; attacks otherwise go ahead of the hero. |
| Controller | KeepLock | 0 | A target lock moves on to the nearest enemy after a kill. |
| Controller | TargetSwitchSensitivity | 50 | 1-100: higher, a lighter push of the right stick switches targets. |
| Controller | Radial | 1 | Holding LT opens the radial menu (see above). |
| Controller | Prompts | 1 | Button prompts (see above). |
| Controller.Bindings | *action* | see above | Button for each action: `A B X Y LB RB LT RT Back Start L3 R3 Up Down Left Right`, or `Modifier+Button` (e.g. `LT+A`); empty = none. |
