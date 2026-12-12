#include "sounds.h"
#include "log.h"
#include "overlay.h"
#include "patch.h"
#include "engine/gear_addr.h"

#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace
{
    using namespace Gear;

    struct Sound
    {
        std::string mod, path;
        uint32_t type = 0, offset = 0, size = 0;
        std::vector<unsigned char> data;   // read on first use
        bool read = false;
    };

    std::unordered_map<uint32_t, Sound> g_sounds;
    std::mutex g_lock;
    uint32_t g_chunk[3] = {};
    decltype(Addr::cMSS_getSoundChunk)::Ptr g_chunkOrig = nullptr;
    decltype(Addr::cMSS_findCached)::Ptr g_cacheOrig = nullptr;

    bool readPak(const std::string& mod, const std::string& path)
    {
        FILE* f = _wfopen(std::wstring(path.begin(), path.end()).c_str(), L"rb");
        if (!f)
        {
            LOG("Sounds: {}: cannot open {}", mod, path);
            return false;
        }
        unsigned char header[0x100] = {};
        uint32_t count = 0;
        if (fread(header, 1, sizeof header, f) != sizeof header || std::memcmp(header, "SND", 3) != 0)
        {
            LOG("Sounds: {}: {} is not a sound.pak", mod, path);
            fclose(f);
            return false;
        }
        std::memcpy(&count, header + 4, 4);
        std::vector<uint32_t> dir(size_t(count) * 3);
        if (count > 200000 || fread(dir.data(), 12, count, f) != count)
        {
            LOG("Sounds: {}: the directory of {} is cut short", mod, path);
            fclose(f);
            return false;
        }
        fclose(f);
        size_t n = 0;
        for (uint32_t id = 0; id < count; ++id)
        {
            const uint32_t type = dir[id * 3], offset = dir[id * 3 + 1], size = dir[id * 3 + 2];
            if (size && offset >= 0x100 && (type == 0x20 || type == 0x21))
            {
                g_sounds[id] = Sound{mod, path, type, offset, size, {}, false};
                ++n;
            }
        }
        LOG("Sounds: {}: {} sound(s)", mod, n);
        return true;
    }

    Sound* find(uint32_t id)
    {
        auto it = g_sounds.find(id);
        return it == g_sounds.end() ? nullptr : &it->second;
    }

    // The entry the play function reads: the mod's type and size (its data comes from the cache hook).
    uint32_t* __fastcall hookChunk(void* mss, void*, uint32_t id)
    {
        if (Sound* s = find(id))
        {
            g_chunk[0] = s->type;
            g_chunk[1] = 0;
            g_chunk[2] = s->size;
            return g_chunk;
        }
        return g_chunkOrig(mss, nullptr, id);
    }

    void* __fastcall hookCache(void* mss, void*, uint32_t id, uint32_t* size)
    {
        Sound* s = find(id);
        if (!s)
        {
            return g_cacheOrig(mss, nullptr, id, size);
        }
        std::lock_guard lock(g_lock);
        if (!s->read)
        {
            s->read = true;
            FILE* f = _wfopen(std::wstring(s->path.begin(), s->path.end()).c_str(), L"rb");
            if (f)
            {
                s->data.resize(s->size);
                if (_fseeki64(f, s->offset, SEEK_SET) != 0 || fread(s->data.data(), 1, s->size, f) != s->size)
                {
                    s->data.clear();
                }
                fclose(f);
            }
            if (s->data.empty())
            {
                LOG("Sounds: {}: sound {} cannot be read from {}", s->mod, id, s->path);
            }
            else
            {
                LOG("Sounds: {}: sound {} read ({} bytes)", s->mod, id, s->size);
            }
        }
        if (s->data.empty())
        {
            return g_cacheOrig(mss, nullptr, id, size);
        }
        if (size)
        {
            *size = s->size;
        }
        return s->data.data();
    }
}

bool Sounds::install()
{
    for (const auto& [mod, path] : Overlay::soundPaks())
    {
        readPak(mod, path);
    }
    if (g_sounds.empty())
    {
        return true;
    }
    if (!Addr::cMSS_getSoundChunk || !Addr::cMSS_findCached)
    {
        LOG("Sounds: this Sacred.exe is not known: the mods' {} sound(s) are not used", g_sounds.size());
        g_sounds.clear();
        return false;
    }
    return Patch::hook(g_chunkOrig, Addr::cMSS_getSoundChunk, hookChunk, "cMSS_getSoundChunk")
        && Patch::hook(g_cacheOrig, Addr::cMSS_findCached, hookCache, "cMSS_findCached");
}

size_t Sounds::count()
{
    return g_sounds.size();
}
