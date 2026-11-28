#pragma once
#include <cstdint>
#include <vector>

// The events `item.equip` and `item.unequip`: a creature put an item into one of its equipment slots (0..18) or took one out. The
// engine's equip (ENG 0x555E00, thiscall (creature, slot, item, flag), ret 0xC) and unequip (ENG 0x556A30, thiscall (creature, slot,
// flag), ret 8) are the two calls every change of the worn items goes through (the equipment window, a double click, the weapon slot
// keys, a creature's own gear); equipping over a worn item unequips that one first. The hooks record {creature, slot, item, type} only
// while a mod listens and only when the slot really changed; the Lua side drains the list on the next tick.
namespace EquipEvents
{
    struct Change
    {
        uint32_t creature;
        uint32_t slot;
        uint32_t item;      // the item's object id
        uint32_t type;      // its object type
        bool equip;         // true: put on, false: taken off
    };

    bool install();
    void setActive(bool on);
    // The changes since the last call (at most 1024 are kept).
    std::vector<Change> take();
}
