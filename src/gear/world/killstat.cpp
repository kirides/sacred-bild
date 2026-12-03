#include "killstat.h"
#include "log.h"
#include "lua_host.h"
#include "party.h"
#include "engine/gear_addr.h"
#include "patch.h"

#include <atomic>
#include <cstdint>
#include <cstring>

namespace
{
    using namespace Gear;

    decltype(Addr::cKillStat_record)::Ptr g_orig = nullptr;
    std::atomic<bool> g_active{false};

    // The engine's function takes 17 stack words after `this`; the first is the record id (the index into the per-id counters when it is
    // below 0x300). The hook passes all of them on untouched.
    void __fastcall hookRecord(void* self, void* edx, uint32_t id, uint32_t a3, uint32_t a4, uint32_t a5, uint32_t a6, uint32_t a7, uint32_t a8,
                               uint32_t a9, uint32_t a10, uint32_t a11, uint32_t a12, uint32_t a13, uint32_t a14, uint32_t a15, uint32_t a16,
                               uint32_t a17, uint32_t a18)
    {
        g_orig(self, edx, id, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18);
        if (g_active.load(std::memory_order_relaxed))
        {
            LuaHost::killRecorded(id);
        }
    }

    int __cdecl partyKill(uintptr_t killer)
    {
        return Party::creditsKill(killer) ? 1 : 0;
    }

    // Replaces the `jne skip` (6 bytes) after `cmp leader, localId`: equal goes on to the record as before; otherwise the party is
    // asked. EAX, ECX and the flags are not used past either destination, pushad keeps the registers.
    void installCredit()
    {
        const uintptr_t site = Addr::killCreditBranch;
        if (!site)
        {
            return;
        }
        const uint8_t* b = reinterpret_cast<const uint8_t*>(site);
        if (b[0] != 0x0F || b[1] != 0x85)
        {
            LOG("Kill credit: the code at {:08x} is not the expected jne: companion kills are not recorded", site);
            return;
        }
        int32_t rel = 0;
        std::memcpy(&rel, b + 2, 4);
        const uintptr_t cont = site + 6, skip = cont + rel;
        auto* code = static_cast<uint8_t*>(VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        if (!code)
        {
            return;
        }
        size_t n = 0;
        const auto emit = [&](std::initializer_list<uint8_t> bytes) { for (uint8_t v : bytes) { code[n++] = v; } };
        const auto word = [&](uintptr_t v) { const uint32_t w = static_cast<uint32_t>(v); std::memcpy(code + n, &w, 4); n += 4; };
        const auto rel32 = [&](uintptr_t to) { word(to - (reinterpret_cast<uintptr_t>(code) + n + 4)); };
        emit({0x0F, 0x84}); rel32(cont);                                  // je cont
        emit({0x60, 0x53});                                               // pushad; push ebx
        emit({0xB8}); word(reinterpret_cast<uintptr_t>(&partyKill));      // mov eax, partyKill
        emit({0xFF, 0xD0, 0x83, 0xC4, 0x04, 0x85, 0xC0, 0x61});           // call eax; add esp, 4; test eax, eax; popad
        emit({0x0F, 0x85}); rel32(cont);                                  // jnz cont
        emit({0xE9}); rel32(skip);                                        // jmp skip
        FlushInstructionCache(GetCurrentProcess(), code, n);
        uint8_t patch[6] = {0xE9, 0, 0, 0, 0, 0x90};
        const uint32_t jump = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(code) - (site + 5));
        std::memcpy(patch + 1, &jump, 4);
        if (Patch::write(site, patch, sizeof(patch)))
        {
            LOG("Kill credit: party companions' kills are recorded (site {:08x})", site);
        }
    }
}

bool KillStat::install()
{
    installCredit();
    if (!Addr::cKillStat_record)
    {
        return false;
    }
    return Patch::hook(g_orig, Addr::cKillStat_record, hookRecord, "cKillStat_record");
}

void KillStat::setActive(bool active)
{
    g_active.store(active);
}
