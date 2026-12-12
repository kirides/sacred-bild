#pragma once
#include <windows.h>
#include <objbase.h>
#include <ddraw.h>

#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

// Registry of the game's textures, plus copies of small ones packed into large video-memory pages so draws
// that used different textures can share one texture binding. Destroyed textures are noticed through surface
// private data; a copy is refreshed when its texture's DirectDraw uniqueness value changes.
//
// Each copy has a one-texel gutter, filled from the opposite edge for wrap addressing or by repeating the
// edge for clamp and mirror addressing, so point and bilinear sampling of texture coordinates in
// [-0.5, size + 0.5] texels reads exactly what the original texture would.
class TextureAtlas
{
public:
    struct Entry;

    struct Page
    {
        struct Shelf
        {
            int y = 0, height = 0, x = 0;
        };

        IDirectDrawSurface7* surface = nullptr;
        int format = 0;
        int size = 0;                                   // texels per side
        std::vector<Shelf> shelves;
        int nextY = 0;
        uint32_t lastUse = 0;
        std::vector<Entry*> entries;             // copies on this page
        bool mips = false;                              // SpriteMips: pieces' pages, with levels
        int64_t usedArea = 0;       // texels handed out since the last reset
        int64_t liveArea = 0;       // of those, texels still holding a copy (destroyed textures leave holes)
        bool full = false;          // an allocation did not fit
        // [Render] SpriteArrays: an array of `slices` square slices of `size` texels, a piece in each (no shelves).
        int slices = 0;
        std::vector<Entry*> sliceOwner;                 // by slice; null: free
        std::vector<int> freeSlices;
        uint32_t noSliceFrame = 0;      // the last frame no slice could be taken: no more searching in it
    };

    struct Entry
    {
        uint32_t trackerId = 0;     // 0: destruction is not tracked
        bool eligible = false;      // may be copied into a page
        int format = -1;
        uint16_t width = 0, height = 0;
        Page* page = nullptr;       // current copy, if any
        uint16_t x = 0, y = 0;      // copy origin inside the page (gutter excluded)
        float scaleU = 1, scaleV = 1, offsetU = 0, offsetV = 0;     // texture -> page coordinates
        DWORD uniqueness = 0;       // of the texture when copied
        uint32_t checkedFrame = 0;
        uint8_t changes = 0;        // content changes seen; frequently changing textures are not copied
        bool clampEdges = false;    // gutter repeats the edges (clamp/mirror) instead of wrapping
        uint8_t edgeSwitches = 0;   // gutter refills for another addressing mode
        // SpriteMips: a piece of the texture (width x height at srcX, srcY) with a cell of its own on a page with mip
        // levels, a gutter of kPieceGutter repeating its edges, the cell on a grid of 4.
        bool piece = false;
        uint16_t srcX = 0, srcY = 0;
        // On a texture's own entry: its uniqueness value as its pieces last saw it, checked once a frame for all.
        uint32_t pieceFrame = 0;
        DWORD pieceUniqueness = 0;
        bool piecesChanged = false;
        // SpriteArrays: the piece's slice, and the last frame a draw used it (the batcher notes it; the least recently
        // used slice not drawn in this or the last frame is taken when the array is full).
        uint16_t slice = 0;
        uint32_t used = 0;
    };
    static constexpr int kPieceGutter = 4;

    // Runs before a page region that pending draws may still use is overwritten.
    using BeforeModifyFn = void (*)(void* context);

    struct Options
    {
        bool copies = true;         // false: registry only
        int pageSize = 8192;        // halved (down to 1024) when the device refuses a page
        int maxPagesPerFormat = 2;
        int maxTextureSize = 512;
        // [Render] SpriteMips (NVRHI): pieces (piece()) go to pages with this many levels; 0: no pieces.
        int pieceMips = 0;
        // Bytes a texel of a page takes on the GPU; 0: the format's own. The NVRHI backend keeps 16-bit formats as
        // BGRA8 (4), and with Direct3D 12 in a 32-bit process each GPU allocation also takes as much address space.
        int gpuBytesPerTexel = 0;
        // [Render] SpriteArrays (NVRHI, with pieceMips): pieces go to arrays of square slices instead of cells on
        // pages: no gutter, no padding, the array grows by doubling up to maxSlices and then reuses the least recently
        // used slices that are no longer drawn. Pieces larger than a slice, or with no slice to take, aren't placed.
        bool sliceArrays = false;
        int sliceSize = 64;
        int firstSlices = 256;
        int maxSlices = 2048;       // of one array: the most a texture array holds
        int maxSliceArrays = 2;     // per format: another once those there are full
    };

    TextureAtlas(IDirectDraw7* ddraw, const Options& options, BeforeModifyFn beforeModify, void* context);
    ~TextureAtlas();
    TextureAtlas(const TextureAtlas&) = delete;
    TextureAtlas& operator=(const TextureAtlas&) = delete;

    // True if a texture seen before may have been destroyed since the last drain().
    static bool destroyedPending();
    // Forgets destroyed textures and appends them to `destroyed`.
    void drain(std::vector<IDirectDrawSurface7*>& destroyed);

    // Registers the texture on first use. The entry stays valid until the texture is destroyed and drained.
    Entry& entry(IDirectDrawSurface7* texture);
    // SpriteMips: the piece [x0, x1) x [y0, y1) of a texture (its entry `base`), registered on first use; null if pieces
    // are off or the texture can't have copies. Placed with place() like a texture; valid until the texture is drained.
    Entry* piece(IDirectDrawSurface7* texture, const Entry& base, int x0, int y0, int x1, int y1);
    bool pieces() const { return m_options.pieceMips > 1 && m_options.copies; }
    bool sliceArrays() const { return pieces() && m_options.sliceArrays; }
    // Changes whenever a piece's copy may have moved or gone (its page emptied, it dropped, it erased): cached
    // placements of pieces are stale.
    uint32_t generation() const { return m_generation; }

    // Makes sure the texture has an up-to-date copy in a page whose gutter suits the addressing mode (wrap, or
    // clamp/mirror with `clampEdges`); false if it can't have one now.
    bool place(IDirectDrawSurface7* texture, Entry& entry, uint32_t frame, bool clampEdges);

    // Once per frame before use: restores lost pages and empties full pages that are mostly holes, so the
    // textures still in use get copied again compactly.
    void beginFrame();

    bool isPage(IDirectDrawSurface7* surface) const;

private:
    void describe(IDirectDrawSurface7* texture, Entry& entry);
    int cellWidth(const Entry& e) const;
    int cellHeight(const Entry& e) const;
    int formatIndex(const DDPIXELFORMAT& pf);
    Page* allocate(int format, bool mips, int w, int h, uint32_t frame, int& x, int& y);
    bool fit(Page& page, int w, int h, int& x, int& y);
    Page* createPage(int format, bool mips);
    // SpriteArrays: a free slice of the format's array (growing it, or taking the least recently used slice).
    Page* allocateSlice(int format, uint32_t frame, int& slice);
    IDirectDrawSurface7* createArray(int format, int slices);
    void resetPage(Page& page);
    void drop(Entry& entry);
    bool upload(IDirectDrawSurface7* texture, Entry& entry, bool gutterOnly);

    IDirectDraw7* m_ddraw;
    Options m_options;
    BeforeModifyFn m_beforeModify;
    void* m_context;
    bool m_failed = false;          // copying into pages does not work: no more copies
    uint32_t m_uploads = 0, m_uploadFailures = 0;
    std::vector<DDPIXELFORMAT> m_formats;
    std::vector<int> m_pageLimit;   // per format; lowered when page creation fails
    std::vector<std::unique_ptr<Page>> m_pages;
    std::unordered_map<IDirectDrawSurface7*, Entry> m_entries;
    uint32_t m_generation = 1;
    bool m_addressSpaceLogged = false;
    struct PieceKey
    {
        IDirectDrawSurface7* texture;
        uint16_t x0, y0, x1, y1;
        bool operator==(const PieceKey&) const = default;
    };
    struct PieceHash
    {
        size_t operator()(const PieceKey& k) const
        {
            uint32_t h = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(k.texture) >> 4) * 0x9E3779B1u;
            h ^= (uint32_t(k.x0) | uint32_t(k.y0) << 16) * 0x85EBCA77u;
            h ^= (uint32_t(k.x1) | uint32_t(k.y1) << 16) * 0xC2B2AE3Du;
            return h ^ (h >> 15);
        }
    };
    std::unordered_map<PieceKey, Entry, PieceHash> m_pieces;
    // Direct-mapped lookup cache in front of m_pieces (cleared when pieces are erased).
    struct PieceLine
    {
        PieceKey key{};
        Entry* entry = nullptr;
    };
    static constexpr size_t kPieceLines = 16384;
    std::unique_ptr<PieceLine[]> m_pieceCache = std::make_unique<PieceLine[]>(kPieceLines);

    // Direct-mapped lookup cache in front of m_entries (entry addresses are stable until erased).
    struct CacheLine
    {
        IDirectDrawSurface7* texture = nullptr;
        Entry* entry = nullptr;
    };
    static constexpr size_t kCacheLines = 512;
    CacheLine m_cache[kCacheLines];
    std::vector<std::pair<IDirectDrawSurface7*, uint32_t>> m_drained;
};
