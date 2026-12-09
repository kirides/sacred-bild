#pragma once

// Shaddar's Tower (GitHub sacred-gear-mods#19): when the hero is inside, the game hides the roof pieces above the room
// and shows five statics of the items "DUMMY" in their places, whose picture is a white square: the indoor versions of
// the roof were never made. At the game's own view they are above the screen; zoomed out they show, over a tower that
// ends in a straight edge. SacredBild draws the roof piece that belongs to each one there instead, cut where the room's
// pictures begin. Works with every renderer: it answers the game's lookups of those five frames.
namespace TowerRoof
{
    void install();
}
