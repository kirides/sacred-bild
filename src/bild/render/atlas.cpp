#include "render/atlas.h"
#include "diag/d3d_stats.h"
#include "ddrawrhi/surface.h"
#include "settings/config/ddraw.h"
#include "log.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <span>
#include <string>

namespace
{
    // Private data tag for the destruction trackers attached to game textures.
    // {5F0C2B71-8E3A-4C4B-9D12-6A1F3E7B2C90}
    constexpr GUID kTrackerGuid = {0x5f0c2b71, 0x8e3a, 0x4c4b, {0x9d, 0x12, 0x6a, 0x1f, 0x3e, 0x7b, 0x2c, 0x90}};

    // A copy is dropped for good once its texture changed this often.
    constexpr uint8_t kMaxChanges = 8;
    // A texture used with alternating addressing modes keeps its gutter after this many refills.
    constexpr uint8_t kMaxEdgeSwitches = 4;

    // Textures whose tracker was released: the surface was destroyed (or its private data replaced). Filled from
    // any thread, possibly while DirectDraw holds its own lock, so it never waits for the renderer.
    struct DestroyedQueue
    {
        std::mutex mutex;
        std::vector<std::pair<IDirectDrawSurface7*, uint32_t>> items;
        std::atomic<bool> pending{false};
    };

    // Never freed: trackers can outlive the atlas. Created when the DLL loads, before any tracker exists.
    DestroyedQueue* const g_destroyedQueue = new DestroyedQueue;

    DestroyedQueue& destroyedQueue()
    {
        return *g_destroyedQueue;
    }

    std::atomic<uint32_t> g_nextTrackerId{1};

    // Attached to a texture with DDSPD_IUNKNOWNPOINTER; DirectDraw releases it when the surface goes away.
    class Tracker final : public IUnknown
    {
    public:
        Tracker(IDirectDrawSurface7* texture, uint32_t id) : m_texture(texture), m_id(id) {}

        STDMETHOD(QueryInterface)(REFIID riid, void** out) override
        {
            if (!out)
            {
                return E_POINTER;
            }
            if (riid == IID_IUnknown)
            {
                *out = this;
                AddRef();
                return S_OK;
            }
            *out = nullptr;
            return E_NOINTERFACE;
        }

        STDMETHOD_(ULONG, AddRef)() override
        {
            return static_cast<ULONG>(InterlockedIncrement(&m_refs));
        }

        STDMETHOD_(ULONG, Release)() override
        {
            const LONG refs = InterlockedDecrement(&m_refs);
            if (refs == 0)
            {
                DestroyedQueue& queue = destroyedQueue();
                {
                    std::scoped_lock lock(queue.mutex);
                    queue.items.emplace_back(m_texture, m_id);
                }
                queue.pending.store(true, std::memory_order_release);
                delete this;
            }
            return static_cast<ULONG>(refs);
        }

    private:
        IDirectDrawSurface7* m_texture;
        uint32_t m_id;
        volatile LONG m_refs = 1;
    };

    bool samePixelFormat(const DDPIXELFORMAT& a, const DDPIXELFORMAT& b)
    {
        constexpr DWORD kFlags = DDPF_RGB | DDPF_ALPHAPIXELS;
        return (a.dwFlags & kFlags) == (b.dwFlags & kFlags) && a.dwRGBBitCount == b.dwRGBBitCount &&
            a.dwRBitMask == b.dwRBitMask && a.dwGBitMask == b.dwGBitMask && a.dwBBitMask == b.dwBBitMask &&
            ((a.dwFlags & DDPF_ALPHAPIXELS) == 0 || a.dwRGBAlphaBitMask == b.dwRGBAlphaBitMask);
    }

    std::string describeFormat(const DDPIXELFORMAT& pf)
    {
        return Fmt::format("{}bpp A{:x}R{:x}G{:x}B{:x}", pf.dwRGBBitCount,
            (pf.dwFlags & DDPF_ALPHAPIXELS) ? pf.dwRGBAlphaBitMask : 0, pf.dwRBitMask, pf.dwGBitMask, pf.dwBBitMask);
    }
}

TextureAtlas::TextureAtlas(IDirectDraw7* ddraw, const Options& options, BeforeModifyFn beforeModify, void* context)
    : m_ddraw(ddraw), m_options(options), m_beforeModify(beforeModify), m_context(context)
{
    if (m_ddraw)
    {
        m_ddraw->AddRef();
    }
    else
    {
        m_options.copies = false;
    }
}

TextureAtlas::~TextureAtlas()
{
    for (auto& page : m_pages)
    {
        if (page->surface)
        {
            page->surface->Release();
        }
    }
    if (m_ddraw)
    {
        m_ddraw->Release();
    }
}

bool TextureAtlas::destroyedPending()
{
    return destroyedQueue().pending.load(std::memory_order_acquire);
}

void TextureAtlas::drain(std::vector<IDirectDrawSurface7*>& destroyed)
{
    DestroyedQueue& queue = destroyedQueue();
    m_drained.clear();
    {
        std::scoped_lock lock(queue.mutex);
        m_drained.swap(queue.items);
        queue.pending.store(false, std::memory_order_relaxed);
    }
    for (const auto& [texture, id] : m_drained)
    {
        auto it = m_entries.find(texture);
        if (it == m_entries.end() || it->second.trackerId != id)
        {
            continue;   // never registered here, or an older tracker of a surface registered again
        }
        drop(it->second);
        for (auto p = m_pieces.begin(); p != m_pieces.end();)
        {
            if (p->first.texture == texture)
            {
                drop(p->second);
                ++m_generation;     // a new texture at the same address mustn't find these placements
                PieceLine& line = m_pieceCache[PieceHash()(p->first) % kPieceLines];
                if (line.entry == &p->second)
                {
                    line = {};
                }
                p = m_pieces.erase(p);
            }
            else
            {
                ++p;
            }
        }
        CacheLine& line = m_cache[(reinterpret_cast<uintptr_t>(texture) >> 4) % kCacheLines];
        if (line.texture == texture)
        {
            line = {};
        }
        m_entries.erase(it);
        destroyed.push_back(texture);
    }
}

TextureAtlas::Entry& TextureAtlas::entry(IDirectDrawSurface7* texture)
{
    CacheLine& line = m_cache[(reinterpret_cast<uintptr_t>(texture) >> 4) % kCacheLines];
    if (line.texture == texture)
    {
        return *line.entry;
    }
    auto [it, inserted] = m_entries.try_emplace(texture);
    if (inserted)
    {
        describe(texture, it->second);
    }
    line = {texture, &it->second};
    return it->second;
}

TextureAtlas::Entry* TextureAtlas::piece(IDirectDrawSurface7* texture, const Entry& base, int x0, int y0, int x1, int y1)
{
    if (!pieces() || !base.eligible || !base.trackerId || x0 < 0 || y0 < 0 || x1 > base.width || y1 > base.height ||
        x1 <= x0 || y1 <= y0)
    {
        return nullptr;
    }
    if (sliceArrays() && (x1 - x0 > m_options.sliceSize || y1 - y0 > m_options.sliceSize))
    {
        return nullptr;     // larger than a slice: the draw goes the plain way
    }
    const PieceKey key = {texture, static_cast<uint16_t>(x0), static_cast<uint16_t>(y0), static_cast<uint16_t>(x1),
        static_cast<uint16_t>(y1)};
    PieceLine& line = m_pieceCache[PieceHash()(key) % kPieceLines];
    if (line.entry && line.key == key)
    {
        return line.entry;
    }
    auto [it, inserted] = m_pieces.try_emplace(key);
    line = {key, &it->second};
    Entry& e = it->second;
    if (inserted)
    {
        e.trackerId = base.trackerId;
        e.eligible = true;
        e.format = base.format;
        e.width = static_cast<uint16_t>(x1 - x0);
        e.height = static_cast<uint16_t>(y1 - y0);
        e.piece = true;
        e.srcX = static_cast<uint16_t>(x0);
        e.srcY = static_cast<uint16_t>(y0);
        e.clampEdges = true;
    }
    return &e;
}

void TextureAtlas::describe(IDirectDrawSurface7* texture, Entry& e)
{
    const uint32_t id = g_nextTrackerId.fetch_add(1, std::memory_order_relaxed);
    auto* tracker = new Tracker(texture, id);
    if (SUCCEEDED(texture->SetPrivateData(kTrackerGuid, static_cast<IUnknown*>(tracker), sizeof(IUnknown*),
            DDSPD_IUNKNOWNPOINTER)))
    {
        e.trackerId = id;
    }
    tracker->Release();     // DirectDraw holds its own reference now
    if (!e.trackerId)
    {
        static bool logged = false;
        if (!logged)
        {
            logged = true;
            LOG("Atlas: texture {} can't be tracked (SetPrivateData failed)", static_cast<void*>(texture));
        }
        return;     // a destroyed texture could not be told from a new one at the same address: no copy
    }
    if (!m_options.copies)
    {
        return;
    }

    // [UI] NativeFonts: font pages are drawn from their sharper copy, which only the page's own binding gets.
    if (Config::ddraw.nvrhi)
    {
        if (const DDrawRhi::Surface* surface = DDrawRhi::Surface::from(texture); surface && surface->fontPage())
        {
            return;
        }
    }
    DDSURFACEDESC2 desc = {};
    desc.dwSize = sizeof(desc);
    if (FAILED(texture->GetSurfaceDesc(&desc)))
    {
        return;
    }
    const DDPIXELFORMAT& pf = desc.ddpfPixelFormat;
    constexpr DWORD kNotPlainRgb = DDPF_FOURCC | DDPF_PALETTEINDEXED1 | DDPF_PALETTEINDEXED2 | DDPF_PALETTEINDEXED4 |
        DDPF_PALETTEINDEXED8 | DDPF_PALETTEINDEXEDTO8 | DDPF_BUMPDUDV | DDPF_ZBUFFER | DDPF_LUMINANCE;
    const bool rgb = (pf.dwFlags & DDPF_RGB) && !(pf.dwFlags & kNotPlainRgb) &&
        (pf.dwRGBBitCount == 16 || pf.dwRGBBitCount == 32);
    const bool mipmapped = (desc.ddsCaps.dwCaps & DDSCAPS_MIPMAP) || ((desc.dwFlags & DDSD_MIPMAPCOUNT) && desc.dwMipMapCount > 1);
    const int w = static_cast<int>(desc.dwWidth), h = static_cast<int>(desc.dwHeight);
    const int limit = std::min(m_options.maxTextureSize, m_options.pageSize - 2);
    if (!(desc.ddsCaps.dwCaps & DDSCAPS_TEXTURE) || (desc.ddsCaps.dwCaps2 & (DDSCAPS2_CUBEMAP | DDSCAPS2_VOLUME)) ||
        mipmapped || (desc.dwFlags & DDSD_CKSRCBLT) || !rgb || w < 1 || h < 1 || w > limit || h > limit)
    {
        return;
    }
    e.format = formatIndex(pf);
    e.width = static_cast<uint16_t>(w);
    e.height = static_cast<uint16_t>(h);
    e.eligible = m_pageLimit[e.format] > 0;
}

int TextureAtlas::formatIndex(const DDPIXELFORMAT& pf)
{
    for (size_t i = 0; i < m_formats.size(); ++i)
    {
        if (samePixelFormat(m_formats[i], pf))
        {
            return static_cast<int>(i);
        }
    }
    m_formats.push_back(pf);
    m_pageLimit.push_back(m_options.maxPagesPerFormat);
    return static_cast<int>(m_formats.size() - 1);
}

bool TextureAtlas::place(IDirectDrawSurface7* texture, Entry& e, uint32_t frame, bool clampEdges)
{
    if (!e.eligible || m_failed)
    {
        return false;
    }
    if (!e.page && Config::ddraw.nvrhi)
    {
        // A streamed texture goes in once it is loaded.
        const DDrawRhi::Surface* source = DDrawRhi::Surface::from(texture);
        if (source && source->pending())
        {
            return false;
        }
    }
    if (e.page && e.checkedFrame != frame)
    {
        e.checkedFrame = frame;
        DWORD uniqueness = 0;
        texture->GetUniquenessValue(&uniqueness);
        if (uniqueness != e.uniqueness)
        {
            // The game changed the texture: refresh the copy, unless it keeps changing.
            m_beforeModify(m_context);
            if (++e.changes > kMaxChanges || !upload(texture, e, false))
            {
                drop(e);
                e.eligible = false;
                return false;
            }
        }
    }
    if (e.page && e.clampEdges != clampEdges)
    {
        if (e.edgeSwitches >= kMaxEdgeSwitches)
        {
            return false;
        }
        ++e.edgeSwitches;
        m_beforeModify(m_context);
        e.clampEdges = clampEdges;
        if (!upload(texture, e, true))
        {
            drop(e);
            e.eligible = false;
            return false;
        }
    }
    if (!e.page && e.piece && sliceArrays())
    {
        int slice = 0;
        Page* page = allocateSlice(e.format, frame, slice);
        if (!page)
        {
            return false;
        }
        e.page = page;
        e.slice = static_cast<uint16_t>(slice);
        e.x = 0;
        e.y = 0;
        e.clampEdges = true;
        page->sliceOwner[slice] = &e;
        const float inv = 1.0f / static_cast<float>(page->size);
        e.scaleU = e.width * inv;
        e.scaleV = e.height * inv;
        e.offsetU = 2.0f * slice;
        e.offsetV = 0.0f;
        e.checkedFrame = frame;
        e.used = frame;
        if (!upload(texture, e, false))
        {
            drop(e);
            e.eligible = false;
            return false;
        }
    }
    if (!e.page)
    {
        int x = 0, y = 0;
        Page* page = allocate(e.format, e.piece, cellWidth(e), cellHeight(e), frame, x, y);
        if (!page)
        {
            return false;
        }
        e.page = page;
        const int gutter = e.piece ? kPieceGutter : 1;
        e.x = static_cast<uint16_t>(x + gutter);
        e.y = static_cast<uint16_t>(y + gutter);
        e.clampEdges = clampEdges;
        page->entries.push_back(&e);
        page->liveArea += int64_t(cellWidth(e)) * cellHeight(e);
        const float inv = 1.0f / static_cast<float>(page->size);
        e.scaleU = e.width * inv;
        e.scaleV = e.height * inv;
        e.offsetU = e.x * inv;
        e.offsetV = e.y * inv;
        e.checkedFrame = frame;
        if (!upload(texture, e, false))
        {
            drop(e);
            e.eligible = false;
            return false;
        }
    }
    e.page->lastUse = frame;
    return true;
}

void TextureAtlas::beginFrame()
{
    for (auto& page : m_pages)
    {
        if (page->surface->IsLost() == DDERR_SURFACELOST)
        {
            const HRESULT hr = page->surface->Restore();
            LOG("Atlas: page {} lost, restore {:08x}", static_cast<void*>(page->surface), static_cast<uint32_t>(hr));
            resetPage(*page);
        }
        else if (!page->slices && page->full && page->liveArea * 10 < page->usedArea * 6)
        {
            // Textures the game unloaded left more than 40 % holes: start over, the ones in use come back as drawn.
            LOG("Atlas: emptying a {}x{} page ({}% in use, {} copies)", page->size, page->size,
                page->liveArea * 100 / std::max<int64_t>(page->usedArea, 1), page->entries.size());
            resetPage(*page);
            D3DStats::count(D3DStats::CAtlasReset);
        }
    }
}

int TextureAtlas::cellWidth(const Entry& e) const
{
    return e.piece ? (e.width + 2 * kPieceGutter + 3) & ~3 : e.width + 2;
}

int TextureAtlas::cellHeight(const Entry& e) const
{
    return e.piece ? (e.height + 2 * kPieceGutter + 3) & ~3 : e.height + 2;
}

TextureAtlas::Page* TextureAtlas::allocate(int format, bool mips, int w, int h, uint32_t frame, int& x, int& y)
{
    Page* lru = nullptr;
    int pages = 0;
    for (auto& page : m_pages)
    {
        if (page->format != format || page->mips != mips)
        {
            continue;
        }
        ++pages;
        if (fit(*page, w, h, x, y))
        {
            return page.get();
        }
        page->full = true;
        if (page->lastUse != frame && (!lru || page->lastUse < lru->lastUse))
        {
            lru = page.get();
        }
    }
    if (pages < m_pageLimit[format])
    {
        if (Page* page = createPage(format, mips))
        {
            return fit(*page, w, h, x, y) ? page : nullptr;
        }
    }
    if (!lru)
    {
        return nullptr;     // every page of this format is used by the current frame
    }
    m_beforeModify(m_context);
    resetPage(*lru);
    D3DStats::count(D3DStats::CAtlasReset);
    return fit(*lru, w, h, x, y) ? lru : nullptr;
}

bool TextureAtlas::isPage(IDirectDrawSurface7* surface) const
{
    for (const auto& page : m_pages)
    {
        if (page->surface == surface)
        {
            return true;
        }
    }
    return false;
}

bool TextureAtlas::fit(Page& page, int w, int h, int& x, int& y)
{
    const int size = page.size;
    int best = -1;
    for (size_t i = 0; i < page.shelves.size(); ++i)
    {
        const Page::Shelf& s = page.shelves[i];
        if (s.height >= h && s.x + w <= size && (best < 0 || s.height < page.shelves[best].height))
        {
            best = static_cast<int>(i);
        }
    }
    // A much taller shelf would waste its height: start a new one while there is room.
    const bool wasteful = best >= 0 && page.shelves[best].height > h + h / 2;
    if ((best < 0 || wasteful) && w <= size && page.nextY + h <= size)
    {
        page.shelves.push_back({page.nextY, h, 0});
        page.nextY += h;
        best = static_cast<int>(page.shelves.size() - 1);
    }
    if (best < 0)
    {
        return false;
    }
    Page::Shelf& shelf = page.shelves[best];
    x = shelf.x;
    y = shelf.y;
    shelf.x += w;
    page.usedArea += int64_t(w) * h;
    return true;
}

TextureAtlas::Page* TextureAtlas::createPage(int format, bool mips)
{
    int pages = 0;
    for (auto& page : m_pages)
    {
        pages += page->format == format && page->mips == mips;
    }
    // At most 128 MB per page (8192 texels at 16 bpp, 4096 at 32 bpp): the game has a 2 GB address space.
    int size = m_options.pageSize;
    // As stored on the GPU; pieces' pages (SpriteMips) are 32 bpp with a third more for the levels.
    const int64_t texel = m_options.gpuBytesPerTexel ? m_options.gpuBytesPerTexel : m_formats[format].dwRGBBitCount / 8;
    const int64_t bytesPerTexel = mips ? texel * 3 / 2 : texel;
    while (size > 1024 && int64_t(size) * size * bytesPerTexel > (int64_t(128) << 20))
    {
        size /= 2;
    }
    // Each page also takes address space, about as much as its GPU memory (Direct3D 12 in a 32-bit process): with the
    // game's 2 GB nearly used up, Direct3D 12 fails inside and removes the device. A further page only while plenty
    // stays free; without it the pages there are get reset as needed.
    const int64_t estimate = int64_t(size) * size * bytesPerTexel;
    constexpr int64_t kReserve = int64_t(384) << 20;
    if (pages > 0 && int64_t(D3DStats::freeAddressSpace()) - estimate < kReserve)
    {
        if (!m_addressSpaceLogged)
        {
            m_addressSpaceLogged = true;
            LOG("Atlas: no further {}{}x{} page, the game's address space is running out ({}); pages are reused instead",
                mips ? "sprite-mips " : "", size, size, D3DStats::memorySummary());
        }
        return nullptr;
    }
    IDirectDrawSurface7* surface = nullptr;
    for (;;)
    {
        DDSURFACEDESC2 desc = {};
        desc.dwSize = sizeof(desc);
        desc.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        desc.dwWidth = static_cast<DWORD>(size);
        desc.dwHeight = static_cast<DWORD>(size);
        desc.ddpfPixelFormat = m_formats[format];
        desc.ddsCaps.dwCaps = DDSCAPS_TEXTURE | DDSCAPS_VIDEOMEMORY;
        if (mips)
        {
            DDrawRhi::Surface::requestMips(static_cast<UINT>(m_options.pieceMips));
        }
        const HRESULT hr = m_ddraw->CreateSurface(&desc, &surface, nullptr);
        DDrawRhi::Surface::requestMips(0);
        if (SUCCEEDED(hr) && surface)
        {
            break;
        }
        LOG("Atlas: creating a {}x{} {} page failed ({:08x})", size, size, describeFormat(m_formats[format]),
            static_cast<uint32_t>(hr));
        surface = nullptr;
        if (pages > 0 || size <= 1024)
        {
            m_pageLimit[format] = pages;    // out of video memory: make do with the pages there are
            return nullptr;
        }
        size /= 2;
        m_options.pageSize = std::min(m_options.pageSize, size);    // the device refused the larger size
    }
    auto page = std::make_unique<Page>();
    page->surface = surface;
    page->format = format;
    page->size = size;
    page->mips = mips;
    LOG("Atlas: page {} ({}x{} {}), {} in total; {}", pages + 1, page->size, page->size,
        describeFormat(m_formats[format]), m_pages.size() + 1, D3DStats::memorySummary());
    m_pages.push_back(std::move(page));
    return m_pages.back().get();
}

void TextureAtlas::resetPage(Page& page)
{
    m_generation += page.mips ? 1 : 0;
    for (Entry* e : page.entries)
    {
        e->page = nullptr;
    }
    page.entries.clear();
    if (page.slices)
    {
        m_generation += 1;
        page.freeSlices.clear();
        for (int s = page.slices - 1; s >= 0; --s)
        {
            if (Entry* owner = page.sliceOwner[s])
            {
                owner->page = nullptr;
            }
            page.sliceOwner[s] = nullptr;
            page.freeSlices.push_back(s);
        }
    }
    page.shelves.clear();
    page.nextY = 0;
    page.usedArea = 0;
    page.liveArea = 0;
    page.full = false;
}

void TextureAtlas::drop(Entry& e)
{
    if (!e.page)
    {
        return;
    }
    m_generation += e.piece ? 1 : 0;
    if (e.page->slices)
    {
        if (e.slice < e.page->sliceOwner.size() && e.page->sliceOwner[e.slice] == &e)
        {
            e.page->sliceOwner[e.slice] = nullptr;
            e.page->freeSlices.push_back(e.slice);
        }
        e.page = nullptr;
        return;
    }
    auto& list = e.page->entries;
    auto it = std::find(list.begin(), list.end(), &e);
    if (it != list.end())
    {
        *it = list.back();
        list.pop_back();
    }
    e.page->liveArea -= int64_t(cellWidth(e)) * cellHeight(e);
    e.page = nullptr;   // the space stays unused until the page is reset
}

bool TextureAtlas::upload(IDirectDrawSurface7* texture, Entry& e, bool gutterOnly)
{
    D3DStats::Scope timer{D3DStats::TAtlasUpload};
    // NVRHI: texture and gutter in one upload and one copy. Pieces (SpriteMips) only this way.
    if ((!gutterOnly || e.piece) && Config::ddraw.nvrhi)
    {
        DDrawRhi::Surface* page = DDrawRhi::Surface::from(e.page->surface);
        DDrawRhi::Surface* source = DDrawRhi::Surface::from(texture);
        if (page && source && e.page->slices)
        {
            if (!page->writeSlice(*source, {e.srcX, e.srcY, LONG(e.srcX) + e.width, LONG(e.srcY) + e.height}, e.slice))
            {
                return false;
            }
            texture->GetUniquenessValue(&e.uniqueness);
            ++m_uploads;
            D3DStats::count(D3DStats::CAtlasUpload);
            return true;
        }
        if (page && source && (e.piece
                ? page->copyWithGutter(*source, e.x, e.y, true, kPieceGutter, {e.srcX, e.srcY, LONG(e.srcX) + e.width, LONG(e.srcY) + e.height})
                : page->copyWithGutter(*source, e.x, e.y, e.clampEdges)))
        {
            texture->GetUniquenessValue(&e.uniqueness);
            ++m_uploads;
            D3DStats::count(D3DStats::CAtlasUpload);
            return true;
        }
    }
    if (e.piece)
    {
        return false;
    }
    if (!gutterOnly)
    {
        texture->GetUniquenessValue(&e.uniqueness);
    }
    const LONG x = e.x, y = e.y, w = e.width, h = e.height;
    // Source column/row for the left/top and right/bottom gutter: the opposite edge (wrap) or the same edge.
    const LONG left = e.clampEdges ? 0 : w - 1, right = e.clampEdges ? w - 1 : 0;
    const LONG top = e.clampEdges ? 0 : h - 1, bottom = e.clampEdges ? h - 1 : 0;
    struct Copy
    {
        LONG dx, dy, sx, sy, cw, ch;
    };
    const Copy copies[] = {
        {x - 1, y, left, 0, 1, h}, {x + w, y, right, 0, 1, h},
        {x, y - 1, 0, top, w, 1}, {x, y + h, 0, bottom, w, 1},
        {x - 1, y - 1, left, top, 1, 1}, {x + w, y - 1, right, top, 1, 1},
        {x - 1, y + h, left, bottom, 1, 1}, {x + w, y + h, right, bottom, 1, 1},
        {x, y, 0, 0, w, h},
    };
    // The gutter first, the texture itself last (skipped when only the addressing mode changed).
    for (const Copy& c : std::span<const Copy>(copies, gutterOnly ? 8 : 9))
    {
        RECT dst = {c.dx, c.dy, c.dx + c.cw, c.dy + c.ch};
        RECT src = {c.sx, c.sy, c.sx + c.cw, c.sy + c.ch};
        const HRESULT hr = e.page->surface->Blt(&dst, texture, &src, DDBLT_WAIT, nullptr);
        if (FAILED(hr))
        {
            ++m_uploadFailures;
            if (m_uploadFailures <= 8)
            {
                LOG("Atlas: copying texture {} ({}x{}) failed: {:08x}", static_cast<void*>(texture), w, h,
                    static_cast<uint32_t>(hr));
            }
            if (m_uploads == 0 && m_uploadFailures >= 4)
            {
                m_failed = true;
                LOG("Atlas: copies don't work here, batching continues without them");
            }
            return false;
        }
    }
    ++m_uploads;
    D3DStats::count(D3DStats::CAtlasUpload);
    return true;
}

IDirectDrawSurface7* TextureAtlas::createArray(int format, int slices)
{
    DDSURFACEDESC2 desc = {};
    desc.dwSize = sizeof(desc);
    desc.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    desc.dwWidth = static_cast<DWORD>(m_options.sliceSize);
    desc.dwHeight = static_cast<DWORD>(m_options.sliceSize);
    desc.ddpfPixelFormat = m_formats[format];
    desc.ddsCaps.dwCaps = DDSCAPS_TEXTURE | DDSCAPS_VIDEOMEMORY;
    DDrawRhi::Surface::requestMips(static_cast<UINT>(m_options.pieceMips));
    DDrawRhi::Surface::requestSlices(static_cast<UINT>(slices));
    IDirectDrawSurface7* surface = nullptr;
    const HRESULT hr = m_ddraw->CreateSurface(&desc, &surface, nullptr);
    DDrawRhi::Surface::requestMips(0);
    DDrawRhi::Surface::requestSlices(0);
    const DDrawRhi::Surface* created = SUCCEEDED(hr) && surface ? DDrawRhi::Surface::from(surface) : nullptr;
    if (!created || !created->isArray())
    {
        LOG("Atlas: creating {} sprite slices of {}x{} failed ({:08x})", slices, m_options.sliceSize, m_options.sliceSize,
            static_cast<uint32_t>(hr));
        if (surface)
        {
            surface->Release();
        }
        return nullptr;
    }
    return surface;
}

TextureAtlas::Page* TextureAtlas::allocateSlice(int format, uint32_t frame, int& slice)
{
    // As stored on the GPU (BGRA8) with the levels: a third more.
    // 16-bit sheets' slices may be 16 bit (DDrawRhi::Surface), counted as 32 here.
    const int64_t sliceBytes = int64_t(m_options.sliceSize) * m_options.sliceSize * 4 * 4 / 3;
    constexpr int64_t kReserve = int64_t(384) << 20;
    const auto fits = [&](int slices) { return int64_t(D3DStats::freeAddressSpace()) - slices * sliceBytes >= kReserve; };

    Page* page = nullptr;       // one with a free slice
    Page* first = nullptr;      // the format's first array
    Page* growable = nullptr;
    int arrays = 0;
    for (auto& p : m_pages)
    {
        if (p->format != format || !p->slices)
        {
            continue;
        }
        ++arrays;
        first = first ? first : p.get();
        if (!page && !p->freeSlices.empty())
        {
            page = p.get();
        }
        if (!growable && p->slices < m_options.maxSlices)
        {
            growable = p.get();
        }
    }
    if (!page && growable)
    {
        // Twice as many slices, the ones there are copied over; the room it takes checked as for a page.
        const int grown = std::min(growable->slices * 2, m_options.maxSlices);
        if (fits(grown))
        {
            if (IDirectDrawSurface7* surface = createArray(format, grown))
            {
                DDrawRhi::Surface* to = DDrawRhi::Surface::from(surface);
                DDrawRhi::Surface* from = DDrawRhi::Surface::from(growable->surface);
                m_beforeModify(m_context);
                if (to && from && to->copySlices(*from, static_cast<UINT>(growable->slices)))
                {
                    growable->surface->Release();
                    growable->surface = surface;
                    growable->sliceOwner.resize(grown, nullptr);
                    for (int s = grown - 1; s >= growable->slices; --s)
                    {
                        growable->freeSlices.push_back(s);
                    }
                    growable->slices = grown;
                    page = growable;
                    ++m_generation;     // the batcher's placements name the old array
                    LOG("Atlas: sprite slices grown to {} ({} MB); {}", grown, grown * sliceBytes >> 20, D3DStats::memorySummary());
                }
                else
                {
                    surface->Release();
                }
            }
        }
    }
    // The first array, or another once those there are full at their largest (a texture array holds 2048 slices).
    if (!page && (!first || (!growable && arrays < m_options.maxSliceArrays && fits(m_options.firstSlices))))
    {
        IDirectDrawSurface7* surface = createArray(format, m_options.firstSlices);
        if (surface)
        {
            auto created = std::make_unique<Page>();
            created->surface = surface;
            created->format = format;
            created->size = m_options.sliceSize;
            created->mips = true;
            created->slices = m_options.firstSlices;
            created->sliceOwner.assign(created->slices, nullptr);
            for (int s = created->slices - 1; s >= 0; --s)
            {
                created->freeSlices.push_back(s);
            }
            LOG("Atlas: array {}: {} sprite slices of {}x{} ({}, {} MB); {}", arrays + 1, created->slices, created->size,
                created->size, describeFormat(m_formats[format]), created->slices * sliceBytes >> 20, D3DStats::memorySummary());
            m_pages.push_back(std::move(created));
            page = m_pages.back().get();
            first = first ? first : page;
        }
        else if (!first)
        {
            m_pageLimit[format] = 0;
        }
    }
    if (!page)
    {
        // The least recently used slice drawn neither this frame nor the last. One drawn last frame is about to be
        // drawn again: with more pieces on screen than slices, taking it made every piece evict the next one, an
        // upload and a flush each, every frame. The pieces that don't fit are drawn without levels instead.
        if (!first || first->noSliceFrame == frame)
        {
            return nullptr;
        }
        Entry* oldest = nullptr;
        for (auto& p : m_pages)
        {
            if (p->format != format || !p->slices)
            {
                continue;
            }
            for (Entry* owner : p->sliceOwner)
            {
                if (owner && owner->used + 1 < frame && (!oldest || owner->used < oldest->used))
                {
                    oldest = owner;
                }
            }
        }
        if (!oldest)
        {
            first->noSliceFrame = frame;
            return nullptr;
        }
        page = oldest->page;
        m_beforeModify(m_context);
        drop(*oldest);
        D3DStats::count(D3DStats::CAtlasReset);
    }
    slice = page->freeSlices.back();
    page->freeSlices.pop_back();
    page->lastUse = frame;
    return page;
}
