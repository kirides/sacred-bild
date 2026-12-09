#include "static_placeholders.h"
#include "engine/sacred_addr.h"
#include "log.h"
#include "patch.h"

#include <atomic>
#include <cstdlib>
#include <cstring>

namespace
{
    using namespace Sacred;

    // The item (sprite descriptor) table: 0x80 bytes an entry, ids 1 .. 0x7E5F (ENG 0x425EA0), the name at +0x37.
    constexpr uint32_t kItems = 0x7E60;
    constexpr uint32_t kItemSize = 0x80;
    constexpr uint32_t kItemName = 0x37;

    // How far a placeholder may stand from its piece (one of the tower's is a unit off).
    constexpr int32_t kNear = 2;

    // Static record (64 bytes): +4 item, +0xE x, +0x12 y, +0x2B floor.
    int32_t item(const uint8_t* r) { int32_t v; std::memcpy(&v, r + 4, 4); return v; }
    int32_t x(const uint8_t* r) { int32_t v; std::memcpy(&v, r + 0xE, 4); return v; }
    int32_t y(const uint8_t* r) { int32_t v; std::memcpy(&v, r + 0x12, 4); return v; }
    int16_t floorOf(const uint8_t* r) { int16_t v; std::memcpy(&v, r + 0x2B, 2); return v; }

    uint8_t* const* g_items = nullptr;      // the global holding the table
    bool g_mapCacheHook = false;
    StaticPlaceholders::Lookup g_original = nullptr;
    // Per item: 0 not looked at yet, 1 not a placeholder, 2 placeholder.
    std::atomic<uint8_t> g_kind[kItems];

    bool placeholder(int32_t id)
    {
        if (id <= 0 || static_cast<uint32_t>(id) >= kItems || !g_items)
        {
            return false;
        }
        uint8_t k = g_kind[id].load(std::memory_order_relaxed);
        if (!k)
        {
            const uint8_t* table = *g_items;
            if (!table)
            {
                return false;   // not loaded yet: ask again later
            }
            k = std::strncmp(reinterpret_cast<const char*>(table + id * kItemSize + kItemName), "DUMMY", 6) == 0 ? 2 : 1;
            g_kind[id].store(k, std::memory_order_relaxed);
        }
        return k == 2;
    }

    uint8_t* __fastcall hookRecords(void* map, void* edx, uint32_t id)
    {
        uint8_t* record = g_original(map, edx, id);
        if (record)
        {
            StaticPlaceholders::recordLoaded(map, id, record, g_original);
        }
        return record;
    }
}

void StaticPlaceholders::recordLoaded(void* map, uint32_t id, uint8_t* record, Lookup lookup)
{
    if (id < 2 || !placeholder(item(record)))
    {
        return;
    }
    const uint8_t* piece = lookup(map, nullptr, id - 1);
    if (!piece || std::abs(x(piece) - x(record)) > kNear || std::abs(y(piece) - y(record)) > kNear || floorOf(piece) == floorOf(record) || placeholder(item(piece)))
    {
        return;
    }
    const int32_t replacement = item(piece);
    std::memcpy(record + 4, &replacement, 4);
    static std::atomic<int> s_logged{0};
    if (s_logged.fetch_add(1) < 16)
    {
        LOG("Static placeholders: static {} (floor {}) shows item {} of static {} instead of a DUMMY", id, floorOf(record),
            replacement, id - 1);
    }
}

void StaticPlaceholders::setMapCacheHook(bool on)
{
    g_mapCacheHook = on;
}

void StaticPlaceholders::install()
{
    // The item table global, from objects2's static-object code (mov ecx, [table]; call sprite).
    const uintptr_t s = Addr::objects2StaticSprite;
    if (!s || !Addr::recordCache || !Patch::verify(s + 0x01B, {0x8B, 0x0D}) || !Patch::verify(s + 0x022, {0xE8}))
    {
        LOG("Static placeholders: the code is not the expected one; DUMMY objects show as the game has them");
        return;
    }
    g_items = *reinterpret_cast<uint8_t* const* const*>(s + 0x01D);
    if (!g_mapCacheHook)
    {
        Patch::hook(g_original, Addr::recordCache, &hookRecords, "recordCache (placeholders)");
    }
}
