#include "pfx_emit.h"

#include "ui/dds.h"
#include "engine/gear_addr.h"
#include "log.h"
#include "ui/ui.h"
#include "world.h"

#include <windows.h>
#include <ddraw.h>
#include <d3d.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <map>
#include <unordered_map>

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_TGA
#define STBI_NO_STDIO
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

namespace
{
    using namespace Gear;
    using PfxEmit::Def;

    // Layout facts of the shared particle base class (decoded from ENG 00761B00 and the class constructors):
    //   system +0x68 / +0x6C: begin / end of the particle array, 0x40 bytes each
    //   particle: +0x00 x, +0x04 y, +0x08 z (relative to the system's render origin +0x5C/+0x60/+0x64), +0x28 half size, +0x2C life 0..255 (the draw
    //   skips a particle at 0; the colour table is indexed by it; the atlas frame follows 255 - it), +0x30 rotation (radians), +0x3C frame byte
    constexpr uintptr_t kParticles = 0x68, kParticlesEnd = 0x6C;
    constexpr size_t kParticleSize = 0x40;
    constexpr uintptr_t kPSize = 0x28, kPLife = 0x2C, kPRot = 0x30, kPFrame = 0x3C;
    constexpr uintptr_t kSysX = 0x08, kSysY = 0x0C, kSysZ = 0x10;       // the system's own position

    constexpr uint32_t kFlagAdd = 1, kFlagTable = 8, kFlagRotate = 4, kFlagFrameByte = 0x100;

    struct Mat16
    {
        float m[16];
    };
    // thiscall (system, device, matrix by value, flags, colour table, atlas, trail, scale, c1, c2), ret 0x60 (a fastcall has the same callee clean-up).
    using BaseDrawFn = void(__fastcall*)(void* self, void* edx, void* device, Mat16 view, uint32_t flags, const uint32_t* table, uint32_t atlas,
                                         void* trail, float scale, uint32_t c1, uint32_t c2);

    struct Particle
    {
        bool live = false;
        float x = 0, y = 0, z = 0;
        float vx = 0, vy = 0, vz = 0;
        float age = 0, life = 1;
        float size = 10;
        float rot = 0, spin = 0;
        uint8_t frame = 0;
    };

    struct Emitter
    {
        Def def;                    // a copy: undefine leaves running emitters alone
        float scale = 1;
        float age = 0;
        float carry = 0;
        bool started = false;
        uint32_t rng = 1;
        float ox = 0, oy = 0, oz = 0;
        std::vector<Particle> particles;
        uint8_t alive = 1;
        size_t livePart = 0;
        // An attached emitter follows a creature and makes particles until it is detached (gear.pfx.attach).
        bool attached = false;
        bool paused = false;            // the creature is dying or dead: no new particles
        uint32_t follow = 0;            // the creature's object id
        std::string key;                // the mod's name for this attachment
        float height = 0;
        // A pinned emitter is placed by its owner each frame (an item model's bone: src/gear/world/item_fx.cpp) and ends when it is not placed for a moment.
        bool pinned = false;
        uint64_t pin = 0;
        double seen = 0;                // seconds of the last placement
    };

    std::map<uint32_t, Def> g_defs;
    std::unordered_map<uintptr_t, Emitter> g_emitters;
    uint32_t g_pending = 0;             // definition id to give the next carrier system (set around the engine's create call)
    float g_pendingScale = 1;
    float g_pendingHeight = 0;
    World::Position g_pendingAt;
    bool g_pendingHasWorld = false;
    float g_pendingWorld[2] = {0, 0};
    uint64_t g_started = 0;
    // Attachments: (creature id, key) -> the emitter system. The registry is the truth about what is attached on this computer: systems die with
    // their carrier objects (a savegame load, a map change), and the entry goes with them.
    std::map<std::pair<uint32_t, std::string>, uintptr_t> g_attach;
    std::unordered_map<uint64_t, uintptr_t> g_pins;      // pin key -> the emitter system
    uint64_t g_pendingPin = 0;
    constexpr double kPinHold = 0.25;                    // seconds a pinned emitter lives on without being placed
    double nowSeconds()
    {
        return static_cast<double>(GetTickCount64()) / 1000.0;
    }
    uint32_t g_pendingFollow = 0;
    std::string g_pendingKey;
    constexpr uintptr_t kCreatureState = 0xFC;      // the state word of a creature (9: dying or dead)
    constexpr uint16_t kStateDead = 9;
    void* g_lookupManager = nullptr;
    std::unordered_map<std::string, uint32_t> g_handles;    // game texture name -> handle

    void* g_vtable[16] = {};            // the class's vtable copy with our functions
    bool g_vtableReady = false;

    // ---- helpers ---------------------------------------------------------------------------------------------------------

    template <class T>
    bool readAt(const void* base, uintptr_t offset, T& out)
    {
        __try
        {
            out = *reinterpret_cast<const T*>(reinterpret_cast<uintptr_t>(base) + offset);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    float rnd(Emitter& e)       // 0..1
    {
        e.rng ^= e.rng << 13;
        e.rng ^= e.rng >> 17;
        e.rng ^= e.rng << 5;
        return static_cast<float>(e.rng & 0xFFFFFF) / 16777216.0f;
    }
    float between(Emitter& e, PfxEmit::Range r)
    {
        return r.lo + (r.hi - r.lo) * rnd(e);
    }

    constexpr float kPi = 3.14159265f;
    constexpr float kRad = kPi / 180.0f;

    uint8_t lerpByte(uint32_t a, uint32_t b, float t, int shift)
    {
        const float x = static_cast<float>((a >> shift) & 0xFF), y = static_cast<float>((b >> shift) & 0xFF);
        return static_cast<uint8_t>(std::clamp(x + (y - x) * t + 0.5f, 0.0f, 255.0f));
    }

    // The colour table: index = life 255 (young) .. 0 (old); colour from start to end, alpha with the fade in and out.
    void buildTable(Def& d)
    {
        d.table.assign(256, 0);
        for (int i = 0; i < 256; ++i)
        {
            const float t = 1.0f - static_cast<float>(i) / 255.0f;     // 0 at birth, 1 at death
            float a = d.alpha;
            if (d.fadeIn > 0.0001f && t < d.fadeIn)
            {
                a *= t / d.fadeIn;
            }
            if (d.fadeOut > 0.0001f && t > 1.0f - d.fadeOut)
            {
                a *= (1.0f - t) / d.fadeOut;
            }
            const uint32_t alpha = static_cast<uint32_t>(std::clamp(a * 255.0f + 0.5f, 0.0f, 255.0f));
            d.table[i] = alpha << 24 | static_cast<uint32_t>(lerpByte(d.colorStart, d.colorEnd, t, 16)) << 16 |
                         static_cast<uint32_t>(lerpByte(d.colorStart, d.colorEnd, t, 8)) << 8 | lerpByte(d.colorStart, d.colorEnd, t, 0);
        }
    }

    // Decodes an image file into straight-alpha ARGB; false with `error`.
    bool decodeImage(const std::string& bytes, int& w, int& h, std::vector<uint32_t>& out, std::string& error)
    {
        if (Gear::Dds::isDds(bytes.data(), bytes.size()))
        {
            Gear::Dds::Image dds;
            if (!Gear::Dds::load(bytes.data(), bytes.size(), false, dds, error))
            {
                return false;
            }
            w = dds.width;
            h = dds.height;
            out = std::move(dds.argb);
            return true;
        }
        int channels = 0;
        stbi_uc* data = stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(bytes.data()), static_cast<int>(bytes.size()), &w, &h, &channels, 4);
        if (!data)
        {
            error = "cannot decode the image (PNG, TGA, JPG or DDS)";
            return false;
        }
        out.resize(size_t(w) * h);
        for (size_t i = 0; i < out.size(); ++i)
        {
            out[i] = static_cast<uint32_t>(data[i * 4 + 3]) << 24 | static_cast<uint32_t>(data[i * 4]) << 16 |
                     static_cast<uint32_t>(data[i * 4 + 1]) << 8 | data[i * 4 + 2];
        }
        stbi_image_free(data);
        return true;
    }

    // ---- the system's functions ------------------------------------------------------------------------------------------

    void spawnParticle(Emitter& e, uintptr_t system)
    {
        Particle* slot = nullptr;
        for (auto& p : e.particles)
        {
            if (!p.live)
            {
                slot = &p;
                break;
            }
        }
        if (!slot)
        {
            return;
        }
        const Def& d = e.def;
        Particle& p = *slot;
        p = Particle{};
        p.live = true;
        const float ang = rnd(e) * 2 * kPi;
        const float rad = d.radius * e.scale * std::sqrt(rnd(e));
        p.x = e.ox + std::cos(ang) * rad;
        p.y = e.oy + std::sin(ang) * rad;
        p.z = e.oz + d.height * e.scale;
        const float az = rnd(e) * 2 * kPi;
        float el = d.elevation;
        if (d.spread >= 180)
        {
            el = (rnd(e) * 2 - 1) * 90;
        }
        else
        {
            el += (rnd(e) * 2 - 1) * d.spread;
        }
        el = std::clamp(el, -90.0f, 90.0f) * kRad;
        const float sp = between(e, d.speed) * e.scale;
        p.vx = std::cos(az) * std::cos(el) * sp;
        p.vy = std::sin(az) * std::cos(el) * sp;
        p.vz = std::sin(el) * sp;
        p.life = std::max(0.05f, between(e, d.life));
        p.size = std::max(0.5f, between(e, d.size)) * e.scale;
        p.rot = between(e, d.rotation) * kRad;
        p.spin = (rnd(e) * 2 - 1) * d.spin * kRad;
        p.frame = static_cast<uint8_t>(d.atlas > 1 ? static_cast<int>(rnd(e) * d.atlas * d.atlas) % (d.atlas * d.atlas) : 0);
        (void)system;
    }

    // Writes the simulation into the engine's particle array.
    void store(Emitter& e, uintptr_t system)
    {
        uintptr_t begin = 0, end = 0;
        if (!readAt(reinterpret_cast<void*>(system), kParticles, begin) || !readAt(reinterpret_cast<void*>(system), kParticlesEnd, end) || !begin)
        {
            return;
        }
        const size_t count = std::min<size_t>((end - begin) / kParticleSize, e.particles.size());
        for (size_t i = 0; i < count; ++i)
        {
            uint8_t* q = reinterpret_cast<uint8_t*>(begin + i * kParticleSize);
            const Particle& p = e.particles[i];
            if (!p.live)
            {
                *reinterpret_cast<float*>(q + kPLife) = 0;
                *reinterpret_cast<float*>(q + kPSize) = 0;
                continue;
            }
            const float t = std::clamp(p.age / p.life, 0.0f, 1.0f);
            const float life = std::clamp(255.0f * (1.0f - t), 0.5f, 255.0f);
            *reinterpret_cast<float*>(q + 0) = p.x;
            *reinterpret_cast<float*>(q + 4) = p.y;
            *reinterpret_cast<float*>(q + 8) = p.z;
            *reinterpret_cast<float*>(q + kPSize) = p.size * (1.0f + (e.def.sizeEnd - 1.0f) * t);
            *reinterpret_cast<float*>(q + kPLife) = life;
            *reinterpret_cast<float*>(q + kPRot) = p.rot;
            q[kPFrame] = p.frame;
            q[kPFrame + 1] = 0;
        }
    }

    void __fastcall sysUpdate(void* self, void*, float dt)
    {
        const uintptr_t system = reinterpret_cast<uintptr_t>(self);
        const auto it = g_emitters.find(system);
        if (it == g_emitters.end())
        {
            return;
        }
        Emitter& e = it->second;
        const Def& d = e.def;
        if (dt > 0.25f)
        {
            dt = 0.25f;
        }
        if (!e.started)
        {
            e.started = true;
            float sx = 0, sy = 0, sz = 0;
            readAt(self, kSysX, sx);
            readAt(self, kSysY, sy);
            readAt(self, kSysZ, sz);
            float rx = 0, ry = 0, rz = 0;
            readAt(self, 0x5C, rx);
            readAt(self, 0x60, ry);
            readAt(self, 0x64, rz);
            LOG("PfxEmit: emitter {} started, system at {} {} {}, render origin {} {} {}", d.id, sx, sy, sz, rx, ry, rz);
            for (int i = 0; i < d.burst; ++i)
            {
                spawnParticle(e, system);
            }
        }
        e.age += dt;
        if (e.attached)
        {
            // Follow the creature: its 3D position, read again each update. A creature that is gone ends the attachment.
            const uintptr_t ca = World::objectAddress(e.follow);
            float x3 = 0, y3 = 0;
            if (!ca)
            {
                LOG("PfxEmit: attached emitter {} lost its creature {}", d.id, e.follow);
                e.attached = false;
                g_attach.erase({e.follow, e.key});
            }
            else if (readAt(reinterpret_cast<void*>(ca), 0x7C, x3) && readAt(reinterpret_cast<void*>(ca), 0x80, y3) && x3 != 0)
            {
                e.ox = x3;
                e.oy = y3;
                uint16_t state = 0;
                e.paused = readAt(reinterpret_cast<void*>(ca), kCreatureState, state) && state == kStateDead;
            }
            else
            {
                e.paused = true;        // its 3D position is not there yet (the model is not placed): nothing is made at the origin
            }
        }
        if (e.pinned && nowSeconds() - e.seen > kPinHold)
        {
            e.pinned = false;           // not placed any more (the item is gone or out of view): it makes no new particles
            g_pins.erase(e.pin);
        }
        if (e.attached ? !e.paused : (e.pinned || e.age < d.duration))
        {
            e.carry += d.rate * dt;
            while (e.carry >= 1.0f)
            {
                e.carry -= 1.0f;
                spawnParticle(e, system);
            }
        }
        size_t live = 0;
        for (auto& p : e.particles)
        {
            if (!p.live)
            {
                continue;
            }
            p.age += dt;
            if (p.age >= p.life)
            {
                p.live = false;
                continue;
            }
            p.vz -= d.gravity * e.scale * dt;
            const float keep = std::max(0.0f, 1.0f - d.drag * dt);
            p.vx *= keep;
            p.vy *= keep;
            p.vz *= keep;
            p.x += p.vx * dt;
            p.y += p.vy * dt;
            p.z += p.vz * dt;
            p.rot += p.spin * dt;
            ++live;
        }
        e.livePart = live;
        e.alive = (e.attached || e.pinned || e.age < d.duration || live > 0) ? 1 : 0;
        store(e, system);
    }

    uint8_t __fastcall sysAlive(void* self, void*)
    {
        const auto it = g_emitters.find(reinterpret_cast<uintptr_t>(self));
        return it == g_emitters.end() ? 0 : it->second.alive;
    }

    void __fastcall sysStart(void* self, void*, void*)
    {
        (void)self;     // nothing to do: onSetup made the emitter
    }

    using DtorFn = void*(__fastcall*)(void* self, void* edx, uint32_t flags);
    DtorFn g_origDtor = nullptr;
    void* __fastcall sysDtor(void* self, void* edx, uint32_t flags)
    {
        const auto it = g_emitters.find(reinterpret_cast<uintptr_t>(self));
        if (it != g_emitters.end())
        {
            if (it->second.attached)
            {
                LOG("PfxEmit: attached emitter {} of creature {} was destroyed with its carrier object", it->second.def.id, it->second.follow);
                const auto a = g_attach.find({it->second.follow, it->second.key});
                if (a != g_attach.end() && a->second == reinterpret_cast<uintptr_t>(self))
                {
                    g_attach.erase(a);
                }
            }
            if (it->second.pinned)
            {
                g_pins.erase(it->second.pin);
            }
            g_emitters.erase(it);
        }
        return g_origDtor(self, edx, flags);
    }

    // The texture's surface for this draw: a picture of the mod's file, or a texture of the game's list.
    void* surfaceOf(const Def& d, void* device)
    {
        if (d.picture)
        {
            return Ui::surfaceFor(reinterpret_cast<IDirect3DDevice7*>(device), d.picture);
        }
        if (!Addr::g_pTextureManager || !*Addr::g_pTextureManager || !g_lookupManager || !Addr::textureMgr_find || !Addr::cTextureManager_get)
        {
            return nullptr;
        }
        void* tm = *Addr::g_pTextureManager;
        uint32_t handle = 0;
        if (const auto h = g_handles.find(d.texture); h != g_handles.end())
        {
            handle = h->second;
        }
        else
        {
            handle = Addr::textureMgr_find(g_lookupManager, d.texture.c_str());
            g_handles[d.texture] = handle;
            LOG("PfxEmit: texture {} is handle {:X}", d.texture, handle);
        }
        if (handle < 0x10)
        {
            return nullptr;
        }
        uint8_t* texture = Addr::cTextureManager_get(tm, handle, 0);
        void* surface = nullptr;
        return texture && readAt(texture, 0x14, surface) ? surface : nullptr;
    }

    using SetTextureFn = HRESULT(__stdcall*)(void* device, DWORD stage, void* surface);

    void __fastcall sysDraw(void* self, void*, void* device, Mat16 view)
    {
        const auto it = g_emitters.find(reinterpret_cast<uintptr_t>(self));
        if (it == g_emitters.end() || !device || !Addr::particle_drawSprites)
        {
            return;
        }
        Emitter& e = it->second;
        if (!e.started)
        {
            return;
        }
        const Def& d = e.def;
        static int logged = 0;
        if (logged < 3)
        {
            ++logged;
            LOG("PfxEmit: draw matrix {} {} {} {} | {} {} {} {} | {} {} {} {} | {} {} {} {}", view.m[0], view.m[1], view.m[2], view.m[3], view.m[4], view.m[5],
                view.m[6], view.m[7], view.m[8], view.m[9], view.m[10], view.m[11], view.m[12], view.m[13], view.m[14], view.m[15]);
        }
        void* surface = surfaceOf(d, device);
        if (!surface)
        {
            return;
        }
        void** vtable = *reinterpret_cast<void***>(device);
        reinterpret_cast<SetTextureFn>(vtable[35])(device, 0, surface);       // IDirect3DDevice7::SetTexture (+0x8C)
        uint32_t flags = kFlagTable;
        if (d.additive)
        {
            flags |= kFlagAdd;
        }
        if (d.spin != 0 || d.rotation.lo != 0 || d.rotation.hi != 0)
        {
            flags |= kFlagRotate;
        }
        if (!d.animate)
        {
            flags |= kFlagFrameByte;
        }
        reinterpret_cast<BaseDrawFn>(Addr::particle_drawSprites)(self, nullptr, device, view, flags, d.table.data(), static_cast<uint32_t>(d.atlas), nullptr,
                                                                 1.0f, 0, 0);
    }

    bool prepareVtable(uintptr_t system)
    {
        if (g_vtableReady)
        {
            return true;
        }
        void** original = nullptr;
        if (!readAt(reinterpret_cast<void*>(system), 0, original) || !original)
        {
            return false;
        }
        for (int i = 0; i < 16; ++i)
        {
            readAt(original, i * sizeof(void*), g_vtable[i]);
        }
        g_origDtor = reinterpret_cast<DtorFn>(g_vtable[0]);
        g_vtable[0] = reinterpret_cast<void*>(sysDtor);
        g_vtable[1] = reinterpret_cast<void*>(sysDraw);
        g_vtable[2] = reinterpret_cast<void*>(sysUpdate);
        g_vtable[3] = reinterpret_cast<void*>(sysAlive);
        g_vtable[4] = reinterpret_cast<void*>(sysStart);
        g_vtableReady = true;
        return true;
    }
}

bool PfxEmit::available()
{
    return Addr::particle_drawSprites && Addr::cObjectFX_setup && Addr::g_pTextureManager && Addr::textureMgr_find && Addr::cTextureManager_get;
}

bool PfxEmit::define(Def def, const char*& error)
{
    static std::string message;
    if (def.id == 0)
    {
        error = "an emitter needs an id";
        return false;
    }
    def.atlas = std::clamp(def.atlas, 1, 8);
    def.max = std::clamp(def.max, 1, kMaxParticles);
    if (def.file.empty() && def.texture.empty())
    {
        error = "an emitter needs a texture (a game texture name or the bytes of an image file)";
        return false;
    }
    if (!(def.life.lo > 0 && def.life.hi >= def.life.lo && def.life.hi <= 60))
    {
        error = "life must be 0 < min <= max <= 60 seconds";
        return false;
    }
    if (def.duration < 0 || def.duration > 600 || def.rate < 0 || def.rate > 2000)
    {
        error = "duration 0..600 seconds, rate 0..2000 a second";
        return false;
    }
    def.picture = 0;
    if (!def.file.empty())
    {
        int w = 0, h = 0;
        std::vector<uint32_t> pixels;
        std::string err;
        if (!decodeImage(def.file, w, h, pixels, err))
        {
            message = err;
            error = message.c_str();
            return false;
        }
        def.picture = Ui::pictureCreate32(w, h, std::move(pixels), false);
        if (!def.picture)
        {
            error = "the image is too large (4096 at most)";
            return false;
        }
        def.file.clear();
        def.file.shrink_to_fit();
    }
    buildTable(def);
    if (const auto old = g_defs.find(def.id); old != g_defs.end() && old->second.picture)
    {
        Ui::pictureRelease(old->second.picture);
    }
    g_defs[def.id] = std::move(def);
    return true;
}

bool PfxEmit::undefine(uint32_t id)
{
    const auto it = g_defs.find(id);
    if (it == g_defs.end())
    {
        return false;
    }
    // Running emitters keep their own copy and picture id: the picture goes with the next definition of the id or stays (small).
    g_defs.erase(it);
    return true;
}

const PfxEmit::Def* PfxEmit::find(uint32_t id)
{
    const auto it = g_defs.find(id);
    return it == g_defs.end() ? nullptr : &it->second;
}

uint32_t PfxEmit::emit(uint32_t id, const World::Position& at, float height, float scale, uint32_t creature, const char*& error)
{
    if (!available())
    {
        error = "the engine functions for particle emitters were not found";
        return 0;
    }
    if (!find(id))
    {
        error = "no such emitter";
        return 0;
    }
    g_pending = id;
    g_pendingScale = scale > 0 ? scale : 1.0f;
    g_pendingHeight = height;
    g_pendingAt = at;
    g_pendingHasWorld = false;
    if (creature)
    {
        // A creature's own 3D position (its model's), which follows slopes and sub-tile moves better than the map position.
        if (const uintptr_t ca = World::objectAddress(creature))
        {
            float x3 = 0, y3 = 0;
            if (readAt(reinterpret_cast<void*>(ca), 0x7C, x3) && readAt(reinterpret_cast<void*>(ca), 0x80, y3) && x3 != 0)
            {
                g_pendingHasWorld = true;
                g_pendingWorld[0] = x3;
                g_pendingWorld[1] = y3;
            }
        }
    }
    const uint32_t object = World::createObject(kCarrierType, at, false, error);
    g_pending = 0;
    if (object)
    {
        // The engine's launch (the effect object's start, which an art's handler calls with an event record) is not made: the object is
        // marked active by hand (+0x48 bit 1) so that its per-frame tick runs the system.
        if (const uintptr_t addr = World::objectAddress(object))
        {
            uint8_t flags = 0;
            if (readAt(reinterpret_cast<void*>(addr), 0x48, flags))
            {
                *reinterpret_cast<uint8_t*>(addr + 0x48) = flags | 2;
            }
            LOG("PfxEmit: carrier object {} at {:X}, +0x48 was {:X}", object, addr, flags);
        }
    }
    return object;
}

bool PfxEmit::onSetup(void* fx, uint32_t effectType, uintptr_t system)
{
    (void)fx;
    if (!g_pending || effectType != kCarrierType || !system)
    {
        return false;
    }
    const uint32_t id = g_pending;
    g_pending = 0;
    const auto def = g_defs.find(id);
    if (def == g_defs.end() || !prepareVtable(system))
    {
        return false;
    }
    Emitter e;
    e.def = def->second;
    e.scale = g_pendingScale;
    e.rng = 0x9E3779B9u ^ static_cast<uint32_t>(++g_started * 2654435761u);
    {
        // The 3D world the particles are drawn in (the view matrix's translation is the camera in it): measured against creatures, which keep
        // their 3D position at +0x7C / +0x80 (fit over nine creatures, error under half a unit):
        //   X = 0.46680 * (x - y) - 16.29,  Y = 0.52081 * (x + y) + 10.32   for a map position (x, y). Z is the height above the ground.
        if (g_pendingHasWorld)
        {
            e.ox = g_pendingWorld[0];
            e.oy = g_pendingWorld[1];
        }
        else
        {
            e.ox = 0.46680f * static_cast<float>(g_pendingAt.x - g_pendingAt.y) - 16.29f;
            e.oy = 0.52081f * static_cast<float>(g_pendingAt.x + g_pendingAt.y) + 10.32f;
        }
        e.oz = g_pendingHeight;
    }
    if (g_pendingPin)
    {
        e.pinned = true;
        e.pin = g_pendingPin;
        e.seen = nowSeconds();
        g_pins[e.pin] = system;
        g_pendingPin = 0;
    }
    if (g_pendingFollow)
    {
        e.attached = true;
        e.follow = g_pendingFollow;
        e.key = g_pendingKey;
        e.height = g_pendingHeight;
        g_attach[{e.follow, e.key}] = system;
        g_pendingFollow = 0;
    }
    e.particles.resize(static_cast<size_t>(e.def.max));
    // The class's own start (called by the engine later) is replaced too: the system is ours from here.
    *reinterpret_cast<void***>(system) = g_vtable;
    g_emitters[system] = std::move(e);
    LOG("PfxEmit: effect object became emitter {} (system {:X})", id, system);
    return true;
}

void PfxEmit::noteLookupManager(void* manager)
{
    g_lookupManager = manager;
}

size_t PfxEmit::liveCount()
{
    return g_emitters.size();
}

uint64_t PfxEmit::startedCount()
{
    return g_started;
}

uint32_t PfxEmit::attach(uint32_t id, uint32_t creature, const World::Position& at, const std::string& key, float height, float scale, const char*& error)
{
    if (!creature || !World::objectAddress(creature))
    {
        error = "no such creature";
        return 0;
    }
    if (key.empty() || key.size() > 64)
    {
        error = "an attachment needs a key of 1 to 64 characters";
        return 0;
    }
    const std::pair<uint32_t, std::string> k{creature, key};
    if (const auto old = g_attach.find(k); old != g_attach.end())
    {
        const auto e = g_emitters.find(old->second);
        if (e != g_emitters.end() && e->second.def.id == id && e->second.height == height && e->second.scale == (scale > 0 ? scale : 1.0f))
        {
            return 1;       // the same attachment is there: nothing to do
        }
        detach(creature, key);
    }
    g_pendingFollow = creature;
    g_pendingKey = key;
    const uint32_t object = emit(id, at, height, scale, creature, error);
    g_pendingFollow = 0;
    return object;
}

bool PfxEmit::detach(uint32_t creature, const std::string& key)
{
    const auto it = g_attach.find({creature, key});
    if (it == g_attach.end())
    {
        return false;
    }
    const auto e = g_emitters.find(it->second);
    if (e != g_emitters.end())
    {
        e->second.attached = false;     // it stops making particles and ends when the last one has died
    }
    g_attach.erase(it);
    return true;
}

std::vector<PfxEmit::Attachment> PfxEmit::attachments(uint32_t creature)
{
    std::vector<Attachment> out;
    for (const auto& [k, system] : g_attach)
    {
        if (creature && k.first != creature)
        {
            continue;
        }
        const auto e = g_emitters.find(system);
        if (e != g_emitters.end())
        {
            out.push_back({k.first, k.second, e->second.def.id, e->second.height, e->second.scale});
        }
    }
    return out;
}

bool PfxEmit::pinMove(uint64_t key, float x, float y, float z)
{
    const auto it = g_pins.find(key);
    if (it == g_pins.end())
    {
        return false;
    }
    const auto e = g_emitters.find(it->second);
    if (e == g_emitters.end())
    {
        return false;
    }
    e->second.ox = x;
    e->second.oy = y;
    e->second.oz = z;
    e->second.seen = nowSeconds();
    return true;
}

uint32_t PfxEmit::pinCreate(uint64_t key, uint32_t id, float x, float y, float z, float scale, const char*& error)
{
    if (g_pins.count(key))
    {
        return pinMove(key, x, y, z) ? 1 : 0;
    }
    // the carrier object is made at the map position that belongs to the 3D position (the inverse of the fit in onSetup); the particles use x, y, z
    const double sum = (static_cast<double>(y) - 10.32) / 0.52081;
    const double diff = (static_cast<double>(x) + 16.29) / 0.46680;
    World::Position at;
    at.x = static_cast<int32_t>((sum + diff) / 2);
    at.y = static_cast<int32_t>((sum - diff) / 2);
    at.layer = 0;
    g_pendingPin = key;
    const uint32_t object = emit(id, at, 0, scale, 0, error);
    g_pendingPin = 0;
    if (object)
    {
        pinMove(key, x, y, z);
    }
    return object;
}
