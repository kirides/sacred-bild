#include "profiler.h"
#include "settings/config/debug.h"
#include "log.h"

#include <windows.h>
#include <psapi.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <vector>

namespace
{
    constexpr int kStackDwords = 1024;  // scanned for return addresses
    constexpr int kMaxFrames = 24;      // return addresses kept per sample

    struct Module
    {
        uintptr_t lo, hi;
        std::string name;
        bool system = false;    // ntdll, kernel32, ...: skipped when looking for the module that called in
    };

    std::atomic<bool> g_running{false};
    std::atomic<ULONGLONG> g_worldSince{0};     // worldDrawn: first world frame (tick count)
    bool g_worldReset = false;                  // the samples before it were dropped (sampler thread)
    HANDLE g_thread = nullptr;
    std::wstring g_reportPath;

    // Target thread; swapped by retarget() while the sampler runs.
    std::atomic<HANDLE> g_target{nullptr};
    std::atomic<DWORD> g_targetId{0};
    std::atomic<HANDLE> g_extra{nullptr};
    std::atomic<DWORD> g_extraId{0};

    uintptr_t g_exeLo = 0, g_exeHi = 0;     // sacred.exe .text
    std::vector<Module> g_modules;
    int g_self = -1;        // SacredBild in g_modules

    struct ThreadProfile
    {
        // EIP -> samples (sacred.exe), and module!caller -> samples (outside sacred.exe).
        std::unordered_map<uintptr_t, uint32_t> exclusive;
        std::unordered_map<uint64_t, uint32_t> external;
        // module << 32 | EIP offset in the module -> samples (outside sacred.exe).
        std::unordered_map<uint64_t, uint32_t> externalEip;
        // EIP module << 48 | calling module << 32 | return address offset in it -> samples (outside sacred.exe):
        // the first non-system module on the stack that called into the EIP's module.
        std::unordered_map<uint64_t, uint32_t> externalCaller;
        // EIP module << 32 | return address offset in SacredBild -> samples (outside sacred.exe and SacredBild): where
        // SacredBild called in, through drivers and runtimes (D3D12Core, the GPU driver, win32u) that call each other.
        std::unordered_map<uint64_t, uint32_t> externalBild;
        // The first and second SacredBild call sites (offsets) of those samples: who called the SacredBild function.
        std::unordered_map<uint64_t, uint32_t> externalBild2;
        // EIP offset in SacredBild << 32 | the first SacredBild call site below it -> samples.
        std::unordered_map<uint64_t, uint32_t> ownCaller;
        // Return address -> samples it appeared in (approximate inclusive time).
        std::unordered_map<uintptr_t, uint32_t> inclusive;
        uint32_t samples = 0;
    };
    std::unordered_map<DWORD, ThreadProfile> g_profiles;     // only touched by the sampler thread

    // The last samples of every sampled thread, for logRecent. The lock also guards g_modules, which the sampler
    // reloads when it meets a new module.
    constexpr int kRingFrames = 6;
    struct RingEntry
    {
        int64_t qpc = 0;
        DWORD thread = 0;
        uintptr_t eip = 0;
        int frames = 0;
        uintptr_t ra[kRingFrames] = {};
    };
    constexpr uint32_t kRingSize = 1024;
    RingEntry g_ring[kRingSize];
    uint32_t g_ringNext = 0;
    SRWLOCK g_ringLock = SRWLOCK_INIT;

    void loadModules()
    {
        g_modules.clear();
        g_self = -1;
        HMODULE mods[512];
        DWORD needed = 0;
        if (!EnumProcessModules(GetCurrentProcess(), mods, sizeof(mods), &needed))
        {
            return;
        }
        HMODULE self = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&loadModules), &self);
        for (DWORD i = 0; i < needed / sizeof(HMODULE) && i < 512; ++i)
        {
            MODULEINFO mi = {};
            char name[MAX_PATH] = {};
            GetModuleInformation(GetCurrentProcess(), mods[i], &mi, sizeof(mi));
            GetModuleBaseNameA(GetCurrentProcess(), mods[i], name, MAX_PATH);
            const auto lo = reinterpret_cast<uintptr_t>(mi.lpBaseOfDll);
            // Our ddraw.dll and the system's share a name.
            const bool system = _stricmp(name, "ntdll.dll") == 0 || _stricmp(name, "KERNELBASE.dll") == 0 ||
                _stricmp(name, "KERNEL32.DLL") == 0 || _stricmp(name, "win32u.dll") == 0;
            if (mods[i] == self)
            {
                g_self = static_cast<int>(g_modules.size());
            }
            g_modules.push_back({lo, lo + mi.SizeOfImage, mods[i] == self ? std::string("SacredBild") : std::string(name),
                system});
        }
    }

    int moduleIndex(uintptr_t addr)
    {
        for (size_t i = 0; i < g_modules.size(); ++i)
        {
            if (addr >= g_modules[i].lo && addr < g_modules[i].hi) return static_cast<int>(i);
        }
        return -1;
    }

    bool inExe(uintptr_t a) { return a >= g_exeLo && a < g_exeHi; }

    // Copies `n` bytes from `addr`; false if they are not readable. The sampler looks at words of another thread's
    // stack that only might be return addresses: a module that was unloaded since the list was made, or a driver's
    // discarded section, leaves addresses inside a module's range that are not mapped (a crash zooming out on an
    // AMD iGPU, where the D3D12 driver's modules come and go).
    bool readBytes(uintptr_t addr, uint8_t* out, size_t n)
    {
        __try
        {
            memcpy(out, reinterpret_cast<const void*>(addr), n);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
        return true;
    }

    // Heuristic: the bytes before `ra` (inside a module starting at `lo`) encode a call instruction.
    bool isCallSite(uintptr_t ra, uintptr_t lo)
    {
        if (ra < lo + 7) return false;
        uint8_t bytes[8];
        if (!readBytes(ra - 8, bytes, 8)) return false;
        const uint8_t* p = bytes + 8;       // p[-n] is the byte n before ra
        if (p[-5] == 0xE8) return true;                                    // call rel32
        if (p[-6] == 0xFF && (p[-5] & 0x38) == 0x10) return true;          // call [disp32] / [reg+disp32]
        if (p[-3] == 0xFF && (p[-2] & 0xF8) == 0x50) return true;          // call [reg+disp8]
        if (p[-2] == 0xFF && ((p[-1] & 0xF8) == 0xD0 || (p[-1] & 0xF8) == 0x10)) return true;  // call reg / [reg]
        if (p[-7] == 0xFF && p[-6] == 0x14) return true;                   // call [sib+disp32]
        if (p[-4] == 0xFF && p[-3] == 0x54) return true;                   // call [sib+disp8]
        return false;
    }

    bool isReturnAddress(uintptr_t ra)
    {
        return inExe(ra) && isCallSite(ra, g_exeLo);
    }

    struct Sample
    {
        uintptr_t eip;
        int frames;
        uintptr_t ra[kMaxFrames];
        int eipModule = -1;
        int callerModule = -1;      // outside sacred.exe: first other non-system module on the stack
        uintptr_t callerRa = 0;
        uintptr_t bildRa = 0;       // outside sacred.exe and SacredBild: first SacredBild call site on the stack
        uintptr_t bildRa2 = 0;      // and the next one
    };

    bool takeSample(HANDLE target, Sample& s, uint32_t* stack)
    {
        CONTEXT ctx = {};
        ctx.ContextFlags = CONTEXT_CONTROL;
        if (SuspendThread(target) == static_cast<DWORD>(-1)) return false;
        bool ok = GetThreadContext(target, &ctx) != FALSE;
        size_t words = 0;
        if (ok)
        {
            MEMORY_BASIC_INFORMATION mbi = {};
            if (VirtualQuery(reinterpret_cast<void*>(ctx.Esp), &mbi, sizeof(mbi)))
            {
                const uintptr_t end = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
                words = std::min<size_t>(kStackDwords, (end - ctx.Esp) / 4);
                memcpy(stack, reinterpret_cast<void*>(ctx.Esp), words * 4);
            }
        }
        ResumeThread(target);
        if (!ok) return false;

        s.eip = ctx.Eip;
        s.frames = 0;
        for (size_t i = 0; i < words && s.frames < kMaxFrames; ++i)
        {
            if (isReturnAddress(stack[i])) s.ra[s.frames++] = stack[i];
        }
        s.eipModule = -1;
        s.callerModule = -1;
        s.bildRa = 0;
        s.bildRa2 = 0;
        if (!inExe(s.eip))
        {
            s.eipModule = moduleIndex(s.eip);
            if (g_self >= 0)
            {
                const Module& self = g_modules[g_self];
                for (size_t i = 0; i < words; ++i)
                {
                    if (stack[i] >= self.lo && stack[i] < self.hi && isCallSite(stack[i], self.lo))
                    {
                        if (!s.bildRa)
                        {
                            s.bildRa = stack[i];
                        }
                        else if (stack[i] != s.bildRa)
                        {
                            s.bildRa2 = stack[i];
                            break;
                        }
                    }
                }
            }
            for (size_t i = 0; i < std::min<size_t>(words, 512); ++i)
            {
                const int mod = moduleIndex(stack[i]);
                if (mod >= 0 && mod != s.eipModule && !g_modules[mod].system && isCallSite(stack[i], g_modules[mod].lo))
                {
                    s.callerModule = mod;
                    s.callerRa = stack[i];
                    break;
                }
            }
        }
        return true;
    }

    void record(ThreadProfile& p, const Sample& s)
    {
        ++p.samples;
        if (inExe(s.eip))
        {
            ++p.exclusive[s.eip];
        }
        else
        {
            int mod = moduleIndex(s.eip);
            if (mod < 0)
            {
                loadModules();
                mod = moduleIndex(s.eip);
            }
            const uintptr_t caller = s.frames ? s.ra[0] : 0;
            ++p.external[(static_cast<uint64_t>(static_cast<uint32_t>(mod)) << 32) | caller];
            if (mod >= 0)
            {
                ++p.externalEip[(static_cast<uint64_t>(mod) << 32) | (s.eip - g_modules[mod].lo)];
            }
            if (mod >= 0 && mod == s.eipModule && s.callerModule >= 0)
            {
                ++p.externalCaller[(static_cast<uint64_t>(mod) << 48) | (static_cast<uint64_t>(s.callerModule) << 32) |
                    (s.callerRa - g_modules[s.callerModule].lo)];
            }
            if (mod >= 0 && mod == g_self && s.bildRa)
            {
                // In SacredBild: the function's caller (a leaf such as memcpy: who called it).
                ++p.ownCaller[(static_cast<uint64_t>(s.eip - g_modules[g_self].lo) << 32) | (s.bildRa - g_modules[g_self].lo)];
            }
            else if (mod >= 0 && mod == s.eipModule && s.bildRa && g_self >= 0)
            {
                ++p.externalBild[(static_cast<uint64_t>(mod) << 32) | (s.bildRa - g_modules[g_self].lo)];
                if (s.bildRa2)
                {
                    ++p.externalBild2[(static_cast<uint64_t>(s.bildRa - g_modules[g_self].lo) << 32) | (s.bildRa2 - g_modules[g_self].lo)];
                }
            }
        }
        // Count each return address once per sample.
        for (int i = 0; i < s.frames; ++i)
        {
            bool seen = false;
            for (int j = 0; j < i; ++j) seen |= s.ra[j] == s.ra[i];
            if (!seen) ++p.inclusive[s.ra[i]];
        }
    }

    void writeReport();

    DWORD WINAPI samplerThread(LPVOID)
    {
        static uint32_t stack[kStackDwords];
        HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        const LONGLONG interval = -10LL * std::max(100, Config::debug.profilerIntervalUs);
        ULONGLONG lastReport = GetTickCount64();
        while (g_running.load())
        {
            // Reports are written here, never from DllMain: exiting can kill this thread mid-allocation.
            if (GetTickCount64() - lastReport > 15000)
            {
                writeReport();
                lastReport = GetTickCount64();
            }
            if (timer)
            {
                LARGE_INTEGER due;
                due.QuadPart = interval;
                SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
                WaitForSingleObject(timer, INFINITE);
            }
            else
            {
                Sleep(1);
            }
            if (!g_worldReset && Config::debug.profilerWorldOnly)
            {
                const ULONGLONG since = g_worldSince.load();
                if (since && GetTickCount64() - since > 2000)
                {
                    g_worldReset = true;
                    g_profiles.clear();
                }
            }
            Sample s;
            const auto keep = [&](DWORD thread) {
                LARGE_INTEGER now;
                QueryPerformanceCounter(&now);
                AcquireSRWLockExclusive(&g_ringLock);
                record(g_profiles[thread], s);
                RingEntry& e = g_ring[g_ringNext++ % kRingSize];
                e.qpc = now.QuadPart;
                e.thread = thread;
                e.eip = s.eip;
                e.frames = std::min(s.frames, kRingFrames);
                std::copy(s.ra, s.ra + e.frames, e.ra);
                ReleaseSRWLockExclusive(&g_ringLock);
            };
            HANDLE target = g_target.load();
            if (target && takeSample(target, s, stack)) keep(g_targetId.load());
            HANDLE extra = g_extra.load();
            if (extra && g_extraId.load() != g_targetId.load() && takeSample(extra, s, stack))
            {
                keep(g_extraId.load());
            }
        }
        if (timer) CloseHandle(timer);
        writeReport();
        return 0;
    }

    template <class Map>
    auto sorted(const Map& m)
    {
        std::vector<std::pair<typename Map::key_type, uint32_t>> v(m.begin(), m.end());
        std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.second > b.second; });
        return v;
    }

    void writeReport()
    {
        FILE* f = _wfopen(g_reportPath.c_str(), L"w");
        if (!f) return;
        std::fprintf(f, "# SacredBild profile, interval %d us. Map addresses with tools/re/profile_report.py\n",
            Config::debug.profilerIntervalUs);
        for (auto& [tid, p] : g_profiles)
        {
            std::fprintf(f, "[thread %lu samples %u]\n", tid, p.samples);
            std::fprintf(f, "[exclusive]\n");
            for (auto& [eip, n] : sorted(p.exclusive)) std::fprintf(f, "%08x %u\n", static_cast<unsigned>(eip), n);
            std::fprintf(f, "[external]\n");
            for (auto& [key, n] : sorted(p.external))
            {
                const int mod = static_cast<int>(key >> 32);
                const char* name = mod >= 0 && mod < static_cast<int>(g_modules.size()) ? g_modules[mod].name.c_str() : "?";
                std::fprintf(f, "%s %08x %u\n", name, static_cast<unsigned>(key & 0xFFFFFFFF), n);
            }
            std::fprintf(f, "[external_eip]\n");
            for (auto& [key, n] : sorted(p.externalEip))
            {
                const int mod = static_cast<int>(key >> 32);
                const char* name = mod >= 0 && mod < static_cast<int>(g_modules.size()) ? g_modules[mod].name.c_str() : "?";
                std::fprintf(f, "%s %08x %u\n", name, static_cast<unsigned>(key & 0xFFFFFFFF), n);
            }
            std::fprintf(f, "[external_caller]\n");
            for (auto& [key, n] : sorted(p.externalCaller))
            {
                const int mod = static_cast<int>(key >> 48), caller = static_cast<int>((key >> 32) & 0xFFFF);
                const int count = static_cast<int>(g_modules.size());
                std::fprintf(f, "%s %s %08x %u\n", mod < count ? g_modules[mod].name.c_str() : "?",
                    caller < count ? g_modules[caller].name.c_str() : "?", static_cast<unsigned>(key & 0xFFFFFFFF), n);
            }
            std::fprintf(f, "[external_bild]\n");
            for (auto& [key, n] : sorted(p.externalBild))
            {
                const int mod = static_cast<int>(key >> 32);
                std::fprintf(f, "%s SacredBild %08x %u\n", mod < static_cast<int>(g_modules.size()) ? g_modules[mod].name.c_str() : "?",
                    static_cast<unsigned>(key & 0xFFFFFFFF), n);
            }
            std::fprintf(f, "[own_caller]\n");
            for (auto& [key, n] : sorted(p.ownCaller))
            {
                std::fprintf(f, "%08x %08x %u\n", static_cast<unsigned>(key >> 32), static_cast<unsigned>(key & 0xFFFFFFFF), n);
            }
            std::fprintf(f, "[external_bild2]\n");
            for (auto& [key, n] : sorted(p.externalBild2))
            {
                std::fprintf(f, "%08x %08x %u\n", static_cast<unsigned>(key >> 32), static_cast<unsigned>(key & 0xFFFFFFFF), n);
            }
            std::fprintf(f, "[inclusive]\n");
            for (auto& [ra, n] : sorted(p.inclusive)) std::fprintf(f, "%08x %u\n", static_cast<unsigned>(ra), n);
        }
        std::fclose(f);
    }
}

void Profiler::retarget(unsigned long threadId)
{
    HANDLE handle = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, threadId);
    if (!handle)
    {
        LOG("Profiler: OpenThread({}) failed", threadId);
        return;
    }
    // The sampler may still be using the old handle; it is leaked rather than closed under it.
    g_targetId = threadId;
    g_target = handle;
    if (g_running.exchange(true))
    {
        LOG("Profiler: now sampling thread {}", threadId);
        return;
    }

    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    g_reportPath = exe;
    g_reportPath = g_reportPath.substr(0, g_reportPath.find_last_of(L"\\/") + 1) + L"SacredBild-profile.txt";

    const auto* base = reinterpret_cast<const uint8_t*>(GetModuleHandleW(nullptr));
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const auto* sec = IMAGE_FIRST_SECTION(nt);
    g_exeLo = reinterpret_cast<uintptr_t>(base) + sec->VirtualAddress;
    g_exeHi = g_exeLo + sec->Misc.VirtualSize;
    loadModules();

    g_thread = CreateThread(nullptr, 0, &samplerThread, nullptr, 0, nullptr);
    SetThreadPriority(g_thread, THREAD_PRIORITY_TIME_CRITICAL);
    LOG("Profiler: sampling thread {} every {} us", threadId, Config::debug.profilerIntervalUs);
}

void Profiler::addThread(unsigned long threadId)
{
    HANDLE handle = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, threadId);
    if (!handle)
    {
        LOG("Profiler: OpenThread({}) failed", threadId);
        return;
    }
    g_extraId = threadId;
    g_extra = handle;
    LOG("Profiler: also sampling thread {}", threadId);
}

void Profiler::logRecent(double ms)
{
    if (!g_running.load())
    {
        return;
    }
    LARGE_INTEGER now, freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    const int64_t since = now.QuadPart - static_cast<int64_t>(ms * 1e-3 * static_cast<double>(freq.QuadPart));
    // thread, location and callers -> samples
    std::unordered_map<std::string, uint32_t> groups;
    uint32_t total = 0;
    AcquireSRWLockShared(&g_ringLock);
    for (const RingEntry& e : g_ring)
    {
        if (!e.qpc || e.qpc < since)
        {
            continue;
        }
        std::string key = std::to_string(e.thread) + " ";
        if (inExe(e.eip))
        {
            key += Fmt::format("{:08x}", e.eip);
        }
        else
        {
            const int mod = moduleIndex(e.eip);
            key += mod >= 0 ? Fmt::format("{}+{:x}", g_modules[mod].name, e.eip - g_modules[mod].lo) : std::string("?");
        }
        for (int i = 0; i < e.frames; ++i)
        {
            key += Fmt::format(" <- {:08x}", e.ra[i]);
        }
        ++groups[key];
        ++total;
    }
    ReleaseSRWLockShared(&g_ringLock);
    LOG("Profiler: {} samples in the last {:.1f} ms (thread, location <- sacred.exe return addresses):", total, ms);
    for (const auto& [key, n] : sorted(groups))
    {
        LOG("Profiler:   {}x {}", n, key);
    }
}

void Profiler::worldDrawn()
{
    if (g_running.load() && !g_worldSince.load())
    {
        g_worldSince = GetTickCount64();
    }
}

void Profiler::stop()
{
    // The sampler writes a final report when it notices; on process exit it may already be gone.
    g_running = false;
}
