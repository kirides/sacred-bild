#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

// Effects on an item's own model (gear.pfx.item_effect in docs/GearPfx.md), like the game's fire weapons: a `gear.pfx.emitter` that sits at a named bone of the item's
// model (`weapon_fx01` ... `weapon_fx03`, `weapon_gl01`, `weapon_gm01` of a weapon's GRN) and moves with it, only for items of the types a mod names.
//
// How the game does it: the item object's draw (ENG 005BEE60: a virtual slot of the item classes, vtables 0x891B20, 0x891B74, 0x891CB4, 0x891D54) draws the model
// (0x44B230) and then its effects (0x5BEE90), reading each effect's anchor from the model's skeleton: 0x44CA30 (thiscall (item, name, float out[3], flag), ret 0xC) asks Granny for the
// bone's state: its position, already in the 3D world the particles live in (the glow lines the engine draws are given the camera matrix only); the direction it is held in is the orientation of the carrier's weapon bone (the engine attaches the item's model to it, see item_fx.cpp). Gear hooks the
// same draw: after the engine's own, for an item whose type has an effect it asks for the bone the same way and moves a pinned emitter (PfxEmit::pin*) to the point. A pinned emitter lives while it is placed (a quarter of a second without a draw ends it), so an item that is taken off, out of view or gone has no effect
// and nothing is kept: no per-item state in the save, no events, and in a network game every computer draws the item (also another player's weapon on their hero),
// so the effect is seen everywhere the mod runs, without packets. The emitters are made on the engine's tick (`pump`), never inside the draw.
namespace ItemFx
{
    struct Effect
    {
        uint32_t emitter = 0;           // a gear.pfx.emitter id
        std::string bone = "__Root";    // every model has the root; weapon models made with effects have weapon_fx01 ... weapon_fx03, weapon_gl01, weapon_gm01
        float offset[3] = {0, 0, 0};    // added to the bone's position, in the frame of the weapon bone the item is held by (it turns with the item)
        float scale = 1;
    };

    // Hooks the item draw (inside the Patch transaction of Hooks::install); false if its addresses are missing.
    bool install();

    // Replaces every item effect: the effects by item type.
    void set(std::map<uint32_t, std::vector<Effect>> byType);

    // Engine thread, once a frame: makes the emitters the draws asked for.
    void pump();

    struct Stats
    {
        uint64_t draws = 0;             // draws of items with an effect
        uint64_t placed = 0;            // emitter placements
        uint64_t created = 0;
        uint64_t noBone = 0;            // draws where the model had no such bone
    };
    Stats stats();
    // Logs the first placements (the bone's local position, the matrix, the world position).
    void setDebug(bool on);
}
