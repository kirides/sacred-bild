#include "diag/layout_check.h"
#include "ground_mesh.h"
#include "ground_textures.h"
#include "diag/d3d_stats.h"
#include "device_proxy.h"
#include "display/resolution.h"
#include "ddraw9/ground.h"
#include "settings/config/ddraw.h"
#include "settings/config/debug.h"
#include "settings/config/render.h"
#include "log.h"
#include "patch.h"
#include "sacred/world.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

namespace
{
    using namespace Sacred;
    namespace Ground = DDraw9::Ground;

    decltype(Addr::cWorldView_renderTileRow)::Ptr g_origTileRow = nullptr;
    decltype(Addr::cWorldView_drawTileLayers)::Ptr g_origLayers = nullptr;
    decltype(Addr::cQuadBatcher_add)::Ptr g_origAdd = nullptr;
    decltype(Addr::cQuadBatcher_setTexture)::Ptr g_origSetTexture = nullptr;

    constexpr int kTilesPerSector = Sector::size * Sector::size;
    constexpr int kLoaded = 192;            // loaded tiles per side (3x3 sectors)
    constexpr float kGroundZ = 0.9f;        // the game's z for ground quads (renderTileRow)
    // Corners in the game's vertex order: left, top, bottom, right. Offsets around the tile position (renderTileRow,
    // set by cWorldView_updateViewMetrics divided by the zoom), and which of the tile's height/light bytes they take.
    constexpr float kCornerX[4] = {-48.2f, 0.0f, 0.0f, 48.2f};
    constexpr float kCornerY[4] = {0.0f, -24.2f, 24.2f, 0.0f};
    constexpr int kCornerByte[4] = {0, 1, 3, 2};
    constexpr size_t kUvFloats = cWorldView::tileUvCells * 8;

    constexpr int kMaxSectorCaches = 16;    // the 9 loaded sectors and some the camera left recently

    using Build = GroundTextures::Result;

    // The fields a tile's quads are made of.
    struct TileKey
    {
        int32_t def = 0;
        uint32_t layers = 0;
        uint32_t heights = 0;
        uint32_t light = 0;
        bool operator==(const TileKey&) const = default;
    };

    // Quads of one pass (0 base tiles, 1.. layer passes) and texture groups (atlas pages), in the order the tiles were built.
    struct Group
    {
        uint16_t pass = 0;
        int8_t group0 = -1, group1 = -1;
        bool onePass = false;   // [Render] GroundOnePass tiles (Ground::OnePassVertex, two quads of room each)
        std::vector<Ground::Vertex> vertices;
        Ground::Mesh* mesh = nullptr;
        uint32_t uploaded = 0;  // quads in the mesh
    };

    // A loaded sector as the cache knows it: the sector objects are reused for other parts of the map.
    struct SectorId
    {
        Sector* sector = nullptr;
        const Tile* tiles = nullptr;
        int32_t x = 0, y = 0;
        bool operator==(const SectorId&) const = default;
    };

    struct SectorCache
    {
        SectorId id;
        uint32_t frame = 0;     // last frame it was used
        std::vector<Group> groups;
        std::vector<TileKey> keys = std::vector<TileKey>(kTilesPerSector);
        std::vector<uint8_t> built = std::vector<uint8_t>(kTilesPerSector);
        float minX = 0, minY = 0, maxX = 0, maxY = 0;
        bool any = false;
        bool stale = false;     // a tile changed: the sector starts over with the next frame
    };

    struct State
    {
        bool enabled = false;       // installed and not given up
        IDirect3DDevice7* real = nullptr;
        bool onePass = false;       // [Render] GroundOnePass on this device
        std::vector<std::unique_ptr<SectorCache>> caches;
        std::unique_ptr<GroundTextures::Source> textures;
        // What every cached quad depends on besides its tile.
        cMapData* mapData = nullptr;
        const TileDef* defs = nullptr;
        float uvs[kUvFloats] = {};
        bool uvsChecked = false;
        bool startOver = false;     // the textures are full: empty everything at the next frame

        // This frame.
        cWorldView* view = nullptr;
        bool active = false;        // the game's ground draws are skipped
        bool groundRows = false;    // a row with ground was walked
        bool rowWalked = false;     // the first row of the frame has been seen
        bool litLogged = false;
        bool haveOffset = false;
        float offsetX = 0, offsetY = 0;     // view position of loaded tile (0, 0)
        bool drawn = false;
        uint32_t frame = 0;
        SectorCache* slots[9] = {};

        // Statistics ([Debug] D3DStats).
        uint32_t tilesBuilt = 0, sectorResets = 0, draws = 0, frames = 0, offsetMismatches = 0;
        DWORD nextLog = 0;
    };
    State g;
    bool g_inRow = false;       // inside the game's renderTileRow while the cache draws the ground

    // renderTileRow builds every visible tile's quad (positions, cell coordinates, corner colors through byte stores
    // and dword loads that stall), adds it to the quad batcher, copies it into the blend layer list and, for water
    // and lava, into a water tile entry: ~7% of the render thread zoomed out. While the cache draws the ground only
    // the water entry needs it, so for other tiles the walk jumps from the start of the build to where the tile
    // goes on after it, as for a tile outside the screen (the only difference: the frame's count of drawn tiles, a
    // statistic, misses them).
    uintptr_t g_quadConstant = 0;   // operand of the replaced `fld dword ptr [...]` (1.0)
    uintptr_t g_quadResume = 0;     // the instruction after it
    uintptr_t g_quadSkip = 0;       // Addr::tileRowAfterGround

    __declspec(naked) void groundQuadStub()
    {
        __asm
        {
            cmp byte ptr [g_inRow], 0
            je keep
            mov eax, dword ptr [esp + 0x64]     // the tile's type byte (+0x1F); eax is free here
            and eax, 0xF0
            cmp eax, 0x90                       // water
            je keep
            cmp eax, 0xA0                       // lava
            je keep
            jmp dword ptr [g_quadSkip]
        keep:
            mov eax, dword ptr [g_quadConstant]
            fld dword ptr [eax]
            jmp dword ptr [g_quadResume]
        }
    }

    bool installQuadSkip()
    {
        const uintptr_t site = Addr::tileRowGroundQuad;
        if (!site || !Addr::tileRowAfterGround || !Patch::verify(site, {0xD9, 0x05}) ||
            !Patch::verify(Addr::tileRowAfterGround, {0xF6, 0x84, 0x24, 0x90, 0x00, 0x00, 0x00, 0x10}))
        {
            return false;
        }
        g_quadConstant = *reinterpret_cast<const uint32_t*>(site + 2);
        g_quadResume = site + 6;
        g_quadSkip = Addr::tileRowAfterGround;
        uint8_t jump[6] = {0xE9, 0, 0, 0, 0, 0x90};     // jmp groundQuadStub; nop
        const int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&groundQuadStub) - (site + 5));
        std::memcpy(jump + 1, &rel, sizeof(rel));
        return Patch::write(site, jump, sizeof(jump));
    }

    void releaseCache(SectorCache& c)
    {
        for (Group& group : c.groups)
        {
            Ground::releaseMesh(group.mesh);
        }
        c.groups.clear();
        std::fill(c.built.begin(), c.built.end(), uint8_t(0));
        c.any = false;
    }

    // Forgets every cached tile and the textures they named.
    void resetAll()
    {
        for (auto& c : g.caches)
        {
            releaseCache(*c);
        }
        g.caches.clear();
        if (g.textures)
        {
            g.textures->reset();
        }
        std::fill(std::begin(g.slots), std::end(g.slots), nullptr);
    }

    void disable(const char* why)
    {
        if (!g.enabled)
        {
            return;
        }
        LOG("Ground mesh: off for this session, {}", why);
        g.enabled = false;
        g.active = false;
        resetAll();
        g.textures.reset();
    }

    TileKey readKey(const Tile& tile)
    {
        TileKey key{tile.def, tile.layers};
        std::memcpy(&key.heights, tile.heights, sizeof(key.heights));
        std::memcpy(&key.light, tile.light, sizeof(key.light));
        return key;
    }

    Group& group(SectorCache& c, uint16_t pass, int group0, int group1, bool onePass = false)
    {
        for (Group& gr : c.groups)
        {
            if (gr.pass == pass && gr.group0 == group0 && gr.group1 == group1 && gr.onePass == onePass)
            {
                return gr;
            }
        }
        Group& gr = c.groups.emplace_back();
        gr.pass = pass;
        gr.onePass = onePass;
        gr.group0 = static_cast<int8_t>(group0);
        gr.group1 = static_cast<int8_t>(group1);
        return gr;
    }

    // The tile definition's texture and cell, through the atlas.
    struct Corners
    {
        float u[4], v[4];
        int group;
        uint32_t entry;
    };

    Build corners(uint32_t defIndex, uint32_t cell, Corners& out)
    {
        const GroundTextures::Texture* slot = nullptr;
        const Build b = g.textures->resolve(g.defs[defIndex].texture, slot);
        if (b != Build::Ok)
        {
            return b;
        }
        out.group = slot->group;
        out.entry = slot->entry;
        // Cells past the table read on into the view, as the game's do; the table holds 18.
        cell = std::min<uint32_t>(cell, cWorldView::tileUvCells - 1);
        for (int i = 0; i < 4; ++i)
        {
            out.u[i] = g.uvs[cell * 8 + i * 2] * slot->scaleU + slot->offsetU;
            out.v[i] = g.uvs[cell * 8 + i * 2 + 1] * slot->scaleV + slot->offsetV;
        }
        return Build::Ok;
    }

    void grow(SectorCache& c, const float (&x)[4], const float (&y)[4])
    {
        for (int i = 0; i < 4; ++i)
        {
            if (!c.any)
            {
                c.minX = c.maxX = x[i];
                c.minY = c.maxY = y[i];
                c.any = true;
            }
            c.minX = std::min(c.minX, x[i]);
            c.maxX = std::max(c.maxX, x[i]);
            c.minY = std::min(c.minY, y[i]);
            c.maxY = std::max(c.maxY, y[i]);
        }
    }

    // [Render] GroundOnePass: the samples of one tile quad (ff.hlsl's groundOnePass), from the atlas's first two pages.
    struct OneTile
    {
        Ground::OnePassVertex v[4] = {};
        int samples = 0;
        static constexpr int kMax = 6;

        static bool page(const Corners& c) { return c.group == 0 || c.group == 1; }
        void add(const Corners& c, uint32_t role)
        {
            for (int i = 0; i < 4; ++i)
            {
                v[i].uv[samples][0] = c.u[i];
                v[i].uv[samples][1] = c.v[i];
                v[i].roles |= role << (2 * samples) | (c.group == 1 ? 1u << (16 + samples) : 0u);
            }
            ++samples;
        }
    };

    void appendQuad(SectorCache& c, Group& gr, const float (&x)[4], const float (&y)[4], const DWORD (&diffuse)[4],
        const Corners& stage0, const Corners* stage1)
    {
        for (int i = 0; i < 4; ++i)
        {
            Ground::Vertex v;
            v.x = x[i];
            v.y = y[i];
            v.diffuse = diffuse[i];
            v.u0 = stage0.u[i];
            v.v0 = stage0.v[i];
            v.u1 = stage1 ? stage1->u[i] : 0.0f;
            v.v1 = stage1 ? stage1->v[i] : 0.0f;
            v.slots = stage0.entry | (stage1 ? stage1->entry << 16 : 0u);
            gr.vertices.push_back(v);
        }
        grow(c, x, y);
    }

    // The base quad and the blend layer quads of tile `t`, as renderTileRow and drawTileLayers make them.
    Build buildTile(SectorCache& c, int t, const Tile& tile, const TileKey& key)
    {
        const int row = t / 64, col = t % 64;
        const float px = 48.0f * static_cast<float>(col - row);
        const float py = 24.0f * static_cast<float>(col + row);
        const int8_t* heights = tile.heights;
        const uint8_t* light = tile.light;
        float x[4], y[4];
        DWORD diffuse[4];
        for (int i = 0; i < 4; ++i)
        {
            const int b = kCornerByte[i];
            x[i] = px + kCornerX[i];
            y[i] = py + kCornerY[i] - static_cast<float>(heights[b]);
            diffuse[i] = 0xFF000000u | 0x010101u * light[b];
        }

        Corners base;
        Build b = corners(static_cast<uint32_t>(key.def), g.defs[static_cast<uint32_t>(key.def)].uvCell, base);
        if (b != Build::Ok)
        {
            return b;
        }
        // One pass: the base and as many layers as fit in one quad, the rest (in order) as their passes draw them.
        std::optional<OneTile> one;
        if (g.onePass && OneTile::page(base))
        {
            one.emplace();
            for (int i = 0; i < 4; ++i)
            {
                one->v[i].x = x[i];
                one->v[i].y = y[i];
                one->v[i].diffuse = diffuse[i];
            }
            one->add(base, 1);
        }
        else
        {
            appendQuad(c, group(c, 0, base.group, -1), x, y, diffuse, base, nullptr);
        }
        bool overflow = !one;

        // Pass 0 (and every even one) draws two-texture records, the odd ones one-texture records; a chain moves on
        // to the next pass at each change of kind.
        auto record = Addr::layerRecordCache.ptr();
        cMapData* mapData = g.mapData;
        uint32_t id = key.layers;
        int pass = 0;
        for (int n = 0; id && n < 256; ++n)
        {
            const LayerRecord* r = record(mapData, nullptr, id);
            if (!r)
            {
                break;
            }
            const uint32_t defs = r->defs;
            const uint32_t next = r->next;
            const uint32_t a = defs & 0x1FFFF, second = defs >> 17;
            const bool twoTextures = second != 0;
            if (twoTextures != (pass % 2 == 0))
            {
                ++pass;
            }
            Corners c0, c1;
            b = corners(a, a % cWorldView::tileUvCells, c0);
            if (b == Build::Ok && twoTextures)
            {
                b = corners(second, second % cWorldView::tileUvCells, c1);
            }
            if (b != Build::Ok)
            {
                return b;
            }
            if (!overflow && one->samples + (twoTextures ? 2 : 1) <= OneTile::kMax && OneTile::page(c0) &&
                (!twoTextures || OneTile::page(c1)))
            {
                one->add(c0, twoTextures ? 2 : 1);
                if (twoTextures)
                {
                    one->add(c1, 3);
                }
            }
            else
            {
                overflow = true;
                appendQuad(c, group(c, static_cast<uint16_t>(1 + pass), c0.group, twoTextures ? c1.group : -1), x, y,
                    diffuse, c0, twoTextures ? &c1 : nullptr);
            }
            id = next;
        }
        if (one)
        {
            Group& gr = group(c, 0, 0, 1, true);
            const auto* raw = reinterpret_cast<const Ground::Vertex*>(one->v);
            gr.vertices.insert(gr.vertices.end(), raw, raw + 8);
            grow(c, x, y);
        }
        c.keys[t] = key;
        c.built[t] = 1;
        ++g.tilesBuilt;
        return Build::Ok;
    }

    // The loaded sector in `slot`; false if it has no tiles.
    bool sectorId(int slot, SectorId& id)
    {
        id.sector = g.view->sectors[slot];
        id.tiles = id.sector ? id.sector->tiles : nullptr;
        if (!id.tiles)
        {
            return false;
        }
        id.x = id.sector->originX;
        id.y = id.sector->originY;
        return true;
    }

    SectorCache* findCache(const SectorId& id)
    {
        for (auto& c : g.caches)
        {
            if (c->id == id)
            {
                return c.get();
            }
        }
        return nullptr;
    }

    SectorCache* cacheFor(const SectorId& id)
    {
        if (SectorCache* c = findCache(id))
        {
            return c;
        }
        if (g.caches.size() >= kMaxSectorCaches)
        {
            // The least recently used one that isn't in use this frame.
            auto oldest = g.caches.end();
            for (auto it = g.caches.begin(); it != g.caches.end(); ++it)
            {
                if ((*it)->frame != g.frame && (oldest == g.caches.end() || (*it)->frame < (*oldest)->frame))
                {
                    oldest = it;
                }
            }
            if (oldest == g.caches.end())
            {
                return nullptr;
            }
            releaseCache(**oldest);
            g.caches.erase(oldest);
        }
        auto& c = g.caches.emplace_back(std::make_unique<SectorCache>());
        c->id = id;
        return c.get();
    }

    // Tile `t` of loaded sector `slot` in the cache, built if it isn't or if it changed.
    bool visitTile(int slot, int t)
    {
        SectorId id;
        if (!sectorId(slot, id))
        {
            return true;
        }
        SectorCache* c = g.slots[slot];
        if (!c || !(c->id == id))
        {
            c = cacheFor(id);
            if (!c)
            {
                return true;
            }
            g.slots[slot] = c;
        }
        c->frame = g.frame;
        const Tile& tile = id.tiles[t];
        const TileKey key = readKey(tile);
        if (c->built[t])
        {
            if (c->keys[t] == key)
            {
                return true;
            }
            // Quads can't be taken out of the buffers: the sector starts over, but not in the middle of the walk (the
            // tiles it had already visited would be missing from this frame, black patches wherever the lights
            // change every frame). This frame draws it as it is; the next builds it again.
            c->stale = true;
            return true;
        }
        switch (buildTile(*c, t, tile, key))
        {
        case Build::Ok:
            return true;
        case Build::Full:
            LOG("Ground mesh: textures full ({}), starting over", g.textures->summary());
            g.startOver = true;
            return false;
        case Build::Unsupported:
            disable("a ground texture can't be made available to the quads");
            return false;
        }
        return false;
    }

    // Builds what is new in the row the game is about to walk, and takes the view offset from it.
    void visitRow(cWorldView* self, const RowPos& pos)
    {
        if (g.startOver || pos.sector < 0 || pos.sector > 8 || pos.tile < 0 || pos.tile > 0xFFF)
        {
            return;
        }
        const int r0 = pos.sector / 3 * 64 + pos.tile / 64;
        const int c0 = pos.sector % 3 * 64 + pos.tile % 64;
        const float ox = pos.x - 48.0f * static_cast<float>(c0 - r0);
        const float oy = pos.y - 24.0f * static_cast<float>(c0 + r0);
        if (!g.haveOffset)
        {
            g.haveOffset = true;
            g.offsetX = ox;
            g.offsetY = oy;
        }
        else if ((ox != g.offsetX || oy != g.offsetY) && g.offsetMismatches++ < 10)
        {
            LOG("Ground mesh: row at ({}, {}) sector {} tile {} gives view offset ({}, {}), the frame's first row ({}, {})",
                pos.x, pos.y, pos.sector, pos.tile, ox, oy, g.offsetX, g.offsetY);
        }
        const int length = self->rowLength;
        // Tile j of the row is (r0 - j, c0 + j) in the loaded tiles.
        for (int j = 0; j < length && g.active; ++j)
        {
            const int r = r0 - j, c = c0 + j;
            if (r < 0 || c >= kLoaded)
            {
                break;
            }
            if (!visitTile(r / 64 * 3 + c / 64, r % 64 * 64 + c % 64))
            {
                // This frame's ground is incomplete: the rows still skip the game's ground draws, the next frame
                // starts over (or the game draws it again).
                return;
            }
        }
    }

    bool drawCallback(IDirect3DDevice7* real, void* context)
    {
        return Ground::draw(real, *static_cast<const Ground::Draw*>(context));
    }

    bool upload(Group& gr)
    {
        const uint32_t quads = static_cast<uint32_t>(gr.vertices.size() / 4);
        if (quads == gr.uploaded && gr.mesh)
        {
            return true;
        }
        if (!gr.mesh || Ground::capacity(gr.mesh) < quads)
        {
            // A new buffer with room to grow; Direct3D keeps the old one alive for frames still in flight.
            const uint32_t capacity = std::max({quads + quads / 2, Ground::capacity(gr.mesh) * 2, 1024u});
            Ground::releaseMesh(gr.mesh);
            gr.uploaded = 0;
            gr.mesh = Ground::createMesh(g.real, capacity);
            if (!gr.mesh)
            {
                return false;
            }
        }
        if (!Ground::write(g.real, gr.mesh, gr.uploaded, gr.vertices.data() + size_t(gr.uploaded) * 4,
                quads - gr.uploaded))
        {
            return false;
        }
        gr.uploaded = quads;
        return true;
    }

    // The ground as drawTileLayers would leave it: base tiles, then the layer passes with their render flag.
    void drawGround(IDirect3DDevice7* device)
    {
        DeviceProxy* proxy = DeviceProxy::instance();
        if (!proxy || device != proxy || !g.haveOffset || !g.groundRows)
        {
            return;
        }
        const float zoom = g.view->zoom;
        if (!(zoom > 0.0f))
        {
            return;
        }
        const float invZoom = 1.0f / zoom;
        const float width = static_cast<float>(Resolution::width());
        const float height = static_cast<float>(Resolution::height());
        // Zoomed, the game places its statics at (x - half) / zoom + half: half * zoom on from the view's corner, in
        // units of the zoomed view. The ground's offset holds the whole units of that only (x87, so 1280 * 1.3f is
        // 1663.9999): up to a unit apart, a line of the ground (the snow under a cliff) showed past a static's edge.
        // The ground takes the fraction too.
        auto fraction = [&](float half) {
            const double shift = static_cast<double>(half) * static_cast<double>(zoom);
            return static_cast<float>(shift - std::floor(shift));
        };
        const float shiftX = fraction(width * 0.5f), shiftY = fraction(height * 0.5f);
        int maxPass = -1;
        float slotX[9], slotY[9];
        bool visible[9] = {};
        for (int s = 0; s < 9; ++s)
        {
            // Every loaded sector the cache has, walked this frame or not: water tiles filling up their list make the
            // walk draw the ground halfway down the screen, before the rows below are walked.
            SectorCache* c = g.slots[s];
            SectorId id;
            if (!c && sectorId(s, id))
            {
                c = findCache(id);
                g.slots[s] = c;
            }
            if (!c || !c->any)
            {
                continue;
            }
            c->frame = g.frame;
            // Loaded tile (64 * row, 64 * column) of this slot.
            const int sr = s / 3 * 64, sc = s % 3 * 64;
            slotX[s] = g.offsetX + shiftX + 48.0f * static_cast<float>(sc - sr);
            slotY[s] = g.offsetY + shiftY + 24.0f * static_cast<float>(sc + sr);
            if ((c->maxX + slotX[s]) * invZoom < 0.0f || (c->minX + slotX[s]) * invZoom > width ||
                (c->maxY + slotY[s]) * invZoom < 0.0f || (c->minY + slotY[s]) * invZoom > height)
            {
                continue;
            }
            visible[s] = true;
            for (Group& gr : c->groups)
            {
                if (!upload(gr))
                {
                    disable("a vertex buffer could not be created or filled");
                    return;
                }
                maxPass = std::max(maxPass, static_cast<int>(gr.pass));
            }
        }
        RenderFlags* flags = RenderFlags::instance();
        bool failed = false;
        for (int pass = 0; pass <= maxPass && !failed; ++pass)
        {
            const bool twoTextures = pass >= 1 && (pass - 1) % 2 == 0;
            if (pass >= 1)
            {
                flags->set(RenderFlags::oneTextureLayers, !twoTextures);
            }
            for (int s = 0; s < 9 && !failed; ++s)
            {
                if (!visible[s])
                {
                    continue;
                }
                for (Group& gr : g.slots[s]->groups)
                {
                    if (gr.pass != pass || !gr.uploaded)
                    {
                        continue;
                    }
                    // Stage 1 only for two-texture layers (and the one-pass tiles' second page); elsewhere the game leaves
                    // it as it is.
                    proxy->SetTexture(0, g.textures->surface(gr.group0));
                    if (twoTextures || gr.onePass)
                    {
                        proxy->SetTexture(1, g.textures->surface(gr.group1));
                    }
                    Ground::Draw d = {gr.mesh, 0, gr.onePass ? gr.uploaded / 2 : gr.uploaded, invZoom, slotX[s] * invZoom,
                        slotY[s] * invZoom, kGroundZ, gr.onePass};
                    if (g.textures->arrays())
                    {
                        d.arrays[0] = gr.group0;
                        d.arrays[1] = twoTextures || gr.onePass ? gr.group1 : -1;
                    }
                    if (!proxy->drawDirect(&drawCallback, &d))
                    {
                        failed = true;
                        break;
                    }
                    ++g.draws;
                }
            }
        }
        if (maxPass >= 1)
        {
            flags->set(RenderFlags::oneTextureLayers, true);
        }
        if (failed)
        {
            disable("the render state at the ground needs something its shader doesn't do");
        }
    }

    bool dynamicLight();

    void __fastcall hookTileRow(cWorldView* self, void* edx, IDirect3DDevice7* device, RowPos* rowPos, int detail)
    {
        if (g.active && self == g.view && !g.rowWalked)
        {
            // The world render turns the lit ground on after the frame began (caves: the light falls off around the
            // hero and the light sources, darker towards the walls): the game draws this frame's ground itself.
            g.rowWalked = true;
            if (dynamicLight())
            {
                g.active = false;
                if (!g.litLogged)
                {
                    g.litLogged = true;
                    LOG("Ground mesh: the game lights the ground itself here (caves), its own ground draws are used");
                }
            }
        }
        if (!g.active || self != g.view)
        {
            g_origTileRow(self, edx, device, rowPos, detail);
            return;
        }
        if (detail)
        {
            g.groundRows = true;
            visitRow(self, *rowPos);
        }
        g_inRow = g.active;
        g_origTileRow(self, edx, device, rowPos, detail);
        g_inRow = false;
        // The game's blend layer list (for drawTileLayers) is not used: keep it empty, so it never fills up and asks
        // for a flush in the middle of the walk.
        self->layeredTileCount = 0;
    }

    void __fastcall hookAdd(cQuadBatcher* self, void* edx, IDirect3DDevice7* device, const float* quad)
    {
        if (!g_inRow)
        {
            g_origAdd(self, edx, device, quad);
        }
    }

    void __fastcall hookSetTexture(cQuadBatcher* self, void* edx, IDirect3DDevice7* device, uint32_t handle)
    {
        if (!g_inRow)
        {
            g_origSetTexture(self, edx, device, handle);
        }
    }

    // After the rows (or in the middle of them, before water tiles the walk flushes early): the cached ground once per
    // frame instead of the game's layers.
    void __fastcall hookLayers(cWorldView* self, void* edx, IDirect3DDevice7* device)
    {
        if (!g.active || self != g.view)
        {
            g_origLayers(self, edx, device);
            return;
        }
        if (!g.drawn)
        {
            g.drawn = true;
            drawGround(device);
        }
    }

    bool dynamicLight()
    {
        const WorldState* ws = WorldState::instance();
        return ws && ws->tileRendererLit();
    }

    void logStats()
    {
        if (!g.textures)
        {
            return;
        }
        ++g.frames;
        const DWORD now = GetTickCount();
        if (!g.nextLog)
        {
            g.nextLog = now + 5000;
            return;
        }
        if (static_cast<int>(now - g.nextLog) < 0)
        {
            return;
        }
        g.nextLog = now + 5000;
        size_t quads = 0, groups = 0;
        for (auto& c : g.caches)
        {
            groups += c->groups.size();
            for (const Group& gr : c->groups)
            {
                quads += gr.vertices.size() / 4;
            }
        }
        const double f = std::max<double>(g.frames, 1);
        LOG("Ground mesh: {} sectors cached ({} groups, {} quads), {:.0f} draws per frame, {} tiles built, {} sector "
            "restarts, {}", g.caches.size(), groups, quads, g.draws / f, g.tilesBuilt, g.sectorResets, g.textures->summary());
        g.frames = g.draws = g.tilesBuilt = g.sectorResets = 0;
    }
}

void GroundMesh::install()
{
    if (!Config::render.groundMesh)
    {
        return;
    }
    if (!Config::ddraw.own())
    {
        LOG("Ground mesh: off, it needs [DDraw] Backend=d3d9 or nvrhi");
        return;
    }
    if (!Addr::cWorldView_renderTileRow || !Addr::cWorldView_drawTileLayers || !Addr::cQuadBatcher_add ||
        !Addr::cQuadBatcher_setTexture || !Addr::renderFlags_instance || !Addr::renderFlags_set ||
        !Addr::worldState_instance || !Addr::layerRecordCache || !Addr::cTextureManager_get || !Addr::g_pTextureManager)
    {
        LOG("Ground mesh: off, game code not found");
        return;
    }
    if (!Sacred::Layout::worldRows() || !Sacred::Layout::worldZoom())
    {
        LOG("Ground mesh: off, the world view is laid out differently in this exe");
        return;
    }
    Patch::begin();
    Patch::hook(g_origTileRow, Addr::cWorldView_renderTileRow, &hookTileRow, "cWorldView::renderTileRow (ground mesh)");
    Patch::hook(g_origLayers, Addr::cWorldView_drawTileLayers, &hookLayers, "cWorldView::drawTileLayers (ground mesh)");
    Patch::hook(g_origAdd, Addr::cQuadBatcher_add, &hookAdd, "cQuadBatcher::add");
    Patch::hook(g_origSetTexture, Addr::cQuadBatcher_setTexture, &hookSetTexture, "cQuadBatcher::setTexture");
    if (Patch::commit())
    {
        g.enabled = true;
        LOG("Ground mesh: on, the ground is drawn from vertex buffers per sector{}",
            installQuadSkip() ? "; the row walk builds quads for water tiles only" : "");
    }
}

bool GroundMesh::active()
{
    return g.active;
}

void GroundMesh::beginFrame(cWorldView* view, IDirect3DDevice7* device)
{
    g.active = false;
    if (!g.enabled || !view)
    {
        return;
    }
    DeviceProxy* proxy = DeviceProxy::instance();
    if (!proxy || device != proxy)
    {
        return;
    }
    if (g.real != proxy->real())
    {
        // A new device: the buffers belonged to the old one.
        resetAll();
        g.real = proxy->real();
        if (!Ground::available(g.real))
        {
            disable("the device can't run its vertex shader");
            return;
        }
        g.onePass = false;
        if (Ground::bindless(g.real))
        {
            g.textures = GroundTextures::makeBindless(g.real);
            LOG("Ground mesh: textures named by the quads (bindless)");
        }
        else
        {
            const bool arrays = Config::render.groundArrays && Ground::arrays(g.real);
            g.textures = arrays ? GroundTextures::makeArrays(g.real) : GroundTextures::makeAtlas();
            g.onePass = Config::render.groundOnePass && Ground::onePass(g.real);
            LOG("Ground mesh: textures copied into {}{}", arrays ? "texture arrays (GroundArrays)" : "atlas pages",
                g.onePass ? ", one quad a tile (GroundOnePass)" : "");
        }
    }
    ++g.frame;
    g.view = view;
    g.groundRows = false;
    g.rowWalked = false;
    g.haveOffset = false;
    g.drawn = false;
    std::fill(std::begin(g.slots), std::end(g.slots), nullptr);
    for (auto& c : g.caches)
    {
        if (c->stale)
        {
            c->stale = false;
            releaseCache(*c);
            ++g.sectorResets;
        }
    }

    // Another map (tile definitions, cell coordinates) or full textures: everything is built again.
    cMapData* mapData = view->mapData;
    const TileDef* defs = mapData ? mapData->tileDefs : nullptr;
    if (!defs)
    {
        return;
    }
    float uvs[kUvFloats];
    std::memcpy(uvs, view->tileUvs, sizeof(uvs));
    if (g.startOver || mapData != g.mapData || defs != g.defs || std::memcmp(uvs, g.uvs, sizeof(uvs)) != 0)
    {
        if (g.mapData || g.startOver)
        {
            LOG("Ground mesh: {}, building the ground again", g.startOver ? "textures full" : "new map data");
        }
        resetAll();
        g.startOver = false;
        g.mapData = mapData;
        g.defs = defs;
        std::memcpy(g.uvs, uvs, sizeof(uvs));
        if (!g.uvsChecked)
        {
            // The cells must lie inside their sheet: the atlas copies hold the sheet and a one-texel gutter.
            g.uvsChecked = true;
            for (float uv : g.uvs)
            {
                if (!(uv >= -0.01f && uv <= 1.01f))
                {
                    LOG("Ground mesh: tile cell coordinate {} outside its texture", uv);
                    disable("the tile cells don't fit the atlas");
                    return;
                }
            }
        }
    }
    // The game lights the ground through another renderer in this mode: leave the ground to it.
    if (dynamicLight())
    {
        return;
    }
    g.active = true;
    if (Config::debug.d3dStats)
    {
        logStats();
    }
}
