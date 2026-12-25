// The Lua host's natives for the world: hook switches, creatures and NPCs, abilities and effects, objects, spawning, teleports.
// Split out of lua_host.cpp; the shared helpers are in lua_native.h.
#include "lua_host.h"
#include "automation.h"
#include "chat.h"
#include "world/classes.h"
#include "items/itemuse.h"
#include "items/equipevents.h"
#include "items/drops.h"
#include "gamecfg.h"
#include "gear.h"
#include "instance.h"
#include "items/inventory.h"
#include "items/itemtip.h"
#include "items/itemicon.h"
#include "ui/keyblock.h"
#include "world/killstat.h"
#include "ui/input.h"
#include "log.h"
#include "netmsg.h"
#include "items/pickup.h"
#include "items/potionpick.h"
#include "items/shop.h"
#include "realm.h"
#include "ui/replace.h"
#include "ui/rml.h"
#include "overlay.h"
#include "world/buffs.h"
#include "world/pfx.h"
#include "world/item_fx.h"
#include "world/pfx_emit.h"
#include "world/zones.h"
#include "world/party.h"
#include "ui/padnav.h"
#include "pipe.h"
#include "save.h"
#include "savegames.h"
#include "sitehook.h"
#include "items/master.h"
#include "tables.h"
#include "engine/gear_addr.h"
#include "ui/ui.h"
#include "world/world.h"
#include <windows.h>
#include <filesystem>
#include <fstream>
#include <lua.hpp>
#include <atomic>
#include <cctype>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>
#include <string>
#include <vector>
#include "lua_native.h"

namespace LuaNative
{
    // native.master_active(event, bool): whether some mod handles `master.price`, `master.layout` or `master.exchange`
    int nativeMasterActive(lua_State* L)
    {
        Master::setActive(luaL_checkstring(L, 1), lua_toboolean(L, 2) != 0);
        return 0;
    }

    // native.branch_active(bool): whether some mod handles `combat.branch`
    int nativeBranchActive(lua_State* L)
    {
        SiteHook::setBranchActive(lua_toboolean(L, 1) != 0);
        return 0;
    }

    // native.skillkey_active(bool): whether some mod handles `skillslot.key`
    int nativeSkillKeyActive(lua_State* L)
    {
        SiteHook::setSkillKeyActive(lua_toboolean(L, 1) != 0);
        return 0;
    }

    // native.skillslot_active(bool): whether some mod handles `skillslot.select`
    int nativeSkillSlotActive(lua_State* L)
    {
        SiteHook::setSkillSlotActive(lua_toboolean(L, 1) != 0);
        return 0;
    }

    // native.cursor_click() -> sent
    int nativeCursorClick(lua_State* L)
    {
        lua_pushboolean(L, LuaHost::cursorClick(lua_toboolean(L, 1) != 0));
        return 1;
    }

    // native.left_held([bool]) -> what it was, or nil
    int nativeLeftHeld(lua_State* L)
    {
        const int was = LuaHost::leftHeld(lua_isnoneornil(L, 1) ? -1 : lua_toboolean(L, 1) != 0);
        if (was < 0)
        {
            lua_pushnil(L);
        }
        else
        {
            lua_pushboolean(L, was);
        }
        return 1;
    }

    // native.bonus_active(bool): whether some mod handles `bonus.constant`
    int nativeBonusActive(lua_State* L)
    {
        SiteHook::setBonusActive(lua_toboolean(L, 1) != 0);
        return 0;
    }

    // native.effect_active(bool): whether some mod handles `effect.add`
    int nativeEffectActive(lua_State* L)
    {
        SiteHook::setEffectActive(lua_toboolean(L, 1) != 0);
        return 0;
    }

    // native.damage_active(bool): whether some mod handles `damage`
    int nativeDamageActive(lua_State* L)
    {
        SiteHook::setDamageActive(lua_toboolean(L, 1) != 0);
        return 0;
    }

    // native.creature_ability_active(bool): whether some mod handles `creature.ability`
    int nativeCreatureAbilityActive(lua_State* L)
    {
        SiteHook::setAbilityActive(lua_toboolean(L, 1) != 0);
        return 0;
    }

    uint32_t checkId(lua_State* L, int arg);
    int pushFailure(lua_State* L, const char* error);

    // native.route_active(bool) / native.motion_active(bool): whether some mod handles `ability.route` / `motion.select`
    int nativeRouteActive(lua_State* L)
    {
        Classes::setRouteActive(lua_toboolean(L, 1) != 0);
        return 0;
    }
    int nativeMotionActive(lua_State* L)
    {
        Classes::setMotionActive(lua_toboolean(L, 1) != 0);
        return 0;
    }
    // native.motion_speed_active(bool) / native.effect_start_active(bool): the same for `motion.speed` and `effect.start`
    int nativeMotionSpeedActive(lua_State* L)
    {
        Classes::setMotionSpeedActive(lua_toboolean(L, 1) != 0);
        return 0;
    }
    int nativeEffectStartActive(lua_State* L)
    {
        Classes::setEffectStartActive(lua_toboolean(L, 1) != 0);
        return 0;
    }

    // native.creature_learn(id, ability, level) / native.creature_forget(id, ability) -> true | nil, message
    int nativeCreatureLearn(lua_State* L)
    {
        const char* error = nullptr;
        if (!Classes::learn(checkId(L, 1), static_cast<uint32_t>(luaL_checknumber(L, 2)), static_cast<uint32_t>(luaL_optnumber(L, 3, 1)), error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }
    int nativeCreatureForget(lua_State* L)
    {
        const char* error = nullptr;
        if (!Classes::forget(checkId(L, 1), static_cast<uint32_t>(luaL_checknumber(L, 2)), error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }

    // native.equip_active(bool): whether some mod handles `item.equip` or `item.unequip` (the engine's equip and unequip are recorded only then)
    int nativeEquipActive(lua_State* L)
    {
        EquipEvents::setActive(lua_toboolean(L, 1) != 0);
        return 0;
    }

    // native.take_equip() -> {{creature, slot, item, type, equip}, ...}: the changes of worn items since the last call
    int nativeTakeEquip(lua_State* L)
    {
        const std::vector<EquipEvents::Change> list = EquipEvents::take();
        lua_createtable(L, static_cast<int>(list.size()), 0);
        int n = 0;
        for (const EquipEvents::Change& c : list)
        {
            lua_createtable(L, 0, 5);
            lua_pushnumber(L, c.creature);
            lua_setfield(L, -2, "creature");
            lua_pushnumber(L, c.slot);
            lua_setfield(L, -2, "slot");
            lua_pushnumber(L, c.item);
            lua_setfield(L, -2, "item");
            lua_pushnumber(L, c.type);
            lua_setfield(L, -2, "type");
            lua_pushboolean(L, c.equip ? 1 : 0);
            lua_setfield(L, -2, "equip");
            lua_rawseti(L, -2, ++n);
        }
        return 1;
    }

    // native.item_use_active(bool): whether some mod handles `item.use`
    int nativeItemUseActive(lua_State* L)
    {
        ItemUse::setActive(lua_toboolean(L, 1) != 0);
        return 0;
    }

    // native.portal_list_active(bool): whether some mod handles `portal.list`
    int nativePortalListActive(lua_State* L)
    {
        ItemUse::setPortalActive(lua_toboolean(L, 1) != 0);
        return 0;
    }

    // native.portals([mask]) -> mask | nil, message
    int nativePortals(lua_State* L)
    {
        uint32_t mask = 0, set = 0;
        const bool write = lua_isnumber(L, 1) != 0;
        if (write)
        {
            set = static_cast<uint32_t>(static_cast<int64_t>(lua_tonumber(L, 1)));
        }
        const char* error = "failed";
        if (!ItemUse::portals(mask, write ? &set : nullptr, error))
        {
            return pushFailure(L, error);
        }
        lua_pushnumber(L, mask);
        return 1;
    }

    // native.open_teleporter(sub) -> true | nil, message
    int nativeOpenTeleporter(lua_State* L)
    {
        const char* error = "failed";
        if (!ItemUse::openTeleporter(static_cast<int>(luaL_optinteger(L, 1, 0)), error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }

    // native.show_text(text_id, color) -> true | nil, message
    int nativeShowText(lua_State* L)
    {
        const char* error = "failed";
        const lua_Number id = luaL_checknumber(L, 1);
        const lua_Number color = luaL_optnumber(L, 2, 0);
        if (!(id >= 1 && id < 2147483648.0) || !(color >= 0 && color < 4294967296.0) ||
            !ItemUse::showText(static_cast<uint32_t>(id), static_cast<uint32_t>(color), error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }

    // native.creature_effect(id, effect, value) -> true | nil, message
    int nativeCreatureEffect(lua_State* L)
    {
        const uint32_t id = checkId(L, 1);
        const lua_Number effect = luaL_checknumber(L, 2);
        const lua_Number value = luaL_checknumber(L, 3);
        const char* error = "failed";
        void* creature = reinterpret_cast<void*>(World::objectAddress(id));
        World::Object o;
        if (!id || !creature || !World::object(id, o) || !o.creature)
        {
            return pushFailure(L, "no such creature");
        }
        if (!(effect >= 0 && effect < 256) || !(value >= -2147483648.0 && value < 2147483648.0) ||
            !ItemUse::applyEffect(creature, static_cast<uint32_t>(effect), static_cast<uint32_t>(static_cast<int32_t>(value)), error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }

    // One entry of a stats block's effect list (stats +0x11A..+0x11E, 0x20 bytes each; see cStats_addEffect).
    struct EffectEntry
    {
        uint32_t type;
        float value, scale;
        uint32_t source;
    };

    // The entries of the creature's effect list; false when its memory is not readable.
    bool readEffects(uintptr_t creature, std::vector<EffectEntry>& out)
    {
        __try
        {
            const uintptr_t stats = creature + 0x3A8;
            const uintptr_t begin = *reinterpret_cast<const uintptr_t*>(stats + 0x11A);
            const uintptr_t end = *reinterpret_cast<const uintptr_t*>(stats + 0x11E);
            if (!begin || end < begin || (end - begin) / 0x20 > 512)
            {
                return end == begin;
            }
            for (uintptr_t at = begin; at < end; at += 0x20)
            {
                EffectEntry e{};
                e.type = *reinterpret_cast<const uint32_t*>(at);
                e.value = *reinterpret_cast<const float*>(at + 0x14);
                e.scale = *reinterpret_cast<const float*>(at + 0x18);
                e.source = *reinterpret_cast<const uint32_t*>(at + 0x1C);
                out.push_back(e);
            }
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    int callAddEffect(uintptr_t creature, uint32_t type, float value, float scale, uint32_t source)
    {
        __try
        {
            Classes::addEffectUnasked(reinterpret_cast<void*>(creature + 0x3A8), type, value, scale, source);
            return 1;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return -1;
        }
    }

    // Takes every entry of `type` out of the creature's effect list; how many, or -1 when the game faulted.
    int removeEffects(uintptr_t creature, uint32_t type)
    {
        __try
        {
            void* stats = reinterpret_cast<void*>(creature + 0x3A8);
            int removed = 0;
            for (; removed < 512; ++removed)
            {
                const uintptr_t begin = *reinterpret_cast<const uintptr_t*>(creature + 0x3A8 + 0x11A);
                const uintptr_t end = *reinterpret_cast<const uintptr_t*>(creature + 0x3A8 + 0x11E);
                int32_t index = -1;
                for (uintptr_t at = begin; begin && at < end && index < 0; at += 0x20)
                {
                    if (*reinterpret_cast<const uint32_t*>(at) == type)
                    {
                        index = static_cast<int32_t>((at - begin) / 0x20);
                    }
                }
                if (index < 0)
                {
                    break;
                }
                Gear::Addr::cStats_removeEffect(stats, index);
            }
            if (removed)
            {
                Gear::Addr::cStats_recalc(stats, 0, 1);
            }
            return removed;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return -1;
        }
    }

    // native.creature_remove_effect(id, effect) -> count | nil, message
    int nativeCreatureRemoveEffect(lua_State* L)
    {
        const uint32_t id = checkId(L, 1);
        const lua_Number effect = luaL_checknumber(L, 2);
        World::Object o;
        const uintptr_t creature = World::objectAddress(id);
        if (!id || !creature || !World::object(id, o) || !o.creature)
        {
            return pushFailure(L, "no such creature");
        }
        if (!Gear::Addr::cStats_removeEffect || !Gear::Addr::cStats_recalc)
        {
            return pushFailure(L, "this game build has no effect list function");
        }
        if (!(effect >= 0 && effect < 256))
        {
            return pushFailure(L, "effect out of range");
        }
        const int removed = removeEffects(creature, static_cast<uint32_t>(effect));
        if (removed < 0)
        {
            return pushFailure(L, "the game faulted");
        }
        lua_pushinteger(L, removed);
        return 1;
    }

    // native.creature_effects(id) -> { {effect, value, scale, source}, ... } | nil, message
    int nativeCreatureEffects(lua_State* L)
    {
        const uint32_t id = checkId(L, 1);
        World::Object o;
        const uintptr_t creature = World::objectAddress(id);
        if (!id || !creature || !World::object(id, o) || !o.creature)
        {
            return pushFailure(L, "no such creature");
        }
        std::vector<EffectEntry> list;
        if (!readEffects(creature, list))
        {
            return pushFailure(L, "the effect list is not readable");
        }
        lua_createtable(L, static_cast<int>(list.size()), 0);
        int n = 0;
        for (const EffectEntry& e : list)
        {
            lua_createtable(L, 0, 4);
            lua_pushinteger(L, e.type);
            lua_setfield(L, -2, "effect");
            lua_pushnumber(L, e.value);
            lua_setfield(L, -2, "value");
            lua_pushnumber(L, e.scale);
            lua_setfield(L, -2, "scale");
            lua_pushinteger(L, e.source);
            lua_setfield(L, -2, "source");
            lua_rawseti(L, -2, ++n);
        }
        return 1;
    }

    // native.creature_add_effect(id, effect, value, scale, source) -> true | nil, message
    int nativeCreatureAddEffect(lua_State* L)
    {
        const uint32_t id = checkId(L, 1);
        const lua_Number effect = luaL_checknumber(L, 2);
        const lua_Number value = luaL_checknumber(L, 3);
        const lua_Number scale = luaL_checknumber(L, 4);
        const lua_Number source = luaL_checknumber(L, 5);
        World::Object o;
        const uintptr_t creature = World::objectAddress(id);
        if (!id || !creature || !World::object(id, o) || !o.creature)
        {
            return pushFailure(L, "no such creature");
        }
        if (!Gear::Addr::cStats_addEffect)
        {
            return pushFailure(L, "this game build has no effect list function");
        }
        if (!(effect >= 0 && effect < 256) || !(source >= 0 && source < 65536))
        {
            return pushFailure(L, "effect or source out of range");
        }
        if (callAddEffect(creature, static_cast<uint32_t>(effect), static_cast<float>(value), static_cast<float>(scale),
                          static_cast<uint32_t>(source)) != 1)
        {
            return pushFailure(L, "the game faulted");
        }
        lua_pushboolean(L, 1);
        return 1;
    }

    // native.creature_raise(id, ability, levels) -> true | nil, message
    int nativeCreatureRaise(lua_State* L)
    {
        const char* error = nullptr;
        if (!Classes::raise(checkId(L, 1), static_cast<uint32_t>(luaL_checknumber(L, 2)), static_cast<uint32_t>(luaL_optnumber(L, 3, 1)), error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }

    // native.kill_recorded_active(bool): whether some mod handles `kill.recorded`
    int nativeKillRecordedActive(lua_State* L)
    {
        KillStat::setActive(lua_toboolean(L, 1) != 0);
        return 0;
    }

    // native.potion_pick_active(bool): whether some mod handles `potion.pick`
    int nativePotionPickActive(lua_State* L)
    {
        PotionPick::setActive(lua_toboolean(L, 1) != 0);
        return 0;
    }

    // native.usable_active(bool): whether some mod handles `rune.usable`
    int nativeUsableActive(lua_State* L)
    {
        Classes::setUsableActive(lua_toboolean(L, 1) != 0);
        return 0;
    }

    // native.pfx_define{id, textures = {{from, to}, ...}, hue, colorize, multiply, alpha, speed} -> true | nil, message
    // native.pfx_undefine(id) -> bool; native.pfx_watch({fx, ...}, all)
    // native.pfx_stats() -> {live, applied}
    int nativePfxDefine(lua_State* L)
    {
        luaL_checktype(L, 1, LUA_TTABLE);
        Pfx::Variant v;
        lua_getfield(L, 1, "id");
        v.id = static_cast<uint32_t>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        lua_getfield(L, 1, "textures");
        if (lua_istable(L, -1))
        {
            const int n = static_cast<int>(lua_objlen(L, -1));
            for (int i = 1; i <= n; ++i)
            {
                lua_rawgeti(L, -1, i);
                lua_rawgeti(L, -1, 1);
                lua_rawgeti(L, -2, 2);
                const char* from = lua_tostring(L, -2);
                const char* to = lua_tostring(L, -1);
                if (from && to)
                {
                    v.textures.emplace_back(from, to);
                }
                lua_pop(L, 3);
            }
        }
        lua_pop(L, 1);
        lua_getfield(L, 1, "hue");
        if (lua_isnumber(L, -1))
        {
            v.hasHue = true;
            v.hue = static_cast<float>(lua_tonumber(L, -1));
        }
        lua_pop(L, 1);
        lua_getfield(L, 1, "colorize");
        if (lua_isnumber(L, -1))
        {
            v.hasColorize = true;
            v.colorize = static_cast<uint32_t>(lua_tonumber(L, -1)) & 0xFFFFFF;
        }
        lua_pop(L, 1);
        lua_getfield(L, 1, "multiply");
        if (lua_isnumber(L, -1))
        {
            v.hasMultiply = true;
            v.multiply = static_cast<uint32_t>(lua_tonumber(L, -1));
        }
        lua_pop(L, 1);
        lua_getfield(L, 1, "alpha");
        if (lua_isnumber(L, -1))
        {
            v.alpha = static_cast<float>(lua_tonumber(L, -1));
        }
        lua_pop(L, 1);
        lua_getfield(L, 1, "speed");
        if (lua_isnumber(L, -1))
        {
            v.speed = static_cast<float>(lua_tonumber(L, -1));
        }
        lua_pop(L, 1);
        const char* error = nullptr;
        if (!Pfx::define(v, error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }

    int nativePfxUndefine(lua_State* L)
    {
        lua_pushboolean(L, Pfx::undefine(static_cast<uint32_t>(luaL_checknumber(L, 1))));
        return 1;
    }

    int nativePfxWatch(lua_State* L)
    {
        std::vector<uint32_t> types;
        if (lua_istable(L, 1))
        {
            const int n = static_cast<int>(lua_objlen(L, 1));
            for (int i = 1; i <= n; ++i)
            {
                lua_rawgeti(L, 1, i);
                types.push_back(static_cast<uint32_t>(lua_tonumber(L, -1)));
                lua_pop(L, 1);
            }
        }
        Pfx::watch(types, lua_toboolean(L, 2) != 0);
        return 0;
    }

    int nativePfxStats(lua_State* L)
    {
        lua_createtable(L, 0, 2);
        lua_pushnumber(L, static_cast<lua_Number>(Pfx::liveCount()));
        lua_setfield(L, -2, "live");
        lua_pushnumber(L, static_cast<lua_Number>(Pfx::appliedCount()));
        lua_setfield(L, -2, "applied");
        return 1;
    }


    // native.pfx_emitter_define(def) -> true | nil, message; native.pfx_emitter_undefine(id) -> bool
    // native.pfx_emit(id, x, y, layer, height, scale, creature_id) -> effect object id | nil, message
    float numField(lua_State* L, int idx, const char* name, float fallback)
    {
        lua_getfield(L, idx, name);
        const float v = lua_isnumber(L, -1) ? static_cast<float>(lua_tonumber(L, -1)) : fallback;
        lua_pop(L, 1);
        return v;
    }
    PfxEmit::Range rangeField(lua_State* L, int idx, const char* name, PfxEmit::Range fallback)
    {
        lua_getfield(L, idx, name);
        PfxEmit::Range r = fallback;
        if (lua_isnumber(L, -1))
        {
            r.lo = r.hi = static_cast<float>(lua_tonumber(L, -1));
        }
        else if (lua_istable(L, -1))
        {
            lua_rawgeti(L, -1, 1);
            lua_rawgeti(L, -2, 2);
            if (lua_isnumber(L, -2))
            {
                r.lo = static_cast<float>(lua_tonumber(L, -2));
                r.hi = lua_isnumber(L, -1) ? static_cast<float>(lua_tonumber(L, -1)) : r.lo;
            }
            lua_pop(L, 2);
        }
        lua_pop(L, 1);
        return r;
    }
    int nativePfxEmitterDefine(lua_State* L)
    {
        luaL_checktype(L, 1, LUA_TTABLE);
        PfxEmit::Def d;
        d.id = static_cast<uint32_t>(numField(L, 1, "id", 0));
        lua_getfield(L, 1, "texture");
        if (lua_isstring(L, -1))
        {
            d.texture = lua_tostring(L, -1);
        }
        lua_pop(L, 1);
        lua_getfield(L, 1, "file_bytes");
        if (lua_isstring(L, -1))
        {
            size_t n = 0;
            const char* b = lua_tolstring(L, -1, &n);
            d.file.assign(b, n);
        }
        lua_pop(L, 1);
        lua_getfield(L, 1, "name");
        if (lua_isstring(L, -1))
        {
            d.name = lua_tostring(L, -1);
        }
        lua_pop(L, 1);
        d.atlas = static_cast<int>(numField(L, 1, "atlas", 1));
        lua_getfield(L, 1, "animate");
        if (!lua_isnil(L, -1))
        {
            d.animate = lua_toboolean(L, -1) != 0;
        }
        lua_pop(L, 1);
        lua_getfield(L, 1, "additive");
        if (!lua_isnil(L, -1))
        {
            d.additive = lua_toboolean(L, -1) != 0;
        }
        lua_pop(L, 1);
        d.duration = numField(L, 1, "duration", d.duration);
        d.rate = numField(L, 1, "rate", d.rate);
        d.burst = static_cast<int>(numField(L, 1, "burst", 0));
        d.life = rangeField(L, 1, "life", d.life);
        d.size = rangeField(L, 1, "size", d.size);
        d.sizeEnd = numField(L, 1, "size_end", d.sizeEnd);
        d.speed = rangeField(L, 1, "speed", d.speed);
        d.elevation = numField(L, 1, "elevation", d.elevation);
        d.spread = numField(L, 1, "spread", d.spread);
        d.gravity = numField(L, 1, "gravity", d.gravity);
        d.drag = numField(L, 1, "drag", d.drag);
        d.radius = numField(L, 1, "radius", d.radius);
        d.height = numField(L, 1, "height", d.height);
        d.colorStart = static_cast<uint32_t>(numField(L, 1, "color_start", static_cast<float>(d.colorStart))) & 0xFFFFFF;
        d.colorEnd = static_cast<uint32_t>(numField(L, 1, "color_end", static_cast<float>(d.colorEnd))) & 0xFFFFFF;
        d.alpha = numField(L, 1, "alpha", d.alpha);
        d.fadeIn = numField(L, 1, "fade_in", d.fadeIn);
        d.fadeOut = numField(L, 1, "fade_out", d.fadeOut);
        d.rotation = rangeField(L, 1, "rotation", d.rotation);
        d.spin = numField(L, 1, "spin", d.spin);
        d.max = static_cast<int>(numField(L, 1, "max", static_cast<float>(d.max)));
        const char* error = nullptr;
        if (!PfxEmit::define(std::move(d), error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }
    int nativePfxEmitterUndefine(lua_State* L)
    {
        lua_pushboolean(L, PfxEmit::undefine(static_cast<uint32_t>(luaL_checknumber(L, 1))));
        return 1;
    }
    int nativePfxEmit(lua_State* L)
    {
        World::Position at;
        at.x = static_cast<int32_t>(luaL_checknumber(L, 2));
        at.y = static_cast<int32_t>(luaL_checknumber(L, 3));
        at.layer = static_cast<uint8_t>(luaL_optnumber(L, 4, 0));
        const char* error = nullptr;
        const uint32_t id = PfxEmit::emit(static_cast<uint32_t>(luaL_checknumber(L, 1)), at, static_cast<float>(luaL_optnumber(L, 5, 0)),
                                          static_cast<float>(luaL_optnumber(L, 6, 1)), static_cast<uint32_t>(luaL_optnumber(L, 7, 0)), error);
        if (!id)
        {
            return pushFailure(L, error);
        }
        lua_pushnumber(L, id);
        return 1;
    }
    // native.pfx_attach(emitter, creature_id, x, y, layer, key, height, scale) -> true | nil, message: an emitter that follows a creature until detached
    // native.pfx_detach(creature_id, key) -> bool; native.pfx_attached(creature_id|0) -> {{creature, key, emitter, height, scale}, ...}
    int nativePfxAttach(lua_State* L)
    {
        World::Position at;
        at.x = static_cast<int32_t>(luaL_checknumber(L, 3));
        at.y = static_cast<int32_t>(luaL_checknumber(L, 4));
        at.layer = static_cast<uint8_t>(luaL_optnumber(L, 5, 0));
        const char* error = nullptr;
        const uint32_t object = PfxEmit::attach(static_cast<uint32_t>(luaL_checknumber(L, 1)), static_cast<uint32_t>(luaL_checknumber(L, 2)), at,
                                                luaL_checkstring(L, 6), static_cast<float>(luaL_optnumber(L, 7, 0)),
                                                static_cast<float>(luaL_optnumber(L, 8, 1)), error);
        if (!object)
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }
    int nativePfxDetach(lua_State* L)
    {
        lua_pushboolean(L, PfxEmit::detach(static_cast<uint32_t>(luaL_checknumber(L, 1)), luaL_checkstring(L, 2)));
        return 1;
    }
    int nativePfxAttached(lua_State* L)
    {
        const auto list = PfxEmit::attachments(static_cast<uint32_t>(luaL_optnumber(L, 1, 0)));
        lua_createtable(L, static_cast<int>(list.size()), 0);
        int n = 0;
        for (const auto& a : list)
        {
            lua_createtable(L, 0, 5);
            lua_pushnumber(L, a.creature);
            lua_setfield(L, -2, "creature");
            lua_pushstring(L, a.key.c_str());
            lua_setfield(L, -2, "key");
            lua_pushnumber(L, a.emitter);
            lua_setfield(L, -2, "emitter");
            lua_pushnumber(L, a.height);
            lua_setfield(L, -2, "height");
            lua_pushnumber(L, a.scale);
            lua_setfield(L, -2, "scale");
            lua_rawseti(L, -2, ++n);
        }
        return 1;
    }
    // native.itemfx_set({[type] = {{emitter, bone, x, y, z, scale}, ...}}) replaces every item effect (src/gear/world/item_fx.cpp); native.itemfx_pump() makes the
    // emitters the item draws asked for (once a frame); native.itemfx_stats() -> {draws, placed, created, no_bone}; native.itemfx_debug(on)
    int nativeItemFxSet(lua_State* L)
    {
        luaL_checktype(L, 1, LUA_TTABLE);
        std::map<uint32_t, std::vector<ItemFx::Effect>> byType;
        lua_pushnil(L);
        while (lua_next(L, 1))
        {
            const uint32_t type = static_cast<uint32_t>(lua_tonumber(L, -2));
            if (type && lua_istable(L, -1))
            {
                const int n = static_cast<int>(lua_objlen(L, -1));
                for (int i = 1; i <= n; ++i)
                {
                    lua_rawgeti(L, -1, i);
                    if (lua_istable(L, -1))
                    {
                        ItemFx::Effect e;
                        e.emitter = static_cast<uint32_t>(numField(L, -1, "emitter", 0));
                        lua_getfield(L, -1, "bone");
                        if (lua_isstring(L, -1))
                        {
                            e.bone = lua_tostring(L, -1);
                        }
                        lua_pop(L, 1);
                        e.offset[0] = static_cast<float>(numField(L, -1, "x", 0));
                        e.offset[1] = static_cast<float>(numField(L, -1, "y", 0));
                        e.offset[2] = static_cast<float>(numField(L, -1, "z", 0));
                        e.scale = static_cast<float>(numField(L, -1, "scale", 1));
                        if (e.emitter)
                        {
                            byType[type].push_back(std::move(e));
                        }
                    }
                    lua_pop(L, 1);
                }
            }
            lua_pop(L, 1);
        }
        ItemFx::set(std::move(byType));
        return 0;
    }
    int nativeItemFxPump(lua_State*)
    {
        ItemFx::pump();
        return 0;
    }
    int nativeItemFxStats(lua_State* L)
    {
        const auto s = ItemFx::stats();
        lua_createtable(L, 0, 4);
        lua_pushnumber(L, static_cast<lua_Number>(s.draws));
        lua_setfield(L, -2, "draws");
        lua_pushnumber(L, static_cast<lua_Number>(s.placed));
        lua_setfield(L, -2, "placed");
        lua_pushnumber(L, static_cast<lua_Number>(s.created));
        lua_setfield(L, -2, "created");
        lua_pushnumber(L, static_cast<lua_Number>(s.noBone));
        lua_setfield(L, -2, "no_bone");
        return 1;
    }
    int nativeItemFxDebug(lua_State* L)
    {
        ItemFx::setDebug(lua_toboolean(L, 1) != 0);
        return 0;
    }
    int nativePfxEmitterStats(lua_State* L)
    {
        lua_createtable(L, 0, 2);
        lua_pushnumber(L, static_cast<lua_Number>(PfxEmit::liveCount()));
        lua_setfield(L, -2, "live");
        lua_pushnumber(L, static_cast<lua_Number>(PfxEmit::startedCount()));
        lua_setfield(L, -2, "started");
        return 1;
    }

    // native.zone_create{owner, x, y, layer, radius, duration, interval, min, max, affects = 0 enemies | 1 allies | 2 all, experience, emitter,
    // emitter_scale, emitter_height} -> zone id | nil, message; native.zone_cancel(id) -> bool; native.zone_clear();
    // native.zone_list() -> {{id, owner, x, y, layer, radius, remaining, ticks, kills, damage}, ...}; native.zone_stats() -> {updates, ticks, kills}
    int nativeZoneCreate(lua_State* L)
    {
        luaL_checktype(L, 1, LUA_TTABLE);
        Zones::Def d;
        d.id = static_cast<uint32_t>(numField(L, 1, "id", 0));
        d.detect = numField(L, 1, "detect", 1) != 0;
        d.owner = static_cast<uint32_t>(numField(L, 1, "owner", 0));
        d.at.x = static_cast<int32_t>(numField(L, 1, "x", 0));
        d.at.y = static_cast<int32_t>(numField(L, 1, "y", 0));
        d.at.layer = static_cast<uint8_t>(numField(L, 1, "layer", 0));
        d.radius = numField(L, 1, "radius", 100);
        d.duration = numField(L, 1, "duration", 5);
        d.interval = numField(L, 1, "interval", 1);
        d.damageMin = static_cast<int>(numField(L, 1, "min", 10));
        d.damageMax = static_cast<int>(numField(L, 1, "max", static_cast<float>(d.damageMin)));
        d.affects = static_cast<Zones::Affects>(std::clamp(static_cast<int>(numField(L, 1, "affects", 0)), 0, 2));
        d.experience = numField(L, 1, "experience", 1) != 0;
        d.emitter = static_cast<uint32_t>(numField(L, 1, "emitter", 0));
        d.emitterScale = numField(L, 1, "emitter_scale", 1);
        d.emitterHeight = numField(L, 1, "emitter_height", 0);
        const char* error = nullptr;
        const uint32_t id = Zones::create(d, error);
        if (!id)
        {
            return pushFailure(L, error);
        }
        lua_pushnumber(L, id);
        return 1;
    }
    int nativeZoneCancel(lua_State* L)
    {
        lua_pushboolean(L, Zones::cancel(static_cast<uint32_t>(luaL_checknumber(L, 1))));
        return 1;
    }
    int nativeZoneClear(lua_State*)
    {
        Zones::clear();
        return 0;
    }
    int nativeZoneList(lua_State* L)
    {
        const auto zones = Zones::list();
        lua_createtable(L, static_cast<int>(zones.size()), 0);
        int n = 0;
        for (const Zones::Info& z : zones)
        {
            lua_createtable(L, 0, 10);
            const auto num = [L](const char* k, double v) {
                lua_pushnumber(L, v);
                lua_setfield(L, -2, k);
            };
            num("id", z.id);
            num("owner", z.def.owner);
            num("x", z.def.at.x);
            num("y", z.def.at.y);
            num("layer", z.def.at.layer);
            num("radius", z.def.radius);
            num("remaining", z.remaining);
            num("ticks", static_cast<double>(z.ticks));
            num("kills", static_cast<double>(z.kills));
            num("damage", static_cast<double>(z.damage));
            lua_rawseti(L, -2, ++n);
        }
        return 1;
    }
    // native.sentry_create{owner, body, x, y, layer, range, duration, interval, min, max, targets, pick = 0 nearest | 1 weakest | 2 strongest,
    // affects, experience, emitter_shot, emitter_muzzle, emitter_scale, muzzle_height, shot_height} -> id | nil, message
    // native.sentry_cancel(id) -> bool; native.sentry_list() -> {{id, owner, body, x, y, range, remaining, volleys, hits, kills, damage}, ...}
    int nativeSentryCreate(lua_State* L)
    {
        luaL_checktype(L, 1, LUA_TTABLE);
        Zones::SentryDef d;
        d.id = static_cast<uint32_t>(numField(L, 1, "id", 0));
        d.detect = numField(L, 1, "detect", 1) != 0;
        d.owner = static_cast<uint32_t>(numField(L, 1, "owner", 0));
        d.body = static_cast<uint32_t>(numField(L, 1, "body", 0));
        d.at.x = static_cast<int32_t>(numField(L, 1, "x", 0));
        d.at.y = static_cast<int32_t>(numField(L, 1, "y", 0));
        d.at.layer = static_cast<uint8_t>(numField(L, 1, "layer", 0));
        d.range = numField(L, 1, "range", 400);
        d.duration = numField(L, 1, "duration", 0);
        d.interval = numField(L, 1, "interval", 1.5f);
        d.damageMin = static_cast<int>(numField(L, 1, "min", 20));
        d.damageMax = static_cast<int>(numField(L, 1, "max", static_cast<float>(d.damageMin)));
        d.targets = static_cast<int>(numField(L, 1, "targets", 1));
        d.pick = static_cast<Zones::Pick>(std::clamp(static_cast<int>(numField(L, 1, "pick", 0)), 0, 2));
        d.affects = static_cast<Zones::Affects>(std::clamp(static_cast<int>(numField(L, 1, "affects", 0)), 0, 2));
        d.experience = numField(L, 1, "experience", 1) != 0;
        d.emitterShot = static_cast<uint32_t>(numField(L, 1, "emitter_shot", 0));
        d.emitterMuzzle = static_cast<uint32_t>(numField(L, 1, "emitter_muzzle", 0));
        d.emitterScale = numField(L, 1, "emitter_scale", 1);
        d.muzzleHeight = numField(L, 1, "muzzle_height", 40);
        d.shotHeight = numField(L, 1, "shot_height", 30);
        const char* error = nullptr;
        const uint32_t id = Zones::createSentry(d, error);
        if (!id)
        {
            return pushFailure(L, error);
        }
        lua_pushnumber(L, id);
        return 1;
    }
    int nativeSentryCancel(lua_State* L)
    {
        lua_pushboolean(L, Zones::cancelSentry(static_cast<uint32_t>(luaL_checknumber(L, 1))));
        return 1;
    }
    int nativeSentryList(lua_State* L)
    {
        const auto list = Zones::sentries();
        lua_createtable(L, static_cast<int>(list.size()), 0);
        int n = 0;
        for (const Zones::SentryInfo& z : list)
        {
            lua_createtable(L, 0, 11);
            const auto num = [L](const char* k, double v) {
                lua_pushnumber(L, v);
                lua_setfield(L, -2, k);
            };
            num("id", z.id);
            num("owner", z.def.owner);
            num("body", z.def.body);
            num("x", z.def.at.x);
            num("y", z.def.at.y);
            num("range", z.def.range);
            num("remaining", z.remaining);
            num("volleys", static_cast<double>(z.volleys));
            num("hits", static_cast<double>(z.hits));
            num("kills", static_cast<double>(z.kills));
            num("damage", static_cast<double>(z.damage));
            lua_rawseti(L, -2, ++n);
        }
        return 1;
    }
    // native.zone_pending() -> bool; native.zone_take_intents() -> {hits = {{owner, victim, amount, experience, site}, ...}, fx = {{emitter, x, y, layer, height, scale, creature}, ...}};
    // native.zone_apply_hit(owner, victim, amount, experience, site) -> {hit, dealt, killed}: the packet handlers' side of a zone or sentry hit
    int nativeZonePending(lua_State* L)
    {
        lua_pushboolean(L, Zones::pending());
        return 1;
    }
    int nativeZoneTakeIntents(lua_State* L)
    {
        std::vector<Zones::HitIntent> hits;
        std::vector<Zones::FxIntent> fx;
        std::vector<uint32_t> ended;
        Zones::takeIntents(hits, fx, ended);
        lua_createtable(L, 0, 3);
        lua_createtable(L, static_cast<int>(hits.size()), 0);
        int n = 0;
        for (const Zones::HitIntent& h : hits)
        {
            lua_createtable(L, 5, 0);
            lua_pushnumber(L, h.owner);
            lua_rawseti(L, -2, 1);
            lua_pushnumber(L, h.victim);
            lua_rawseti(L, -2, 2);
            lua_pushnumber(L, h.amount);
            lua_rawseti(L, -2, 3);
            lua_pushboolean(L, h.experience);
            lua_rawseti(L, -2, 4);
            lua_pushnumber(L, h.site);
            lua_rawseti(L, -2, 5);
            lua_rawseti(L, -2, ++n);
        }
        lua_setfield(L, -2, "hits");
        lua_createtable(L, static_cast<int>(fx.size()), 0);
        n = 0;
        for (const Zones::FxIntent& f : fx)
        {
            lua_createtable(L, 7, 0);
            lua_pushnumber(L, f.emitter);
            lua_rawseti(L, -2, 1);
            lua_pushnumber(L, f.at.x);
            lua_rawseti(L, -2, 2);
            lua_pushnumber(L, f.at.y);
            lua_rawseti(L, -2, 3);
            lua_pushnumber(L, f.at.layer);
            lua_rawseti(L, -2, 4);
            lua_pushnumber(L, f.height);
            lua_rawseti(L, -2, 5);
            lua_pushnumber(L, f.scale);
            lua_rawseti(L, -2, 6);
            lua_pushnumber(L, f.creature);
            lua_rawseti(L, -2, 7);
            lua_rawseti(L, -2, ++n);
        }
        lua_setfield(L, -2, "fx");
        lua_createtable(L, static_cast<int>(ended.size()), 0);
        n = 0;
        for (const uint32_t id : ended)
        {
            lua_pushnumber(L, id);
            lua_rawseti(L, -2, ++n);
        }
        lua_setfield(L, -2, "ended");
        return 1;
    }
    // native.body_create(type, x, y, layer) -> object id | nil, message (announced to the other players in a network game);
    // native.body_setup(id, owner) -> true | nil, message (allegiance, level and standing behavior of the copy of a sentry body)
    int nativeBodyCreate(lua_State* L)
    {
        World::Position at;
        at.x = static_cast<int32_t>(luaL_checknumber(L, 2));
        at.y = static_cast<int32_t>(luaL_checknumber(L, 3));
        at.layer = static_cast<uint8_t>(luaL_optnumber(L, 4, 0));
        const char* error = nullptr;
        const uint32_t id = World::createBody(static_cast<uint32_t>(luaL_checknumber(L, 1)), at, World::networkGame(), error);
        if (!id)
        {
            return pushFailure(L, error);
        }
        lua_pushnumber(L, id);
        return 1;
    }
    int nativeBodySetup(lua_State* L)
    {
        const char* error = nullptr;
        if (!World::setupBody(static_cast<uint32_t>(luaL_checknumber(L, 1)), static_cast<uint32_t>(luaL_checknumber(L, 2)), error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }
    int nativeZoneApplyHit(lua_State* L)
    {
        const Zones::Applied r = Zones::applyHit(static_cast<uint32_t>(luaL_checknumber(L, 1)), static_cast<uint32_t>(luaL_checknumber(L, 2)),
                                                 static_cast<int>(luaL_checknumber(L, 3)), lua_toboolean(L, 4) != 0, static_cast<int>(luaL_optnumber(L, 5, 1)));
        lua_createtable(L, 0, 3);
        lua_pushboolean(L, r.hit);
        lua_setfield(L, -2, "hit");
        lua_pushnumber(L, r.dealt);
        lua_setfield(L, -2, "dealt");
        lua_pushboolean(L, r.killed);
        lua_setfield(L, -2, "killed");
        return 1;
    }
    int nativeZoneStats(lua_State* L)
    {
        lua_createtable(L, 0, 5);
        lua_pushnumber(L, static_cast<lua_Number>(Zones::updatesSeen()));
        lua_setfield(L, -2, "updates");
        lua_pushnumber(L, static_cast<lua_Number>(Zones::ticksTotal()));
        lua_setfield(L, -2, "ticks");
        lua_pushnumber(L, static_cast<lua_Number>(Zones::killsTotal()));
        lua_setfield(L, -2, "kills");
        lua_pushnumber(L, static_cast<lua_Number>(Zones::volleysTotal()));
        lua_setfield(L, -2, "volleys");
        lua_pushnumber(L, static_cast<lua_Number>(Zones::hitsTotal()));
        lua_setfield(L, -2, "hits");
        return 1;
    }

    // native.alias_create(alias, base) -> true | nil, message; native.alias_remove(alias); native.alias_clear();
    // native.alias_list() -> {{id, base, table = 1|2, index}, ...}
    int nativeAliasCreate(lua_State* L)
    {
        const char* error = nullptr;
        if (!Classes::aliasCreate(static_cast<uint32_t>(luaL_checknumber(L, 1)), static_cast<uint32_t>(luaL_checknumber(L, 2)), error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }
    int nativeAliasRemove(lua_State* L)
    {
        lua_pushboolean(L, Classes::aliasRemove(static_cast<uint32_t>(luaL_checknumber(L, 1))));
        return 1;
    }
    // native.alias_link(art_alias, spell_alias | 0) -> true | nil, message; native.linked_spell(base art id) -> spell id | 0
    int nativeAliasLink(lua_State* L)
    {
        const char* error = nullptr;
        if (!Classes::aliasLink(static_cast<uint32_t>(luaL_checknumber(L, 1)), static_cast<uint32_t>(luaL_checknumber(L, 2)), error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }
    int nativeLinkedSpell(lua_State* L)
    {
        lua_pushinteger(L, Classes::linkedSpell(static_cast<uint32_t>(luaL_checknumber(L, 1))));
        return 1;
    }
    int nativeAliasClear(lua_State*)
    {
        Classes::aliasClear();
        return 0;
    }
    int nativeAliasList(lua_State* L)
    {
        lua_newtable(L);
        int n = 0;
        for (int which = 1; which <= 2; ++which)
        {
            uintptr_t first = 0;
            size_t count = 0;
            Classes::aliasPool(which, first, count);
            for (size_t i = 0; i < count; ++i)
            {
                uint32_t base = 0;
                const uint32_t id = Classes::aliasId(which, i, base);
                if (!id)
                {
                    continue;
                }
                lua_newtable(L);
                lua_pushnumber(L, id);
                lua_setfield(L, -2, "id");
                lua_pushnumber(L, base);
                lua_setfield(L, -2, "base");
                lua_pushnumber(L, which);
                lua_setfield(L, -2, "table");
                lua_pushnumber(L, static_cast<lua_Number>(i));
                lua_setfield(L, -2, "index");
                lua_rawseti(L, -2, ++n);
            }
        }
        return 1;
    }

    // native.hero_record(type) -> 0x56 bytes as a string | nil; native.hero_record_set(type, offset, bytes) -> bool
    int nativeHeroRecord(lua_State* L)
    {
        uint8_t record[0x56];
        if (!Classes::heroRecord(static_cast<uint32_t>(luaL_checknumber(L, 1)), record))
        {
            lua_pushnil(L);
            return 1;
        }
        lua_pushlstring(L, reinterpret_cast<const char*>(record), sizeof(record));
        return 1;
    }
    int nativeHeroRecordSet(lua_State* L)
    {
        size_t length = 0;
        const char* bytes = luaL_checklstring(L, 3, &length);
        lua_pushboolean(L, Classes::setHeroRecord(static_cast<uint32_t>(luaL_checknumber(L, 1)), static_cast<uint32_t>(luaL_checknumber(L, 2)),
                                                  reinterpret_cast<const uint8_t*>(bytes), static_cast<uint32_t>(length)));
        return 1;
    }

    // native.text_add(utf8) -> id | nil, message
    int nativeTextAdd(lua_State* L)
    {
        const char* error = nullptr;
        const uint32_t id = Classes::addText(luaL_checkstring(L, 1), error);
        if (!id)
        {
            return pushFailure(L, error);
        }
        lua_pushnumber(L, id);
        return 1;
    }

    // native.text_key(key, utf8) -> id | nil, message: Gear's own text with an id taken from the key (the same in every session)
    int nativeTextKey(lua_State* L)
    {
        const char* error = nullptr;
        const uint32_t id = Classes::keyText(luaL_checkstring(L, 1), luaL_checkstring(L, 2), error);
        if (!id)
        {
            return pushFailure(L, error);
        }
        lua_pushnumber(L, id);
        return 1;
    }

    // native.text_key_of(id) -> the key | nil
    int nativeTextKeyOf(lua_State* L)
    {
        const std::string key = Classes::keyOfText(static_cast<uint32_t>(luaL_checknumber(L, 1)));
        if (key.empty())
        {
            lua_pushnil(L);
        }
        else
        {
            lua_pushlstring(L, key.data(), key.size());
        }
        return 1;
    }

    // native.name_text(id) -> text id (0: the type's name) | nil; native.set_name_text(id, text) -> true | nil, message
    int nativeNameText(lua_State* L)
    {
        uint32_t text = 0;
        if (!World::nameText(checkId(L, 1), text))
        {
            lua_pushnil(L);
            return 1;
        }
        lua_pushnumber(L, text);
        return 1;
    }
    int nativeSetNameText(lua_State* L)
    {
        const char* error = nullptr;
        if (!World::setNameText(checkId(L, 1), static_cast<uint32_t>(luaL_checknumber(L, 2)), error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }

    // native.clock() -> minutes since midnight | nil
    int nativeClock(lua_State* L)
    {
        uint32_t minutes = 0;
        if (!World::clockMinutes(minutes))
        {
            lua_pushnil(L);
            return 1;
        }
        lua_pushnumber(L, minutes);
        return 1;
    }

    // native.texture_image(name) -> image id for gear.ui.image | nil
    int nativeTextureImage(lua_State* L)
    {
        const uint32_t id = Ui::textureImage(luaL_checkstring(L, 1));
        if (!id)
        {
            lua_pushnil(L);
            return 1;
        }
        lua_pushnumber(L, id);
        return 1;
    }

    // native.texture_names() -> {name, ...}: the textures of the game's Texture.pak, sorted
    int nativeTextureNames(lua_State* L)
    {
        const auto names = Ui::textureNames();
        lua_createtable(L, static_cast<int>(names.size()), 0);
        int i = 0;
        for (const auto& name : names)
        {
            lua_pushlstring(L, name.data(), name.size());
            lua_rawseti(L, -2, ++i);
        }
        return 1;
    }

    // native.world_cursor(exclude id) -> object id (0: none), world x, y, layer, pixel x, y | nil
    int nativeWorldCursor(lua_State* L)
    {
        Classes::Cursor c;
        if (!Classes::cursor(static_cast<uint32_t>(luaL_optnumber(L, 1, 0)), c))
        {
            lua_pushnil(L);
            return 1;
        }
        lua_pushnumber(L, c.object);
        lua_pushnumber(L, c.x);
        lua_pushnumber(L, c.y);
        lua_pushnumber(L, c.layer);
        lua_pushnumber(L, c.pixelX);
        lua_pushnumber(L, c.pixelY);
        return 6;
    }

    // native.art_in_flight(id) -> the ability id a creature object has in flight (0: none)
    int nativeArtInFlight(lua_State* L)
    {
        lua_pushnumber(L, Classes::artInFlight(checkId(L, 1)));
        return 1;
    }

    // native.item_define_type(type, base, art, name_text) -> true | nil, message; native.item_use(creature id, item id) -> true | nil, message
    int nativeItemDefineType(lua_State* L)
    {
        const char* error = nullptr;
        if (!Classes::defineItemType(static_cast<uint32_t>(luaL_checknumber(L, 1)), static_cast<uint32_t>(luaL_checknumber(L, 2)),
                                     static_cast<uint32_t>(luaL_optnumber(L, 3, 0)), static_cast<uint32_t>(luaL_optnumber(L, 4, 0)), error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }
    // native.item_copy_words(type, from, {offsets}) -> true | nil, message
    int nativeItemCopyWords(lua_State* L)
    {
        const char* error = nullptr;
        uint32_t offsets[32];
        size_t count = 0;
        const int n = static_cast<int>(lua_objlen(L, 3));
        for (int i = 1; i <= n && count < 32; ++i)
        {
            lua_rawgeti(L, 3, i);
            offsets[count++] = static_cast<uint32_t>(lua_tonumber(L, -1));
            lua_pop(L, 1);
        }
        if (!Classes::copyTypeWords(static_cast<uint32_t>(luaL_checknumber(L, 1)), static_cast<uint32_t>(luaL_checknumber(L, 2)), offsets, count, error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }
    // native.item_set_model(type, mod folder, path) -> true | nil, message
    int nativeItemSetModel(lua_State* L)
    {
        const char* error = nullptr;
        size_t dirLen = 0, relLen = 0;
        const char* dir = luaL_checklstring(L, 2, &dirLen);
        const char* rel = luaL_checklstring(L, 3, &relLen);
        if (!Classes::setTypeModel(static_cast<uint32_t>(luaL_checknumber(L, 1)), LuaNative::modPath(dir, dirLen, rel, relLen), error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }
    // native.item_set_values(type, bytes) -> true | nil, message
    int nativeItemSetValues(lua_State* L)
    {
        const char* error = nullptr;
        size_t size = 0;
        const char* bytes = luaL_checklstring(L, 2, &size);
        if (!Classes::setTypeValues(static_cast<uint32_t>(luaL_checknumber(L, 1)), reinterpret_cast<const uint8_t*>(bytes), size, error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }
    // native.item_set_size(type, w, h) -> true | nil, message
    int nativeItemSetSize(lua_State* L)
    {
        const char* error = nullptr;
        if (!Classes::setTypeSize(static_cast<uint32_t>(luaL_checknumber(L, 1)), static_cast<uint32_t>(luaL_checknumber(L, 2)), static_cast<uint32_t>(luaL_checknumber(L, 3)), static_cast<float>(luaL_optnumber(L, 4, 0)), error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }

    // native.item_type_texture(type, part, image) -> true | nil, message
    int nativeItemTypeTexture(lua_State* L)
    {
        const char* error = nullptr;
        if (!World::setTypeTexture(static_cast<uint32_t>(luaL_checknumber(L, 1)), static_cast<uint32_t>(luaL_checknumber(L, 2)), static_cast<uint32_t>(luaL_checknumber(L, 3)), error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }

    // native.item_record(type) -> hex of the 0x102 bytes | nil, message
    int nativeItemRecord(lua_State* L)
    {
        const char* error = nullptr;
        uint8_t bytes[0x102] = {};
        if (!Classes::readItemRecord(static_cast<uint32_t>(luaL_checknumber(L, 1)), bytes, sizeof(bytes), error))
        {
            return pushFailure(L, error);
        }
        char hex[0x102 * 2 + 1];
        for (size_t i = 0; i < sizeof(bytes); ++i)
        {
            std::snprintf(hex + i * 2, 3, "%02x", bytes[i]);
        }
        lua_pushlstring(L, hex, sizeof(bytes) * 2);
        return 1;
    }
    int nativeItemUse(lua_State* L)
    {
        const char* error = nullptr;
        if (!Classes::useItem(checkId(L, 1), static_cast<uint32_t>(luaL_checknumber(L, 2)), error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }

    // native.text_set(id, utf8) -> true | nil, message
    int nativeTextSet(lua_State* L)
    {
        const char* error = nullptr;
        if (!Classes::setText(static_cast<uint32_t>(luaL_checknumber(L, 1)), luaL_checkstring(L, 2), error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }

    // native.model_motion(type, slot) -> record index (0: none) | nil; native.model_set_motion(type, slot, record) -> bool;
    // native.model_has_motion(type, slot) -> bool | nil
    int nativeModelMotion(lua_State* L)
    {
        const int r = Classes::motionRecord(static_cast<uint32_t>(luaL_checknumber(L, 1)), static_cast<uint32_t>(luaL_checknumber(L, 2)));
        if (r < 0) { lua_pushnil(L); } else { lua_pushnumber(L, r); }
        return 1;
    }
    int nativeModelSetMotion(lua_State* L)
    {
        lua_pushboolean(L, Classes::setMotionRecord(static_cast<uint32_t>(luaL_checknumber(L, 1)), static_cast<uint32_t>(luaL_checknumber(L, 2)),
                                                    static_cast<uint32_t>(luaL_checknumber(L, 3))));
        return 1;
    }
    int nativeModelHasMotion(lua_State* L)
    {
        const int r = Classes::hasMotion(static_cast<uint32_t>(luaL_checknumber(L, 1)), static_cast<uint32_t>(luaL_checknumber(L, 2)));
        if (r < 0) { lua_pushnil(L); } else { lua_pushboolean(L, r); }
        return 1;
    }

    // native.combat_constant_active(bool): whether some mod handles `combat.constant`
    int nativeCombatConstantActive(lua_State* L)
    {
        SiteHook::setConstantActive(lua_toboolean(L, 1) != 0);
        return 0;
    }

    // native.site_hooks(name) -> calls, answered, busy: the counters of the site hooks of `level.factor` (default) or `combat.constant`
    int nativeSiteHooks(lua_State* L)
    {
        const char* which = luaL_optstring(L, 1, "level.factor");
        const SiteHook::Stats s = std::strcmp(which, "combat.constant") == 0 ? SiteHook::constantStats() : std::strcmp(which, "creature.ability") == 0 ? SiteHook::abilityStats() : std::strcmp(which, "damage") == 0 ? SiteHook::damageStats() : std::strcmp(which, "effect.add") == 0 ? SiteHook::effectStats() : std::strcmp(which, "bonus.constant") == 0 ? SiteHook::bonusStats() : std::strcmp(which, "skillslot.select") == 0 ? SiteHook::skillSlotStats() : std::strcmp(which, "combat.branch") == 0 ? SiteHook::branchStats() : std::strcmp(which, "skillslot.key") == 0 ? SiteHook::skillKeyStats() : SiteHook::levelFactorStats();
        lua_pushnumber(L, s.calls);
        lua_pushnumber(L, s.answered);
        lua_pushnumber(L, s.busy);
        return 3;
    }

    // native.engine_free_slot() -> the number the game's own "first free savegame number" (ENG 00619B80, replaced by
    // Savegames::install) answers, nil if it was not found (automation: the detour is called as the engine calls it).
    int nativeEngineFreeSlot(lua_State* L)
    {
        if (!Gear::Addr::cSave_firstFreeSlot)
        {
            lua_pushnil(L);
            return 1;
        }
        lua_pushnumber(L, Gear::Addr::cSave_firstFreeSlot());
        return 1;
    }

    // native.engine_level_factor_start(level) -> started: tests of the level.factor hook (automation): a worker thread calls the
    // engine's own level function (ENG 0051CC30, whose first block is a site hook) a moment later, when Lua is not running, so the
    // answer path of the hook can be exercised; native.engine_level_factor_result() -> value | nil.
    std::atomic<int> g_levelCallState{0};       // 0 idle, 1 running, 2 done
    std::atomic<int> g_levelCallResult{0};

    int nativeEngineLevelFactorStart(lua_State* L)
    {
        const int level = static_cast<int>(luaL_checknumber(L, 1));
        const uintptr_t fn = Gear::Addr::levelFn51CC30;
        int idle = 0;
        if (!fn || !g_levelCallState.compare_exchange_strong(idle, 1))
        {
            lua_pushboolean(L, 0);
            return 1;
        }
        std::thread([level, fn] {
            Sleep(150);
            g_levelCallResult = reinterpret_cast<int(__stdcall*)(int)>(fn)(level);
            g_levelCallState = 2;
        }).detach();
        lua_pushboolean(L, 1);
        return 1;
    }

    int nativeEngineLevelFactorResult(lua_State* L)
    {
        if (g_levelCallState.load() != 2)
        {
            lua_pushnil(L);
            return 1;
        }
        lua_pushnumber(L, g_levelCallResult.load());
        g_levelCallState = 0;
        return 1;
    }

    // An id argument: a whole number in 1..2^31-1, or 0 if it is none.
    uint32_t checkId(lua_State* L, int arg)
    {
        const lua_Number v = luaL_checknumber(L, arg);
        return v >= 1 && v < 2147483648.0 && v == static_cast<lua_Number>(static_cast<uint32_t>(v))
                   ? static_cast<uint32_t>(v) : 0;
    }

    bool checkPosition(lua_State* L, int arg, World::Position& out)
    {
        const lua_Number x = luaL_checknumber(L, arg), y = luaL_checknumber(L, arg + 1);
        const lua_Number layer = luaL_optnumber(L, arg + 2, 0);
        if (!(x > -2e9 && x < 2e9 && y > -2e9 && y < 2e9 && layer >= 0 && layer < 256))
        {
            return false;
        }
        out = {static_cast<int32_t>(x), static_cast<int32_t>(y), static_cast<uint8_t>(layer)};
        return true;
    }

    int pushFailure(lua_State* L, const char* error)
    {
        lua_pushnil(L);
        lua_pushstring(L, error ? error : "failed");
        return 2;
    }

    // native.hero() -> id | nil
    int nativeHero(lua_State* L)
    {
        const uint32_t id = World::hero();
        if (!id)
        {
            lua_pushnil(L);
            return 1;
        }
        lua_pushnumber(L, id);
        return 1;
    }

    // native.force(fn, ...) -> what fn returns: runs fn with world changes allowed in a network game (World::ForceChanges). Only the creature packet
    // layer of the kernel (kernel_creatures.lua) calls it, for a packet that arrived (or that this computer made and applies itself).
    int nativeForce(lua_State* L)
    {
        luaL_checktype(L, 1, LUA_TFUNCTION);
        World::ForceChanges force;
        const int args = lua_gettop(L) - 1;
        if (lua_pcall(L, args, LUA_MULTRET, 0) != 0)
        {
            return lua_error(L);
        }
        return lua_gettop(L);
    }

    // native.object_owner(id) -> the computer (player id) that simulates the object (+0x39), the local player id | nil
    int nativeObjectOwner(lua_State* L)
    {
        uint32_t owner = 0;
        if (!World::ownerOf(checkId(L, 1), owner))
        {
            lua_pushnil(L);
            return 1;
        }
        lua_pushnumber(L, owner);
        lua_pushnumber(L, World::localId());
        return 2;
    }

    // native.world_changes() -> whether world changes are possible (a single player game runs)
    int nativeWorldChanges(lua_State* L)
    {
        lua_pushboolean(L, World::changesAllowed());
        return 1;
    }

    // native.hero_count() -> how many of the hero slots (ids 1..16) hold a creature: gear.mp.active() without building the players
    int nativeHeroCount(lua_State* L)
    {
        int n = 0;
        World::Object o;
        for (uint32_t id = 1; id <= 16; ++id)
        {
            if (World::object(id, o) && o.creature)
            {
                ++n;
            }
        }
        lua_pushinteger(L, n);
        return 1;
    }

    // native.object(id) -> {id, type, flags, x, y, layer, sector, creature, hp, max_hp, gold, exp, level, in_combat} | nil
    int nativeObject(lua_State* L)
    {
        const uint32_t id = checkId(L, 1);
        World::Object o;
        if (!id || !World::object(id, o))
        {
            lua_pushnil(L);
            return 1;
        }
        lua_createtable(L, 0, 12);
        auto set = [L](const char* key, lua_Number v) { lua_pushnumber(L, v); lua_setfield(L, -2, key); };
        set("id", o.id);
        set("type", o.type);
        set("flags", o.flags);
        set("x", o.position.x);
        set("y", o.position.y);
        set("layer", o.position.layer);
        set("sector", o.position.sector);
        lua_pushboolean(L, o.creature);
        lua_setfield(L, -2, "creature");
        if (o.creature)
        {
            set("hp", o.health);
            set("max_hp", o.maxHealth);
            set("gold", o.gold);
            set("exp", o.experience);
            set("level", o.level);
            lua_pushboolean(L, o.inCombat);
            lua_setfield(L, -2, "in_combat");
            set("casting", o.casting);
        }
        return 1;
    }

    // native.object_read(id) -> type, flags, x, y, layer, sector, creature[, hp, max_hp, gold, exp, level, in_combat, casting]
    // | nothing: nativeObject's fields as values, no table (the creature accessors, many times a frame).
    int nativeObjectRead(lua_State* L)
    {
        const uint32_t id = checkId(L, 1);
        World::Object o;
        if (!id || !World::object(id, o))
        {
            return 0;
        }
        lua_pushnumber(L, o.type);
        lua_pushnumber(L, o.flags);
        lua_pushnumber(L, o.position.x);
        lua_pushnumber(L, o.position.y);
        lua_pushnumber(L, o.position.layer);
        lua_pushnumber(L, o.position.sector);
        lua_pushboolean(L, o.creature);
        if (!o.creature)
        {
            return 7;
        }
        lua_pushnumber(L, o.health);
        lua_pushnumber(L, o.maxHealth);
        lua_pushnumber(L, o.gold);
        lua_pushnumber(L, o.experience);
        lua_pushnumber(L, o.level);
        lua_pushboolean(L, o.inCombat);
        lua_pushnumber(L, o.casting);
        return 14;
    }

    // native.creatures_near(x, y, layer, radius, limit) -> {id, ...}
    int nativeCreaturesNear(lua_State* L)
    {
        World::Position at;
        const bool ok = checkPosition(L, 1, at);
        const lua_Number radius = luaL_checknumber(L, 4);
        const lua_Number limit = luaL_optnumber(L, 5, 64);
        std::vector<uint32_t> ids;
        if (ok && radius > 0 && radius < 1e6 && limit >= 1)
        {
            ids = World::creaturesNear(at, radius, static_cast<size_t>(limit < 4096 ? limit : 4096));
        }
        lua_createtable(L, static_cast<int>(ids.size()), 0);
        for (size_t i = 0; i < ids.size(); ++i)
        {
            lua_pushnumber(L, ids[i]);
            lua_rawseti(L, -2, static_cast<int>(i + 1));
        }
        return 1;
    }

    // native.spawn(type, x, y, layer) -> id | nil, message
    int nativeSpawn(lua_State* L)
    {
        const uint32_t type = checkId(L, 1);
        World::Position at;
        if (!checkPosition(L, 2, at))
        {
            return pushFailure(L, "bad position");
        }
        const char* error = nullptr;
        const uint32_t id = type ? World::spawn(type, at, error) : 0;
        if (!id)
        {
            return pushFailure(L, type ? error : "bad type");
        }
        lua_pushnumber(L, id);
        return 1;
    }

    // native.created_active(bool): whether some mod handles `creature.created` (the engine's create is recorded only then)
    int nativeCreatedActive(lua_State* L)
    {
        World::setCreatedActive(lua_toboolean(L, 1) != 0);
        return 0;
    }

    // native.created_suppress(bool): creations are not recorded while the `creature.created` handlers run (no event loops)
    int nativeCreatedSuppress(lua_State* L)
    {
        World::setCreatedSuppress(lua_toboolean(L, 1) != 0);
        return 0;
    }

    // native.take_created() -> {{id, type, x, y, layer}, ...}, dropped: the objects the engine itself created since the last call
    // that are still live creatures (not heroes), and how many creations did not fit into the list so far.
    int nativeTakeCreated(lua_State* L)
    {
        uint64_t dropped = 0;
        const std::vector<World::Created> list = World::takeCreated(&dropped);
        lua_createtable(L, static_cast<int>(list.size()), 0);
        int n = 0;
        for (const World::Created& c : list)
        {
            World::Object o;
            if (!World::object(c.id, o) || !o.creature)
            {
                continue;
            }
            lua_createtable(L, 0, 5);
            lua_pushnumber(L, c.id);
            lua_setfield(L, -2, "id");
            lua_pushnumber(L, c.type);
            lua_setfield(L, -2, "type");
            lua_pushnumber(L, o.position.x);
            lua_setfield(L, -2, "x");
            lua_pushnumber(L, o.position.y);
            lua_setfield(L, -2, "y");
            lua_pushnumber(L, o.position.layer);
            lua_setfield(L, -2, "layer");
            lua_rawseti(L, -2, ++n);
        }
        lua_pushnumber(L, static_cast<lua_Number>(dropped));
        return 2;
    }

    // native.teleport(id, x, y, layer) -> true | nil, message
    int nativeTeleport(lua_State* L)
    {
        const uint32_t id = checkId(L, 1);
        World::Position at;
        if (!checkPosition(L, 2, at))
        {
            return pushFailure(L, "bad position");
        }
        const char* error = "no such object";
        if (!id || !World::teleport(id, at, error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }

    int nativeRemove(lua_State* L)
    {
        const uint32_t id = checkId(L, 1);
        const char* error = "no such creature";
        if (!id || !World::remove(id, error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }

    // native.set_health(id, hp) / native.set_gold(id, gold) -> true | nil, message
    int nativeSetHealth(lua_State* L)
    {
        const uint32_t id = checkId(L, 1);
        const lua_Number v = luaL_checknumber(L, 2);
        const char* error = "no such creature";
        if (!id || !(v > -1e9 && v < 1e9) || !World::setHealth(id, static_cast<int32_t>(v), error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }

    // native.copy_allegiance(id, from) -> true | nil, message
    int nativeCopyAllegiance(lua_State* L)
    {
        const uint32_t id = checkId(L, 1);
        const uint32_t from = checkId(L, 2);
        const char* error = "no such creature";
        if (!id || !from || !World::copyAllegiance(id, from, error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }

    // native.copy_stats(id, from) -> true | nil, message
    int nativeCopyStats(lua_State* L)
    {
        const uint32_t id = checkId(L, 1);
        const uint32_t from = checkId(L, 2);
        const char* error = "no such creature";
        if (!id || !from || !World::copyStats(id, from, error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }

    // native.set_level(id, level) -> true | nil, message
    int nativeSetLevel(lua_State* L)
    {
        const uint32_t id = checkId(L, 1);
        const lua_Number level = luaL_checknumber(L, 2);
        const char* error = "no such creature";
        if (!id || !(level >= 1 && level <= 250) || !World::setLevel(id, static_cast<uint32_t>(level), error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }

    // native.set_pet(id, scale, untargetable) -> true | nil, message
    int nativeSetPet(lua_State* L)
    {
        const uint32_t id = checkId(L, 1);
        const lua_Number scale = luaL_checknumber(L, 2);
        const bool untargetable = lua_toboolean(L, 3) != 0;
        const char* error = "no such creature";
        if (!id || !(scale > 0 && scale <= 4) || !World::setPet(id, scale, untargetable, error))
        {
            return pushFailure(L, scale > 0 && scale <= 4 ? error : "the scale is 0.1 to 4");
        }
        lua_pushboolean(L, 1);
        return 1;
    }

    // native.set_tint(id, part, argb) -> true | nil, message
    int nativeSetTint(lua_State* L)
    {
        const char* error = nullptr;
        if (!World::setTint(checkId(L, 1), static_cast<uint32_t>(luaL_checknumber(L, 2)), static_cast<uint32_t>(static_cast<int64_t>(luaL_checknumber(L, 3))), error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }

    // native.set_temporary(id, on) -> true | nil, message
    int nativeSetTemporary(lua_State* L)
    {
        const char* error = nullptr;
        if (!World::setTemporary(checkId(L, 1), lua_toboolean(L, 2) != 0, error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }

    // native.is_temporary(id) -> boolean
    int nativeIsTemporary(lua_State* L)
    {
        lua_pushboolean(L, World::temporary(checkId(L, 1)));
        return 1;
    }

    // native.clear_temporary(): the game ends or another one is loaded
    int nativeClearTemporary(lua_State*)
    {
        World::clearTemporary();
        return 0;
    }

    // native.set_talk(id, value) -> true | nil, message
    int nativeSetTalk(lua_State* L)
    {
        const char* error = nullptr;
        if (!World::setTalk(checkId(L, 1), static_cast<int32_t>(luaL_checknumber(L, 2)), error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }

    // native.set_texture(id, part, image) -> true | nil, message
    int nativeSetTexture(lua_State* L)
    {
        const char* error = nullptr;
        if (!World::setTexture(checkId(L, 1), static_cast<uint32_t>(luaL_checknumber(L, 2)), static_cast<uint32_t>(luaL_checknumber(L, 3)), error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }

    // native.set_model(id, type) -> true | nil, message; native.model_of(id) -> type (0: none)
    int nativeSetModel(lua_State* L)
    {
        const char* error = "no such creature";
        if (!Classes::setModel(checkId(L, 1), static_cast<uint32_t>(luaL_optnumber(L, 2, 0)), error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }
    int nativeModelOf(lua_State* L)
    {
        lua_pushnumber(L, Classes::modelOf(checkId(L, 1)));
        return 1;
    }

    // native.clear_pets()
    int nativeClearPets(lua_State*)
    {
        World::clearPets();
        return 0;
    }

    // native.allegiance(id) -> faction, behavior | nil; native.set_allegiance(id, faction, behavior) -> true | nil, message
    int nativeAllegiance(lua_State* L)
    {
        uint32_t faction = 0, behavior = 0;
        if (!World::allegiance(checkId(L, 1), faction, behavior))
        {
            lua_pushnil(L);
            return 1;
        }
        lua_pushnumber(L, faction);
        lua_pushnumber(L, behavior);
        return 2;
    }
    int nativeSetAllegiance(lua_State* L)
    {
        const char* error = nullptr;
        if (!World::setAllegiance(checkId(L, 1), static_cast<uint32_t>(luaL_checknumber(L, 2)), static_cast<uint32_t>(luaL_checknumber(L, 3)), error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }

    // native.flag_word(id, which) -> value | nil; native.set_flag_word(id, which, value) -> true | nil, message
    // `which`: 0 the object word, 1 the behavior word, 2 the state word, 3 the rank word (see World::flagWord).
    int nativeFlagWord(lua_State* L)
    {
        uint32_t value = 0;
        if (!World::flagWord(checkId(L, 1), static_cast<uint32_t>(luaL_checknumber(L, 2)), value))
        {
            lua_pushnil(L);
            return 1;
        }
        lua_pushnumber(L, value);
        return 1;
    }
    int nativeSetFlagWord(lua_State* L)
    {
        const char* error = nullptr;
        if (!World::setFlagWord(checkId(L, 1), static_cast<uint32_t>(luaL_checknumber(L, 2)),
                                static_cast<uint32_t>(static_cast<int64_t>(luaL_checknumber(L, 3))), error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }

    // native.carry(id, slot, item) -> true | nil, message
    int nativeCarry(lua_State* L)
    {
        const char* error = nullptr;
        if (!World::carry(checkId(L, 1), static_cast<uint32_t>(luaL_checknumber(L, 2)), checkId(L, 3), error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }

    // native.gait(id, value?) -> gait | nil, message: a creature's gait (1 walk, 2 run); with a value it is set first.
    int nativeGait(lua_State* L)
    {
        const uint32_t id = checkId(L, 1);
        int32_t value = static_cast<int32_t>(luaL_optnumber(L, 2, 0));
        const bool set = lua_isnumber(L, 2) != 0;
        if (!id || (set && (value < 0 || value > 3)))
        {
            return pushFailure(L, "bad gait (0 to 3)");
        }
        if (!World::gait(id, value, set) || (set && !World::gait(id, value, false)))
        {
            return pushFailure(L, "no such creature");
        }
        lua_pushnumber(L, value);
        return 1;
    }

    // native.set_max_health(id, max, hp?) -> true | nil, message: a creature's maximum health, and its current health (default: the
    // same share of the new maximum as before).
    int nativeSetMaxHealth(lua_State* L)
    {
        const uint32_t id = checkId(L, 1);
        const lua_Number v = luaL_checknumber(L, 2);
        const bool haveHp = lua_isnumber(L, 3) != 0;
        const lua_Number hp = haveHp ? lua_tonumber(L, 3) : 0;
        const char* error = "no such creature";
        if (!id || !(v >= 1 && v < 1e9) || !(hp > -1e9 && hp < 1e9) ||
            !World::setMaxHealth(id, static_cast<int32_t>(v), haveHp, static_cast<int32_t>(hp), error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }

    int nativeSetGold(lua_State* L)
    {
        const uint32_t id = checkId(L, 1);
        const lua_Number v = luaL_checknumber(L, 2);
        const char* error = "no such hero";
        if (!id || !(v >= 0 && v < 4294967296.0) || !World::setGold(id, static_cast<uint32_t>(v), error))
        {
            return pushFailure(L, error);
        }
        lua_pushboolean(L, 1);
        return 1;
    }


    // The script variables (Gear::Addr::g_scriptVars): 0x24-byte entries, the name (char[0x20]) and the value (int32 at +0x20).
    constexpr size_t kScriptVarSize = 0x24;
    constexpr size_t kScriptVarName = 0x20;

    // Copies up to `max` entries (name, value) into `names` / `values`; the count, or -1 if the vector cannot be read.
    int readScriptVars(char (*names)[kScriptVarName + 1], int32_t* values, int max)
    {
        if (!Gear::Addr::g_scriptVars)
        {
            return -1;
        }
        __try
        {
            uint8_t* begin = Gear::Addr::g_scriptVars.get()[0];
            uint8_t* end = Gear::Addr::g_scriptVars.get()[1];
            if (!begin || end < begin || (end - begin) % kScriptVarSize != 0)
            {
                return begin ? -1 : 0;
            }
            int n = 0;
            for (uint8_t* e = begin; e < end && n < max; e += kScriptVarSize, ++n)
            {
                std::memcpy(names[n], e, kScriptVarName);
                names[n][kScriptVarName] = 0;
                values[n] = *reinterpret_cast<int32_t*>(e + kScriptVarName);
            }
            return n;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return -1;
        }
    }

    // Writes the value of the variable `name`; 1 written, 0 no such variable, -1 the vector cannot be read.
    int writeScriptVar(const char* name, int32_t value)
    {
        if (!Gear::Addr::g_scriptVars)
        {
            return -1;
        }
        __try
        {
            uint8_t* begin = Gear::Addr::g_scriptVars.get()[0];
            uint8_t* end = Gear::Addr::g_scriptVars.get()[1];
            if (!begin || end < begin || (end - begin) % kScriptVarSize != 0)
            {
                return begin ? -1 : 0;
            }
            for (uint8_t* e = begin; e < end; e += kScriptVarSize)
            {
                if (_strnicmp(reinterpret_cast<const char*>(e), name, kScriptVarName) == 0)   // the script compiler keeps names in lower case
                {
                    *reinterpret_cast<int32_t*>(e + kScriptVarName) = value;
                    return 1;
                }
            }
            return 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return -1;
        }
    }

    // native.script_vars([prefix]) -> {name = value} | nil, message: the game's script variables (those whose name starts with prefix,
    // in any case: the script compiler keeps the names in lower case).
    int nativeScriptVars(lua_State* L)
    {
        const char* prefix = luaL_optstring(L, 1, "");
        const size_t plen = std::strlen(prefix);
        constexpr int kMax = 16384;
        auto names = std::make_unique<char[][kScriptVarName + 1]>(kMax);
        auto values = std::make_unique<int32_t[]>(kMax);
        const int n = readScriptVars(names.get(), values.get(), kMax);
        if (n < 0)
        {
            return pushFailure(L, Gear::Addr::g_scriptVars ? "the script variables cannot be read" : "not available in this build");
        }
        lua_createtable(L, 0, n);
        for (int i = 0; i < n; ++i)
        {
            if (names[i][0] && _strnicmp(names[i], prefix, plen) == 0)
            {
                lua_pushinteger(L, values[i]);
                lua_setfield(L, -2, names[i]);
            }
        }
        return 1;
    }

    // native.script_set_var(name, value) -> true | nil, message
    int nativeScriptSetVar(lua_State* L)
    {
        size_t len = 0;
        const char* name = luaL_checklstring(L, 1, &len);
        const auto value = static_cast<int32_t>(luaL_checkinteger(L, 2));
        if (len == 0 || len >= kScriptVarName)
        {
            return pushFailure(L, "bad variable name");
        }
        const int r = writeScriptVar(name, value);
        if (r <= 0)
        {
            return pushFailure(L, r == 0 ? "no such variable" : Gear::Addr::g_scriptVars ? "the script variables cannot be written" : "not available in this build");
        }
        lua_pushboolean(L, 1);
        return 1;
    }

    // The quest table (Gear::Addr::g_questTable): 0x124-byte records, +0 the id, +0x10C the trigger function's place, +0x120 the state.
    constexpr size_t kQuestSize = 0x124;
    constexpr size_t kQuestTrigger = 0x10C;
    constexpr size_t kQuestState = 0x120;
    constexpr uint32_t kQuestSetUp = 1, kQuestStarted = 4;

    // The table index of quest `id` (record 0 is empty), 0 if there is none, -1 if the table cannot be read.
    int questIndex(uint32_t id)
    {
        if (!Gear::Addr::g_questTable || id == 0)
        {
            return Gear::Addr::g_questTable ? 0 : -1;
        }
        __try
        {
            uint8_t* begin = Gear::Addr::g_questTable.get()[0];
            uint8_t* end = Gear::Addr::g_questTable.get()[1];
            if (!begin || end < begin || (end - begin) % kQuestSize != 0)
            {
                return begin ? -1 : 0;
            }
            int i = 0;
            for (uint8_t* q = begin; q < end; q += kQuestSize, ++i)
            {
                if (*reinterpret_cast<uint32_t*>(q) == id)
                {
                    return i;
                }
            }
            return 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return -1;
        }
    }

    uint8_t* questRecord(int index)
    {
        return Gear::Addr::g_questTable.get()[0] + (static_cast<size_t>(index) * kQuestSize);
    }

    // Whether the script function table has a function of this name (the runner compares in any case); -1 if it cannot be read.
    int scriptFunctionExists(const char* name)
    {
        constexpr size_t kFunctionSize = 0x54, kFunctionName = 0x40;
        if (!Gear::Addr::g_scriptFunctions)
        {
            return -1;
        }
        __try
        {
            uint8_t* begin = Gear::Addr::g_scriptFunctions.get()[0];
            uint8_t* end = Gear::Addr::g_scriptFunctions.get()[1];
            if (!begin || end < begin || (end - begin) % kFunctionSize != 0)
            {
                return -1;
            }
            for (uint8_t* e = begin; e < end; e += kFunctionSize)
            {
                if (_strnicmp(reinterpret_cast<const char*>(e), name, kFunctionName) == 0)
                {
                    return 1;
                }
            }
            return 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return -1;
        }
    }

    // Runs a script function by name for the hero, as the game's dialogs do; -1 if it crashed.
    int callScriptFunction(const char* name, void* hero)
    {
        __try
        {
            return Gear::Addr::scriptCallFunction(name, hero, 0) ? 1 : 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return -1;
        }
    }

    // TriggerQuest for quest table index `index`: the trigger function decides (unless `force`), then the quest starts.
    // 1 started, 0 the trigger said no, -1 it crashed.
    int triggerQuest(int index, void* hero, bool force)
    {
        __try
        {
            uint8_t* q = questRecord(index);
            if (!force)
            {
                const int32_t place = *reinterpret_cast<int32_t*>(q + kQuestTrigger);
                bool yes = false;
                if (place > 0)
                {
                    yes = Gear::Addr::scriptRunFunction(place, hero, 0);
                }
                else
                {
                    char name[0x40];
                    std::snprintf(name, sizeof name, "QIS_Trigger%u", *reinterpret_cast<uint32_t*>(q));
                    yes = Gear::Addr::scriptCallFunction(name, hero, 0);
                }
                if (!yes)
                {
                    return 0;
                }
            }
            Gear::Addr::cScriptMachine_startQuest(Gear::Addr::g_scriptMachine.get(), index, hero);
            return 1;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return -1;
        }
    }

    bool scriptCallsAvailable()
    {
        return Gear::Addr::g_questTable && Gear::Addr::scriptRunFunction && Gear::Addr::scriptCallFunction &&
               Gear::Addr::cScriptMachine_startQuest && Gear::Addr::g_scriptMachine;
    }

    // native.script_call(name) -> result (boolean) | nil, message: runs a function of the game's scripts (FunkCode) for the local hero;
    // "no such function" if the function table has none of that name.
    int nativeScriptCall(lua_State* L)
    {
        size_t len = 0;
        const char* name = luaL_checklstring(L, 1, &len);
        if (len == 0 || len >= 0x40)
        {
            return pushFailure(L, "bad function name");
        }
        if (!scriptCallsAvailable())
        {
            return pushFailure(L, "not available in this build");
        }
        void* hero = reinterpret_cast<void*>(World::objectAddress(World::hero()));
        if (!hero)
        {
            return pushFailure(L, "no hero");
        }
        if (scriptFunctionExists(name) == 0)
        {
            return pushFailure(L, "no such function");
        }
        const int r = callScriptFunction(name, hero);
        if (r < 0)
        {
            return pushFailure(L, "the function failed");
        }
        lua_pushboolean(L, r);
        return 1;
    }

    // native.quest_state(id) -> state | nil, message: the quest's state bits (1 set up, 4 started ...).
    int nativeQuestState(lua_State* L)
    {
        const auto id = static_cast<uint32_t>(luaL_checkinteger(L, 1));
        const int index = questIndex(id);
        if (index <= 0)
        {
            return pushFailure(L, index == 0 ? "no such quest" : "the quest table cannot be read");
        }
        lua_pushinteger(L, *reinterpret_cast<uint32_t*>(questRecord(index) + kQuestState));
        return 1;
    }

    // native.quest_start(id, force) -> true | nil, message: TriggerQuest(id) for the local hero (with force without asking the
    // quest's trigger function).
    int nativeQuestStart(lua_State* L)
    {
        const auto id = static_cast<uint32_t>(luaL_checkinteger(L, 1));
        const bool force = lua_toboolean(L, 2) != 0;
        if (!scriptCallsAvailable())
        {
            return pushFailure(L, "not available in this build");
        }
        const int index = questIndex(id);
        if (index <= 0)
        {
            return pushFailure(L, index == 0 ? "no such quest" : "the quest table cannot be read");
        }
        const uint32_t state = *reinterpret_cast<uint32_t*>(questRecord(index) + kQuestState);
        if ((state & kQuestSetUp) == 0)
        {
            return pushFailure(L, "the quest is not set up (SetUpQuest in the start code)");
        }
        if ((state & kQuestStarted) != 0)
        {
            return pushFailure(L, "the quest has started already");
        }
        void* hero = reinterpret_cast<void*>(World::objectAddress(World::hero()));
        if (!hero)
        {
            return pushFailure(L, "no hero");
        }
        const int r = triggerQuest(index, hero, force);
        if (r <= 0)
        {
            return pushFailure(L, r == 0 ? "the quest's trigger condition is not met" : "the quest start failed");
        }
        lua_pushboolean(L, 1);
        return 1;
    }

    void registerWorld(lua_State* L, bool automation)
    {
        static constexpr luaL_Reg kNatives[] = {
            {"master_active", nativeMasterActive},
            {"branch_active", nativeBranchActive},
            {"skillkey_active", nativeSkillKeyActive},
            {"skillslot_active", nativeSkillSlotActive},
            {"cursor_click", nativeCursorClick},
            {"left_held", nativeLeftHeld},
            {"bonus_active", nativeBonusActive},
            {"effect_active", nativeEffectActive},
            {"damage_active", nativeDamageActive},
            {"creature_ability_active", nativeCreatureAbilityActive},
            {"route_active", nativeRouteActive},
            {"motion_active", nativeMotionActive},
            {"motion_speed_active", nativeMotionSpeedActive},
            {"effect_start_active", nativeEffectStartActive},
            {"creature_learn", nativeCreatureLearn},
            {"creature_forget", nativeCreatureForget},
            {"item_use_active", nativeItemUseActive},
            {"portal_list_active", nativePortalListActive},
            {"equip_active", nativeEquipActive},
            {"take_equip", nativeTakeEquip},
            {"portals", nativePortals},
            {"script_vars", nativeScriptVars},
            {"script_set_var", nativeScriptSetVar},
            {"script_call", nativeScriptCall},
            {"quest_state", nativeQuestState},
            {"quest_start", nativeQuestStart},
            {"open_teleporter", nativeOpenTeleporter},
            {"show_text", nativeShowText},
            {"creature_effect", nativeCreatureEffect},
            {"creature_effects", nativeCreatureEffects},
            {"creature_add_effect", nativeCreatureAddEffect},
            {"creature_remove_effect", nativeCreatureRemoveEffect},
            {"creature_raise", nativeCreatureRaise},
            {"kill_recorded_active", nativeKillRecordedActive},
            {"potion_pick_active", nativePotionPickActive},
            {"usable_active", nativeUsableActive},
            {"pfx_define", nativePfxDefine},
            {"pfx_undefine", nativePfxUndefine},
            {"pfx_watch", nativePfxWatch},
            {"pfx_stats", nativePfxStats},
            {"pfx_emitter_define", nativePfxEmitterDefine},
            {"pfx_emitter_undefine", nativePfxEmitterUndefine},
            {"pfx_emit", nativePfxEmit},
            {"itemfx_set", nativeItemFxSet},
            {"itemfx_pump", nativeItemFxPump},
            {"itemfx_stats", nativeItemFxStats},
            {"itemfx_debug", nativeItemFxDebug},
            {"pfx_attach", nativePfxAttach},
            {"pfx_detach", nativePfxDetach},
            {"pfx_attached", nativePfxAttached},
            {"pfx_emitter_stats", nativePfxEmitterStats},
            {"zone_create", nativeZoneCreate},
            {"zone_cancel", nativeZoneCancel},
            {"zone_clear", nativeZoneClear},
            {"zone_list", nativeZoneList},
            {"zone_stats", nativeZoneStats},
            {"zone_pending", nativeZonePending},
            {"zone_take_intents", nativeZoneTakeIntents},
            {"zone_apply_hit", nativeZoneApplyHit},
            {"force", nativeForce},
            {"object_owner", nativeObjectOwner},
            {"body_create", nativeBodyCreate},
            {"body_setup", nativeBodySetup},
            {"sentry_create", nativeSentryCreate},
            {"sentry_cancel", nativeSentryCancel},
            {"sentry_list", nativeSentryList},
            {"alias_create", nativeAliasCreate},
            {"alias_remove", nativeAliasRemove},
            {"alias_link", nativeAliasLink},
            {"linked_spell", nativeLinkedSpell},
            {"alias_clear", nativeAliasClear},
            {"alias_list", nativeAliasList},
            {"hero_record", nativeHeroRecord},
            {"hero_record_set", nativeHeroRecordSet},
            {"text_add", nativeTextAdd},
            {"text_key", nativeTextKey},
            {"text_key_of", nativeTextKeyOf},
            {"name_text", nativeNameText},
            {"set_name_text", nativeSetNameText},
            {"clock", nativeClock},
            {"texture_image", nativeTextureImage},
            {"texture_names", nativeTextureNames},
            {"world_cursor", nativeWorldCursor},
            {"art_in_flight", nativeArtInFlight},
            {"item_define_type", nativeItemDefineType},
            {"item_copy_words", nativeItemCopyWords},
            {"item_set_size", nativeItemSetSize},
        {"item_set_values", nativeItemSetValues},
        {"item_set_model", nativeItemSetModel},
            {"item_type_texture", nativeItemTypeTexture},
            {"item_record", nativeItemRecord},
            {"item_use", nativeItemUse},
            {"text_set", nativeTextSet},
            {"model_motion", nativeModelMotion},
            {"model_set_motion", nativeModelSetMotion},
            {"model_has_motion", nativeModelHasMotion},
            {"combat_constant_active", nativeCombatConstantActive},
            {"site_hooks", nativeSiteHooks},
            {"engine_free_slot", nativeEngineFreeSlot},
            {"engine_level_factor_start", nativeEngineLevelFactorStart},
            {"engine_level_factor_result", nativeEngineLevelFactorResult},
            {"hero", nativeHero},
            {"world_changes", nativeWorldChanges},
            {"object", nativeObject},
            {"object_read", nativeObjectRead},
            {"hero_count", nativeHeroCount},
            {"creatures_near", nativeCreaturesNear},
            {"spawn", nativeSpawn},
            {"created_active", nativeCreatedActive},
            {"created_suppress", nativeCreatedSuppress},
            {"take_created", nativeTakeCreated},
            {"teleport", nativeTeleport},
            {"remove", nativeRemove},
            {"set_health", nativeSetHealth},
            {"copy_allegiance", nativeCopyAllegiance},
            {"copy_stats", nativeCopyStats},
            {"set_level", nativeSetLevel},
            {"set_pet", nativeSetPet},
            {"set_tint", nativeSetTint},
            {"set_talk", nativeSetTalk},
            {"set_temporary", nativeSetTemporary},
            {"is_temporary", nativeIsTemporary},
            {"clear_temporary", nativeClearTemporary},
            {"set_texture", nativeSetTexture},
            {"clear_pets", nativeClearPets},
            {"set_model", nativeSetModel},
            {"model_of", nativeModelOf},
            {"set_max_health", nativeSetMaxHealth},
            {"set_gold", nativeSetGold},
            {"gait", nativeGait},
            {"allegiance", nativeAllegiance},
            {"carry", nativeCarry},
            {"set_allegiance", nativeSetAllegiance},
            {"flag_word", nativeFlagWord},
            {"set_flag_word", nativeSetFlagWord},
            {nullptr, nullptr},
        };
        setFunctions(L, kNatives);
        (void)automation;
    }
}
