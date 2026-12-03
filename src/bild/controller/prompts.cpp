#include "prompts.h"
#include "ddraw9/gpu.h"
#include "ddrawrhi/context.h"
#include "log.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <vector>

namespace
{
    // The atlas (tools/re/gen_prompts.py): 64x64 cells, 8 per row, 18 per style, then the "+"; premultiplied alpha.
    constexpr int kAtlasResource = 201;     // RCDATA in version.rc
    constexpr int kAtlasWidth = 512, kAtlasHeight = 512;
    constexpr int kCell = 64;
    constexpr int kColumns = 8;
    constexpr int kPerStyle = 18;
    constexpr int kPlusCell = 3 * kPerStyle;
    constexpr float kPlusWidth = 0.55f;     // of a button's size
    constexpr float kGap = 0.04f;
    constexpr DWORD kStaleMs = 250;         // prompts not renewed for this long are not drawn

    struct Vertex
    {
        float x, y, z, rhw;
        DWORD color;
        float u, v;
    };
    constexpr DWORD kFvf = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1;

    // The presenting thread's.
    std::vector<Vertex> g_building;
    Gamepad::Style g_style = Gamepad::Style::Xbox;

    std::mutex g_lock;
    std::vector<Vertex> g_ready;
    DWORD g_readyTick = 0;

    // The NVRHI backend's atlas, created on first draw.
    nvrhi::TextureHandle g_rhiTexture;
    bool g_rhiFailed = false;

    // The device's, created on first draw.
    d9::IDirect3DDevice9Ex* g_device = nullptr;
    d9::IDirect3DTexture9* g_texture = nullptr;
    bool g_failed = false;

    // The cell of a single button (or stick) in the current style; -1 if there is none.
    int cellOf(uint32_t button)
    {
        if (!button || (button & (button - 1)))
        {
            return -1;
        }
        unsigned long bit = 0;
        _BitScanForward(&bit, button);
        return bit < kPerStyle ? static_cast<int>(g_style) * kPerStyle + static_cast<int>(bit) : -1;
    }

    void quad(int cell, float x, float y, float w, float h, float alpha)
    {
        if (cell < 0)
        {
            return;
        }
        const float u0 = static_cast<float>(cell % kColumns) * kCell, v0 = static_cast<float>(cell / kColumns) * kCell;
        // Premultiplied: the vertex color scales all four channels.
        const DWORD a = static_cast<DWORD>(std::clamp(alpha, 0.0f, 1.0f) * 255.0f + 0.5f);
        const DWORD color = (a << 24) | (a << 16) | (a << 8) | a;
        // Pixel centers: Direct3D 9 samples a pretransformed pixel at its top-left corner.
        const float l = x - 0.5f, t = y - 0.5f, r = x + w - 0.5f, b = y + h - 0.5f;
        constexpr float su = 1.0f / kAtlasWidth, sv = 1.0f / kAtlasHeight;
        const Vertex v[4] = {
            {l, t, 0.0f, 1.0f, color, u0 * su, v0 * sv},
            {r, t, 0.0f, 1.0f, color, (u0 + kCell) * su, v0 * sv},
            {l, b, 0.0f, 1.0f, color, u0 * su, (v0 + kCell) * sv},
            {r, b, 0.0f, 1.0f, color, (u0 + kCell) * su, (v0 + kCell) * sv},
        };
        for (int i : {0, 1, 2, 2, 1, 3})
        {
            g_building.push_back(v[i]);
        }
    }

    // A solid texel of our own in the atlas's unused last row, for plain shapes.
    constexpr int kWhiteX = 4, kWhiteY = kAtlasHeight - 4;

    // Printable ASCII in the rows above it, drawn with GDI when the atlas is decoded.
    constexpr int kFontTop = 448, kGlyphWidth = 16, kGlyphHeight = 20, kGlyphColumns = 32, kFontHeight = 60;
    int g_advance[96] = {};

    void addFont(std::vector<uint32_t>& atlas)
    {
        BITMAPINFO info = {};
        info.bmiHeader = {sizeof(BITMAPINFOHEADER), kAtlasWidth, -kFontHeight, 1, 32, BI_RGB};
        void* bits = nullptr;
        HDC dc = CreateCompatibleDC(nullptr);
        HBITMAP bitmap = dc ? CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
        HFONT font = CreateFontW(-15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
            CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        if (bitmap && font && bits)
        {
            const HGDIOBJ oldBitmap = SelectObject(dc, bitmap);
            const HGDIOBJ oldFont = SelectObject(dc, font);
            std::memset(bits, 0, size_t(kAtlasWidth) * kFontHeight * 4);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(255, 255, 255));
            for (int i = 0; i < 95; ++i)
            {
                const wchar_t c = static_cast<wchar_t>(32 + i);
                TextOutW(dc, (i % kGlyphColumns) * kGlyphWidth, (i / kGlyphColumns) * kGlyphHeight, &c, 1);
                INT advance = 0;
                GetCharWidth32W(dc, c, c, &advance);
                g_advance[i] = std::min<int>(advance, kGlyphWidth);
            }
            GdiFlush();
            const auto* source = static_cast<const uint32_t*>(bits);
            for (int i = 0; i < kAtlasWidth * kFontHeight; ++i)
            {
                atlas[size_t(kFontTop) * kAtlasWidth + i] = ((source[i] >> 8) & 0xFFu) * 0x01010101u;
            }
            SelectObject(dc, oldFont);
            SelectObject(dc, oldBitmap);
        }
        if (font)
        {
            DeleteObject(font);
        }
        if (bitmap)
        {
            DeleteObject(bitmap);
        }
        if (dc)
        {
            DeleteDC(dc);
        }
    }

    void addShapeCells(std::vector<uint32_t>& atlas)
    {
        addFont(atlas);
        for (int y = kAtlasHeight - 8; y < kAtlasHeight; ++y)
        {
            for (int x = 0; x < 8; ++x)
            {
                atlas[size_t(y) * kAtlasWidth + x] = 0xFFFFFFFFu;
            }
        }
    }

    // The atlas decoded on the CPU, for glyph() (premultiplied ARGB); empty until first asked for.
    std::mutex g_cpuLock;
    std::vector<uint32_t> g_cpuAtlas;
    bool g_cpuTried = false;

    bool loadCpuAtlas()
    {
        if (g_cpuTried)
        {
            return !g_cpuAtlas.empty();
        }
        g_cpuTried = true;
        HMODULE module = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&loadCpuAtlas), &module);
        HRSRC resource = FindResourceW(module, MAKEINTRESOURCEW(kAtlasResource), MAKEINTRESOURCEW(10));
        HGLOBAL loaded = resource ? LoadResource(module, resource) : nullptr;
        const void* png = loaded ? LockResource(loaded) : nullptr;
        if (!png)
        {
            return false;
        }
        SDL_Surface* decoded = SDL_LoadPNG_IO(SDL_IOFromConstMem(png, SizeofResource(module, resource)), true);
        SDL_Surface* argb = decoded ? SDL_ConvertSurface(decoded, SDL_PIXELFORMAT_ARGB8888) : nullptr;
        SDL_DestroySurface(decoded);
        if (argb && argb->w == kAtlasWidth && argb->h == kAtlasHeight)
        {
            g_cpuAtlas.resize(size_t(kAtlasWidth) * kAtlasHeight);
            for (int y = 0; y < argb->h; ++y)
            {
                memcpy(&g_cpuAtlas[size_t(y) * kAtlasWidth], static_cast<const uint8_t*>(argb->pixels) + y * argb->pitch,
                    size_t(kAtlasWidth) * 4);
            }
        }
        SDL_DestroySurface(argb);
        if (!g_cpuAtlas.empty())
        {
            addShapeCells(g_cpuAtlas);
        }
        return !g_cpuAtlas.empty();
    }

    // The CPU atlas as a texture of the device.
    bool createTexture(d9::IDirect3DDevice9Ex* device)
    {
        std::scoped_lock lock(g_cpuLock);
        if (!loadCpuAtlas())
        {
            LOG("Prompts: atlas not decoded");
            return false;
        }
        d9::IDirect3DTexture9* staging = nullptr;
        bool ok = SUCCEEDED(device->CreateTexture(kAtlasWidth, kAtlasHeight, 1, 0, d9::D3DFMT_A8R8G8B8, d9::D3DPOOL_SYSTEMMEM,
                      &staging, nullptr)) &&
            SUCCEEDED(device->CreateTexture(kAtlasWidth, kAtlasHeight, 1, 0, d9::D3DFMT_A8R8G8B8, d9::D3DPOOL_DEFAULT,
                &g_texture, nullptr));
        d9::D3DLOCKED_RECT locked = {};
        if (ok && SUCCEEDED(staging->LockRect(0, &locked, nullptr, 0)))
        {
            for (int y = 0; y < kAtlasHeight; ++y)
            {
                memcpy(static_cast<uint8_t*>(locked.pBits) + y * locked.Pitch, &g_cpuAtlas[size_t(y) * kAtlasWidth],
                    size_t(kAtlasWidth) * 4);
            }
            staging->UnlockRect(0);
            ok = SUCCEEDED(device->UpdateTexture(staging, g_texture));
        }
        else
        {
            ok = false;
        }
        if (staging)
        {
            staging->Release();
        }
        if (!ok)
        {
            LOG("Prompts: no atlas texture");
            if (g_texture)
            {
                g_texture->Release();
                g_texture = nullptr;
            }
            return false;
        }
        LOG("Prompts: atlas loaded");
        return true;
    }
}

void Prompts::begin(Gamepad::Style style)
{
    g_building.clear();
    g_style = style;
}

void Prompts::triangle(float x0, float y0, float x1, float y1, float x2, float y2, uint32_t color)
{
    // Premultiplied, as the atlas blends.
    const uint32_t alpha = color >> 24;
    const auto scaled = [&](int shift) { return (((color >> shift) & 0xFFu) * alpha / 255u) << shift; };
    const DWORD c = (alpha << 24) | scaled(16) | scaled(8) | scaled(0);
    constexpr float u = static_cast<float>(kWhiteX) / kAtlasWidth, v = static_cast<float>(kWhiteY) / kAtlasHeight;
    g_building.push_back({x0 - 0.5f, y0 - 0.5f, 0.0f, 1.0f, c, u, v});
    g_building.push_back({x1 - 0.5f, y1 - 0.5f, 0.0f, 1.0f, c, u, v});
    g_building.push_back({x2 - 0.5f, y2 - 0.5f, 0.0f, 1.0f, c, u, v});
}

void Prompts::ring(float x, float y, float rx, float ry, float thickness, uint32_t color)
{
    constexpr int kSegments = 48;
    const float half = thickness * 0.5f;
    float px = 1.0f, py = 0.0f;
    for (int i = 1; i <= kSegments; ++i)
    {
        const float angle = 6.2831853f * i / kSegments;
        const float qx = std::cos(angle), qy = std::sin(angle);
        const float ax = x + px * (rx - half), ay = y + py * (ry - half), bx = x + px * (rx + half), by = y + py * (ry + half);
        const float cx = x + qx * (rx - half), cy = y + qy * (ry - half), dx = x + qx * (rx + half), dy = y + qy * (ry + half);
        triangle(ax, ay, bx, by, cx, cy, color);
        triangle(cx, cy, bx, by, dx, dy, color);
        px = qx;
        py = qy;
    }
}

void Prompts::text(const char* line, float x, float y, float size, uint32_t color)
{
    {
        std::scoped_lock lock(g_cpuLock);
        if (!loadCpuAtlas())
        {
            return;
        }
    }
    const uint32_t alpha = color >> 24;
    const auto scaled = [&](int shift) { return (((color >> shift) & 0xFFu) * alpha / 255u) << shift; };
    const DWORD c = (alpha << 24) | scaled(16) | scaled(8) | scaled(0);
    const float scale = size / kGlyphHeight;
    float width = 0.0f;
    for (const char* p = line; *p; ++p)
    {
        width += (*p >= 32 && *p < 127 ? g_advance[*p - 32] : 0) * scale;
    }
    float left = std::round(x - width * 0.5f);
    const float top = std::round(y - size * 0.5f);
    for (const char* p = line; *p; ++p)
    {
        if (*p < 32 || *p >= 127)
        {
            continue;
        }
        const int i = *p - 32;
        const float u0 = static_cast<float>((i % kGlyphColumns) * kGlyphWidth);
        const float v0 = static_cast<float>(kFontTop + (i / kGlyphColumns) * kGlyphHeight);
        const float u1 = u0 + g_advance[i], v1 = v0 + kGlyphHeight;
        const float l = left - 0.5f, t = top - 0.5f, r = l + g_advance[i] * scale, b = t + size;
        constexpr float su = 1.0f / kAtlasWidth, sv = 1.0f / kAtlasHeight;
        const Vertex v[4] = {{l, t, 0.0f, 1.0f, c, u0 * su, v0 * sv}, {r, t, 0.0f, 1.0f, c, u1 * su, v0 * sv},
            {l, b, 0.0f, 1.0f, c, u0 * su, v1 * sv}, {r, b, 0.0f, 1.0f, c, u1 * su, v1 * sv}};
        for (int k : {0, 1, 2, 2, 1, 3})
        {
            g_building.push_back(v[k]);
        }
        left += g_advance[i] * scale;
    }
}

float Prompts::width(Bindings::Binding binding, float size)
{
    if (!binding.button)
    {
        return 0.0f;
    }
    return binding.modifier ? size * (2.0f + kPlusWidth + 2.0f * kGap) : size;
}

float Prompts::add(Bindings::Binding binding, float x, float y, float size, float ax, float ay, float alpha)
{
    const float w = width(binding, size);
    if (w <= 0.0f)
    {
        return 0.0f;
    }
    float left = std::round(x - w * ax);
    const float top = std::round(y - size * ay);
    size = std::round(size);
    if (binding.modifier)
    {
        quad(cellOf(binding.modifier), left, top, size, size, alpha);
        left += size * (1.0f + kGap);
        const float plus = std::round(size * kPlusWidth);
        quad(kPlusCell, std::round(left), std::round(top + (size - plus) * 0.5f), plus, plus, alpha);
        left = std::round(left + size * (kPlusWidth + kGap));
    }
    quad(cellOf(binding.button), left, top, size, size, alpha);
    return w;
}

void Prompts::addStacked(Bindings::Binding binding, float x, float bottom, float size, float alpha)
{
    if (!binding.button)
    {
        return;
    }
    size = std::round(size);
    const float left = std::round(x - size * 0.5f);
    float top = std::round(bottom - size);
    quad(cellOf(binding.button), left, top, size, size, alpha);
    if (binding.modifier)
    {
        const float plus = std::round(size * kPlusWidth);
        top -= std::round(size * kGap) + plus;
        quad(kPlusCell, std::round(x - plus * 0.5f), top, plus, plus, alpha);
        top -= std::round(size * (1.0f + kGap));
        quad(cellOf(binding.modifier), left, top, size, size, alpha);
    }
}

void Prompts::end()
{
    std::scoped_lock lock(g_lock);
    g_ready.swap(g_building);
    g_readyTick = GetTickCount();
}

bool Prompts::pending()
{
    std::scoped_lock lock(g_lock);
    return !g_ready.empty() && GetTickCount() - g_readyTick < kStaleMs;
}

void Prompts::draw(d9::IDirect3DDevice9Ex* device, float width, float height)
{
    static std::vector<Vertex> vertices;    // presenting thread only; keeps its room between frames
    {
        std::scoped_lock lock(g_lock);
        if (g_ready.empty() || GetTickCount() - g_readyTick >= kStaleMs)
        {
            return;
        }
        vertices = g_ready;
    }
    if (device != g_device)
    {
        if (g_texture)
        {
            g_texture->Release();
            g_texture = nullptr;
        }
        g_device = device;
        g_failed = !createTexture(device);
    }
    if (g_failed || !g_texture)
    {
        return;
    }
    d9::IDirect3DStateBlock9* saved = nullptr;
    if (FAILED(device->CreateStateBlock(d9::D3DSBT_ALL, &saved)))
    {
        return;
    }
    const d9::D3DVIEWPORT9 viewport = {0, 0, static_cast<DWORD>(width), static_cast<DWORD>(height), 0.0f, 1.0f};
    device->SetViewport(&viewport);
    device->SetPixelShader(nullptr);
    device->SetVertexShader(nullptr);
    device->SetFVF(kFvf);
    device->SetTexture(0, g_texture);
    device->SetTexture(1, nullptr);
    device->SetRenderState(d9::D3DRS_ZENABLE, FALSE);
    device->SetRenderState(d9::D3DRS_ZWRITEENABLE, FALSE);
    device->SetRenderState(d9::D3DRS_CULLMODE, d9::D3DCULL_NONE);
    device->SetRenderState(d9::D3DRS_LIGHTING, FALSE);
    device->SetRenderState(d9::D3DRS_FOGENABLE, FALSE);
    device->SetRenderState(d9::D3DRS_ALPHATESTENABLE, FALSE);
    device->SetRenderState(d9::D3DRS_STENCILENABLE, FALSE);
    device->SetRenderState(d9::D3DRS_SCISSORTESTENABLE, FALSE);
    device->SetRenderState(d9::D3DRS_SRGBWRITEENABLE, FALSE);
    device->SetRenderState(d9::D3DRS_FILLMODE, d9::D3DFILL_SOLID);
    device->SetRenderState(d9::D3DRS_SHADEMODE, d9::D3DSHADE_GOURAUD);
    device->SetRenderState(d9::D3DRS_COLORWRITEENABLE, 0xF);
    device->SetRenderState(d9::D3DRS_ALPHABLENDENABLE, TRUE);
    device->SetRenderState(d9::D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    device->SetRenderState(d9::D3DRS_BLENDOP, d9::D3DBLENDOP_ADD);
    device->SetRenderState(d9::D3DRS_SRCBLEND, d9::D3DBLEND_ONE);
    device->SetRenderState(d9::D3DRS_DESTBLEND, d9::D3DBLEND_INVSRCALPHA);
    device->SetTextureStageState(0, d9::D3DTSS_COLOROP, d9::D3DTOP_MODULATE);
    device->SetTextureStageState(0, d9::D3DTSS_COLORARG1, D3DTA_TEXTURE);
    device->SetTextureStageState(0, d9::D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    device->SetTextureStageState(0, d9::D3DTSS_ALPHAOP, d9::D3DTOP_MODULATE);
    device->SetTextureStageState(0, d9::D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    device->SetTextureStageState(0, d9::D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    device->SetTextureStageState(0, d9::D3DTSS_TEXCOORDINDEX, 0);
    device->SetTextureStageState(0, d9::D3DTSS_TEXTURETRANSFORMFLAGS, d9::D3DTTFF_DISABLE);
    device->SetTextureStageState(1, d9::D3DTSS_COLOROP, d9::D3DTOP_DISABLE);
    device->SetTextureStageState(1, d9::D3DTSS_ALPHAOP, d9::D3DTOP_DISABLE);
    device->SetSamplerState(0, d9::D3DSAMP_MINFILTER, d9::D3DTEXF_LINEAR);
    device->SetSamplerState(0, d9::D3DSAMP_MAGFILTER, d9::D3DTEXF_LINEAR);
    device->SetSamplerState(0, d9::D3DSAMP_MIPFILTER, d9::D3DTEXF_NONE);
    device->SetSamplerState(0, d9::D3DSAMP_ADDRESSU, d9::D3DTADDRESS_CLAMP);
    device->SetSamplerState(0, d9::D3DSAMP_ADDRESSV, d9::D3DTADDRESS_CLAMP);
    device->SetSamplerState(0, d9::D3DSAMP_SRGBTEXTURE, FALSE);
    device->DrawPrimitiveUP(d9::D3DPT_TRIANGLELIST, static_cast<UINT>(vertices.size() / 3), vertices.data(),
        sizeof(Vertex));
    saved->Apply();
    saved->Release();
}

void Prompts::drawRhi(nvrhi::ITexture* target)
{
    static std::vector<Vertex> vertices;    // presenting thread only
    {
        std::scoped_lock lock(g_lock);
        if (g_ready.empty() || GetTickCount() - g_readyTick >= kStaleMs)
        {
            return;
        }
        vertices = g_ready;
    }
    if (!g_rhiTexture && !g_rhiFailed)
    {
        std::vector<uint32_t> pixels;
        {
            std::scoped_lock lock(g_cpuLock);
            if (loadCpuAtlas())
            {
                pixels = g_cpuAtlas;
            }
        }
        g_rhiFailed = pixels.empty();
        if (!g_rhiFailed)
        {
            g_rhiTexture = DDrawRhi::Context::device()->createTexture(nvrhi::TextureDesc().setWidth(kAtlasWidth)
                .setHeight(kAtlasHeight).setFormat(nvrhi::Format::BGRA8_UNORM).setDebugName("prompts")
                .setInitialState(nvrhi::ResourceStates::ShaderResource).setKeepInitialState(true));
            g_rhiFailed = !g_rhiTexture;
            if (g_rhiTexture)
            {
                DDrawRhi::Context::commands()->writeTexture(g_rhiTexture, 0, 0, pixels.data(), size_t(kAtlasWidth) * 4);
                LOG("Prompts: atlas loaded (NVRHI)");
            }
        }
    }
    if (g_rhiFailed || vertices.empty())
    {
        return;
    }
    DDrawRhi::Context::Upload vb, ib;
    const uint32_t count = static_cast<uint32_t>(vertices.size());
    if (count > 65535 || !DDrawRhi::Context::upload(count * sizeof(Vertex), vb) ||
        !DDrawRhi::Context::upload(count * sizeof(uint16_t), ib))
    {
        return;
    }
    std::memcpy(vb.data, vertices.data(), count * sizeof(Vertex));
    auto* indices = reinterpret_cast<uint16_t*>(ib.data);
    for (uint32_t i = 0; i < count; ++i)
    {
        indices[i] = static_cast<uint16_t>(i);
    }
    const nvrhi::TextureDesc& desc = target->getDesc();
    DDrawRhi::Context::drawUi(target, DDrawRhi::Context::UiVertex::Rhw, true, g_rhiTexture, true, vb, ib, 0, count, 0,
        {0, 0, static_cast<LONG>(desc.width), static_cast<LONG>(desc.height)});
}

bool Prompts::glyph(Gamepad::Style style, uint32_t button, uint32_t* pixels)
{
    if (!button || (button & (button - 1)) || !pixels)
    {
        return false;
    }
    unsigned long bit = 0;
    _BitScanForward(&bit, button);
    if (bit >= kPerStyle)
    {
        return false;
    }
    std::scoped_lock lock(g_cpuLock);
    if (!loadCpuAtlas())
    {
        return false;
    }
    const int cell = static_cast<int>(style) * kPerStyle + static_cast<int>(bit);
    const int x0 = (cell % kColumns) * kCell, y0 = (cell / kColumns) * kCell;
    for (int y = 0; y < kCell; ++y)
    {
        memcpy(pixels + y * kCell, &g_cpuAtlas[size_t(y0 + y) * kAtlasWidth + x0], size_t(kCell) * 4);
    }
    return true;
}
