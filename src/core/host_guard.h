#pragma once
#include <cstdint>
#include <string_view>

// What kind of process the DLLs are in, decided from the main module (the exe), never from a file next to it.
// Sacred Gear is a mod kit that can change the game's state; some exes it must never touch (a third-party build whose
// makers do not want it). Those are blocked by a list; every other exe is taken for the game (Gear still stays off
// where it does not find the game's code). Both DLLs ask here: SacredBild before it loads SacredGear.dll,
// SacredGear.dll itself in DllMain (so any DLL or ASI loader that puts it into a blocked exe gets a failed load).
//
// A build is blocked by any one of:
//   - the hash of what it executes (exeHash), the same for a copy with another name, the LAA flag, another checksum,
//     timestamp, icon or signature,
//   - its build banner string inside the image (" Compiled on <date> at <time>"), still there after code patches,
//   - its own file name.
namespace HostGuard
{
    enum class Host
    {
        Game,        // any exe that is not blocked
        GameServer,  // gameserver.exe
        ThirdParty,  // a blocked build: Gear must never run in it
    };

    struct Verdict
    {
        Host host;
        const char* reason;     // why, for the log
    };

    // The main module's verdict; computed once.
    const Verdict& verdict();

    // Whether Sacred Gear may run in this process: not in a `ThirdParty` one.
    bool gearAllowed();

    // Same decision for a given exe path, image and hash (tests, tools).
    Verdict classify(std::wstring_view exePath, const void* imageBase, uint64_t hash = 0);

    // FNV-1a over the parts of a 32-bit exe file that decide how it behaves: entry point, image base and every
    // section but the resources. Not the headers a patcher edits, nor data appended after the sections. 0: not read.
    uint64_t exeHash(const wchar_t* path);
}
