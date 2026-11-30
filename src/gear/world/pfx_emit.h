#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "world.h"

// Custom particle emitters of Gear (gear.pfx.emitter in docs/GearPfx.md): effects a mod designs with its own texture, size, duration and motion,
// drawn by the engine's own particle sprite drawing (ENG 00761B00, the shared one every particle class uses: the same render states, billboard
// matrix and blending on every backend; Direct3D 9 and NVRHI see the same Direct3D 7 calls as for the engine's own effects).
//
// How it runs: the engine has no way to make a particle system without an effect object (cObjectFX) around it, so an emitter is carried by a
// real effect object of an ordinary type (0x308, class 7: 300 particles, a sprite pool of the shared base class). Right after the engine's setup of
// that object the system gets a vtable of Gear's own (a copy of the class's, with the update, draw, alive and start functions replaced): the update
// runs the emitter's simulation into the base class's particle array (position, size, life, rotation), the draw sets the texture (a game texture,
// or a picture of the mod's own file) and calls the shared sprite drawing with a colour table (the emitter's colour and alpha over life).
// The effect object's own lifetime follows `alive`: the emitter ends when its duration is over and its last particle has died.
// Everything runs on the engine's thread (update) and the render thread (draw); effects are local (peers do not see them).
namespace PfxEmit
{
    constexpr uint32_t kCarrierType = 0x308;
    constexpr int kMaxParticles = 300;

    struct Range
    {
        float lo = 0, hi = 0;
    };

    struct Def
    {
        uint32_t id = 0;
        std::string name;
        std::string texture;                // a texture of the game's list (PARTICLE_GLOW01.TGA), when there are no `file` bytes
        std::string file;                   // the bytes of the mod's own image (PNG, TGA, JPG, DDS); decoded into a picture at define
        uint32_t picture = 0;               // Ui picture id of `file` (set by define)
        int atlas = 1;                      // the texture holds atlas x atlas frames, row by row
        bool animate = true;                // frames follow the particle's life (off: each particle takes a random frame)
        bool additive = true;               // additive (glow) or ordinary alpha blending
        float duration = 1;                 // seconds the emitter makes particles (0: only the burst)
        float rate = 20;                    // particles a second
        int burst = 0;                      // particles at the start
        Range life{0.8f, 1.2f};             // seconds
        Range size{10, 10};                 // sprite half size at birth: lo..hi (random)
        float sizeEnd = 1;                  // multiplied into the size at death (1: constant)
        Range speed{20, 40};                // world units a second
        float elevation = 90;               // degrees above the ground the particles start (90: straight up)
        float spread = 20;                  // degrees of random cone around it (180 or more: any direction)
        float gravity = 0;                  // world units a second squared, down
        float drag = 0;                     // fraction of the speed lost a second
        float radius = 0;                   // particles start inside this circle on the ground around the emitter
        float height = 0;                   // and this far above it
        uint32_t colorStart = 0xFFFFFF;     // 0xRRGGBB at birth
        uint32_t colorEnd = 0xFFFFFF;       // and at death
        float alpha = 1;                    // peak alpha 0..1
        float fadeIn = 0.1f;                // fraction of the life it takes to reach the peak
        float fadeOut = 0.5f;               // fraction of the life it takes to fade out at the end
        Range rotation{0, 0};               // start angle in degrees (random between)
        float spin = 0;                     // degrees a second (random sign, up to this)
        int max = 150;                      // particles alive at once (1..kMaxParticles)
        std::vector<uint32_t> table;        // the colour table (256 entries by life, built by define)
    };

    // Installs nothing by itself (pfx.cpp's hooks call onSetup); true when the addresses it needs are there.
    bool available();

    bool define(Def def, const char*& error);
    bool undefine(uint32_t id);
    const Def* find(uint32_t id);

    // Makes an emitter of definition `id` at a world position (x, y, layer) at `height` above the ground; `scale` multiplies sizes and speeds.
    // `creature` (a creature id, 0: none) takes the emitter's position from that creature's model instead of the map position `at`.
    // Returns the carrier effect's object id, 0 with `error` set.
    uint32_t emit(uint32_t id, const World::Position& at, float height, float scale, uint32_t creature, const char*& error);

    // An emitter that follows a creature (its 3D position, read each update) and makes particles until it is detached: an aura. `key` names the
    // attachment on that creature (the same key replaces it; the same emitter, height and scale again changes nothing). `at` is the creature's map
    // position (where the carrier object is made), `height` is the emitter's height above the creature's position. Returns the carrier object's id (1
    // when the same attachment was already there), 0 with `error` set. The attachment ends with detach, with the creature, and with its carrier
    // object (a savegame load, a map change): the registry always shows what is alive on this computer.
    uint32_t attach(uint32_t id, uint32_t creature, const World::Position& at, const std::string& key, float height, float scale, const char*& error);
    // Stops an attachment (it fades out: its last particles live on). False if there was none.
    bool detach(uint32_t creature, const std::string& key);

    struct Attachment
    {
        uint32_t creature;
        std::string key;
        uint32_t emitter;
        float height;
        float scale;
    };
    // The attachments alive on a creature (0: on every creature).
    std::vector<Attachment> attachments(uint32_t creature);

    // A pinned emitter is placed by its owner every frame at a 3D position (x, y, z in the 3D world the particles are drawn in) and lives while it is
    // placed: item_fx.cpp moves one to the bone of an item's model on each draw of the item. `key` is the owner's name for it. pinMove returns false when
    // there is no such emitter (it ended: pinCreate it again); pinCreate makes it (returns the carrier object's id, 0 with `error` set).
    bool pinMove(uint64_t key, float x, float y, float z);
    uint32_t pinCreate(uint64_t key, uint32_t id, float x, float y, float z, float scale, const char*& error);

    // For pfx.cpp: the texture manager object the engine's name lookup (ENG 00657360) runs on, captured from its calls.
    void noteLookupManager(void* manager);

    // For pfx.cpp: called after the engine's setup of an effect object whose particle system is `system`; true when it became an emitter.
    bool onSetup(void* fx, uint32_t effectType, uintptr_t system);

    // The number of emitter systems alive and how many were ever started, for the tests.
    size_t liveCount();
    uint64_t startedCount();
}
