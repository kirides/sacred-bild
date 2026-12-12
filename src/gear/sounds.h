#pragma once

// A mod's own sounds: `PAK\sound.pak` of a mod in the game's layout ("SND", 50000 entries {u32 type, u32 offset, u32 size} at 0x100, the
// data: a WAV file for type 0x20, an MP3 behind a 208-byte header for 0x21) with only its sound ids filled. The engine opens one sound pak
// (PAK\SOUND.PAK or the language's in its place), so the ids are served where the play function looks a sound up: a mod's id replaces the
// game's of that number or adds a new one (a later mod wins an id two have).
namespace Sounds
{
    bool install();

    // How many sound ids the mods serve.
    size_t count();
}
