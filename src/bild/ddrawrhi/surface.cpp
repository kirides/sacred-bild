#include "ddrawrhi/surface.h"
#include "ddrawrhi/pixel_ops.h"
#include "ddrawrhi/context.h"
#include "ddrawrhi/texture_stream.h"
#include "ddrawrhi/directdraw.h"
#include "ddraw9/format.h"
#include "settings/config/render.h"
#include "log.h"

#include <algorithm>
#include <cstring>
#include <mutex>

namespace DDrawRhi
{
    namespace
    {
        thread_local UINT t_requestedMips = 0;     // Surface::requestMips
        thread_local UINT t_requestedSlices = 0;   // Surface::requestSlices

        // A4R4G4B4, the format of the game's sheets, stays 16 bit on the GPU (half the memory of BGRA8) where the
        // device samples it and renders to it (atlas pages' mip levels are drawn). All textures of the format or none:
        // copies between them need one format.
        bool native16(d9::D3DFORMAT format)
        {
            if (format != d9::D3DFMT_A4R4G4B4)
            {
                return false;
            }
            static const bool native = [] {
                const auto need = nvrhi::FormatSupport::Texture | nvrhi::FormatSupport::ShaderSample | nvrhi::FormatSupport::RenderTarget;
                const bool ok = (Context::device()->queryFormatSupport(nvrhi::Format::BGRA4_UNORM) & need) == need;
                LOG("NVRHI backend: A4R4G4B4 textures {}", ok ? "stay 16 bit" : "are 32 bit (the device can't use BGRA4)");
                return ok;
            }();
            return native;
        }
    }

    namespace Format = DDraw9::Format;

    namespace
    {
        const void* g_vtable7 = nullptr;
        const void* g_vtable1 = nullptr;

        const void* vtableOf(const void* object)
        {
            return *static_cast<const void* const*>(object);
        }

        LONG rectWidth(const RECT& r) { return r.right - r.left; }
        LONG rectHeight(const RECT& r) { return r.bottom - r.top; }

        // Index into Surface::m_colorKeys for a DDCKEY_* flag.
        int colorKeyIndex(DWORD flags)
        {
            if (flags & DDCKEY_DESTBLT) return 0;
            if (flags & DDCKEY_DESTOVERLAY) return 1;
            if (flags & DDCKEY_SRCBLT) return 2;
            if (flags & DDCKEY_SRCOVERLAY) return 3;
            return -1;
        }

        // A 32-bit top-down DIB section.
        HBITMAP createDib(UINT width, UINT height, DWORD bits, const DWORD masks[3], uint8_t*& pixels)
        {
            struct
            {
                BITMAPINFOHEADER header;
                DWORD masks[3];
            } info = {};
            info.header.biSize = sizeof(info.header);
            info.header.biWidth = static_cast<LONG>(width);
            info.header.biHeight = -static_cast<LONG>(height);
            info.header.biPlanes = 1;
            info.header.biBitCount = static_cast<WORD>(bits);
            info.header.biCompression = masks ? BI_BITFIELDS : BI_RGB;
            if (masks)
            {
                std::memcpy(info.masks, masks, sizeof(info.masks));
            }
            void* p = nullptr;
            HBITMAP dib = CreateDIBSection(nullptr, reinterpret_cast<BITMAPINFO*>(&info), DIB_RGB_COLORS, &p, nullptr, 0);
            pixels = static_cast<uint8_t*>(p);
            return dib;
        }

        // GDI can draw into DIB sections of these formats directly.
        bool gdiFormat(d9::D3DFORMAT format, DWORD& bits, DWORD masks[3], bool& bitfields)
        {
            bitfields = true;
            switch (format)
            {
            case d9::D3DFMT_X8R8G8B8: case d9::D3DFMT_A8R8G8B8:
                bits = 32; masks[0] = 0xFF0000; masks[1] = 0xFF00; masks[2] = 0xFF;
                return true;
            case d9::D3DFMT_R5G6B5:
                bits = 16; masks[0] = 0xF800; masks[1] = 0x7E0; masks[2] = 0x1F;
                return true;
            case d9::D3DFMT_X1R5G5B5: case d9::D3DFMT_A1R5G5B5:
                bits = 16; masks[0] = 0x7C00; masks[1] = 0x3E0; masks[2] = 0x1F;
                return true;
            case d9::D3DFMT_R8G8B8:
                bits = 24; bitfields = false;
                return true;
            default:
                return false;
            }
        }

        // A D3DCOLOR from a DirectDraw fill value in the surface's format.
        D3DCOLOR fillColor(const DDPIXELFORMAT& pf, DWORD value)
        {
            const Format::Rgb rgb(pf);
            return rgb.valid() ? rgb.toArgb(value) : value;
        }

        struct EnumThunk1
        {
            LPDDENUMSURFACESCALLBACK callback;
            LPVOID context;

            static HRESULT CALLBACK thunk(LPDIRECTDRAWSURFACE7 surface, LPDDSURFACEDESC2 desc, LPVOID self)
            {
                auto* me = static_cast<EnumThunk1*>(self);
                DDSURFACEDESC desc1;
                toDesc1(*desc, desc1);
                return me->callback(Surface::from(surface)->v1(), &desc1, me->context);
            }
        };
    }

    // ------------------------------------------------------------------------------------------------------------
    // Creation and lifetime

    Surface::Surface(DirectDraw* ddraw, Kind kind, const DDSURFACEDESC2& desc, d9::D3DFORMAT format)
        : m_ddraw(ddraw), m_kind(kind), m_desc(desc), m_format(format)
    {
        m_ddraw->AddRef();
        if (!g_vtable7)
        {
            g_vtable7 = vtableOf(static_cast<IDirectDrawSurface7*>(this));
            g_vtable1 = vtableOf(static_cast<IDirectDrawSurface*>(&m_v1));
        }
    }

    namespace
    {
        Surface::TextureOverride g_fontOverride = nullptr;
        Surface::PageGone g_fontPageGone = nullptr;
        thread_local Surface* t_lastLocked = nullptr;
        thread_local const void* t_lastLockedBits = nullptr;
    }

    void Surface::setFontPageHooks(TextureOverride override, PageGone gone)
    {
        g_fontOverride = override;
        g_fontPageGone = gone;
    }

    Surface* Surface::lastLocked(const void* bits)
    {
        return bits && bits == t_lastLockedBits ? t_lastLocked : nullptr;
    }

    Surface::~Surface()
    {
        if (m_fontPage && g_fontPageGone)
        {
            g_fontPageGone(this);
        }
        if (t_lastLocked == this)
        {
            t_lastLocked = nullptr;
            t_lastLockedBits = nullptr;
        }
        for (PrivateData& data : m_privateData)
        {
            if (data.object)
            {
                data.object->Release();
            }
        }
        if (m_dc)
        {
            DeleteDC(m_dc);
        }
        releaseDcTemp();
        if (m_backBuffer)
        {
            m_backBuffer->m_frontBuffer = nullptr;
            m_backBuffer->Release();
        }
        if (m_depth)
        {
            m_depth->Release();
        }
        if (m_clipper)
        {
            m_clipper->Release();
        }
        if (m_gpu)
        {
            Context::forget(m_gpu);
        }
        if (m_dib)
        {
            DeleteObject(m_dib);
        }
        m_ddraw->Release();
    }

    Surface* Surface::from(const void* iface)
    {
        if (!iface)
        {
            return nullptr;
        }
        const void* vtable = vtableOf(iface);
        if (vtable && vtable == g_vtable7)
        {
            return static_cast<Surface*>(static_cast<IDirectDrawSurface7*>(const_cast<void*>(iface)));
        }
        if (vtable && vtable == g_vtable1)
        {
            return &static_cast<Surface1*>(static_cast<IDirectDrawSurface*>(const_cast<void*>(iface)))->owner();
        }
        return nullptr;
    }

    HRESULT Surface::create(DirectDraw* ddraw, const DDSURFACEDESC2& in, Surface** out)
    {
        *out = nullptr;
        DDSURFACEDESC2 desc = in;
        desc.dwSize = sizeof(desc);
        if (!(desc.dwFlags & DDSD_CAPS))
        {
            desc.ddsCaps = {};
        }
        DWORD& caps = desc.ddsCaps.dwCaps;
        const DWORD caps2 = desc.ddsCaps.dwCaps2;
        // Textures the game explicitly puts into video memory without management have no system memory copy: only
        // Blt from other textures writes them (SacredBild's atlas pages).
        const bool gpuOnly = (caps & DDSCAPS_TEXTURE) && (caps & DDSCAPS_VIDEOMEMORY) && !(caps & DDSCAPS_SYSTEMMEMORY) &&
            !(caps2 & (DDSCAPS2_TEXTUREMANAGE | DDSCAPS2_D3DTEXTUREMANAGE));
        if (caps2 & (DDSCAPS2_CUBEMAP | DDSCAPS2_VOLUME))
        {
            unsupported("cube map and volume surfaces");
            return DDERR_UNSUPPORTED;
        }

        Kind kind = Kind::Memory;
        if (caps & DDSCAPS_PRIMARYSURFACE)
        {
            kind = Kind::Primary;
        }
        else if (caps & DDSCAPS_ZBUFFER)
        {
            kind = Kind::Depth;
        }
        else if (caps & DDSCAPS_TEXTURE)
        {
            kind = Kind::Texture;
        }
        else if (caps & DDSCAPS_3DDEVICE)
        {
            kind = Kind::RenderTarget;
        }

        DDSURFACEDESC2 mode;
        ddraw->displayMode(mode);
        if (kind == Kind::Primary)
        {
            desc.dwWidth = mode.dwWidth;
            desc.dwHeight = mode.dwHeight;
            desc.ddpfPixelFormat = mode.ddpfPixelFormat;
        }
        else if (!(desc.dwFlags & DDSD_WIDTH) || !(desc.dwFlags & DDSD_HEIGHT) || !desc.dwWidth || !desc.dwHeight)
        {
            return DDERR_INVALIDPARAMS;
        }

        d9::D3DFORMAT format = d9::D3DFMT_UNKNOWN;
        if (kind == Kind::Depth && !(desc.dwFlags & DDSD_PIXELFORMAT))
        {
            // Old-style description: the depth sits where version 1 descriptions keep dwZBufferBitDepth.
            DDPIXELFORMAT pf = {};
            pf.dwSize = sizeof(pf);
            pf.dwFlags = DDPF_ZBUFFER;
            pf.dwZBufferBitDepth = (desc.dwFlags & DDSD_ZBUFFERBITDEPTH) ? desc.dwMipMapCount : 16;
            format = Format::fromPixelFormat(pf);
            desc.dwFlags &= ~DDSD_ZBUFFERBITDEPTH;
            desc.dwMipMapCount = 0;
        }
        else if (kind != Kind::Primary && (desc.dwFlags & DDSD_PIXELFORMAT))
        {
            format = Format::fromPixelFormat(desc.ddpfPixelFormat);
        }
        else
        {
            format = Format::fromPixelFormat(mode.ddpfPixelFormat);
        }
        if (format == d9::D3DFMT_UNKNOWN)
        {
            const DDPIXELFORMAT& pf = desc.ddpfPixelFormat;
            LOG("Direct3D 9: surface format not supported (caps {:08x}, flags {:08x}, fourcc {:08x}, {} bits, masks {:x} {:x} {:x} {:x})",
                caps, pf.dwFlags, pf.dwFourCC, pf.dwRGBBitCount, pf.dwRBitMask, pf.dwGBitMask, pf.dwBBitMask,
                pf.dwRGBAlphaBitMask);
            return DDERR_INVALIDPIXELFORMAT;
        }
        desc.ddpfPixelFormat = Format::toPixelFormat(format);

        if ((caps & DDSCAPS_MIPMAP) && (desc.dwFlags & DDSD_MIPMAPCOUNT) && desc.dwMipMapCount > 1)
        {
            unsupported("mipmapped textures (only the top level is created)");
        }
        if (desc.dwFlags & DDSD_MIPMAPCOUNT)
        {
            desc.dwMipMapCount = 1;
        }
        switch (kind)
        {
        case Kind::Primary: caps |= DDSCAPS_FRONTBUFFER | DDSCAPS_VISIBLE | DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM; break;
        case Kind::RenderTarget: case Kind::Depth: caps |= DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM; break;
        case Kind::Texture:
            if (!(caps & DDSCAPS_SYSTEMMEMORY))
            {
                caps |= DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM;
            }
            break;
        case Kind::Memory: caps = (caps & ~(DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM)) | DDSCAPS_SYSTEMMEMORY; break;
        }
        desc.dwFlags |= DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT | DDSD_PITCH;
        desc.lPitch = static_cast<LONG>(Format::pitch(format, desc.dwWidth));
        desc.lpSurface = nullptr;

        auto* surface = new Surface(ddraw, kind, desc, format);
        surface->m_gpuOnly = gpuOnly;
        HRESULT hr = surface->init();
        if (FAILED(hr))
        {
            surface->Release();
            return hr;
        }

        // A flip chain: one back buffer, whatever the count (frames go through Direct3D 9's swap chain anyway).
        if (kind == Kind::Primary && (caps & DDSCAPS_FLIP) && (desc.dwFlags & DDSD_BACKBUFFERCOUNT) && desc.dwBackBufferCount)
        {
            DDSURFACEDESC2 back = {};
            back.dwSize = sizeof(back);
            back.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT | DDSD_PITCH;
            back.dwWidth = desc.dwWidth;
            back.dwHeight = desc.dwHeight;
            back.lPitch = desc.lPitch;
            back.ddpfPixelFormat = desc.ddpfPixelFormat;
            back.ddsCaps.dwCaps = DDSCAPS_BACKBUFFER | DDSCAPS_COMPLEX | DDSCAPS_FLIP | DDSCAPS_3DDEVICE |
                DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM;
            auto* backBuffer = new Surface(ddraw, Kind::RenderTarget, back, format);
            hr = backBuffer->init();
            if (FAILED(hr))
            {
                backBuffer->Release();
                surface->Release();
                return hr;
            }
            surface->m_backBuffer = backBuffer;
            backBuffer->m_frontBuffer = surface;
        }
        *out = surface;
        return DD_OK;
    }

    HRESULT Surface::init()
    {
        const UINT w = width(), h = height();
        if (m_kind == Kind::Primary)
        {
            return DD_OK;
        }
        if (m_kind == Kind::Memory)
        {
            DWORD bits = 0, masks[3] = {};
            bool bitfields = false;
            if (gdiFormat(m_format, bits, masks, bitfields))
            {
                m_dib = createDib(w, h, bits, bitfields ? masks : nullptr, m_bits);
                if (m_dib)
                {
                    m_pitch = static_cast<int>(((w * bits + 31) / 32) * 4);
                }
            }
            if (!m_dib)
            {
                m_pitch = static_cast<int>((Format::pitch(m_format, w) + 3) & ~3u);
                const size_t size = size_t(m_pitch) * Format::rows(m_format, h);
                m_heapBits.reset(new (std::nothrow) uint8_t[size]());
                m_bits = m_heapBits.get();
                if (!m_bits)
                {
                    return DDERR_OUTOFMEMORY;
                }
            }
            m_desc.lPitch = m_pitch;
            return DD_OK;
        }

        if (!Context::available())
        {
            return DDERR_GENERIC;
        }
        const nvrhi::Format gpuFormat = DDrawRhi::gpuFormat(m_format);
        if (gpuFormat == nvrhi::Format::UNKNOWN)
        {
            LOG("NVRHI backend: no GPU format for {}", Format::name(m_format));
            return DDERR_INVALIDPIXELFORMAT;
        }
        nvrhi::TextureDesc desc;
        desc.width = w;
        desc.height = h;
        desc.format = gpuFormat;
        switch (m_kind)
        {
        case Kind::RenderTarget:
            desc.debugName = "render target";
            desc.isRenderTarget = true;
            desc.initialState = nvrhi::ResourceStates::RenderTarget;
            desc.keepInitialState = true;
            break;
        case Kind::Depth:
            desc.debugName = "z-buffer";
            desc.isRenderTarget = true;
            desc.initialState = nvrhi::ResourceStates::DepthWrite;
            desc.keepInitialState = true;
            break;
        case Kind::Texture:
            desc.debugName = m_gpuOnly ? "texture (GPU only)" : "texture";
            desc.initialState = nvrhi::ResourceStates::ShaderResource;
            desc.keepInitialState = true;
            // The system memory copy (zeroed) is uploaded whole before the texture is drawn with; a GPU-only texture is
            // filled by Blts that may cover part of it, so it keeps zeroed memory of its own.
            desc.sharesMemory = !m_gpuOnly;
            if (native16(m_format))
            {
                desc.format = nvrhi::Format::BGRA4_UNORM;
            }
            if (t_requestedSlices > 0)
            {
                // SpriteArrays' pages: slices filled from the CPU (writeSlice), levels included.
                desc.dimension = nvrhi::TextureDimension::Texture2DArray;
                desc.arraySize = t_requestedSlices;
                desc.mipLevels = std::max(1u, t_requestedMips);
                desc.sharesMemory = false;
                desc.debugName = "sprite slices";
                t_requestedSlices = 0;
                t_requestedMips = 0;
            }
            else if (t_requestedMips > 1)
            {
                // SpriteMips' atlas pages: the levels are drawn into.
                desc.mipLevels = t_requestedMips;
                desc.isRenderTarget = true;
                desc.sharesMemory = false;
                desc.debugName = "texture with mips";
                t_requestedMips = 0;
            }
            break;
        default:
            break;
        }
        {
            std::scoped_lock lock(Context::lock());
            LARGE_INTEGER t0, t1, f;
            QueryPerformanceCounter(&t0);
            m_gpu = Context::device()->createTexture(desc);
            QueryPerformanceCounter(&t1);
            QueryPerformanceFrequency(&f);
            ++Context::counters().textures;
            Context::counters().textureMicros += static_cast<uint64_t>((t1.QuadPart - t0.QuadPart) * 1000000 / f.QuadPart);
            if (m_gpu && m_kind == Kind::RenderTarget)
            {
                Context::commands()->clearTextureFloat(m_gpu, nvrhi::AllSubresources, nvrhi::Color(0.0f, 0.0f, 0.0f, 1.0f));
            }
            else if (m_gpu && m_kind == Kind::Depth)
            {
                Context::commands()->clearDepthStencilTexture(m_gpu, nvrhi::AllSubresources, true, 1.0f, true, 0);
            }
        }
        if (!m_gpu)
        {
            LOG("NVRHI backend: creating a {}x{} {} {} failed", w, h, Format::name(m_format),
                m_kind == Kind::RenderTarget ? "render target" : m_kind == Kind::Depth ? "depth buffer" : "texture");
            return DDERR_OUTOFVIDEOMEMORY;
        }
        if (m_kind == Kind::Texture && !m_gpuOnly)
        {
            m_cpuPitch = Format::pitch(m_format, w);
            m_cpu.assign(size_t(m_cpuPitch) * Format::rows(m_format, h), 0);
            m_dirty.store(true, std::memory_order_relaxed);
        }
        return DD_OK;
    }

    HRESULT Surface::QueryInterface(REFIID riid, LPVOID* out)
    {
        if (!out)
        {
            return E_POINTER;
        }
        *out = nullptr;
        if (riid == IID_IUnknown || riid == IID_IDirectDrawSurface7)
        {
            *out = static_cast<IDirectDrawSurface7*>(this);
        }
        else if (riid == IID_IDirectDrawSurface)
        {
            *out = &m_v1;
        }
        else
        {
            unsupported("IDirectDrawSurface7::QueryInterface for an interface other than IDirectDrawSurface7, IDirectDrawSurface");
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    ULONG Surface::AddRef()
    {
        return static_cast<ULONG>(InterlockedIncrement(&m_refs));
    }

    ULONG Surface::Release()
    {
        const LONG refs = InterlockedDecrement(&m_refs);
        if (refs == 0)
        {
            delete this;
        }
        return static_cast<ULONG>(refs);
    }

    // ------------------------------------------------------------------------------------------------------------
    // CPU access

    bool Surface::fullRect(const RECT* in, RECT& out) const
    {
        const RECT all = {0, 0, static_cast<LONG>(width()), static_cast<LONG>(height())};
        if (!in)
        {
            out = all;
            return true;
        }
        return IntersectRect(&out, in, &all) != FALSE;
    }

    HRESULT Surface::map(const RECT* rect, bool readOnly, Mapping& out)
    {
        std::scoped_lock lock(m_lock);
        if (m_mapped)
        {
            return DDERR_SURFACEBUSY;
        }
        RECT r;
        fullRect(rect, r);
        const UINT bytes = Format::bitsPerPixel(m_format) / 8;
        HRESULT hr = DD_OK;
        switch (m_kind)
        {
        case Kind::Primary:
            if (!m_primaryBits)
            {
                m_primaryBits.reset(new (std::nothrow) uint8_t[size_t(m_desc.lPitch) * height()]());
                if (!m_primaryBits)
                {
                    return DDERR_OUTOFMEMORY;
                }
            }
            out.bits = m_primaryBits.get() + r.top * m_desc.lPitch + r.left * bytes;
            out.pitch = m_desc.lPitch;
            break;
        case Kind::Memory:
            GdiFlush();
            out.bits = m_bits + r.top * m_pitch + Format::pitch(m_format, r.left);
            out.pitch = m_pitch;
            break;
        case Kind::RenderTarget:
        {
            hr = readBack();
            if (FAILED(hr))
            {
                return hr;
            }
            out.bits = m_cpu.data() + size_t(r.top) * m_cpuPitch + Format::pitch(m_format, r.left);
            out.pitch = static_cast<int>(m_cpuPitch);
            break;
        }
        case Kind::Texture:
        {
            if (m_cpu.empty() && !materialize())
            {
                unsupported("locking a video memory texture without system memory copy");
                return DDERR_UNSUPPORTED;
            }
            const UINT row = Format::blockCompressed(m_format) ? r.top / 4 : r.top;
            const UINT col = Format::blockCompressed(m_format) ? Format::pitch(m_format, r.left & ~3) : Format::pitch(m_format, r.left);
            out.bits = m_cpu.data() + size_t(row) * m_cpuPitch + col;
            out.pitch = static_cast<int>(m_cpuPitch);
            break;
        }
        case Kind::Depth:
            unsupported("locking a depth buffer");
            return DDERR_UNSUPPORTED;
        }
        m_mapped = true;
        m_mapReadOnly = readOnly;
        m_mapRect = r;
        return DD_OK;
    }

    HRESULT Surface::readBack()
    {
        const UINT w = width(), h = height();
        std::scoped_lock lock(Context::lock());
        nvrhi::IDevice* dev = Context::device();
        if (!m_staging)
        {
            m_staging = dev->createStagingTexture(nvrhi::TextureDesc().setWidth(w).setHeight(h)
                .setFormat(nvrhi::Format::BGRA8_UNORM).setDebugName("render target read-back"), nvrhi::CpuAccessMode::Read);
            if (!m_staging)
            {
                LOG("NVRHI backend: creating the render target's read-back texture failed");
                return DDERR_GENERIC;
            }
        }
        Context::commands()->copyTexture(m_staging, nvrhi::TextureSlice(), m_gpu, nvrhi::TextureSlice());
        ++Context::counters().readBacks;
        Context::flush(true);
        size_t pitch = 0;
        auto* bits = static_cast<uint8_t*>(dev->mapStagingTexture(m_staging, nvrhi::TextureSlice(), nvrhi::CpuAccessMode::Read, &pitch));
        if (!bits)
        {
            unsupported("reading the render target back (mapping failed)");
            return DDERR_GENERIC;
        }
        m_cpuPitch = Format::pitch(m_format, w);
        m_cpu.resize(size_t(m_cpuPitch) * h);
        Format::Image from = {bits, static_cast<int>(pitch), w, h, d9::D3DFMT_A8R8G8B8, Format::toPixelFormat(d9::D3DFMT_A8R8G8B8)};
        Format::Image to = {m_cpu.data(), static_cast<int>(m_cpuPitch), w, h, m_format, m_desc.ddpfPixelFormat};
        const RECT all = {0, 0, static_cast<LONG>(w), static_cast<LONG>(h)};
        if (m_format == d9::D3DFMT_X8R8G8B8 || m_format == d9::D3DFMT_A8R8G8B8)
        {
            for (UINT y = 0; y < h; ++y)
            {
                std::memcpy(m_cpu.data() + size_t(y) * m_cpuPitch, bits + y * pitch, size_t(w) * 4);
            }
        }
        else
        {
            Format::copy(from, all, to, all, nullptr);
        }
        dev->unmapStagingTexture(m_staging);
        return DD_OK;
    }

    nvrhi::TextureHandle Surface::temporaryTexture(const uint8_t* bits, int pitch, UINT w, UINT h, d9::D3DFORMAT format,
        const DDPIXELFORMAT& pf, nvrhi::Format target)
    {
        const nvrhi::Format gpu = target != nvrhi::Format::UNKNOWN ? target : DDrawRhi::gpuFormat(format);
        nvrhi::TextureHandle temp = Context::scratchTexture(w, h, gpu);
        if (!temp)
        {
            return nullptr;
        }
        if (gpu == nvrhi::Format::BGRA8_UNORM)
        {
            std::vector<uint8_t> converted(size_t(w) * h * 4);
            if (!toBgra8(format, pf, bits, pitch, w, h, converted.data(), w * 4))
            {
                return nullptr;
            }
            Context::commands()->writeTexture(temp, 0, 0, converted.data(), w * 4);
        }
        else
        {
            Context::commands()->writeTexture(temp, 0, 0, bits, static_cast<size_t>(pitch));
        }
        return temp;
    }

    void Surface::uploadRect(const RECT& rect)
    {
        const UINT w = static_cast<UINT>(rect.right - rect.left), h = static_cast<UINT>(rect.bottom - rect.top);
        if (!m_gpu || !w || !h || m_cpu.empty())
        {
            return;
        }
        std::scoped_lock lock(Context::lock());
        const uint8_t* bits = m_cpu.data() + size_t(rect.top) * m_cpuPitch + Format::pitch(m_format, rect.left);
        nvrhi::TextureHandle temp = temporaryTexture(bits, static_cast<int>(m_cpuPitch), w, h, m_format, m_desc.ddpfPixelFormat);
        if (!temp)
        {
            unsupported("writing the render target from the CPU");
            return;
        }
        nvrhi::TextureSlice dst;
        dst.x = static_cast<uint32_t>(rect.left);
        dst.y = static_cast<uint32_t>(rect.top);
        dst.width = w;
        dst.height = h;
        nvrhi::TextureSlice src;
        src.width = w;
        src.height = h;
        Context::commands()->copyTexture(m_gpu, dst, temp, src);
    }

    void Surface::unmap()
    {
        std::scoped_lock lock(m_lock);
        if (!m_mapped)
        {
            return;
        }
        m_mapped = false;
        switch (m_kind)
        {
        case Kind::Primary:
            m_primaryBits.reset();      // 4 bytes per desktop pixel nobody looks at again
            break;
        case Kind::RenderTarget:
            if (!m_mapReadOnly)
            {
                uploadRect(m_mapRect);
            }
            break;
        case Kind::Texture:
            if (!m_mapReadOnly)
            {
                m_dirty.store(true, std::memory_order_release);
            }
            break;
        default:
            break;
        }
        if (!m_mapReadOnly)
        {
            changed();
        }
    }

    HRESULT Surface::Lock(LPRECT rect, LPDDSURFACEDESC2 desc, DWORD flags, HANDLE)
    {
        if (!desc || desc->dwSize != sizeof(DDSURFACEDESC2))
        {
            return DDERR_INVALIDPARAMS;
        }
        std::scoped_lock lock(m_lock);
        if (m_locked || m_dc)
        {
            return DDERR_SURFACEBUSY;
        }
        RECT r;
        if (!fullRect(rect, r))
        {
            return DDERR_INVALIDRECT;
        }
        Mapping m;
        const HRESULT hr = map(&r, (flags & DDLOCK_READONLY) != 0, m);
        if (FAILED(hr))
        {
            return hr;
        }
        m_locked = true;
        *desc = m_desc;
        desc->dwFlags |= DDSD_LPSURFACE | DDSD_PITCH;
        desc->lpSurface = m.bits;
        desc->lPitch = m.pitch;
        t_lastLocked = this;
        t_lastLockedBits = m.bits;
        return DD_OK;
    }

    HRESULT Surface::Unlock(LPRECT)
    {
        std::scoped_lock lock(m_lock);
        if (!m_locked)
        {
            return DDERR_NOTLOCKED;
        }
        m_locked = false;
        unmap();
        return DD_OK;
    }

    void Surface::releaseDcTemp()
    {
        if (m_dcTemp)
        {
            DeleteObject(m_dcTemp);
            m_dcTemp = nullptr;
            m_dcTempBits = nullptr;
        }
    }

    HRESULT Surface::GetDC(HDC* dc)
    {
        if (!dc)
        {
            return DDERR_INVALIDPARAMS;
        }
        std::scoped_lock lock(m_lock);
        if (m_dc)
        {
            return DDERR_DCALREADYCREATED;
        }
        if (m_locked)
        {
            return DDERR_SURFACEBUSY;
        }
        if (m_kind == Kind::Memory && m_dib)
        {
            GdiFlush();
            m_dc = CreateCompatibleDC(nullptr);
            m_dcOldBitmap = SelectObject(m_dc, m_dib);
            *dc = m_dc;
            return DD_OK;
        }
        // Anything else (the render target too): GDI draws into a 32-bit copy, converted back on ReleaseDC.
        HRESULT hr = map(nullptr, false, m_dcMapping);
        if (FAILED(hr))
        {
            return DDERR_CANTCREATEDC;
        }
        const DWORD masks[3] = {0xFF0000, 0xFF00, 0xFF};
        m_dcTemp = createDib(width(), height(), 32, masks, m_dcTempBits);
        if (!m_dcTemp)
        {
            unmap();
            return DDERR_CANTCREATEDC;
        }
        Format::Image surface = {m_dcMapping.bits, m_dcMapping.pitch, width(), height(), m_format, m_desc.ddpfPixelFormat};
        Format::Image temp = {m_dcTempBits, static_cast<int>(width() * 4), width(), height(), d9::D3DFMT_X8R8G8B8,
            Format::toPixelFormat(d9::D3DFMT_X8R8G8B8)};
        const RECT all = {0, 0, static_cast<LONG>(width()), static_cast<LONG>(height())};
        if (!Format::copy(surface, all, temp, all, nullptr))
        {
            unsupported("GetDC on a surface of this format");
            releaseDcTemp();
            unmap();
            return DDERR_CANTCREATEDC;
        }
        m_dc = CreateCompatibleDC(nullptr);
        m_dcOldBitmap = SelectObject(m_dc, m_dcTemp);
        *dc = m_dc;
        return DD_OK;
    }

    HRESULT Surface::ReleaseDC(HDC dc)
    {
        std::scoped_lock lock(m_lock);
        if (!m_dc || dc != m_dc)
        {
            return DDERR_NODC;
        }
        GdiFlush();
        if (m_dcTemp)
        {
            SelectObject(m_dc, m_dcOldBitmap);
            DeleteDC(m_dc);
            Format::Image surface = {m_dcMapping.bits, m_dcMapping.pitch, width(), height(), m_format, m_desc.ddpfPixelFormat};
            Format::Image temp = {m_dcTempBits, static_cast<int>(width() * 4), width(), height(), d9::D3DFMT_X8R8G8B8,
                Format::toPixelFormat(d9::D3DFMT_X8R8G8B8)};
            const RECT all = {0, 0, static_cast<LONG>(width()), static_cast<LONG>(height())};
            Format::copy(temp, all, surface, all, nullptr);
            releaseDcTemp();
            unmap();
        }
        else
        {
            SelectObject(m_dc, m_dcOldBitmap);
            DeleteDC(m_dc);
            changed();
        }
        m_dc = nullptr;
        return DD_OK;
    }

    // ------------------------------------------------------------------------------------------------------------
    // Blt

    HRESULT Surface::fill(const RECT& rect, DWORD color)
    {
        switch (m_kind)
        {
        case Kind::RenderTarget:
        {
            const D3DCOLOR argb = fillColor(m_desc.ddpfPixelFormat, color);
            const float rgba[4] = {((argb >> 16) & 255) / 255.0f, ((argb >> 8) & 255) / 255.0f, (argb & 255) / 255.0f,
                (argb >> 24) / 255.0f};
            std::scoped_lock lock(Context::lock());
            Context::fill(m_gpu, nullptr, rect, rgba, true, false, 0.0f);
            changed();
            return DD_OK;
        }
        case Kind::Depth:
            unsupported("depth fill Blt");
            return DD_OK;
        default:
        {
            Mapping m;
            const HRESULT hr = map(&rect, false, m);
            if (FAILED(hr))
            {
                return hr;
            }
            Format::Image image = {m.bits, m.pitch, width(), height(), m_format, m_desc.ddpfPixelFormat};
            Format::fill(image, {0, 0, rectWidth(rect), rectHeight(rect)}, color);
            unmap();
            return DD_OK;
        }
        }
    }

    HRESULT Surface::uploadToRenderTarget(Surface& src, const RECT& srcRect, const RECT& dstRect)
    {
        const UINT w = static_cast<UINT>(rectWidth(srcRect)), h = static_cast<UINT>(rectHeight(srcRect));
        Mapping from;
        HRESULT hr = src.map(&srcRect, true, from);
        if (FAILED(hr))
        {
            unsupported("Blt from a texture or system memory surface to the render target");
            return DDERR_GENERIC;
        }
        {
            std::scoped_lock lock(Context::lock());
            nvrhi::TextureHandle temp = temporaryTexture(from.bits, from.pitch, w, h, src.m_format, src.m_desc.ddpfPixelFormat);
            if (temp)
            {
                const bool scaled = rectWidth(dstRect) != static_cast<LONG>(w) || rectHeight(dstRect) != static_cast<LONG>(h);
                Context::copy(temp, {0, 0, static_cast<LONG>(w), static_cast<LONG>(h)}, m_gpu, dstRect, scaled);
            }
            else
            {
                hr = DDERR_GENERIC;
            }
        }
        src.unmap();
        if (FAILED(hr))
        {
            unsupported("Blt from a texture or system memory surface to the render target");
            return DDERR_GENERIC;
        }
        changed();
        return DD_OK;
    }

    HRESULT Surface::copyFrom(Surface& src, const RECT& srcRect, const RECT& dstRect, const DDCOLORKEY* key)
    {
        const bool sameSize = rectWidth(srcRect) == rectWidth(dstRect) && rectHeight(srcRect) == rectHeight(dstRect);
        if (m_kind == Kind::RenderTarget && !key)
        {
            if (src.m_kind == Kind::RenderTarget)
            {
                std::scoped_lock lock(Context::lock());
                if (&src == this)
                {
                    // Within one render target: through a copy of the source rectangle.
                    const UINT w = static_cast<UINT>(rectWidth(srcRect)), h = static_cast<UINT>(rectHeight(srcRect));
                    nvrhi::ITexture* temp = Context::scratchTexture(w, h, nvrhi::Format::BGRA8_UNORM);
                    if (!temp)
                    {
                        return DDERR_GENERIC;
                    }
                    nvrhi::TextureSlice from;
                    from.x = static_cast<uint32_t>(srcRect.left);
                    from.y = static_cast<uint32_t>(srcRect.top);
                    from.width = w;
                    from.height = h;
                    nvrhi::TextureSlice to;
                    to.width = w;
                    to.height = h;
                    Context::commands()->copyTexture(temp, to, m_gpu, from);
                    Context::copy(temp, {0, 0, static_cast<LONG>(w), static_cast<LONG>(h)}, m_gpu, dstRect, !sameSize);
                }
                else
                {
                    Context::copy(src.m_gpu, srcRect, m_gpu, dstRect, !sameSize);
                }
                changed();
                return DD_OK;
            }
            return uploadToRenderTarget(src, srcRect, dstRect);
        }
        if (m_kind == Kind::Texture && m_cpu.empty() && !m_stream)
        {
            // A video memory texture: copied on the GPU from another texture's system memory copy.
            if (src.m_stream && sameSize && src.m_format == m_format && !key)
            {
                // A streamed source has only its GPU texture. A copy wants it now (the ground mesh's atlas).
                src.finishLoading();
                std::scoped_lock lock(Context::lock());
                if (!src.streamUpload())
                {
                    return DDERR_GENERIC;
                }
                nvrhi::TextureSlice from;
                from.x = static_cast<uint32_t>(srcRect.left);
                from.y = static_cast<uint32_t>(srcRect.top);
                from.width = static_cast<uint32_t>(rectWidth(srcRect));
                from.height = static_cast<uint32_t>(rectHeight(srcRect));
                nvrhi::TextureSlice to = from;
                to.x = static_cast<uint32_t>(dstRect.left);
                to.y = static_cast<uint32_t>(dstRect.top);
                Context::commands()->copyTexture(m_gpu, to, src.m_gpu, from);
                changed();
                return DD_OK;
            }
            if (src.m_kind == Kind::Texture && !src.m_cpu.empty() && sameSize && src.m_format == m_format && !key)
            {
                const UINT w = static_cast<UINT>(rectWidth(srcRect)), h = static_cast<UINT>(rectHeight(srcRect));
                std::scoped_lock lock(Context::lock());
                std::scoped_lock srcLock(src.m_lock);
                const bool bc = Format::blockCompressed(m_format);
                const uint8_t* bits = src.m_cpu.data() + size_t(bc ? srcRect.top / 4 : srcRect.top) * src.m_cpuPitch +
                    Format::pitch(m_format, bc ? srcRect.left & ~3 : srcRect.left);
                nvrhi::TextureHandle temp = temporaryTexture(bits, static_cast<int>(src.m_cpuPitch), w, h, m_format,
                    m_desc.ddpfPixelFormat, m_gpu->getDesc().format);
                if (!temp)
                {
                    return DDERR_GENERIC;
                }
                nvrhi::TextureSlice to;
                to.x = static_cast<uint32_t>(dstRect.left);
                to.y = static_cast<uint32_t>(dstRect.top);
                to.width = w;
                to.height = h;
                nvrhi::TextureSlice from;
                from.width = w;
                from.height = h;
                Context::commands()->copyTexture(m_gpu, to, temp, from);
                changed();
                return DD_OK;
            }
            unsupported("Blt into a video memory texture from anything but a same-format texture of the same size");
            return DDERR_UNSUPPORTED;
        }

        // Everything else on the CPU.
        if (&src == this)
        {
            // Overlapping copies within one surface go through a temporary copy of the source.
            Mapping m;
            HRESULT hr = map(nullptr, false, m);
            if (FAILED(hr))
            {
                return hr;
            }
            const UINT pitch = Format::pitch(m_format, width());
            std::vector<uint8_t> copy(size_t(pitch) * Format::rows(m_format, height()));
            for (UINT y = 0; y < Format::rows(m_format, height()); ++y)
            {
                std::memcpy(copy.data() + size_t(y) * pitch, m.bits + size_t(y) * m.pitch, pitch);
            }
            Format::Image from = {copy.data(), static_cast<int>(pitch), width(), height(), m_format, m_desc.ddpfPixelFormat};
            Format::Image to = {m.bits, m.pitch, width(), height(), m_format, m_desc.ddpfPixelFormat};
            const bool ok = Format::copy(from, srcRect, to, dstRect, key);
            unmap();
            return ok ? DD_OK : DDERR_UNSUPPORTED;
        }
        Mapping from, to;
        HRESULT hr = src.map(nullptr, true, from);
        if (FAILED(hr))
        {
            return hr;
        }
        hr = map(nullptr, false, to);
        if (FAILED(hr))
        {
            src.unmap();
            return hr;
        }
        Format::Image in = {from.bits, from.pitch, src.width(), src.height(), src.m_format, src.m_desc.ddpfPixelFormat};
        Format::Image out = {to.bits, to.pitch, width(), height(), m_format, m_desc.ddpfPixelFormat};
        const bool ok = Format::copy(in, srcRect, out, dstRect, key);
        unmap();
        src.unmap();
        if (!ok)
        {
            unsupported("Blt between these surface formats");
            return DDERR_UNSUPPORTED;
        }
        return DD_OK;
    }

    HRESULT Surface::present(Surface& src, const RECT* srcRect)
    {
        if (src.m_kind != Kind::RenderTarget)
        {
            unsupported("Blt to the primary surface from anything but the render target");
            return DD_OK;
        }
        return Context::present(src.m_gpu, srcRect);
    }

    HRESULT Surface::Blt(LPRECT dstRect, LPDIRECTDRAWSURFACE7 srcIface, LPRECT srcRect, DWORD flags, LPDDBLTFX fx)
    {
        if (m_kind == Kind::Primary)
        {
            // The window: a Blt from the render target presents a frame (the destination is the window's client
            // area in screen coordinates, wherever it is). Fills would only be overwritten by the next frame.
            if (flags & (DDBLT_COLORFILL | DDBLT_DEPTHFILL))
            {
                return DD_OK;
            }
            Surface* src = from(srcIface);
            if (!src)
            {
                return DDERR_INVALIDPARAMS;
            }
            // The game derives the source rectangle from the window's screen position; whole frames it is.
            RECT srcArea;
            const bool inside = srcRect && src->fullRect(srcRect, srcArea) && EqualRect(&srcArea, srcRect);
            return present(*src, inside ? &srcArea : nullptr);
        }
        RECT dst;
        if (!fullRect(dstRect, dst))
        {
            return DD_OK;   // entirely outside: nothing to do
        }
        if (flags & DDBLT_COLORFILL)
        {
            return fx ? fill(dst, fx->dwFillColor) : DDERR_INVALIDPARAMS;
        }
        if (flags & DDBLT_DEPTHFILL)
        {
            unsupported("depth fill Blt");
            return DD_OK;
        }
        Surface* src = from(srcIface);
        if (!src)
        {
            return DDERR_INVALIDPARAMS;
        }
        RECT srcArea;
        if (!src->fullRect(srcRect, srcArea))
        {
            return DD_OK;
        }
        const DDCOLORKEY* key = nullptr;
        if ((flags & DDBLT_KEYSRCOVERRIDE) && fx)
        {
            key = &fx->ddckSrcColorkey;
        }
        else if ((flags & DDBLT_KEYSRC) && (src->m_colorKeySet & (1u << 2)))
        {
            key = &src->m_colorKeys[2];
        }
        if (flags & (DDBLT_KEYDEST | DDBLT_KEYDESTOVERRIDE))
        {
            unsupported("Blt with a destination color key");
        }
        return copyFrom(*src, srcArea, dst, key);
    }

    HRESULT Surface::BltFast(DWORD x, DWORD y, LPDIRECTDRAWSURFACE7 srcIface, LPRECT srcRect, DWORD flags)
    {
        Surface* src = from(srcIface);
        if (!src)
        {
            return DDERR_INVALIDPARAMS;
        }
        RECT srcArea;
        if (!src->fullRect(srcRect, srcArea))
        {
            return DD_OK;
        }
        RECT dst = {static_cast<LONG>(x), static_cast<LONG>(y), static_cast<LONG>(x) + rectWidth(srcArea),
            static_cast<LONG>(y) + rectHeight(srcArea)};
        if (m_kind == Kind::Primary)
        {
            return present(*src, &srcArea);
        }
        RECT clipped;
        if (!fullRect(&dst, clipped))
        {
            return DD_OK;
        }
        srcArea.right -= dst.right - clipped.right;
        srcArea.bottom -= dst.bottom - clipped.bottom;
        const DDCOLORKEY* key = (flags & DDBLTFAST_SRCCOLORKEY) && (src->m_colorKeySet & (1u << 2)) ? &src->m_colorKeys[2] : nullptr;
        if (flags & DDBLTFAST_DESTCOLORKEY)
        {
            unsupported("BltFast with a destination color key");
        }
        return copyFrom(*src, srcArea, clipped, key);
    }

    HRESULT Surface::BltBatch(LPDDBLTBATCH, DWORD, DWORD)
    {
        unsupported("IDirectDrawSurface7::BltBatch");
        return DDERR_UNSUPPORTED;
    }

    HRESULT Surface::Flip(LPDIRECTDRAWSURFACE7, DWORD)
    {
        if (m_kind == Kind::Primary && m_backBuffer)
        {
            return present(*m_backBuffer, nullptr);
        }
        return DDERR_NOTFLIPPABLE;
    }

    void Surface::alphaFrom(const uint8_t* bgra, size_t pitch, UINT x, UINT y, UINT w, UINT h, bool keepRest)
    {
        static std::atomic<uint32_t> s_gen{0};
        if (!Config::render.trimSprites)
        {
            return;
        }
        const UINT words = (width() + 63) / 64;
        const bool had = m_alpha.words == words && m_alpha.bits.size() == size_t(words) * height();
        if (keepRest && had && !m_alpha.gen)
        {
            return;     // the rest is not known: stays unknown
        }
        if (!had)
        {
            // What was never written counts as opaque (only cells written through here are drawn from).
            m_alpha.words = words;
            m_alpha.bits.assign(size_t(words) * height(), ~uint64_t(0));
        }
        for (UINT row = 0; row < h; ++row)
        {
            Pixels::alphaBits(bgra + size_t(row) * pitch, w, x, m_alpha.bits.data() + size_t(y + row) * words);
        }
        uint32_t gen = s_gen.fetch_add(1, std::memory_order_relaxed) + 1;
        m_alpha.gen = gen ? gen : s_gen.fetch_add(1, std::memory_order_relaxed) + 1;
    }

    // The alpha mask from 16-bit pixels: only the trimmed sprites ([Render] TrimSprites) read it.
    void Surface::alphaFrom16(const uint8_t* bits, size_t pitch)
    {
        if (!Config::render.trimSprites)
        {
            return;
        }
        thread_local std::vector<uint8_t> converted;
        converted.resize(size_t(width()) * height() * 4);
        if (toBgra8(m_format, m_desc.ddpfPixelFormat, bits, static_cast<int>(pitch), width(), height(), converted.data(), width() * 4))
        {
            alphaFrom(converted.data(), size_t(width()) * 4, 0, 0, width(), height(), false);
        }
    }

    void Surface::requestMips(UINT levels)
    {
        t_requestedMips = levels;
    }

    void Surface::requestSlices(UINT slices)
    {
        t_requestedSlices = slices;
    }

    bool Surface::isArray() const
    {
        return m_gpu && m_gpu->getDesc().dimension == nvrhi::TextureDimension::Texture2DArray;
    }

    UINT Surface::slices() const
    {
        return isArray() ? m_gpu->getDesc().arraySize : 0;
    }

    namespace
    {
        // Streamed sheets as BGRA8, the last few read: a frame places several pieces of one sheet, each would read and
        // unpack its pak entry again.
        struct SheetCache
        {
            struct Sheet
            {
                uint8_t slot = 0;
                uint32_t offset = 0;
                std::vector<uint8_t> bgra;
            };
            std::mutex mutex;
            std::vector<Sheet> sheets;      // most recent last
            static constexpr size_t kSheets = 8;
        };
        SheetCache g_sheets;

        // The next level of a square BGRA8 image: 2x2 weighted by alpha, alpha their mean; a texel with nothing visible
        // takes its color from the visible ones around (the 4x4 window; as blit.hlsl's psMipDown).
        void mipDownCpu(const uint32_t* in, UINT size, uint32_t* out)
        {
            const UINT half = size / 2;
            const auto at = [&](int x, int y) {
                return in[size_t(std::clamp(y, 0, int(size) - 1)) * size + std::clamp(x, 0, int(size) - 1)];
            };
            for (UINT y = 0; y < half; ++y)
            {
                for (UINT x = 0; x < half; ++x)
                {
                    uint32_t r = 0, g = 0, b = 0, w = 0;
                    const auto add = [&](uint32_t p) {
                        const uint32_t a = p >> 24;
                        r += ((p >> 16) & 255) * a;
                        g += ((p >> 8) & 255) * a;
                        b += (p & 255) * a;
                        w += a;
                    };
                    const int x2 = int(x) * 2, y2 = int(y) * 2;
                    add(at(x2, y2)); add(at(x2 + 1, y2)); add(at(x2, y2 + 1)); add(at(x2 + 1, y2 + 1));
                    const uint32_t alpha = (w + 2) / 4;
                    if (!w)
                    {
                        for (int dy = -1; dy <= 2; ++dy)
                        {
                            for (int dx = -1; dx <= 2; ++dx)
                            {
                                add(at(x2 + dx, y2 + dy));
                            }
                        }
                    }
                    out[size_t(y) * half + x] = w ? alpha << 24 | (r / w) << 16 | (g / w) << 8 | (b / w)
                                                  : at(x2, y2) & 0x00FFFFFFu;
                }
            }
        }
    }

    bool Surface::writeSlice(Surface& src, RECT part, UINT slice)
    {
        if (!isArray() || slice >= slices() || src.m_kind != Kind::Texture || src.m_format != m_format)
        {
            return false;
        }
        const nvrhi::TextureDesc& desc = m_gpu->getDesc();
        const UINT size = desc.width;
        const UINT w = static_cast<UINT>(part.right - part.left), h = static_cast<UINT>(part.bottom - part.top);
        if (part.left < 0 || part.top < 0 || part.right > static_cast<LONG>(src.width()) || part.bottom > static_cast<LONG>(src.height()) ||
            !w || !h || w > size || h > size)
        {
            return false;
        }
        thread_local std::vector<uint32_t> level;
        level.assign(size_t(size) * size, 0);
        const UINT srcW = src.width();
        bool have = false;
        {
            std::scoped_lock srcLock(src.m_lock);
            if (!src.m_cpu.empty() && !src.m_mapped)
            {
                const size_t at = size_t(part.top) * src.m_cpuPitch + size_t(part.left) * (src.m_desc.ddpfPixelFormat.dwRGBBitCount / 8);
                have = toBgra8(m_format, m_desc.ddpfPixelFormat, src.m_cpu.data() + at, static_cast<int>(src.m_cpuPitch), w, h,
                    reinterpret_cast<uint8_t*>(level.data()), size * 4);
            }
        }
        if (!have)
        {
            std::shared_ptr<TextureStream::Job> stream;
            {
                std::scoped_lock srcLock(src.m_lock);
                stream = src.m_stream;
                if (stream && stream->state.load(std::memory_order_acquire) == TextureStream::Job::Ready &&
                    stream->upload.size() >= size_t(srcW) * src.height() * 4)
                {
                    // Loaded and not drawn with yet: straight from the loaded pixels.
                    for (UINT row = 0; row < h; ++row)
                    {
                        std::memcpy(level.data() + size_t(row) * size,
                            stream->upload.data() + (size_t(part.top + row) * srcW + part.left) * 4, size_t(w) * 4);
                    }
                    have = true;
                    if (!src.m_gpu)
                    {
                        // Not drawn with itself (so far): the pixels move to the cache for the sheet's other pieces.
                        std::scoped_lock cacheLock(g_sheets.mutex);
                        if (g_sheets.sheets.size() >= SheetCache::kSheets)
                        {
                            g_sheets.sheets.erase(g_sheets.sheets.begin());
                        }
                        g_sheets.sheets.push_back({stream->source.slot, stream->source.offset, std::move(stream->upload)});
                        stream->upload = {};
                        stream->state.store(TextureStream::Job::Released, std::memory_order_release);
                    }
                }
            }
        }
        if (!have)
        {
            std::shared_ptr<TextureStream::Job> stream;
            {
                std::scoped_lock srcLock(src.m_lock);
                stream = src.m_stream;
            }
            if (!stream)
            {
                return false;
            }
            const TextureStream::Source& source = stream->source;
            std::scoped_lock lock(g_sheets.mutex);
            auto& sheets = g_sheets.sheets;
            auto it = std::find_if(sheets.begin(), sheets.end(),
                [&](const SheetCache::Sheet& s) { return s.slot == source.slot && s.offset == source.offset; });
            if (it == sheets.end())
            {
                SheetCache::Sheet sheet{source.slot, source.offset, {}};
                thread_local std::vector<uint8_t> raw;
                const UINT sh = src.height();
                if (!TextureStream::read(source, raw) || raw.size() < size_t(srcW) * sh * source.bytesPerPixel())
                {
                    return false;
                }
                sheet.bgra.resize(size_t(srcW) * sh * 4);
                if (!toBgra8(src.m_format, src.m_desc.ddpfPixelFormat, raw.data(), static_cast<int>(srcW * source.bytesPerPixel()),
                        srcW, sh, sheet.bgra.data(), srcW * 4))
                {
                    return false;
                }
                if (sheets.size() >= SheetCache::kSheets)
                {
                    sheets.erase(sheets.begin());
                }
                sheets.push_back(std::move(sheet));
                it = sheets.end() - 1;
            }
            else if (it != sheets.end() - 1)
            {
                std::rotate(it, it + 1, sheets.end());
                it = sheets.end() - 1;
            }
            // The piece's rows out of the whole sheet; its transparent texels were filled from all their neighbors.
            for (UINT row = 0; row < h; ++row)
            {
                std::memcpy(level.data() + size_t(row) * size,
                    it->bgra.data() + (size_t(part.top + row) * srcW + part.left) * 4, size_t(w) * 4);
            }
        }
        // The rest of the slice repeats the last column, then the last row.
        for (UINT row = 0; row < h; ++row)
        {
            uint32_t* line = level.data() + size_t(row) * size;
            std::fill(line + w, line + size, line[w - 1]);
        }
        for (UINT row = h; row < size; ++row)
        {
            std::memcpy(level.data() + size_t(row) * size, level.data() + size_t(h - 1) * size, size_t(size) * 4);
        }
        thread_local std::vector<uint32_t> next;
        thread_local std::vector<uint16_t> packed;
        const bool bgra4 = desc.format == nvrhi::Format::BGRA4_UNORM;
        std::scoped_lock lock(Context::lock());
        Context::Cmd* cmd = Context::commands();
        UINT edge = size;
        for (uint32_t m = 0; m < desc.mipLevels; ++m)
        {
            if (m)
            {
                next.resize(size_t(edge / 2) * (edge / 2));
                mipDownCpu(level.data(), edge, next.data());
                level.swap(next);
                edge /= 2;
            }
            if (bgra4)
            {
                // A4R4G4B4, rounded (level 0 comes back as it was in the sheet).
                packed.resize(size_t(edge) * edge);
                for (size_t k = 0; k < packed.size(); ++k)
                {
                    const uint32_t p = level[k];
                    const auto q = [&](int shift) { return (((p >> shift) & 255u) * 15u + 127u) / 255u; };
                    packed[k] = static_cast<uint16_t>(q(24) << 12 | q(16) << 8 | q(8) << 4 | q(0));
                }
                cmd->writeTexture(m_gpu, slice, m, packed.data(), size_t(edge) * 2);
            }
            else
            {
                cmd->writeTexture(m_gpu, slice, m, level.data(), size_t(edge) * 4);
            }
        }
        changed();
        return true;
    }

    bool Surface::copySlices(Surface& from, UINT count)
    {
        if (!isArray() || !from.isArray() || count > slices() || count > from.slices())
        {
            return false;
        }
        const nvrhi::TextureDesc& a = m_gpu->getDesc();
        const nvrhi::TextureDesc& b = from.m_gpu->getDesc();
        if (a.width != b.width || a.format != b.format || a.mipLevels != b.mipLevels)
        {
            return false;
        }
        std::scoped_lock lock(Context::lock());
        Context::Cmd* cmd = Context::commands();
        for (UINT slice = 0; slice < count; ++slice)
        {
            for (uint32_t m = 0; m < a.mipLevels; ++m)
            {
                nvrhi::TextureSlice t;
                t.arraySlice = slice;
                t.mipLevel = m;
                cmd->copyTexture(m_gpu, t, from.m_gpu, t);
            }
        }
        changed();
        return true;
    }

    bool Surface::copyWithGutter(Surface& src, LONG x, LONG y, bool clampEdges, UINT g, RECT part)
    {
        const bool alphaKnown = m_alpha.gen != 0 || m_alpha.bits.empty();
        if (part.right <= 0)
        {
            part = {0, 0, static_cast<LONG>(src.width()), static_cast<LONG>(src.height())};
        }
        if (part.left < 0 || part.top < 0 || part.right > static_cast<LONG>(src.width()) || part.bottom > static_cast<LONG>(src.height()) ||
            part.right <= part.left || part.bottom <= part.top)
        {
            return false;
        }
        const UINT sx = static_cast<UINT>(part.left), sy = static_cast<UINT>(part.top);
        const UINT w = static_cast<UINT>(part.right - part.left), h = static_cast<UINT>(part.bottom - part.top);
        // With mips the cell is a multiple of 4 (TextureAtlas): the right and bottom gutters fill it up, so no texel a
        // level reads is left from before.
        const bool mips = m_gpu && m_gpu->getDesc().mipLevels > 1;
        const UINT gr = mips ? g + (4 - (2 * g + w) % 4) % 4 : g;
        const UINT gb = mips ? g + (4 - (2 * g + h) % 4) % 4 : g;
        if (m_kind != Kind::Texture || !m_cpu.empty() || !m_gpu || src.m_kind != Kind::Texture || g < 1 ||
            (src.m_cpu.empty() && !src.m_stream) || src.m_format != m_format || (m_gpu->getDesc().format != nvrhi::Format::BGRA8_UNORM &&
                m_gpu->getDesc().format != nvrhi::Format::BGRA4_UNORM) ||
            x < static_cast<LONG>(g) || y < static_cast<LONG>(g) ||
            static_cast<UINT>(x) + w + gr > width() || static_cast<UINT>(y) + h + gb > height() || !w || !h)
        {
            return false;
        }
        // The gutter's source column/row for a cell column/row (-g .. w + g - 1): the opposite edge (wrap) or the same.
        auto srcCol = [&](int c) { return clampEdges ? std::clamp(c, 0, int(w) - 1) : ((c % int(w)) + int(w)) % int(w); };
        auto srcRow = [&](int r) { return clampEdges ? std::clamp(r, 0, int(h) - 1) : ((r % int(h)) + int(h)) % int(h); };
        const RECT cell = {x - static_cast<LONG>(g), y - static_cast<LONG>(g), x + static_cast<LONG>(w + gr), y + static_cast<LONG>(h + gb)};
        if (src.m_stream)
        {
            // A streamed source has only its GPU texture: texture and gutter copied from there.
            std::scoped_lock lock(Context::lock());
            if (!src.streamUpload())
            {
                return false;
            }
            // The texture whole, then the gutter a column and a row at a time (the cell's columns -g..-1 and w..w+g-1
            // and rows likewise, each from its source column/row).
            struct Band
            {
                int at, from, size;
            };
            std::vector<Band> cols, rows;
            cols.push_back({0, 0, int(w)});
            rows.push_back({0, 0, int(h)});
            for (int k = 1; k <= int(std::max(gr, gb)); ++k)
            {
                if (k <= int(g))
                {
                    cols.push_back({-k, srcCol(-k), 1});
                    rows.push_back({-k, srcRow(-k), 1});
                }
                if (k <= int(gr))
                {
                    cols.push_back({int(w) - 1 + k, srcCol(int(w) - 1 + k), 1});
                }
                if (k <= int(gb))
                {
                    rows.push_back({int(h) - 1 + k, srcRow(int(h) - 1 + k), 1});
                }
            }
            Context::Cmd* cmd = Context::commands();
            for (const Band& r : rows)
            {
                for (const Band& c : cols)
                {
                    nvrhi::TextureSlice from;
                    from.x = static_cast<uint32_t>(c.from) + sx;
                    from.y = static_cast<uint32_t>(r.from) + sy;
                    from.width = static_cast<uint32_t>(c.size);
                    from.height = static_cast<uint32_t>(r.size);
                    nvrhi::TextureSlice to = from;
                    to.x = static_cast<uint32_t>(x + c.at);
                    to.y = static_cast<uint32_t>(y + r.at);
                    cmd->copyTexture(m_gpu, to, src.m_gpu, from);
                }
            }
            Context::mipDown(m_gpu, cell);
            changed();
            if (alphaKnown && src.m_alpha.gen && Config::render.trimSprites)
            {
                // The source's mask into this one's cell.
                if (m_alpha.bits.empty())
                {
                    m_alpha.words = (width() + 63) / 64;
                    m_alpha.bits.assign(size_t(m_alpha.words) * height(), ~uint64_t(0));
                }
                thread_local std::vector<uint8_t> rowBgra;
                rowBgra.assign(size_t(w) * 4, 0);
                m_alpha.gen = 1;    // known while the rows go in
                for (UINT row = 0; row < h; ++row)
                {
                    const uint64_t* in = src.m_alpha.bits.data() + size_t(row + sy) * src.m_alpha.words;
                    for (UINT col = 0; col < w; ++col)
                    {
                        rowBgra[col * 4 + 3] = (in[(col + sx) >> 6] >> ((col + sx) & 63)) & 1 ? 0xFF : 0;
                    }
                    alphaFrom(rowBgra.data(), 0, static_cast<UINT>(x), static_cast<UINT>(y) + row, w, 1, true);
                }
            }
            return true;
        }
        const UINT gw = w + g + gr, gh = h + g + gb;
        thread_local std::vector<uint32_t> pixels;
        pixels.resize(size_t(gw) * gh);
        {
            std::scoped_lock srcLock(src.m_lock);
            const size_t at = size_t(sy) * src.m_cpuPitch + size_t(sx) * (m_desc.ddpfPixelFormat.dwRGBBitCount / 8);
            if (!toBgra8(m_format, m_desc.ddpfPixelFormat, src.m_cpu.data() + at, static_cast<int>(src.m_cpuPitch), w, h,
                    reinterpret_cast<uint8_t*>(pixels.data() + size_t(g) * gw + g), gw * 4))
            {
                return false;
            }
        }
        // The gutter: columns first (the texture's rows), then whole rows, so the corners come with them.
        for (UINT row = g; row < g + h; ++row)
        {
            uint32_t* line = pixels.data() + size_t(row) * gw;
            for (int k = 1; k <= int(g); ++k)
            {
                line[g - k] = line[g + srcCol(-k)];
            }
            for (int k = 1; k <= int(gr); ++k)
            {
                line[g + w - 1 + k] = line[g + srcCol(int(w) - 1 + k)];
            }
        }
        for (int k = 1; k <= int(g); ++k)
        {
            std::memcpy(pixels.data() + size_t(g - k) * gw, pixels.data() + size_t(g + srcRow(-k)) * gw, gw * 4);
        }
        for (int k = 1; k <= int(gb); ++k)
        {
            std::memcpy(pixels.data() + size_t(g + h - 1 + k) * gw, pixels.data() + size_t(g + srcRow(int(h) - 1 + k)) * gw, gw * 4);
        }

        std::scoped_lock lock(Context::lock());
        const nvrhi::Format format = m_gpu->getDesc().format;
        nvrhi::ITexture* temp = Context::scratchTexture(gw, gh, format);
        if (!temp)
        {
            return false;
        }
        Context::Cmd* cmd = Context::commands();
        if (format == nvrhi::Format::BGRA4_UNORM)
        {
            // Back to the sheet's own 4 bits a channel (toBgra8 widened them by 17).
            thread_local std::vector<uint16_t> narrow;
            narrow.resize(pixels.size());
            for (size_t i = 0; i < pixels.size(); ++i)
            {
                const uint32_t p = pixels[i];
                narrow[i] = static_cast<uint16_t>(((p >> 4) & 0xF) | ((p >> 8) & 0xF0) | ((p >> 12) & 0xF00) | ((p >> 16) & 0xF000));
            }
            cmd->writeTexture(temp, 0, 0, narrow.data(), gw * 2);
        }
        else
        {
            cmd->writeTexture(temp, 0, 0, pixels.data(), gw * 4);
        }
        nvrhi::TextureSlice to;
        to.x = static_cast<uint32_t>(x - static_cast<LONG>(g));
        to.y = static_cast<uint32_t>(y - static_cast<LONG>(g));
        to.width = gw;
        to.height = gh;
        nvrhi::TextureSlice from;
        from.width = gw;
        from.height = gh;
        cmd->copyTexture(m_gpu, to, temp, from);
        Context::mipDown(m_gpu, cell);
        changed();
        if (alphaKnown)
        {
            if (m_alpha.bits.empty() || m_alpha.words != (width() + 63) / 64)
            {
                alphaFrom(reinterpret_cast<const uint8_t*>(pixels.data() + size_t(g) * gw + g), size_t(gw) * 4, static_cast<UINT>(x), static_cast<UINT>(y), w, h, false);
            }
            else
            {
                m_alpha.gen = 1;
                alphaFrom(reinterpret_cast<const uint8_t*>(pixels.data() + size_t(g) * gw + g), size_t(gw) * 4, static_cast<UINT>(x), static_cast<UINT>(y), w, h, true);
            }
        }
        return true;
    }

    void Surface::ensureGpu()
    {
        if (!m_gpuDeferred)
        {
            return;
        }
        std::scoped_lock lock(Context::lock());
        if (!m_gpu)
        {
            m_gpu = Context::device()->createTexture(m_deferredDesc);
            ++Context::counters().textures;
        }
        m_gpuDeferred = false;
    }

    bool Surface::stream(const TextureStream::Source& source)
    {
        nvrhi::TextureHandle unused;     // released after m_lock (no draw has seen it)
        std::scoped_lock lock(m_lock);
        const d9::D3DFORMAT wanted = source.type == 6 ? d9::D3DFMT_A8R8G8B8 : d9::D3DFMT_A4R4G4B4;
        if (m_kind != Kind::Texture || m_gpuOnly || m_mapped || m_stream || !m_gpu || m_format != wanted ||
            width() != source.width || height() != source.height)
        {
            return false;
        }
        m_stream = std::make_shared<TextureStream::Job>();
        m_stream->source = source;
        m_stream->format = m_format;
        m_stream->pixelFormat = m_desc.ddpfPixelFormat;
        m_stream->native = m_gpu->getDesc().format == nvrhi::Format::BGRA4_UNORM;
        std::vector<uint8_t>().swap(m_cpu);
        m_dirty.store(false, std::memory_order_relaxed);
        TextureStream::queue(m_stream);
        m_deferredDesc = m_gpu->getDesc();
        m_gpuDeferred = true;
        unused = std::move(m_gpu);
        return true;
    }

    bool Surface::pending() const
    {
        if (!m_stream)
        {
            return false;
        }
        const TextureStream::Job::State state = m_stream->state.load(std::memory_order_acquire);
        return state == TextureStream::Job::Queued || state == TextureStream::Job::Loading;
    }

    void Surface::finishLoading()
    {
        if (pending())
        {
            TextureStream::finish(*m_stream);
        }
    }

    bool Surface::readBgra8(std::vector<uint8_t>& out)
    {
        const UINT w = width(), h = height();
        if (m_kind != Kind::Texture || !w || !h)
        {
            return false;
        }
        out.resize(size_t(w) * h * 4);
        {
            std::scoped_lock lock(m_lock);
            if (m_stream && m_stream->state.load(std::memory_order_acquire) == TextureStream::Job::Ready &&
                m_stream->upload.size() == out.size())
            {
                std::memcpy(out.data(), m_stream->upload.data(), out.size());
                return true;
            }
            if (m_stream && m_stream->native && m_stream->state.load(std::memory_order_acquire) == TextureStream::Job::Ready &&
                m_stream->upload.size() == size_t(w) * h * 2)
            {
                return toBgra8(m_format, m_desc.ddpfPixelFormat, m_stream->upload.data(), static_cast<int>(w * 2), w, h, out.data(), w * 4);
            }
        }
        if (m_stream)
        {
            std::vector<uint8_t> pixels;
            return TextureStream::read(m_stream->source, pixels) &&
                pixels.size() >= size_t(w) * h * m_stream->source.bytesPerPixel() &&
                toBgra8(m_format, m_desc.ddpfPixelFormat, pixels.data(), static_cast<int>(w * m_stream->source.bytesPerPixel()),
                    w, h, out.data(), w * 4);
        }
        std::scoped_lock lock(m_lock);
        return !m_cpu.empty() && !m_mapped &&
            toBgra8(m_format, m_desc.ddpfPixelFormat, m_cpu.data(), static_cast<int>(m_cpuPitch), w, h, out.data(), w * 4);
    }

    void Surface::releaseStreamPixels()
    {
        std::scoped_lock lock(m_lock);
        if (m_stream && !m_gpu && m_stream->state.load(std::memory_order_acquire) == TextureStream::Job::Ready)
        {
            std::vector<uint8_t>().swap(m_stream->upload);
            m_stream->state.store(TextureStream::Job::Released, std::memory_order_release);
        }
    }

    bool Surface::streamUpload()
    {
        std::scoped_lock lock(m_lock);
        if (!m_stream)
        {
            return true;
        }
        switch (m_stream->state.load(std::memory_order_acquire))
        {
        case TextureStream::Job::Uploaded:
            m_streamUploaded.store(true, std::memory_order_release);
            return true;
        case TextureStream::Job::Ready:
            ensureGpu();
            if (!m_gpu)
            {
                return false;
            }
            if (m_stream->native)
            {
                Context::commands()->writeTexture(m_gpu, 0, 0, m_stream->upload.data(), width() * 2);
                alphaFrom16(m_stream->upload.data(), width() * 2);
            }
            else
            {
                Context::commands()->writeTexture(m_gpu, 0, 0, m_stream->upload.data(), width() * 4);
                alphaFrom(m_stream->upload.data(), size_t(width()) * 4, 0, 0, width(), height(), false);
            }
            std::vector<uint8_t>().swap(m_stream->upload);
            m_stream->state.store(TextureStream::Job::Uploaded, std::memory_order_relaxed);
            m_streamUploaded.store(true, std::memory_order_release);
            return true;
        case TextureStream::Job::Released:
            // Drawn with after all: loaded again (transparent until then, as when it first came).
            m_stream->state.store(TextureStream::Job::Queued, std::memory_order_release);
            TextureStream::queue(m_stream);
            return false;
        default:
            return false;
        }
    }

    bool Surface::materialize()
    {
        std::scoped_lock lock(m_lock);
        std::vector<uint8_t> pixels;
        if (!m_stream || !TextureStream::read(m_stream->source, pixels))
        {
            return false;
        }
        m_cpuPitch = Format::pitch(m_format, width());
        m_cpu = std::move(pixels);
        m_streamUploaded.store(false, std::memory_order_release);
        m_stream.reset();       // a job still queued is skipped
        m_dirty.store(true, std::memory_order_release);
        TextureStream::countReadOnTheSpot();
        return true;
    }

    nvrhi::ITexture* Surface::texture()
    {
        if (m_kind == Kind::Texture)
        {
            if (m_streamUploaded.load(std::memory_order_acquire))
            {
                return m_gpu.Get();     // the common case of a streamed texture: nothing to do, no lock
            }
            if (m_stream)
            {
                return streamUpload() ? m_gpu.Get() : Context::clearTexture();
            }
            ensureGpu();    // a streamed texture locked before it was drawn with (materialize)
            if (m_fontPage && g_fontOverride)
            {
                if (nvrhi::ITexture* sharper = g_fontOverride(*this))
                {
                    return sharper;
                }
            }
            if (m_dirty.load(std::memory_order_relaxed) && m_lock.try_lock())
            {
                // Locked elsewhere right now (another thread is writing it): uploaded next time.
                if (m_dirty.exchange(false, std::memory_order_acquire) && !m_cpu.empty() && !m_mapped)
                {
                    const UINT w = width(), h = height();
                    if (m_gpu->getDesc().format == nvrhi::Format::BGRA8_UNORM)
                    {
                        thread_local std::vector<uint8_t> converted;
                        converted.resize(size_t(w) * h * 4);
                        if (toBgra8(m_format, m_desc.ddpfPixelFormat, m_cpu.data(), static_cast<int>(m_cpuPitch), w, h,
                                converted.data(), w * 4))
                        {
                            Context::commands()->writeTexture(m_gpu, 0, 0, converted.data(), w * 4);
                            alphaFrom(converted.data(), size_t(w) * 4, 0, 0, w, h, false);
                        }
                    }
                    else
                    {
                        Context::commands()->writeTexture(m_gpu, 0, 0, m_cpu.data(), m_cpuPitch);
                        alphaFrom16(m_cpu.data(), m_cpuPitch);
                    }
                }
                else if (m_mapped)
                {
                    m_dirty.store(true, std::memory_order_relaxed);
                }
                m_lock.unlock();
            }
            return m_gpu;
        }
        if (m_kind == Kind::RenderTarget)
        {
            return m_gpu;
        }
        return nullptr;
    }

    // ------------------------------------------------------------------------------------------------------------
    // Attachments and the rest of IDirectDrawSurface7

    HRESULT Surface::AddAttachedSurface(LPDIRECTDRAWSURFACE7 iface)
    {
        Surface* surface = from(iface);
        if (!surface)
        {
            return DDERR_INVALIDPARAMS;
        }
        if (surface->m_kind == Kind::Depth && (m_kind == Kind::RenderTarget || (m_kind == Kind::Primary && m_backBuffer)))
        {
            Surface* target = m_kind == Kind::Primary ? m_backBuffer : this;
            if (target->m_depth)
            {
                return DDERR_SURFACEALREADYATTACHED;
            }
            surface->AddRef();
            target->m_depth = surface;
            return DD_OK;
        }
        unsupported("AddAttachedSurface of anything but a z-buffer to a render target");
        return DDERR_CANNOTATTACHSURFACE;
    }

    HRESULT Surface::DeleteAttachedSurface(DWORD, LPDIRECTDRAWSURFACE7 iface)
    {
        Surface* surface = from(iface);
        if (m_depth && (!surface || surface == m_depth))
        {
            m_depth->Release();
            m_depth = nullptr;
            return DD_OK;
        }
        return DDERR_SURFACENOTATTACHED;
    }

    HRESULT Surface::EnumAttachedSurfaces(LPVOID context, LPDDENUMSURFACESCALLBACK7 callback)
    {
        if (!callback)
        {
            return DDERR_INVALIDPARAMS;
        }
        for (Surface* surface : {m_backBuffer, m_depth})
        {
            if (!surface)
            {
                continue;
            }
            surface->AddRef();
            DDSURFACEDESC2 desc = surface->m_desc;
            if (callback(surface, &desc, context) == DDENUMRET_CANCEL)
            {
                break;
            }
        }
        return DD_OK;
    }

    HRESULT Surface::GetAttachedSurface(LPDDSCAPS2 caps, LPDIRECTDRAWSURFACE7* out)
    {
        if (!caps || !out)
        {
            return DDERR_INVALIDPARAMS;
        }
        *out = nullptr;
        Surface* found = nullptr;
        if (m_backBuffer && (caps->dwCaps & (DDSCAPS_BACKBUFFER | DDSCAPS_FLIP | DDSCAPS_3DDEVICE)))
        {
            found = m_backBuffer;
        }
        else if (caps->dwCaps & DDSCAPS_ZBUFFER)
        {
            found = m_kind == Kind::Primary && m_backBuffer ? m_backBuffer->m_depth : m_depth;
        }
        else if (m_frontBuffer && (caps->dwCaps & (DDSCAPS_FRONTBUFFER | DDSCAPS_FLIP)))
        {
            found = m_frontBuffer;
        }
        if (!found)
        {
            return DDERR_NOTFOUND;
        }
        found->AddRef();
        *out = found;
        return DD_OK;
    }

    HRESULT Surface::AddOverlayDirtyRect(LPRECT)
    {
        return DDERR_NOTAOVERLAYSURFACE;
    }

    HRESULT Surface::EnumOverlayZOrders(DWORD, LPVOID, LPDDENUMSURFACESCALLBACK7)
    {
        return DDERR_NOTAOVERLAYSURFACE;
    }

    HRESULT Surface::GetBltStatus(DWORD)
    {
        return DD_OK;
    }

    HRESULT Surface::GetCaps(LPDDSCAPS2 caps)
    {
        if (!caps)
        {
            return DDERR_INVALIDPARAMS;
        }
        *caps = m_desc.ddsCaps;
        return DD_OK;
    }

    HRESULT Surface::GetClipper(LPDIRECTDRAWCLIPPER* out)
    {
        if (!out)
        {
            return DDERR_INVALIDPARAMS;
        }
        *out = m_clipper;
        if (!m_clipper)
        {
            return DDERR_NOCLIPPERATTACHED;
        }
        m_clipper->AddRef();
        return DD_OK;
    }

    HRESULT Surface::GetColorKey(DWORD flags, LPDDCOLORKEY key)
    {
        const int i = colorKeyIndex(flags);
        if (!key || i < 0)
        {
            return DDERR_INVALIDPARAMS;
        }
        if (!(m_colorKeySet & (1u << i)))
        {
            return DDERR_NOCOLORKEY;
        }
        *key = m_colorKeys[i];
        return DD_OK;
    }

    HRESULT Surface::GetFlipStatus(DWORD)
    {
        return DD_OK;
    }

    HRESULT Surface::GetOverlayPosition(LPLONG, LPLONG)
    {
        return DDERR_NOTAOVERLAYSURFACE;
    }

    HRESULT Surface::GetPalette(LPDIRECTDRAWPALETTE*)
    {
        return DDERR_NOPALETTEATTACHED;
    }

    HRESULT Surface::GetPixelFormat(LPDDPIXELFORMAT pf)
    {
        if (!pf)
        {
            return DDERR_INVALIDPARAMS;
        }
        *pf = m_desc.ddpfPixelFormat;
        return DD_OK;
    }

    HRESULT Surface::GetSurfaceDesc(LPDDSURFACEDESC2 desc)
    {
        if (!desc || desc->dwSize != sizeof(DDSURFACEDESC2))
        {
            return DDERR_INVALIDPARAMS;
        }
        *desc = m_desc;
        return DD_OK;
    }

    HRESULT Surface::Initialize(LPDIRECTDRAW, LPDDSURFACEDESC2)
    {
        return DDERR_ALREADYINITIALIZED;
    }

    HRESULT Surface::IsLost()
    {
        return DD_OK;
    }

    HRESULT Surface::Restore()
    {
        return DD_OK;
    }

    HRESULT Surface::SetClipper(LPDIRECTDRAWCLIPPER clipper)
    {
        if (clipper)
        {
            clipper->AddRef();
        }
        if (m_clipper)
        {
            m_clipper->Release();
        }
        m_clipper = clipper;
        return DD_OK;
    }

    HRESULT Surface::SetColorKey(DWORD flags, LPDDCOLORKEY key)
    {
        const int i = colorKeyIndex(flags);
        if (i < 0)
        {
            return DDERR_INVALIDPARAMS;
        }
        if (!key)
        {
            m_colorKeySet &= ~(1u << i);
            return DD_OK;
        }
        m_colorKeys[i] = *key;
        if (!(flags & DDCKEY_COLORSPACE))
        {
            m_colorKeys[i].dwColorSpaceHighValue = key->dwColorSpaceLowValue;
        }
        m_colorKeySet |= 1u << i;
        if (m_kind == Kind::Texture && i == 2)
        {
            unsupported("color keyed textures (the key is ignored when drawing)");
        }
        return DD_OK;
    }

    HRESULT Surface::SetOverlayPosition(LONG, LONG)
    {
        return DDERR_NOTAOVERLAYSURFACE;
    }

    HRESULT Surface::SetPalette(LPDIRECTDRAWPALETTE)
    {
        unsupported("palettes");
        return DDERR_UNSUPPORTED;
    }

    HRESULT Surface::UpdateOverlay(LPRECT, LPDIRECTDRAWSURFACE7, LPRECT, DWORD, LPDDOVERLAYFX)
    {
        return DDERR_NOTAOVERLAYSURFACE;
    }

    HRESULT Surface::UpdateOverlayDisplay(DWORD)
    {
        return DDERR_NOTAOVERLAYSURFACE;
    }

    HRESULT Surface::UpdateOverlayZOrder(DWORD, LPDIRECTDRAWSURFACE7)
    {
        return DDERR_NOTAOVERLAYSURFACE;
    }

    HRESULT Surface::GetDDInterface(LPVOID* out)
    {
        if (!out)
        {
            return DDERR_INVALIDPARAMS;
        }
        *out = static_cast<IDirectDraw7*>(m_ddraw);
        m_ddraw->AddRef();
        return DD_OK;
    }

    HRESULT Surface::PageLock(DWORD)
    {
        return DD_OK;
    }

    HRESULT Surface::PageUnlock(DWORD)
    {
        return DD_OK;
    }

    HRESULT Surface::SetSurfaceDesc(LPDDSURFACEDESC2, DWORD)
    {
        unsupported("IDirectDrawSurface7::SetSurfaceDesc");
        return DDERR_UNSUPPORTED;
    }

    HRESULT Surface::SetPrivateData(REFGUID tag, LPVOID data, DWORD size, DWORD flags)
    {
        if (!data && size)
        {
            return DDERR_INVALIDPARAMS;
        }
        PrivateData entry = {tag};
        if (flags & DDSPD_IUNKNOWNPOINTER)
        {
            if (size != sizeof(IUnknown*))
            {
                return DDERR_INVALIDPARAMS;
            }
            entry.object = static_cast<IUnknown*>(data);
            entry.object->AddRef();
        }
        else
        {
            entry.bytes.assign(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + size);
        }
        IUnknown* replaced = nullptr;
        {
            std::scoped_lock lock(m_lock);
            auto it = std::find_if(m_privateData.begin(), m_privateData.end(), [&](const PrivateData& d) { return d.tag == tag; });
            if (it != m_privateData.end())
            {
                replaced = it->object;
                *it = std::move(entry);
            }
            else
            {
                m_privateData.push_back(std::move(entry));
            }
        }
        if (replaced)
        {
            replaced->Release();
        }
        return DD_OK;
    }

    HRESULT Surface::GetPrivateData(REFGUID tag, LPVOID data, LPDWORD size)
    {
        if (!size)
        {
            return DDERR_INVALIDPARAMS;
        }
        std::scoped_lock lock(m_lock);
        auto it = std::find_if(m_privateData.begin(), m_privateData.end(), [&](const PrivateData& d) { return d.tag == tag; });
        if (it == m_privateData.end())
        {
            return DDERR_NOTFOUND;
        }
        const DWORD needed = it->object ? sizeof(IUnknown*) : static_cast<DWORD>(it->bytes.size());
        if (!data || *size < needed)
        {
            *size = needed;
            return DDERR_MOREDATA;
        }
        if (it->object)
        {
            std::memcpy(data, &it->object, sizeof(IUnknown*));
        }
        else if (needed)
        {
            std::memcpy(data, it->bytes.data(), needed);
        }
        *size = needed;
        return DD_OK;
    }

    HRESULT Surface::FreePrivateData(REFGUID tag)
    {
        IUnknown* object = nullptr;
        {
            std::scoped_lock lock(m_lock);
            auto it = std::find_if(m_privateData.begin(), m_privateData.end(), [&](const PrivateData& d) { return d.tag == tag; });
            if (it == m_privateData.end())
            {
                return DDERR_NOTFOUND;
            }
            object = it->object;
            m_privateData.erase(it);
        }
        if (object)
        {
            object->Release();
        }
        return DD_OK;
    }

    HRESULT Surface::GetUniquenessValue(LPDWORD value)
    {
        if (!value)
        {
            return DDERR_INVALIDPARAMS;
        }
        *value = m_uniqueness.load(std::memory_order_relaxed);
        return DD_OK;
    }

    HRESULT Surface::ChangeUniquenessValue()
    {
        changed();
        return DD_OK;
    }

    HRESULT Surface::SetPriority(DWORD priority)
    {
        m_priority = priority;
        return DD_OK;
    }

    HRESULT Surface::GetPriority(LPDWORD priority)
    {
        if (!priority)
        {
            return DDERR_INVALIDPARAMS;
        }
        *priority = m_priority;
        return DD_OK;
    }

    HRESULT Surface::SetLOD(DWORD lod)
    {
        m_lod = lod;
        return DD_OK;
    }

    HRESULT Surface::GetLOD(LPDWORD lod)
    {
        if (!lod)
        {
            return DDERR_INVALIDPARAMS;
        }
        *lod = m_lod;
        return DD_OK;
    }

    // ------------------------------------------------------------------------------------------------------------
    // Surface1: the version 1 interface

    HRESULT Surface1::QueryInterface(REFIID riid, LPVOID* out)
    {
        return m_owner.QueryInterface(riid, out);
    }

    ULONG Surface1::AddRef()
    {
        return m_owner.AddRef();
    }

    ULONG Surface1::Release()
    {
        return m_owner.Release();
    }

    HRESULT Surface1::AddAttachedSurface(LPDIRECTDRAWSURFACE surface)
    {
        Surface* s = Surface::from(surface);
        return m_owner.AddAttachedSurface(s);
    }

    HRESULT Surface1::AddOverlayDirtyRect(LPRECT rect)
    {
        return m_owner.AddOverlayDirtyRect(rect);
    }

    HRESULT Surface1::Blt(LPRECT dstRect, LPDIRECTDRAWSURFACE src, LPRECT srcRect, DWORD flags, LPDDBLTFX fx)
    {
        return m_owner.Blt(dstRect, Surface::from(src), srcRect, flags, fx);
    }

    HRESULT Surface1::BltBatch(LPDDBLTBATCH batch, DWORD count, DWORD flags)
    {
        return m_owner.BltBatch(batch, count, flags);
    }

    HRESULT Surface1::BltFast(DWORD x, DWORD y, LPDIRECTDRAWSURFACE src, LPRECT srcRect, DWORD flags)
    {
        return m_owner.BltFast(x, y, Surface::from(src), srcRect, flags);
    }

    HRESULT Surface1::DeleteAttachedSurface(DWORD flags, LPDIRECTDRAWSURFACE surface)
    {
        return m_owner.DeleteAttachedSurface(flags, Surface::from(surface));
    }

    HRESULT Surface1::EnumAttachedSurfaces(LPVOID context, LPDDENUMSURFACESCALLBACK callback)
    {
        if (!callback)
        {
            return DDERR_INVALIDPARAMS;
        }
        EnumThunk1 thunk = {callback, context};
        return m_owner.EnumAttachedSurfaces(&thunk, &EnumThunk1::thunk);
    }

    HRESULT Surface1::EnumOverlayZOrders(DWORD, LPVOID, LPDDENUMSURFACESCALLBACK)
    {
        return DDERR_NOTAOVERLAYSURFACE;
    }

    HRESULT Surface1::Flip(LPDIRECTDRAWSURFACE target, DWORD flags)
    {
        return m_owner.Flip(Surface::from(target), flags);
    }

    HRESULT Surface1::GetAttachedSurface(LPDDSCAPS caps, LPDIRECTDRAWSURFACE* out)
    {
        if (!caps || !out)
        {
            return DDERR_INVALIDPARAMS;
        }
        DDSCAPS2 caps2 = {caps->dwCaps};
        LPDIRECTDRAWSURFACE7 found = nullptr;
        const HRESULT hr = m_owner.GetAttachedSurface(&caps2, &found);
        *out = SUCCEEDED(hr) ? Surface::from(found)->v1() : nullptr;
        return hr;
    }

    HRESULT Surface1::GetBltStatus(DWORD flags)
    {
        return m_owner.GetBltStatus(flags);
    }

    HRESULT Surface1::GetCaps(LPDDSCAPS caps)
    {
        if (!caps)
        {
            return DDERR_INVALIDPARAMS;
        }
        caps->dwCaps = m_owner.m_desc.ddsCaps.dwCaps;
        return DD_OK;
    }

    HRESULT Surface1::GetClipper(LPDIRECTDRAWCLIPPER* out)
    {
        return m_owner.GetClipper(out);
    }

    HRESULT Surface1::GetColorKey(DWORD flags, LPDDCOLORKEY key)
    {
        return m_owner.GetColorKey(flags, key);
    }

    HRESULT Surface1::GetDC(HDC* dc)
    {
        return m_owner.GetDC(dc);
    }

    HRESULT Surface1::GetFlipStatus(DWORD flags)
    {
        return m_owner.GetFlipStatus(flags);
    }

    HRESULT Surface1::GetOverlayPosition(LPLONG x, LPLONG y)
    {
        return m_owner.GetOverlayPosition(x, y);
    }

    HRESULT Surface1::GetPalette(LPDIRECTDRAWPALETTE* out)
    {
        return m_owner.GetPalette(out);
    }

    HRESULT Surface1::GetPixelFormat(LPDDPIXELFORMAT pf)
    {
        return m_owner.GetPixelFormat(pf);
    }

    HRESULT Surface1::GetSurfaceDesc(LPDDSURFACEDESC desc)
    {
        if (!desc || desc->dwSize != sizeof(DDSURFACEDESC))
        {
            return DDERR_INVALIDPARAMS;
        }
        toDesc1(m_owner.m_desc, *desc);
        return DD_OK;
    }

    HRESULT Surface1::Initialize(LPDIRECTDRAW, LPDDSURFACEDESC)
    {
        return DDERR_ALREADYINITIALIZED;
    }

    HRESULT Surface1::IsLost()
    {
        return m_owner.IsLost();
    }

    HRESULT Surface1::Lock(LPRECT rect, LPDDSURFACEDESC desc, DWORD flags, HANDLE event)
    {
        if (!desc || desc->dwSize != sizeof(DDSURFACEDESC))
        {
            return DDERR_INVALIDPARAMS;
        }
        DDSURFACEDESC2 desc2 = {};
        desc2.dwSize = sizeof(desc2);
        const HRESULT hr = m_owner.Lock(rect, &desc2, flags, event);
        if (SUCCEEDED(hr))
        {
            toDesc1(desc2, *desc);
        }
        return hr;
    }

    HRESULT Surface1::ReleaseDC(HDC dc)
    {
        return m_owner.ReleaseDC(dc);
    }

    HRESULT Surface1::Restore()
    {
        return m_owner.Restore();
    }

    HRESULT Surface1::SetClipper(LPDIRECTDRAWCLIPPER clipper)
    {
        return m_owner.SetClipper(clipper);
    }

    HRESULT Surface1::SetColorKey(DWORD flags, LPDDCOLORKEY key)
    {
        return m_owner.SetColorKey(flags, key);
    }

    HRESULT Surface1::SetOverlayPosition(LONG x, LONG y)
    {
        return m_owner.SetOverlayPosition(x, y);
    }

    HRESULT Surface1::SetPalette(LPDIRECTDRAWPALETTE palette)
    {
        return m_owner.SetPalette(palette);
    }

    HRESULT Surface1::Unlock(LPVOID)
    {
        return m_owner.Unlock(nullptr);
    }

    HRESULT Surface1::UpdateOverlay(LPRECT, LPDIRECTDRAWSURFACE, LPRECT, DWORD, LPDDOVERLAYFX)
    {
        return DDERR_NOTAOVERLAYSURFACE;
    }

    HRESULT Surface1::UpdateOverlayDisplay(DWORD flags)
    {
        return m_owner.UpdateOverlayDisplay(flags);
    }

    HRESULT Surface1::UpdateOverlayZOrder(DWORD, LPDIRECTDRAWSURFACE)
    {
        return DDERR_NOTAOVERLAYSURFACE;
    }
}
