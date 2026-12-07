#pragma once
#include <cstdint>
#include <string>

// Saving the game as mods see it: the savegame window's own save request, sent to the engine with a slot number
// (Save\GAMEnn.PAK, or GAMEnnnnn up to kMaxSlot; 0 is the quicksave, the game's list sorts by file name), the state it needs, and the result of
// the write. The engine writes the file on its render thread a moment after the request; this module watches the
// engine's flags for that and compares the file before and after. Single player, and in a network game the savegame
// window's own save for the player the game lets save (World::networkSaveHost). Engine thread only (the Lua
// host's thread).
namespace Save
{
    // The savegame number is a 16-bit value in the engine (0xFFFF asks for the first free one) and only ever becomes the
    // file name Save\GAME%02d.PAK; the game's list and its scan of the folder take any number of digits. The game's own
    // "first free number" stopped at 509 (0x619B80, replaced by a hook of Savegames::install); numbers up to a signed short keep
    // the comparisons of the list sorting safe.
    constexpr uint32_t kMaxSlot = 0x7FFE;

    // Once per in-game frame, before the mods run: remembers the engine (the hook's `this`) and finishes a save the
    // engine completed.
    void frame(void* engine);

    // The render thread, once per frame after the world view is drawn and before the interface goes over it: takes the
    // picture of a savegame window's save that waits for one (request with fromWindow), so the picture shows the
    // world and not what the back buffer held when the window opened.
    void renderCapture();

    // Whether the addresses were found and a frame has run (the engine is known).
    bool available();

    // Whether a save or a load is queued or being written.
    bool pending();

    // nullptr if a save may start now, else why not (a short sentence): not single player, no hero or a dead one,
    // not in the game, an exclusive window / escape menu / message box / cinematic, a save or load pending.
    const char* blocked();

    // Sends the save request for `slot` (0..kMaxSlot) with the savegame's display name (at most 60 characters of
    // UTF-8, kept as Windows-1252 like the game's own names; other characters become ?). `thumbnail`: let the engine capture the savegame's picture first (the savegame window captures it
    // before it opens). False with `error` set if the request is not possible or the engine refused it.
    // `fromWindow`: as the savegame window's own Save button (a mod's replacement of it saves): only while that window
    // is open in game; the picture is taken of the world in the next frame (renderCapture), the request follows it and
    // the window closes once the engine took the request. Such a save that the engine then refuses is reported as
    // game.save_failed, not by this call.
    bool request(uint32_t slot, const std::string& name, bool thumbnail, const char*& error, bool fromWindow = false);

    // The file Save\GAME<slot>.PAK.
    struct FileInfo
    {
        bool exists = false;
        uint64_t size = 0;
        int64_t mtime = 0;      // unix seconds
        uint64_t stamp = 0;     // the write time in 100 ns (FILETIME), to tell two writes apart
    };
    FileInfo fileInfo(uint32_t slot);

    // The finished saves, oldest first: false if there is none (left).
    struct Result
    {
        uint32_t slot = 0;
        bool ok = false;
        std::string message;    // why not, if !ok
        FileInfo info;          // the file after the write
        // A save the game made on its own, or the player's (quicksave, savegame window, the game's Auto-Save at a
        // script's command): not one a mod asked for. Only `slot` and `ok` are set.
        bool external = false;
    };
    bool takeResult(Result& out);
}
