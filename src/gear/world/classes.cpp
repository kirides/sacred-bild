#include "memfault.h"
#include "classes.h"
#include "log.h"
#include "lua_host.h"
#include "world.h"
#include "engine/gear_addr.h"
#include "patch.h"

#include <windows.h>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <intrin.h>

namespace
{
    using namespace Gear;

    constexpr uintptr_t kType = 0x10, kArtInFlight = 0x120, kAction = 0x150, kStats = 0x3A8;
    constexpr uintptr_t kAbilities = kStats + 0x102;                    // vector {begin, end, capacity} of 0x16-byte entries
    constexpr uintptr_t kAbilityKind = 0, kAbilityId = 4, kAbilityLevel = 6, kAbilitySize = 0x16;
    constexpr uintptr_t kModels = 0x48, kModelsEnd = 0x4C;              // the model manager's model records (0x4AA bytes)
    constexpr uintptr_t kModelSize = 0x4AA, kModelSlots = 0x70;
    constexpr uintptr_t kTypeNames = 0x37, kTypeSize = 0x80;            // the type manager's 0x80-byte records, the model name at +0x37

    std::atomic<bool> g_routeActive{false}, g_motionActive{false};
    std::atomic<bool> g_speedActive{false}, g_effectStartActive{false};
    std::atomic<unsigned> g_routeCalls{0}, g_motionCalls{0};

    decltype(Addr::cCreature_classOf)::Ptr g_origClassOf = nullptr;
    decltype(Addr::cCreature_playMotion)::Ptr g_origPlayMotion = nullptr;
    decltype(Addr::cStats_addEffect)::Ptr g_origAddEffect = nullptr;
    decltype(Addr::cObject3D_loadModel)::Ptr g_origLoadModel = nullptr;
    template <class T>
    bool readAt(uintptr_t base, uintptr_t offset, T& out)
    {
        __try
        {
            std::memcpy(&out, reinterpret_cast<const void*>(base + offset), sizeof(T));
            return true;
        }
        __except (Gear::isMemoryFault(GetExceptionCode()) ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH)
        {
            return false;
        }
    }

    bool isHeroType(uint32_t type)
    {
        return type >= 1 && type <= 9;
    }


    // Creatures with a model of their own: object id -> the model's type and the type the creature had when it was set (a stale id of another
    // savegame's creature does not match).
    struct OwnModel
    {
        uint32_t model = 0, own = 0;
    };
    std::mutex g_ownLock;
    std::unordered_map<uint32_t, OwnModel> g_own;
    std::atomic<bool> g_ownAny{false};

    // The type to show for the object, 0 if it has no model of its own.
    uint32_t modelFor(uintptr_t object)
    {
        uint32_t id = 0, type = 0;
        if (!readAt(object, 0x0C, id) || !readAt(object, kType, type))
        {
            return 0;
        }
        std::lock_guard<std::mutex> lock(g_ownLock);
        const auto it = g_own.find(id);
        return it != g_own.end() && it->second.own == type ? it->second.model : 0;
    }

    // Puts the object's type field away for the length of a scope and writes the model's type in.
    thread_local int t_swap = 0;
    struct TypeSwap
    {
        uintptr_t object = 0;
        uint32_t saved = 0;
        explicit TypeSwap(void* creature)
        {
            if (!creature || !g_ownAny.load(std::memory_order_relaxed))
            {
                return;
            }
            const uint32_t model = modelFor(reinterpret_cast<uintptr_t>(creature));
            if (model && readAt(reinterpret_cast<uintptr_t>(creature), kType, saved))
            {
                object = reinterpret_cast<uintptr_t>(creature);
                std::memcpy(reinterpret_cast<void*>(object + kType), &model, 4);
                t_swap++;
            }
        }
        ~TypeSwap()
        {
            if (object)
            {
                std::memcpy(reinterpret_cast<void*>(object + kType), &saved, 4);
                t_swap--;
            }
        }
        TypeSwap(const TypeSwap&) = delete;
        TypeSwap& operator=(const TypeSwap&) = delete;
    };

    // The creature update picks clips by the type's model name without going through the object's type (follow-up attacks, the
    // battle stance), and must not see another type (the class logic reads it): only its clip lookups are renamed.
    struct NameAlias
    {
        const char* from = nullptr;
        const char* to = nullptr;
    };
    thread_local NameAlias t_alias;

    const char* modelName(uint32_t type)
    {
        void* manager = Addr::g_pTypeManager && Addr::cTypeManager_modelName ? *reinterpret_cast<void**>(Addr::g_pTypeManager.address) : nullptr;
        return manager ? Addr::cTypeManager_modelName(manager, type) : nullptr;
    }

    struct AliasScope
    {
        NameAlias previous;
        explicit AliasScope(void* creature) : previous(t_alias)
        {
            if (!creature || !g_ownAny.load(std::memory_order_relaxed))
            {
                return;
            }
            uint32_t type = 0;
            const uint32_t model = modelFor(reinterpret_cast<uintptr_t>(creature));
            if (model && readAt(reinterpret_cast<uintptr_t>(creature), kType, type))
            {
                const char* from = modelName(type);
                const char* to = modelName(model);
                t_alias = {from, to};
            }
            else
            {
                t_alias = {};
            }
        }
        ~AliasScope() { t_alias = previous; }
        AliasScope(const AliasScope&) = delete;
        AliasScope& operator=(const AliasScope&) = delete;
    };

    decltype(Addr::cCreature_update)::Ptr g_origUpdate = nullptr;
    void __fastcall hookUpdate(void* creature, void* edx, uint32_t flag)
    {
        AliasScope alias(creature);
        g_origUpdate(creature, edx, flag);
    }
    decltype(Addr::cCreature_playAnim)::Ptr g_origCreatureAnim = nullptr;
    uint32_t __fastcall hookCreatureAnim(void* creature, void* edx, uint32_t motion, float a, uint32_t b)
    {
        AliasScope alias(creature);
        return g_origCreatureAnim(creature, edx, motion, a, b);
    }

    // A hero's armor, hood and hair are meshes for the hero's own skeleton: on another body only what it holds in its hands is shown.
    decltype(Addr::cCreature_showEquipment)::Ptr g_origShowEquipment = nullptr;
    uint32_t __fastcall hookShowEquipment(void* creature, void* edx, uint32_t slot)
    {
        constexpr uint32_t kWeaponSlot = 12, kOffHandSlot = 13;
        const uint32_t s = slot & 0xFFFF;
        if (s != kWeaponSlot && s != kOffHandSlot && g_ownAny.load(std::memory_order_relaxed) &&
            modelFor(reinterpret_cast<uintptr_t>(creature)))
        {
            return 0;
        }
        return g_origShowEquipment(creature, edx, slot);
    }

    // The game's own portraits are picked by the creature's type: a creature with another model gets that model's, where the
    // game has one (0 = none), its own otherwise.
    uint32_t __stdcall portraitFor(void* creature, uint32_t type)
    {
        using Image = uint32_t(__stdcall*)(uint32_t);
        const Image image = reinterpret_cast<Image>(Addr::creaturePortraitImage);
        if (g_ownAny.load(std::memory_order_relaxed) && creature && image(type))
        {
            if (const uint32_t model = modelFor(reinterpret_cast<uintptr_t>(creature)))
            {
                if (const uint32_t other = image(model))
                {
                    return other;
                }
            }
        }
        return image(type);
    }

    // Stand in for `call creaturePortraitImage` (stdcall, one argument) and hand the creature on.
    __declspec(naked) void heroPortraitThunk()
    {
        __asm
        {
            mov eax, [esp + 0x20]
            push dword ptr [esp + 4]
            push eax
            call portraitFor
            ret 4
        }
    }
    __declspec(naked) void partyPortraitThunk()
    {
        __asm
        {
            push dword ptr [esp + 4]
            push edi
            call portraitFor
            ret 4
        }
    }

    bool reloadModel(uintptr_t address)
    {
        uint32_t flags = 0;
        if (!readAt(address, 0x14, flags))
        {
            return false;
        }
        if (!(flags >> 26 & 1))
        {
            return true;
        }
        __try
        {
            // Through the object's own virtual: a hero's takes the equipment off and puts it on the new mesh (the plain
            // cObject3D load leaves it floating where the hero stood).
            using Load = uint32_t(__fastcall*)(void*, void*, uint32_t);
            constexpr size_t kLoadModelSlot = 0x28 / sizeof(void*);
            void* object = reinterpret_cast<void*>(address);
            const Load load = reinterpret_cast<Load>((*reinterpret_cast<void***>(object))[kLoadModelSlot]);
            load(object, nullptr, 0);
            load(object, nullptr, 1);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    // Starting a clip for a spell or combat art (0x593770) and cObject3D::playAnim: they pick the clip by the object's type too.
    decltype(Addr::cCreature_playMotionArt)::Ptr g_origPlayArt = nullptr;
    uint32_t __fastcall hookPlayArt(void* creature, void* edx, uint32_t motion, float a, uint32_t b)
    {
        TypeSwap swap(creature);
        return g_origPlayArt(creature, edx, motion, a, b);
    }
    decltype(Addr::cObject3D_playAnim)::Ptr g_origPlayAnim = nullptr;
    uint32_t __fastcall hookPlayAnim(void* object, void* edx, uint32_t motion, float a, uint32_t b)
    {
        TypeSwap swap(object);
        return g_origPlayAnim(object, edx, motion, a, b);
    }

    // The motion slots of a model (Models.tmp): per action one slot for each weapon style (bare, one handed, two handed, axe, staff,
    // dagger, throwing, bow, two weapons, one and two handed blade, whip, crossbow); attacks have five slots a style. A hero asks for the
    // slot of its weapon, which a creature's body mostly has no clip for: it then stands frozen or cannot walk at all. The substitutes
    // keep the action: the same action one handed, bare handed, any style of it, then the closest other action.
    size_t motionSubstitutes(uint32_t motion, uint32_t (&out)[64])
    {
        size_t n = 0;
        const auto add = [&](uint32_t m) { if (m != motion && n < 64) out[n++] = m; };
        const auto group = [&](uint32_t first) {
            add(first + 1);
            add(first);
            for (uint32_t i = 2; i < 13; i++) add(first + i);
        };
        constexpr uint32_t kIdle = 1, kFightIdle = 14, kWalk = 27, kRun = 40, kDefend = 53, kAttack = 79, kAttackEnd = 144;
        if (motion >= kIdle && motion < kFightIdle) { group(kIdle); group(kFightIdle); }
        else if (motion >= kFightIdle && motion < kWalk) { group(kFightIdle); group(kIdle); }
        else if (motion >= kWalk && motion < kRun) { group(kWalk); group(kRun); }
        else if (motion >= kRun && motion < kDefend) { group(kRun); group(kWalk); }
        else if (motion >= kDefend && motion < kDefend + 13) { group(kDefend); group(kFightIdle); group(kIdle); }
        else if (motion >= kAttack)
        {
            if (motion < kAttackEnd)
            {
                const uint32_t variant = (motion - kAttack) % 5;
                add(kAttack + 5 + variant);
                add(kAttack + variant);
            }
            for (uint32_t m = kAttack; m < kAttack + 20; m++) add(m);
            for (uint32_t m = kAttack + 20; m < kAttackEnd; m += 5) add(m);
        }
        return n;
    }

    decltype(Addr::cModelManager_getMotion)::Ptr g_origGetMotion = nullptr;
    uint32_t* __fastcall hookGetMotion(void* manager, void* edx, uint32_t* out, const char* name, uint32_t motion)
    {
        const bool aliased = t_alias.from && t_alias.to && name && std::strcmp(name, t_alias.from) == 0;
        if (aliased)
        {
            name = t_alias.to;
        }
        // Another body keeps its normal stance in a fight: motion slots 14..26 are the battle stances, 1..13 the idle ones.
        if ((t_swap || aliased) && motion >= 14 && motion < 27)
        {
            motion -= 13;
        }
        uint32_t* r = g_origGetMotion(manager, edx, out, name, motion);
        if ((t_swap || aliased) && out && !out[3] && motion < 0x100)
        {
            uint32_t other[64];
            const size_t n = motionSubstitutes(motion, other);
            for (size_t i = 0; i < n && !out[3]; i++)
            {
                r = g_origGetMotion(manager, edx, out, name, other[i]);
            }
            if (!out[3])
            {
                r = g_origGetMotion(manager, edx, out, name, motion);   // nothing fits: the engine's own answer
            }
        }
        return r;
    }

    uint32_t __fastcall hookLoadModel(void* object, void* edx, uint32_t load)
    {
        if (!load)
        {
            // Freeing never reads the type.
            return g_origLoadModel(object, edx, load);
        }
        TypeSwap swap(object);
        return g_origLoadModel(object, edx, load);
    }

    // The class (1..9, what classOf returns) that runs the art in flight, from the mods; the engine's own where none answers.
    int __fastcall hookClassOf(void* creature, void* edx)
    {
        const int vanilla = g_origClassOf(creature, edx);
        if (!g_routeActive.load(std::memory_order_relaxed) || !creature)
        {
            return vanilla;
        }
        uint32_t type = 0;
        uint16_t art = 0;
        if (!readAt(reinterpret_cast<uintptr_t>(creature), kType, type) || !isHeroType(type) ||
            !readAt(reinterpret_cast<uintptr_t>(creature), kArtInFlight, art))
        {
            return vanilla;
        }
        if (art < 100)
        {
            return vanilla;
        }
        uint16_t action = 0;
        readAt(reinterpret_cast<uintptr_t>(creature), kAction, action);
        g_routeCalls.fetch_add(1, std::memory_order_relaxed);
        if (g_routeCalls.load() < 400)
        {
        }
        int answer = 0;
        uint32_t id = 0;
        readAt(reinterpret_cast<uintptr_t>(creature), 0x0C, id);
        if (LuaHost::abilityRoute(static_cast<int>(type), art, vanilla, action, id, answer) == LuaHost::Answer::Value && answer >= 1 && answer <= 9)
        {
            return answer;
        }
        return vanilla;
    }

    // `a` is the blend time, `c` the playback speed of the clip (the handlers pass cast or attack speed / 100, many arts a
    // constant); the engine measures the action's progress in the clip's own length, so its mid-clip steps follow.
    void __fastcall hookPlayMotion(void* creature, void* edx, int slot, float a, float b, float c)
    {
        const bool select = g_motionActive.load(std::memory_order_relaxed);
        const bool speed = g_speedActive.load(std::memory_order_relaxed);
        if ((select || speed) && creature)
        {
            uint32_t type = 0, id = 0;
            if (readAt(reinterpret_cast<uintptr_t>(creature), kType, type) && isHeroType(type))
            {
                g_motionCalls.fetch_add(1, std::memory_order_relaxed);
                readAt(reinterpret_cast<uintptr_t>(creature), 0x0C, id);
                int answer = 0;
                if (select && LuaHost::motionSelect(static_cast<int>(type), slot, id, answer) == LuaHost::Answer::Value && answer >= 0 && answer < 256)
                {
                    slot = answer;
                }
                float factor = 1.0f;
                if (speed && LuaHost::motionSpeed(static_cast<int>(type), slot, id, c, factor) == LuaHost::Answer::Value && factor >= 0.05f &&
                    factor <= 20.0f)
                {
                    c *= factor;
                }
            }
        }
        TypeSwap swap(creature);
        g_origPlayMotion(creature, edx, slot, a, b, c);
    }

    // The narrow arguments of the engine's function are declared as whole dwords (cStats_addEffect): their upper bits are kept.
    uint32_t __fastcall hookAddEffect(void* stats, void* edx, uint32_t type, int32_t a, float value, float seconds, uint32_t source,
                                      uint32_t send, uint32_t c, uint32_t d)
    {
        // What came over the network was already asked about on the sender's computer.
        if (g_effectStartActive.load(std::memory_order_relaxed) && stats &&
            (!Addr::netAddEffectCall || reinterpret_cast<uintptr_t>(_ReturnAddress()) != Addr::netAddEffectCall + 5))
        {
            uintptr_t object = 0;
            uint32_t id = 0;
            if (readAt(reinterpret_cast<uintptr_t>(stats), 4, object) && object && readAt(object, 0x0C, id))
            {
                float v = value, s = seconds;
                if (LuaHost::effectStart(id, static_cast<int>(type), static_cast<int>(source & 0xFFFF), v, s) == LuaHost::Answer::Value &&
                    std::isfinite(v) && std::isfinite(s) && s >= 0.0f)
                {
                    value = v;
                    seconds = s;
                }
            }
        }
        return g_origAddEffect(stats, edx, type, a, value, seconds, source, send, c, d);
    }

    // The hero object for id 1..16, a live creature with a hero type.
    uintptr_t heroObject(uint32_t id)
    {
        if (id < 1 || id > 16)
        {
            return 0;
        }
        const uintptr_t o = World::objectAddress(id);
        uint32_t type = 0;
        return o && readAt(o, kType, type) && isHeroType(type) ? o : 0;
    }

    struct Range
    {
        uintptr_t begin = 0, end = 0, capacity = 0;
    };

    bool abilityRange(uintptr_t hero, Range& range)
    {
        return readAt(hero, kAbilities, range) && range.begin && range.end >= range.begin &&
               range.end - range.begin <= kAbilitySize * 1024 && (range.end - range.begin) % kAbilitySize == 0;
    }

    // The group of an ability's entry, the engine's own numbers: its cooldown is shared by the entries of the same group.
    constexpr uint32_t kKindSpell = 1, kKindArt = 2;
    uint32_t kindOf(uint32_t ability)
    {
        return ability >= 1000 ? kKindArt : kKindSpell;
    }

    // The engine's learn function takes the 0x16-byte entry by value (six dwords on the stack).
    using Entry = Gear::Addr::LearnEntry;

    // The model record of a creature type: found by the model name in the type record (compared without case).
    uintptr_t modelRecord(uint32_t type)
    {
        if (!Addr::g_pTypeManager || !Addr::g_pModelManager)
        {
            return 0;
        }
        const uintptr_t types = reinterpret_cast<uintptr_t>(*reinterpret_cast<void**>(Addr::g_pTypeManager.address));
        const uintptr_t models = reinterpret_cast<uintptr_t>(*reinterpret_cast<void**>(Addr::g_pModelManager.address));
        if (!types || !models || type == 0 || type >= 0x7E60)
        {
            return 0;
        }
        char name[0x80] = {};
        __try
        {
            const char* source = reinterpret_cast<const char*>(types + kTypeNames + type * kTypeSize);
            strncpy_s(name, source, 0x3F);
            name[0x3F] = 0;
            uintptr_t begin = 0, end = 0;
            std::memcpy(&begin, reinterpret_cast<const void*>(models + kModels), 4);
            std::memcpy(&end, reinterpret_cast<const void*>(models + kModelsEnd), 4);
            if (!begin || end <= begin || !name[0])
            {
                return 0;
            }
            for (uintptr_t r = begin; r + kModelSize <= end; r += kModelSize)
            {
                if (_stricmp(reinterpret_cast<const char*>(r), name) == 0)
                {
                    return r;
                }
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
        return 0;
    }
}

bool Classes::install()
{
    if (!Addr::cCreature_classOf || !Addr::cCreature_playMotion)
    {
        LOG("Classes: the class and motion code was not found: no ability.route / motion.select");
        return false;
    }
    bool ok = Patch::hook(g_origClassOf, Addr::cCreature_classOf, hookClassOf, "cCreature_classOf");
    ok = Patch::hook(g_origPlayMotion, Addr::cCreature_playMotion, hookPlayMotion, "cCreature_playMotion") && ok;
    if (Addr::cStats_addEffect)
    {
        ok = Patch::hook(g_origAddEffect, Addr::cStats_addEffect, hookAddEffect, "cStats_addEffect") && ok;
    }
    if (Addr::cObject3D_loadModel)
    {
        ok = Patch::hook(g_origLoadModel, Addr::cObject3D_loadModel, hookLoadModel, "cObject3D_loadModel") && ok;
    }
    if (Addr::creaturePortraitImage && Addr::heroPortraitCall) ok = Patch::redirectCall(Addr::heroPortraitCall, reinterpret_cast<const void*>(heroPortraitThunk)) && ok;
    if (Addr::creaturePortraitImage && Addr::partyPortraitCall) ok = Patch::redirectCall(Addr::partyPortraitCall, reinterpret_cast<const void*>(partyPortraitThunk)) && ok;
    if (Addr::cCreature_update) ok = Patch::hook(g_origUpdate, Addr::cCreature_update, hookUpdate, "cCreature_update") && ok;
    if (Addr::cCreature_playAnim) ok = Patch::hook(g_origCreatureAnim, Addr::cCreature_playAnim, hookCreatureAnim, "cCreature_playAnim") && ok;
    if (Addr::cCreature_showEquipment) ok = Patch::hook(g_origShowEquipment, Addr::cCreature_showEquipment, hookShowEquipment, "cCreature_showEquipment") && ok;
    if (Addr::cCreature_playMotionArt) ok = Patch::hook(g_origPlayArt, Addr::cCreature_playMotionArt, hookPlayArt, "cCreature_playMotionArt") && ok;
    if (Addr::cObject3D_playAnim) ok = Patch::hook(g_origPlayAnim, Addr::cObject3D_playAnim, hookPlayAnim, "cObject3D_playAnim") && ok;
    if (Addr::cModelManager_getMotion) ok = Patch::hook(g_origGetMotion, Addr::cModelManager_getMotion, hookGetMotion, "cModelManager_getMotion") && ok;
    ok = installAliases() && ok;
    ok = installModModels() && ok;
    return ok;
}

void Classes::setMotionSpeedActive(bool active)
{
    g_speedActive.store(active);
}

void Classes::setEffectStartActive(bool active)
{
    g_effectStartActive.store(active);
}

void Classes::addEffectUnasked(void* stats, uint32_t type, float value, float seconds, uint32_t source)
{
    const auto add = g_origAddEffect ? g_origAddEffect : Addr::cStats_addEffect.ptr();
    add(stats, nullptr, type, 0, value, seconds, source, 0, 0, 0);
}

void Classes::setRouteActive(bool active)
{
    g_routeActive.store(active);
}

void Classes::setMotionActive(bool active)
{
    g_motionActive.store(active);
}

bool Classes::learn(uint32_t id, uint32_t ability, uint32_t level, const char*& error)
{
    const uintptr_t hero = heroObject(id);
    if (!hero)
    {
        error = "not a hero";
        return false;
    }
    if (!Addr::cStats_learnAbility)
    {
        error = "the game's learn function was not found";
        return false;
    }
    if (ability == 0 || ability > 0xFFFF)
    {
        error = "an ability id is 1..65535";
        return false;
    }
    Range range;
    if (!abilityRange(hero, range))
    {
        error = "the hero has no abilities vector";
        return false;
    }
    for (uintptr_t e = range.begin; e + kAbilitySize <= range.end; e += kAbilitySize)
    {
        uint16_t known = 0;
        if (readAt(e, kAbilityId, known) && known == ability)
        {
            error = "the hero knows it already";
            return false;
        }
    }
    Entry entry = {};
    const uint32_t kind = kindOf(ability);
    std::memcpy(entry.bytes + kAbilityKind, &kind, 4);
    const uint16_t shortId = static_cast<uint16_t>(ability);
    std::memcpy(entry.bytes + kAbilityId, &shortId, 2);
    entry.bytes[kAbilityLevel] = static_cast<uint8_t>(level ? level : 1);
    __try
    {
        Addr::cStats_learnAbility(reinterpret_cast<void*>(hero + kStats), entry);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        error = "the game faulted on the learn function";
        return false;
    }
    return true;
}

void Classes::repairKinds()
{
    for (uint32_t id = 1; id <= 16; ++id)
    {
        const uintptr_t hero = heroObject(id);
        Range range;
        if (!hero || !abilityRange(hero, range))
        {
            continue;
        }
        unsigned repaired = 0;
        for (uintptr_t e = range.begin; e + kAbilitySize <= range.end; e += kAbilitySize)
        {
            uint16_t ability = 0;
            uint32_t kind = 0;
            if (!readAt(e, kAbilityId, ability) || !ability || !readAt(e, kAbilityKind, kind))
            {
                continue;
            }
            // only the exact swap the old learn() wrote; any other number is left alone
            const uint32_t right = kindOf(ability);
            if (kind == (right == kKindArt ? kKindSpell : kKindArt))
            {
                __try
                {
                    std::memcpy(reinterpret_cast<void*>(e + kAbilityKind), &right, 4);
                    ++repaired;
                }
                __except (EXCEPTION_EXECUTE_HANDLER)
                {
                }
            }
        }
        if (repaired)
        {
            LOG("Classes: hero {}: {} learned arts and spells moved to their own group", id, repaired);
        }
    }
}

bool Classes::raise(uint32_t id, uint32_t ability, uint32_t levels, const char*& error)
{
    const uintptr_t hero = heroObject(id);
    if (!hero)
    {
        error = "not a hero";
        return false;
    }
    if (!Addr::cStats_abilityIndex || !Addr::cStats_raiseAbility)
    {
        error = "the game's level raise function was not found";
        return false;
    }
    if (ability == 0 || ability > 0xFFFF || levels == 0 || levels > 0xFF)
    {
        error = "an ability id is 1..65535 and the levels 1..255";
        return false;
    }
    Range range;
    if (!abilityRange(hero, range))
    {
        error = "the hero has no abilities vector";
        return false;
    }
    __try
    {
        void* stats = reinterpret_cast<void*>(hero + kStats);
        const uint32_t index = Addr::cStats_abilityIndex(stats, static_cast<int>(ability)) & 0xFFFF;
        if (index >= (range.end - range.begin) / kAbilitySize)
        {
            error = "the hero does not know it";
            return false;
        }
        if ((Addr::cStats_raiseAbility(stats, index, levels, 1, 0) & 0xFF) == 0)
        {
            error = "the level would pass 255";
            return false;
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        error = "the game faulted on the level raise function";
        return false;
    }
    return true;
}

bool Classes::forget(uint32_t id, uint32_t ability, const char*& error)
{
    const uintptr_t hero = heroObject(id);
    if (!hero)
    {
        error = "not a hero";
        return false;
    }
    Range range;
    if (!abilityRange(hero, range))
    {
        error = "the hero has no abilities vector";
        return false;
    }
    __try
    {
        for (uintptr_t e = range.begin; e + kAbilitySize <= range.end; e += kAbilitySize)
        {
            uint16_t known = 0;
            std::memcpy(&known, reinterpret_cast<const void*>(e + kAbilityId), 2);
            if (known == ability)
            {
                std::memmove(reinterpret_cast<void*>(e), reinterpret_cast<const void*>(e + kAbilitySize), range.end - e - kAbilitySize);
                const uintptr_t end = range.end - kAbilitySize;
                std::memcpy(reinterpret_cast<void*>(hero + kAbilities + 4), &end, 4);
                return true;
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        error = "the game's memory faulted";
        return false;
    }
    error = "the hero does not know it";
    return false;
}

bool Classes::setModel(uint32_t id, uint32_t model, const char*& error)
{
    World::Object o;
    const uintptr_t address = World::objectAddress(id);
    if (!address || !World::object(id, o) || !o.creature)
    {
        error = "no such creature";
        return false;
    }
    if (!g_origLoadModel || !Addr::cObject3D_loadModel)
    {
        error = "the model loader was not found";
        return false;
    }
    if (model >= 0x7E60 || (model && !modelRecord(model)))
    {
        error = "no model of that type";
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(g_ownLock);
        if (model && model != o.type)
        {
            g_own[id] = {model, o.type};
            g_ownAny.store(true);
        }
        else
        {
            g_own.erase(id);
        }
    }
    // Load the mesh again if it is loaded now (the clips follow with the next motion the creature starts).
    if (!reloadModel(address))
    {
        error = "the game's memory faulted";
        return false;
    }
    return true;
}

uint32_t Classes::modelOf(uint32_t id)
{
    std::lock_guard<std::mutex> lock(g_ownLock);
    const auto it = g_own.find(id);
    return it != g_own.end() ? it->second.model : 0;
}

void Classes::clearModels()
{
    std::lock_guard<std::mutex> lock(g_ownLock);
    g_own.clear();
}

int Classes::motionRecord(uint32_t type, uint32_t slot)
{
    const uintptr_t model = modelRecord(type);
    uint32_t record = 0;
    if (!model || slot > 255 || !readAt(model, kModelSlots + slot * 4, record))
    {
        return -1;
    }
    return static_cast<int>(record);
}

bool Classes::setMotionRecord(uint32_t type, uint32_t slot, uint32_t record)
{
    const uintptr_t model = modelRecord(type);
    if (!model || slot > 255)
    {
        return false;
    }
    __try
    {
        std::memcpy(reinterpret_cast<void*>(model + kModelSlots + slot * 4), &record, 4);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

int Classes::hasMotion(uint32_t type, uint32_t slot)
{
    const int record = motionRecord(type, slot);
    if (record < 0)
    {
        return -1;
    }
    return record != 0 ? 1 : 0;
}
