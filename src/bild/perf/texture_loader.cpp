#include "texture_loader.h"
#include "ddrawrhi/surface.h"
#include "ddrawrhi/texture_stream.h"
#include "engine/sacred_addr.h"
#include "sacred/render.h"
#include "settings/config/ddraw.h"
#include "settings/config/render.h"
#include "log.h"
#include "patch.h"

#include <cstring>
#include <string_view>

namespace
{
    using namespace Sacred;
    namespace TextureStream = DDrawRhi::TextureStream;
    using DDrawRhi::Surface;

    // The loader's table of entries (Texture.TMP), at cTextureLoader + 0x88, indexed by cTexture + 0x10.
#pragma pack(push, 1)
    struct Record
    {
        char name[0x20];
        uint16_t width, height;
        uint8_t type;
        uint32_t size;
        uint8_t slot;
        uint32_t offset;
        uint8_t _2E[0x50 - 0x2E];
    };
#pragma pack(pop)
    static_assert(sizeof(Record) == 0x50);

    // What cTextureLoader::load fills of a cTexture.
    struct LoadedTexture
    {
        uint8_t _00[0x10];
        uint32_t index;
        IDirectDrawSurface7* surface;
        uint32_t bytes;     // what the manager counts against its budget: 2 a pixel
        uint16_t width, height;
    };
    static_assert(offsetof(LoadedTexture, surface) == 0x14 && offsetof(LoadedTexture, width) == 0x1C);

    constexpr int kSlots = 32;
    constexpr uint32_t kMaxSide = 2048;

    // The first texture of each pak: its header there names the texture the loader's table does.
    bool pakMatches(const Record& r)
    {
        static int8_t known[kSlots] = {};   // engine thread only: 1 yes, -1 no
        if (r.slot >= kSlots)
        {
            return false;
        }
        if (!known[r.slot])
        {
            const bool ok = TextureStream::entryNamed(r.slot, r.offset, r.name, sizeof(r.name));
            known[r.slot] = ok ? 1 : -1;
            if (!ok)
            {
                LOG("Texture streaming: pak {} is not laid out as expected; its textures load as before", r.slot);
            }
        }
        return known[r.slot] > 0;
    }

    // As cTextureLoader::load, but the pixels come later. False: nothing done, the game's loader takes it.
    bool load(const void* loader, LoadedTexture& texture)
    {
        const Record* records = *reinterpret_cast<const Record* const*>(static_cast<const uint8_t*>(loader) + 0x88);
        if (!records || !texture.index || texture.surface)
        {
            return false;
        }
        const Record& r = records[texture.index];
        const bool packed = r.type == 4;
        if ((r.type > 2 && !packed && r.type != 6) || !r.width || !r.height || r.width > kMaxSide || r.height > kMaxSide)
        {
            return false;
        }
        TextureStream::Source source;
        source.slot = r.slot;
        source.type = r.type;
        source.width = r.width;
        source.height = r.height;
        source.offset = r.offset;
        source.size = r.size;
        const uint32_t pixelBytes = uint32_t(r.width) * r.height * source.bytesPerPixel();
        if ((packed ? r.size > pixelBytes * 2 : r.size < pixelBytes) || !r.size)
        {
            return false;
        }
        // A loose file in PAK\ replaces the entry.
        char loose[8 + sizeof(r.name) + 1] = ".\\PAK\\";
        strncat_s(loose, r.name, sizeof(r.name));
        if (GetFileAttributesA(loose) != INVALID_FILE_ATTRIBUTES || !pakMatches(r))
        {
            return false;
        }

        cTextureManager* manager = cTextureManager::instance();
        dxDriver7* driver = *Addr::g_pDxDriver;
        if (!manager || !driver)
        {
            return false;
        }
        Addr::cTextureManager_makeRoom(manager, 0, 0, 0, 0);
        DDPIXELFORMAT pf = {};
        pf.dwFlags = DDPF_ALPHAPIXELS | DDPF_ALPHA;     // the loader's flags
        pf.dwRGBAlphaBitMask = r.type == 6 ? 0xFF000000u : 0xF000u;
        Addr::dxDriver7_textureFormat(driver, r.type == 6 ? 32 : 16, &pf);
        IDirectDrawSurface7* surface = Addr::dxDriver7_createSurface(driver, 1, r.width, r.height, 1, &pf);
        if (!surface)
        {
            Addr::cTextureManager_purge(manager, 0);
            surface = Addr::dxDriver7_createSurface(driver, 1, r.width, r.height, 1, &pf);
        }
        if (!surface)
        {
            return false;
        }
        Surface* ours = Surface::from(surface);
        if (!ours || !ours->stream(source))
        {
            surface->Release();
            return false;
        }
        texture.surface = surface;
        texture.bytes = uint32_t(r.width) * r.height * 2;
        texture.width = r.width;
        texture.height = r.height;
        return true;
    }

    decltype(Addr::cTextureLoader_load)::Ptr g_origLoad = nullptr;

    bool __fastcall hookLoad(void* loader, void* edx, cTexture* texture)
    {
        LoadedTexture& t = *reinterpret_cast<LoadedTexture*>(texture);
        if (load(loader, t))
        {
            return true;
        }
        static uint32_t left = 0;   // engine thread only
        ++left;
        if (!(left & (left - 1)))
        {
            const Record* records = *reinterpret_cast<const Record* const*>(static_cast<const uint8_t*>(loader) + 0x88);
            const Record* r = records && t.index ? records + t.index : nullptr;
            LOG("Texture streaming: {} textures left to the game's loader (this one: type {}, {})", left,
                r ? int(r->type) : -1, r ? std::string_view(r->name, strnlen(r->name, sizeof(r->name))) : std::string_view());
        }
        return g_origLoad(loader, edx, texture);
    }
}

void TextureLoader::install()
{
    if (!Config::ddraw.nvrhi || !Config::render.textureStreaming)
    {
        return;
    }
    if (!Addr::cTextureLoader_load || !Addr::cTextureManager_makeRoom || !Addr::cTextureManager_purge || !Addr::g_pDxDriver ||
        !Addr::dxDriver7_textureFormat || !Addr::dxDriver7_createSurface || !Addr::g_pTextureManager)
    {
        LOG("Texture streaming: the game's loader was not found; textures load as before");
        return;
    }
    Patch::hook(g_origLoad, static_cast<uintptr_t>(Addr::cTextureLoader_load), &hookLoad, "cTextureLoader::load");
    LOG("Texture streaming: the game's pak textures load in the background");
}
