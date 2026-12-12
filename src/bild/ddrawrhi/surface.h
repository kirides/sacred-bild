#pragma once
#include "ddraw9/d3d9_api.h"
#include "spin_lock.h"
#include "ddrawrhi/texture_stream.h"

#include <nvrhi/nvrhi.h>

#include <atomic>
#include <memory>
#include <vector>

namespace DDrawRhi
{

    class DirectDraw;
    class Surface;

    // The IDirectDrawSurface (version 1) interface of a Surface, for DirectShow's DirectDraw video stream.
    class Surface1 final : public IDirectDrawSurface
    {
    public:
        explicit Surface1(Surface& owner) : m_owner(owner) {}
        Surface& owner() const { return m_owner; }

        STDMETHOD(QueryInterface)(REFIID riid, LPVOID* out) override;
        STDMETHOD_(ULONG, AddRef)() override;
        STDMETHOD_(ULONG, Release)() override;
        STDMETHOD(AddAttachedSurface)(LPDIRECTDRAWSURFACE surface) override;
        STDMETHOD(AddOverlayDirtyRect)(LPRECT rect) override;
        STDMETHOD(Blt)(LPRECT dstRect, LPDIRECTDRAWSURFACE src, LPRECT srcRect, DWORD flags, LPDDBLTFX fx) override;
        STDMETHOD(BltBatch)(LPDDBLTBATCH batch, DWORD count, DWORD flags) override;
        STDMETHOD(BltFast)(DWORD x, DWORD y, LPDIRECTDRAWSURFACE src, LPRECT srcRect, DWORD flags) override;
        STDMETHOD(DeleteAttachedSurface)(DWORD flags, LPDIRECTDRAWSURFACE surface) override;
        STDMETHOD(EnumAttachedSurfaces)(LPVOID context, LPDDENUMSURFACESCALLBACK callback) override;
        STDMETHOD(EnumOverlayZOrders)(DWORD flags, LPVOID context, LPDDENUMSURFACESCALLBACK callback) override;
        STDMETHOD(Flip)(LPDIRECTDRAWSURFACE target, DWORD flags) override;
        STDMETHOD(GetAttachedSurface)(LPDDSCAPS caps, LPDIRECTDRAWSURFACE* out) override;
        STDMETHOD(GetBltStatus)(DWORD flags) override;
        STDMETHOD(GetCaps)(LPDDSCAPS caps) override;
        STDMETHOD(GetClipper)(LPDIRECTDRAWCLIPPER* out) override;
        STDMETHOD(GetColorKey)(DWORD flags, LPDDCOLORKEY key) override;
        STDMETHOD(GetDC)(HDC* dc) override;
        STDMETHOD(GetFlipStatus)(DWORD flags) override;
        STDMETHOD(GetOverlayPosition)(LPLONG x, LPLONG y) override;
        STDMETHOD(GetPalette)(LPDIRECTDRAWPALETTE* out) override;
        STDMETHOD(GetPixelFormat)(LPDDPIXELFORMAT pf) override;
        STDMETHOD(GetSurfaceDesc)(LPDDSURFACEDESC desc) override;
        STDMETHOD(Initialize)(LPDIRECTDRAW ddraw, LPDDSURFACEDESC desc) override;
        STDMETHOD(IsLost)() override;
        STDMETHOD(Lock)(LPRECT rect, LPDDSURFACEDESC desc, DWORD flags, HANDLE event) override;
        STDMETHOD(ReleaseDC)(HDC dc) override;
        STDMETHOD(Restore)() override;
        STDMETHOD(SetClipper)(LPDIRECTDRAWCLIPPER clipper) override;
        STDMETHOD(SetColorKey)(DWORD flags, LPDDCOLORKEY key) override;
        STDMETHOD(SetOverlayPosition)(LONG x, LONG y) override;
        STDMETHOD(SetPalette)(LPDIRECTDRAWPALETTE palette) override;
        STDMETHOD(Unlock)(LPVOID bits) override;
        STDMETHOD(UpdateOverlay)(LPRECT srcRect, LPDIRECTDRAWSURFACE dst, LPRECT dstRect, DWORD flags, LPDDOVERLAYFX fx) override;
        STDMETHOD(UpdateOverlayDisplay)(DWORD flags) override;
        STDMETHOD(UpdateOverlayZOrder)(DWORD flags, LPDIRECTDRAWSURFACE reference) override;

    private:
        Surface& m_owner;
    };

    // A DirectDraw surface on NVRHI (DDrawRhi::Context):
    // - Primary: the window. Blt from the render target (windowed) or Flip (flip chain) presents a frame.
    // - RenderTarget: a BGRA8 render target texture; CPU access (Lock, GetDC) reads it back into a copy in the
    //   surface's format and writes the changes back.
    // - Depth: a depth/stencil texture.
    // - Texture: a GPU texture plus a copy in system memory the CPU locks; changes are uploaded (converted to BGRA8, A4R4G4B4 as it is) when
    //   the texture is next drawn with. Large video-memory textures (SacredBild's atlas pages) have no copy and are
    //   only written by Blt from other textures.
    // - Memory: system memory (a DIB section where GDI can draw into it).
    class Surface final : public IDirectDrawSurface7
    {
    public:
        enum class Kind
        {
            Primary,
            RenderTarget,
            Depth,
            Texture,
            Memory,
        };

        // Creates the surface `desc` describes, and the back buffers of a flip chain.
        static HRESULT create(DirectDraw* ddraw, const DDSURFACEDESC2& desc, Surface** out);
        // The surface behind an IDirectDrawSurface7 or IDirectDrawSurface pointer, or null if it isn't one of ours.
        static Surface* from(const void* iface);

        Kind kind() const { return m_kind; }
        UINT width() const { return m_desc.dwWidth; }
        UINT height() const { return m_desc.dwHeight; }
        d9::D3DFORMAT format() const { return m_format; }
        DirectDraw* ddraw() const { return m_ddraw; }
        IDirectDrawSurface* v1() { return &m_v1; }

        // The render target or depth texture (null for other kinds).
        nvrhi::ITexture* gpu() const { return m_gpu; }
        Surface* attachedDepth() const { return m_depth; }
        // The texture to draw with; uploads changes made through the CPU first (records into the frame: Context lock held).
        nvrhi::ITexture* texture();
        // [UI] NativeFonts (render/font_shadow.h): a font page the game draws its text from. texture() hands out what
        // the override gives for it (a sharper copy at the UI's scale) instead of the surface's own texture; the
        // override hears of the page going away.
        using TextureOverride = nvrhi::ITexture* (*)(Surface& page);
        using PageGone = void (*)(Surface* page);
        static void setFontPageHooks(TextureOverride override, PageGone gone);
        void setFontPage(bool on) { m_fontPage = on; }
        bool fontPage() const { return m_fontPage; }
        // The surface the calling thread locked last and the bits Lock handed out for it (the game's glyph copy
        // only has the lock's description).
        static Surface* lastLocked(const void* bits);
        // TextureAtlas: all of `src` (a texture with a system memory copy, this surface's format) into this video
        // memory texture at (x, y) with a one-pixel gutter around it (the opposite edge, or with clampEdges the same edge),
        // in one upload and one copy instead of nine Blts. False if the formats or kinds don't allow it.
        // `gutter` texels wide (SpriteMips: 4); a texture with mips gets its levels of the cell made again.
        // `part` (right > 0): only that rectangle of `src` (TextureAtlas pieces).
        bool copyWithGutter(Surface& src, LONG x, LONG y, bool clampEdges, UINT gutter = 1, RECT part = {});
        // [Render] SpriteMips: the next texture created on this thread gets `levels` mip levels (made from level 0 on
        // the GPU, Context::mipDown).
        static void requestMips(UINT levels);
        // [Render] SpriteArrays: the next texture created on this thread is an array of `slices` square slices (with
        // the levels requestMips asked for), filled through writeSlice; a page of TextureAtlas's sprite pieces.
        static void requestSlices(UINT slices);
        bool isArray() const;
        UINT slices() const;
        // A sprite piece (`part` of `src`, at most a slice's size) into slice `slice` at its corner: the rest of the slice
        // repeats the piece's last column and row (bilinear filtering and clamping read the edge), the levels are made
        // on the CPU (colors weighted by alpha). From `src`'s system memory copy or its pak entry; no GPU copy of `src`
        // is needed. False if `src` has neither or the formats don't fit.
        bool writeSlice(Surface& src, RECT part, UINT slice);
        // The first `count` slices of `from` (an array of the same size, format and levels) into this one.
        bool copySlices(Surface& from, UINT count);
        bool uploadPending() const { return m_dirty.load(std::memory_order_relaxed); }
        // [Render] TrimSprites: which texels of a texture are not fully transparent, one bit each (row by row,
        // `words` 64-bit words a row), as far as its pixels went through the CPU. `gen` is 0 while unknown (the
        // texture changed some other way) and else unique to this content, for caches.
        struct AlphaMask
        {
            uint32_t gen = 0;
            UINT words = 0;
            std::vector<uint64_t> bits;
        };
        const AlphaMask& alphaMask() const { return m_alpha; }
        // [Render] TextureStreaming: this texture's pixels are the entry `source`, loaded by the workers; the system memory
        // copy goes away. False (nothing changed) if the surface is not a texture of the entry's size and format.
        bool stream(const TextureStream::Source& source);
        // A streamed texture whose pixels are not there yet (it draws as transparent).
        bool pending() const;
        // Waits for a streamed texture's pixels (or reads them on this thread).
        void finishLoading();
        // A texture's pixels as BGRA8 (width * 4 a row), from its system memory copy or its pak entry (streamed); false
        // if it has neither (GPU-only, or the pak can't be read).
        bool readBgra8(std::vector<uint8_t>& out);
        // A streamed texture whose pixels were only taken into arrays (sprite slices, ground sheets) and that has no
        // GPU texture of its own: its loaded pixels are let go (read again should it be drawn with).
        void releaseStreamPixels();

        // IUnknown
        STDMETHOD(QueryInterface)(REFIID riid, LPVOID* out) override;
        STDMETHOD_(ULONG, AddRef)() override;
        STDMETHOD_(ULONG, Release)() override;

        // IDirectDrawSurface7
        STDMETHOD(AddAttachedSurface)(LPDIRECTDRAWSURFACE7 surface) override;
        STDMETHOD(AddOverlayDirtyRect)(LPRECT rect) override;
        STDMETHOD(Blt)(LPRECT dstRect, LPDIRECTDRAWSURFACE7 src, LPRECT srcRect, DWORD flags, LPDDBLTFX fx) override;
        STDMETHOD(BltBatch)(LPDDBLTBATCH batch, DWORD count, DWORD flags) override;
        STDMETHOD(BltFast)(DWORD x, DWORD y, LPDIRECTDRAWSURFACE7 src, LPRECT srcRect, DWORD flags) override;
        STDMETHOD(DeleteAttachedSurface)(DWORD flags, LPDIRECTDRAWSURFACE7 surface) override;
        STDMETHOD(EnumAttachedSurfaces)(LPVOID context, LPDDENUMSURFACESCALLBACK7 callback) override;
        STDMETHOD(EnumOverlayZOrders)(DWORD flags, LPVOID context, LPDDENUMSURFACESCALLBACK7 callback) override;
        STDMETHOD(Flip)(LPDIRECTDRAWSURFACE7 target, DWORD flags) override;
        STDMETHOD(GetAttachedSurface)(LPDDSCAPS2 caps, LPDIRECTDRAWSURFACE7* out) override;
        STDMETHOD(GetBltStatus)(DWORD flags) override;
        STDMETHOD(GetCaps)(LPDDSCAPS2 caps) override;
        STDMETHOD(GetClipper)(LPDIRECTDRAWCLIPPER* out) override;
        STDMETHOD(GetColorKey)(DWORD flags, LPDDCOLORKEY key) override;
        STDMETHOD(GetDC)(HDC* dc) override;
        STDMETHOD(GetFlipStatus)(DWORD flags) override;
        STDMETHOD(GetOverlayPosition)(LPLONG x, LPLONG y) override;
        STDMETHOD(GetPalette)(LPDIRECTDRAWPALETTE* out) override;
        STDMETHOD(GetPixelFormat)(LPDDPIXELFORMAT pf) override;
        STDMETHOD(GetSurfaceDesc)(LPDDSURFACEDESC2 desc) override;
        STDMETHOD(Initialize)(LPDIRECTDRAW ddraw, LPDDSURFACEDESC2 desc) override;
        STDMETHOD(IsLost)() override;
        STDMETHOD(Lock)(LPRECT rect, LPDDSURFACEDESC2 desc, DWORD flags, HANDLE event) override;
        STDMETHOD(ReleaseDC)(HDC dc) override;
        STDMETHOD(Restore)() override;
        STDMETHOD(SetClipper)(LPDIRECTDRAWCLIPPER clipper) override;
        STDMETHOD(SetColorKey)(DWORD flags, LPDDCOLORKEY key) override;
        STDMETHOD(SetOverlayPosition)(LONG x, LONG y) override;
        STDMETHOD(SetPalette)(LPDIRECTDRAWPALETTE palette) override;
        STDMETHOD(Unlock)(LPRECT rect) override;
        STDMETHOD(UpdateOverlay)(LPRECT srcRect, LPDIRECTDRAWSURFACE7 dst, LPRECT dstRect, DWORD flags, LPDDOVERLAYFX fx) override;
        STDMETHOD(UpdateOverlayDisplay)(DWORD flags) override;
        STDMETHOD(UpdateOverlayZOrder)(DWORD flags, LPDIRECTDRAWSURFACE7 reference) override;
        STDMETHOD(GetDDInterface)(LPVOID* out) override;
        STDMETHOD(PageLock)(DWORD flags) override;
        STDMETHOD(PageUnlock)(DWORD flags) override;
        STDMETHOD(SetSurfaceDesc)(LPDDSURFACEDESC2 desc, DWORD flags) override;
        STDMETHOD(SetPrivateData)(REFGUID tag, LPVOID data, DWORD size, DWORD flags) override;
        STDMETHOD(GetPrivateData)(REFGUID tag, LPVOID data, LPDWORD size) override;
        STDMETHOD(FreePrivateData)(REFGUID tag) override;
        STDMETHOD(GetUniquenessValue)(LPDWORD value) override;
        STDMETHOD(ChangeUniquenessValue)() override;
        STDMETHOD(SetPriority)(DWORD priority) override;
        STDMETHOD(GetPriority)(LPDWORD priority) override;
        STDMETHOD(SetLOD)(DWORD lod) override;
        STDMETHOD(GetLOD)(LPDWORD lod) override;

    private:
        friend class Surface1;

        struct PrivateData
        {
            GUID tag;
            std::vector<uint8_t> bytes;
            IUnknown* object = nullptr;     // DDSPD_IUNKNOWNPOINTER: released with the entry
        };

        // CPU view of a locked surface.
        struct Mapping
        {
            uint8_t* bits = nullptr;
            int pitch = 0;
        };

        Surface(DirectDraw* ddraw, Kind kind, const DDSURFACEDESC2& desc, d9::D3DFORMAT format);
        ~Surface();
        HRESULT init();
        void changed()
        {
            m_uniqueness.fetch_add(1, std::memory_order_relaxed);
            m_alpha.gen = 0;
        }

        // CPU access to `rect` (null: all) of the surface; bits point at the rectangle's top left pixel.
        HRESULT map(const RECT* rect, bool readOnly, Mapping& out);
        void unmap();
        // Render target: copies it into m_cpu (waits for the GPU).
        HRESULT readBack();
        // Writes `rect` of m_cpu (the surface's format) into the GPU texture.
        void uploadRect(const RECT& rect);
        // A texture of `w` x `h` with these pixels converted to the GPU format (for copies into other textures).
        nvrhi::TextureHandle temporaryTexture(const uint8_t* bits, int pitch, UINT w, UINT h, d9::D3DFORMAT format,
            const DDPIXELFORMAT& pf, nvrhi::Format target = nvrhi::Format::UNKNOWN);   // target: the format it is copied into
        bool fullRect(const RECT* in, RECT& out) const;
        HRESULT fill(const RECT& rect, DWORD color);
        HRESULT copyFrom(Surface& src, const RECT& srcRect, const RECT& dstRect, const DDCOLORKEY* key);
        HRESULT uploadToRenderTarget(Surface& src, const RECT& srcRect, const RECT& dstRect);
        HRESULT present(Surface& src, const RECT* srcRect);
        // A streamed texture: moves the loaded pixels into the GPU texture; false while there are none.
        bool streamUpload();
        // A streamed texture wanted by the CPU: reads it into a system memory copy; from then on an ordinary texture.
        bool materialize();
        void releaseDcTemp();

        LONG m_refs = 1;
        DirectDraw* m_ddraw;
        Kind m_kind;
        DDSURFACEDESC2 m_desc;
        d9::D3DFORMAT m_format;
        RecursiveSpinLock m_lock;

        // Primary
        Surface* m_backBuffer = nullptr;    // flip chain (holds a reference)
        Surface* m_frontBuffer = nullptr;   // a back buffer's primary (weak)
        std::unique_ptr<uint8_t[]> m_primaryBits;   // what Lock hands out (the game only reads the description)

        // RenderTarget, Depth, Texture
        nvrhi::TextureHandle m_gpu;
        Surface* m_depth = nullptr;                     // attached z-buffer (holds a reference)
        nvrhi::StagingTextureHandle m_staging;          // render target read-back

        // Texture (and RenderTarget while the CPU has it): pixels in the surface's own format
        bool m_gpuOnly = false;                         // no system memory copy (see create)
        bool m_fontPage = false;                        // setFontPage
        std::vector<uint8_t> m_cpu;
        AlphaMask m_alpha;                              // alphaMask
        void alphaFrom16(const uint8_t* bits, size_t pitch);    // the whole mask from a 16-bit texture's rows
        // The mask of all of the texture from BGRA8 rows; of the rectangle at (x, y), the rest kept.
        void alphaFrom(const uint8_t* bgra, size_t pitch, UINT x, UINT y, UINT w, UINT h, bool keepRest);
        std::shared_ptr<TextureStream::Job> m_stream;   // streamed: no m_cpu
        std::atomic<bool> m_streamUploaded{false};      // m_stream's pixels are in m_gpu: texture() needs no lock
        // A streamed texture gets its GPU texture when first drawn with (sheets only used through the atlas's sprite
        // slices or the ground's arrays never do): m_gpu is null until then, made from this description.
        nvrhi::TextureDesc m_deferredDesc;
        bool m_gpuDeferred = false;
        void ensureGpu();     // takes the Context lock
        UINT m_cpuPitch = 0;
        std::atomic<bool> m_dirty{false};

        // Memory
        HBITMAP m_dib = nullptr;
        uint8_t* m_bits = nullptr;
        int m_pitch = 0;
        std::unique_ptr<uint8_t[]> m_heapBits;

        // Lock / GetDC state
        bool m_locked = false;              // by Lock (map/unmap are also used inside Blt and GetDC)
        bool m_mapped = false;
        bool m_mapReadOnly = false;
        RECT m_mapRect = {};
        HDC m_dc = nullptr;
        HGDIOBJ m_dcOldBitmap = nullptr;
        HBITMAP m_dcTemp = nullptr;         // 32-bit DIB for surfaces GDI can't draw into directly
        uint8_t* m_dcTempBits = nullptr;
        Mapping m_dcMapping;

        IDirectDrawClipper* m_clipper = nullptr;
        DDCOLORKEY m_colorKeys[4] = {};     // DDCKEY_DESTBLT, DESTOVERLAY, SRCBLT, SRCOVERLAY
        DWORD m_colorKeySet = 0;
        DWORD m_priority = 0, m_lod = 0;
        std::atomic<DWORD> m_uniqueness{1};
        std::vector<PrivateData> m_privateData;
        Surface1 m_v1{*this};
    };
}
