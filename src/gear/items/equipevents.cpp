#include "equipevents.h"
#include "log.h"
#include "engine/gear_addr.h"
#include "patch.h"
#include "world/world.h"

#include <windows.h>
#include <atomic>
#include <mutex>

namespace
{
    using namespace Gear;

    decltype(Addr::cCreature_equip)::Ptr g_equipOrig = nullptr;
    decltype(Addr::cCreature_unequip)::Ptr g_unequipOrig = nullptr;
    std::atomic<bool> g_active{false};
    std::mutex g_lock;
    std::vector<EquipEvents::Change> g_changes;
    constexpr size_t kMax = 1024;
    constexpr uint32_t kEquipmentWords = 0x1A4;   // creature +0x1A4: one object id per equipment slot 0..18
    constexpr uint32_t kSlots = 19;

    bool readWord(const void* base, uint32_t offset, uint32_t& out)
    {
        __try
        {
            out = *reinterpret_cast<const uint32_t*>(static_cast<const uint8_t*>(base) + offset);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    bool slotItem(void* creature, uint32_t slot, uint32_t& item)
    {
        return slot < kSlots && readWord(creature, kEquipmentWords + slot * 4, item);
    }

    void record(void* creature, uint32_t slot, uint32_t item, bool equip)
    {
        uint32_t id = 0;
        if (!item || !readWord(creature, 0xC, id) || !id)
        {
            return;
        }
        World::Object o;
        const uint32_t type = World::object(item, o) ? o.type : 0;
        std::lock_guard<std::mutex> lock(g_lock);
        if (g_changes.size() < kMax)
        {
            g_changes.push_back({id, slot, item, type, equip});
        }
    }

    uint32_t __fastcall hookEquip(void* creature, void* edx, uint32_t slot, uint32_t item, uint32_t flag)
    {
        const uint32_t result = g_equipOrig(creature, edx, slot, item, flag);
        if (g_active.load(std::memory_order_relaxed) && creature)
        {
            uint32_t now = 0;
            if (slotItem(creature, slot, now) && now == item)
            {
                record(creature, slot, item, true);
            }
        }
        return result;
    }

    int32_t __fastcall hookUnequip(void* creature, void* edx, uint32_t slot, uint32_t flag)
    {
        uint32_t before = 0;
        const bool watch = g_active.load(std::memory_order_relaxed) && creature && slotItem(creature, slot & 0xFFFF, before) && before;
        const int32_t result = g_unequipOrig(creature, edx, slot, flag);
        if (watch)
        {
            uint32_t now = 0;
            if (slotItem(creature, slot & 0xFFFF, now) && now != before)
            {
                record(creature, slot & 0xFFFF, before, false);
            }
        }
        return result;
    }
}

bool EquipEvents::install()
{
    if (!Addr::cCreature_equip || !Addr::cCreature_unequip)
    {
        return false;
    }
    const bool a = Patch::hook(g_equipOrig, Addr::cCreature_equip, hookEquip, "cCreature_equip");
    const bool b = Patch::hook(g_unequipOrig, Addr::cCreature_unequip, hookUnequip, "cCreature_unequip");
    return a && b;
}

void EquipEvents::setActive(bool on)
{
    g_active.store(on);
    if (!on)
    {
        std::lock_guard<std::mutex> lock(g_lock);
        g_changes.clear();
    }
}

std::vector<EquipEvents::Change> EquipEvents::take()
{
    std::vector<Change> out;
    std::lock_guard<std::mutex> lock(g_lock);
    out.swap(g_changes);
    return out;
}
