#include "device_proxy.h"
#include "ui_quads.h"
#include "engine/build.h"
#include "diag/d3d_stats.h"
#include "gpu_skin.h"
#include "world_labels.h"
#include "game/pets.h"
#include "render/target_glow.h"
#include "display/resolution.h"
#include "ui/ui_canvas.h"
#include "ui/ui_state.h"
#include "ui/ui_windows.h"
#include "render/fvf.h"
#include "settings/config/ddraw.h"
#include "settings/config/render.h"
#include "settings/config/ui.h"
#include "log.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <intrin.h>
#include <unordered_set>

using namespace D3DStats;

namespace
{
    DeviceProxy* g_instance = nullptr;

    bool isNear(float a, float b) { return std::fabs(a - b) < 0.05f; }

    // One axis of a textured UI rectangle: screen positions p0 < p1 carry texture coordinates e0, e1 (texels).
    // Replaces e0, e1 so that each covered pixel samples the texture at its middle, as the unscaled game's texels
    // were drawn, and the outermost pixels stay `margin` texels inside the rectangle's texels: UI textures are sheets
    // of images, and the next image is often transparent or dark (bilinear filtering blended it in as seams).
    void fitTexelAxis(float p0, float p1, float& e0, float& e1, float margin)
    {
        constexpr float eps = 0.02f;
        auto isWhole = [](float v) { return std::fabs(v - std::round(v)) < eps; };
        float lo = std::min(e0, e1), hi = std::max(e0, e1);
        // The game's UI image records reach half a texel past the image (FUN_00761580: u1 = (x1 + 0.5) / 256).
        if (isWhole(lo) && isWhole(hi - 0.5f) && hi - lo > 1.0f)
        {
            (e1 > e0 ? e1 : e0) -= 0.5f;
            hi -= 0.5f;
        }
        // Pixels lie on whole coordinates (Direct3D 7/9) and are covered from p0 up to, not including, p1.
        const float c0 = std::ceil(p0), c1 = std::ceil(p1) - 1.0f;
        if (c1 < c0)
        {
            return;
        }
        const float r = (e1 - e0) / (p1 - p0);
        float lowest = std::floor(lo + eps) + margin, highest = std::ceil(hi - eps) - margin;
        if (lowest > highest)
        {
            lowest = highest = (lo + hi) / 2.0f;
        }
        const float s0 = std::clamp(e0 + (c0 + 0.5f - p0) * r, lowest, highest);
        const float s1 = std::clamp(e0 + (c1 + 0.5f - p0) * r, lowest, highest);
        const float k = c1 > c0 ? (s1 - s0) / (c1 - c0) : 0.0f;
        e0 = s0 + (p0 - c0) * k;
        e1 = s0 + (p1 - c0) * k;
    }

    // Logs each game call site once that draws in UI mode with geometry the canvas can't place exactly.
    void noteUiDraw(const void* site, const char* what)
    {
        static std::unordered_set<const void*> seen;
        if (seen.size() < 64 && seen.insert(site).second)
        {
            LOG("UI canvas: {} at {}", what, site);
        }
    }
}

DeviceProxy* DeviceProxy::wrap(IDirect3DDevice7* real, IDirectDraw7* ddraw)
{
    if (!real)
    {
        return nullptr;
    }
    g_instance = new DeviceProxy(real);
    if (Config::render.batch)
    {
        Batcher::Options options;
        options.noClip = Config::render.batchNoClip;
        options.models = Config::render.batchModels;
        options.vertexBuffers = Config::render.batchVertexBuffer;
        options.atlas = Config::render.atlas;
        options.atlasPageSize = Config::render.atlasPageSize;
        options.atlasPages = Config::render.atlasPages;
        options.atlasMaxTextureSize = Config::render.atlasMaxTextureSize;
        g_instance->m_batcher = std::make_unique<Batcher>(real, ddraw, options);
    }
    return g_instance;
}

DeviceProxy::CallLock::CallLock(DeviceProxy& proxy, void* site) : m_proxy(proxy)
{
    proxy.m_mutex.lock();
    const DWORD thread = SpinLock::currentThread();
    if (thread != proxy.m_presentThread && proxy.m_presentThread)
    {
        proxy.noteForeignCall(thread, site);
    }
}

void DeviceProxy::noteForeignCall(DWORD thread, void* site)
{
    ++m_foreignCalls;
    for (ForeignSite& s : m_foreignSites)
    {
        if (s.site == site && s.thread == thread)
        {
            ++s.calls;
            return;
        }
    }
    if (m_foreignSites.size() < 64)
    {
        m_foreignSites.push_back({site, thread, 1});
    }
}

void DeviceProxy::onPresent(DWORD thread)
{
    CallLock lock(*this, _ReturnAddress());
    m_presentThread = thread;
    const DWORD now = GetTickCount();
    if (!m_foreignReportTick)
    {
        m_foreignReportTick = now;
    }
    if (now - m_foreignReportTick < 10000)
    {
        return;
    }
    m_foreignReportTick = now;
    std::sort(m_foreignSites.begin(), m_foreignSites.end(), [](const auto& a, const auto& b) { return a.calls > b.calls; });
    std::string sites;
    for (size_t i = 0; i < std::min<size_t>(m_foreignSites.size(), 8); ++i)
    {
        sites += Fmt::format(" {}(thread {}) x{}", m_foreignSites[i].site, m_foreignSites[i].thread, m_foreignSites[i].calls);
    }
    LOG("Device calls from threads other than the presenting one ({}) in 10 s: {}{}", thread, m_foreignCalls,
        sites.empty() ? "" : ";" + sites);
    m_foreignSites.clear();
    m_foreignCalls = 0;
    LOG("Memory: {}", D3DStats::memorySummary());     // the game has 2 GB of address space
}

void DeviceProxy::beginBatch()
{
    Scope p{TProxy};
    CallLock lock(*this, _ReturnAddress());
    if (m_batcher && !m_batcher->active())
    {
        m_batcher->begin();
    }
}

void DeviceProxy::endBatch()
{
    Scope p{TProxy};
    CallLock lock(*this, _ReturnAddress());
    if (m_batcher && m_batcher->active())
    {
        m_batcher->end();
    }
}

void DeviceProxy::syncBatch()
{
    Scope p{TProxy};
    CallLock lock(*this, _ReturnAddress());
    if (batching())
    {
        m_batcher->sync();
    }
}

DeviceProxy* DeviceProxy::instance()
{
    return g_instance;
}

D3DVIEWPORT7 DeviceProxy::canvasViewport(const D3DVIEWPORT7& virt) const
{
    const UiCanvas::Placement p = UiCanvas::placement();
    const float s = p.scale;
    const float l = std::max(p.clipLeft, p.originX);
    const float t = std::max(p.clipTop, p.originY);
    // ReBorn's windows have the offset of their anchor in their coordinates: they are not inside the canvas.
    const bool wholeScreen = Sacred::reBorn() && !UiCanvas::frame().confine;
    const float r = wholeScreen ? p.clipRight : std::min(p.clipRight, p.originX + 1024.0f * s);
    const float b = wholeScreen ? p.clipBottom : std::min(p.clipBottom, p.originY + 768.0f * s);
    float x0 = std::max(p.originX + virt.dwX * s, l);
    float y0 = std::max(p.originY + virt.dwY * s, t);
    float x1 = std::min(p.originX + (virt.dwX + virt.dwWidth) * s, r);
    float y1 = std::min(p.originY + (virt.dwY + virt.dwHeight) * s, b);
    if (!UiCanvas::frame().confine && !Sacred::reBorn())
    {
        // An unconfined frame draws on the whole screen: a viewport reaching a 1024x768 edge (the full UI viewport the
        // game and Sacred Gear's item icons restore) reaches the screen's edge there, not the canvas' (the canvas
        // only is the screen's middle when the UI is scaled). Smaller viewports stay what they are.
        if (virt.dwX == 0) x0 = p.clipLeft;
        if (virt.dwY == 0) y0 = p.clipTop;
        if (virt.dwX + virt.dwWidth >= 1024) x1 = p.clipRight;
        if (virt.dwY + virt.dwHeight >= 768) y1 = p.clipBottom;
    }
    D3DVIEWPORT7 vp = virt;
    vp.dwX = static_cast<DWORD>(std::lround(x0));
    vp.dwY = static_cast<DWORD>(std::lround(y0));
    vp.dwWidth = static_cast<DWORD>(std::max(1L, std::lround(x1 - x0)));
    vp.dwHeight = static_cast<DWORD>(std::max(1L, std::lround(y1 - y0)));
    if (UiCanvas::tracing())
    {
        UiCanvas::trace(Fmt::format("viewport {},{} {}x{} -> {},{} {}x{} (clip {:.0f},{:.0f}..{:.0f},{:.0f}, origin {:.0f},{:.0f} scale {:.2f})", virt.dwX, virt.dwY, virt.dwWidth, virt.dwHeight, vp.dwX, vp.dwY, vp.dwWidth, vp.dwHeight, p.clipLeft, p.clipTop, p.clipRight, p.clipBottom, p.originX, p.originY, s));
    }
    return vp;
}

bool DeviceProxy::beginOverlay3D(Overlay3D& restore)
{
    if (!m_ui || UiCanvas::frame().confine)
    {
        return false;
    }
    constexpr DWORD kProjection = D3DTRANSFORMSTATE_PROJECTION;
    D3DMATRIX projection;
    if (m_transformKnown[kProjection])
    {
        projection = m_transforms[kProjection];
    }
    else if (FAILED(m_real->GetTransform(D3DTRANSFORMSTATE_PROJECTION, &projection)))
    {
        return false;
    }
    // Where the game's viewport lands (x0, y0, w0, h0) ...
    const UiCanvas::Placement p = UiCanvas::placement();
    const float x0 = p.originX + m_uiViewport.dwX * p.scale, y0 = p.originY + m_uiViewport.dwY * p.scale;
    const float w0 = m_uiViewport.dwWidth * p.scale, h0 = m_uiViewport.dwHeight * p.scale;
    // ... inside the viewport the device gets: the frame's whole clip rect.
    D3DVIEWPORT7 vp = m_uiViewport;
    vp.dwX = static_cast<DWORD>(std::lround(p.clipLeft));
    vp.dwY = static_cast<DWORD>(std::lround(p.clipTop));
    vp.dwWidth = static_cast<DWORD>(std::max(0L, std::lround(p.clipRight - p.clipLeft)));
    vp.dwHeight = static_cast<DWORD>(std::max(0L, std::lround(p.clipBottom - p.clipTop)));
    if (vp.dwWidth == 0 || vp.dwHeight == 0 || w0 < 1.0f || h0 < 1.0f)
    {
        return false;
    }
    // Screen x = X + (1 + ndc) W / 2 (y: Y + (1 - ndc) H / 2): in clip space x' = a x + b w, y' = c y + d w keep
    // each point where the game's viewport would have put it.
    const float tw = static_cast<float>(vp.dwWidth), th = static_cast<float>(vp.dwHeight);
    const float a = w0 / tw, b = (2.0f * (x0 - vp.dwX) + w0) / tw - 1.0f;
    const float c = h0 / th, d = 1.0f - (2.0f * (y0 - vp.dwY) + h0) / th;
    if (UiCanvas::tracing())
    {
        D3DVIEWPORT7 cur;
        m_real->GetViewport(&cur);
        UiCanvas::trace(Fmt::format("overlay3D game viewport {},{} {}x{} -> screen {:.0f},{:.0f} {:.0f}x{:.0f} in {},{} {}x{} (real now {},{} {}x{}) proj m11 {:.4f} m22 {:.4f}", m_uiViewport.dwX, m_uiViewport.dwY, m_uiViewport.dwWidth, m_uiViewport.dwHeight, x0, y0, w0, h0, vp.dwX, vp.dwY, vp.dwWidth, vp.dwHeight, cur.dwX, cur.dwY, cur.dwWidth, cur.dwHeight, projection._11, projection._22));
    }
    D3DMATRIX adjusted = projection;
    for (int r = 0; r < 4; ++r)
    {
        D3DVALUE* row = &adjusted._11 + r * 4;
        row[0] = row[0] * a + row[3] * b;
        row[1] = row[1] * c + row[3] * d;
    }
    m_real->GetViewport(&restore.viewport);
    restore.projection = projection;
    m_real->SetViewport(&vp);
    m_real->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &adjusted);
    return true;
}

void DeviceProxy::endOverlay3D(const Overlay3D& restore)
{
    D3DVIEWPORT7 vp = restore.viewport;
    D3DMATRIX projection = restore.projection;
    m_real->SetViewport(&vp);
    m_real->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &projection);
}

DWORD DeviceProxy::uiFilter(DWORD value) const
{
    return Config::ui.linearFilter && value == D3DTFG_POINT ? D3DTFG_LINEAR : value;
}

DWORD DeviceProxy::worldFilter(DWORD value) const
{
    if (value != D3DTFG_POINT)
    {
        return value;
    }
    // Sharp bilinear is the Direct3D 9 backend's: it samples with a pixel shader where it can and with points where
    // it can't (D3DTFG_POINT and D3DTFN_POINT are both 1, so one value serves both filters).
    if (Config::render.textureFilter == 1)
    {
        return Config::ddraw.d3d9 ? static_cast<DWORD>(Config::Render::sharpFilter) : value;
    }
    return Config::render.textureFilter == 2 ? D3DTFG_LINEAR : value;
}

void DeviceProxy::beginUi()
{
    CallLock lock(*this, _ReturnAddress());
    if (m_ui)
    {
        return;
    }
    // UI mode talks to the device directly.
    if (batching())
    {
        m_batcher->sync();
    }
    m_ui = true;
    m_real->GetViewport(&m_savedViewport);
    // ReBorn lays the UI out in screen coordinates: its item models' projection spans the whole screen.
    m_uiViewport = Sacred::reBorn()
        ? D3DVIEWPORT7{0, 0, static_cast<DWORD>(Resolution::width()), static_cast<DWORD>(Resolution::height()), m_savedViewport.dvMinZ, m_savedViewport.dvMaxZ}
        : D3DVIEWPORT7{0, 0, 1024, 768, m_savedViewport.dvMinZ, m_savedViewport.dvMaxZ};
    if (UiCanvas::frame().confine)
    {
        D3DVIEWPORT7 vp = canvasViewport(m_uiViewport);
        m_real->SetViewport(&vp);
    }
    for (DWORD stage = 0; stage < 2; ++stage)
    {
        m_real->SetTextureStageState(stage, D3DTSS_MAGFILTER, uiFilter(m_filters[stage][0]));
        m_real->SetTextureStageState(stage, D3DTSS_MINFILTER, uiFilter(m_filters[stage][1]));
    }
}

void DeviceProxy::uiFrameChanged()
{
    CallLock lock(*this, _ReturnAddress());
    if (!m_ui)
    {
        return;
    }
    // Confined frames clip through the viewport; unconfined ones draw on the whole screen.
    D3DVIEWPORT7 vp = UiCanvas::frame().confine ? canvasViewport(m_uiViewport) : m_savedViewport;
    m_real->SetViewport(&vp);
}

void DeviceProxy::endUi()
{
    CallLock lock(*this, _ReturnAddress());
    if (!m_ui)
    {
        return;
    }
    m_ui = false;
    m_real->SetViewport(&m_savedViewport);
    for (DWORD stage = 0; stage < 2; ++stage)
    {
        m_real->SetTextureStageState(stage, D3DTSS_MAGFILTER, worldFilter(m_filters[stage][0]));
        m_real->SetTextureStageState(stage, D3DTSS_MINFILTER, worldFilter(m_filters[stage][1]));
    }
    if (batching())
    {
        m_batcher->invalidate();
    }
}

bool DeviceProxy::mapToCanvas(DWORD fvf, const void* verts, DWORD count, const void*& mapped)
{
    const UINT stride = Fvf::stride(fvf);
    const size_t bytes = size_t(stride) * count;
    if (m_scratch.size() < bytes)
    {
        m_scratch.resize(bytes);
    }
    std::memcpy(m_scratch.data(), verts, bytes);
    m_virtMinX = m_virtMinY = 1e30f;
    m_virtMaxX = m_virtMaxY = -1e30f;
    const UiCanvas::Placement place = UiCanvas::placement();
    const bool confine = UiCanvas::frame().confine;
    const float s = place.scale, ox = place.originX, oy = place.originY;
    float minX = 1e30f, minY = 1e30f, maxX = -1e30f, maxY = -1e30f;
    for (DWORD i = 0; i < count; ++i)
    {
        auto* p = reinterpret_cast<float*>(m_scratch.data() + size_t(i) * stride);
        m_virtMinX = std::min(m_virtMinX, p[0]);
        m_virtMaxX = std::max(m_virtMaxX, p[0]);
        m_virtMinY = std::min(m_virtMinY, p[1]);
        m_virtMaxY = std::max(m_virtMaxY, p[1]);
        p[0] = p[0] * s + ox;
        p[1] = p[1] * s + oy;
        minX = std::min(minX, p[0]);
        maxX = std::max(maxX, p[0]);
        minY = std::min(minY, p[1]);
        maxY = std::max(maxY, p[1]);
    }
    mapped = m_scratch.data();
    // ReBorn's menu backdrops cover the whole screen (its menus are laid out for the screen size, the widgets for
    // 1024x768): they are drawn as they are, not scaled with the canvas.
    if (Sacred::reBorn() && !UiCanvas::inGame() && m_virtMinX <= 0.5f && m_virtMinY <= 0.5f &&
        m_virtMaxX >= Resolution::width() - 1.5f && m_virtMaxY >= Resolution::height() - 1.5f)
    {
        std::memcpy(m_scratch.data(), verts, bytes);
        return true;
    }
    UiWindows::noteDraw(m_virtMinX, m_virtMinY, m_virtMaxX, m_virtMaxY);
    const bool onScreen = m_virtMaxX > 0 && m_virtMinX < 1024 && m_virtMaxY > 0 && m_virtMinY < 768;
    if (confine && onScreen && (m_virtMaxX > 1100 || m_virtMaxY > 830 || m_virtMinX < -76 || m_virtMinY < -62))
    {
        noteUiDraw(m_site, "draw beyond 1024x768");
    }
    // Windows parked outside the 1024x768 screen must stay invisible.
    return !confine || maxX > place.clipLeft && minX < place.clipRight && maxY > place.clipTop && minY < place.clipBottom;
}

// Gear's overlay quads (strips of 4, pretransformed): each fitted and clipped as DrawPrimitive does it, then drawn in one
// call. Screen dims and bars are not looked for: Gear draws its screen-wide quads one by one.
bool DeviceProxy::drawUiQuads(DWORD fvf, const void* strips, DWORD quads)
{
    CallLock lock(*this, _ReturnAddress());
    if (!m_ui || m_recording || !strips || !Fvf::pretransformed(fvf) || WorldLabels::active())
    {
        return false;
    }
    flushLines();
    m_site = _ReturnAddress();
    const UINT stride = Fvf::stride(fvf);
    // What mapToCanvas, fitTexels and clipQuad do per draw, with what is the same for every quad looked up once: a
    // mod's HUD is hundreds of quads a frame, and the lookups were most of this function's time.
    const UiCanvas::Placement place = UiCanvas::placement();
    const bool confine = UiCanvas::frame().confine;
    const bool fit = m_texture0 && Fvf::texCount(fvf) != 0;
    const UINT texOffset = Fvf::texCoordOffset(fvf, 0), texCount = Fvf::texCount(fvf);
    bool linear = false;
    if (fit)
    {
        if (m_texture0Width == 0)
        {
            DDSURFACEDESC2 desc = {};
            desc.dwSize = sizeof(desc);
            if (SUCCEEDED(m_texture0->GetSurfaceDesc(&desc)))
            {
                m_texture0Width = desc.dwWidth;
                m_texture0Height = desc.dwHeight;
            }
        }
        // Bilinear sampling reads half a texel around the sample position; point sampling only the texel under it.
        linear = uiFilter(m_filters[0][0]) != D3DTFG_POINT || uiFilter(m_filters[0][1]) != D3DTFN_POINT;
    }
    const size_t bytes = size_t(stride) * 4;
    if (m_scratch.size() < bytes)
    {
        m_scratch.resize(bytes);
    }
    uint8_t* quad = m_scratch.data();
    m_quadList.resize(size_t(quads) * 6 * stride);
    uint8_t* out = m_quadList.data();
    for (DWORD q = 0; q < quads; ++q)
    {
        std::memcpy(quad, static_cast<const uint8_t*>(strips) + size_t(q) * bytes, bytes);
        float virtMinX = 1e30f, virtMinY = 1e30f, virtMaxX = -1e30f, virtMaxY = -1e30f;
        for (int i = 0; i < 4; ++i)
        {
            auto* v = reinterpret_cast<float*>(quad + size_t(i) * stride);
            virtMinX = std::min(virtMinX, v[0]);
            virtMaxX = std::max(virtMaxX, v[0]);
            virtMinY = std::min(virtMinY, v[1]);
            virtMaxY = std::max(virtMaxY, v[1]);
            v[0] = v[0] * place.scale + place.originX;
            v[1] = v[1] * place.scale + place.originY;
        }
        UiWindows::noteDraw(virtMinX, virtMinY, virtMaxX, virtMaxY);
        // Windows parked outside the 1024x768 screen must stay invisible.
        if (confine && !(virtMaxX * place.scale + place.originX > place.clipLeft &&
                virtMinX * place.scale + place.originX < place.clipRight &&
                virtMaxY * place.scale + place.originY > place.clipTop &&
                virtMinY * place.scale + place.originY < place.clipBottom))
        {
            continue;
        }
        if (fit && m_texture0Width)
        {
            UiQuads::fitTexels(quad, stride, texOffset, static_cast<float>(m_texture0Width),
                static_cast<float>(m_texture0Height), linear);
        }
        if (confine)
        {
            UiQuads::clip(quad, stride, texOffset, texCount, place);
        }
        for (int i : {0, 1, 2, 2, 1, 3})
        {
            std::memcpy(out, quad + size_t(i) * stride, stride);
            out += stride;
        }
    }
    m_quadList.resize(static_cast<size_t>(out - m_quadList.data()));
    const DWORD count = static_cast<DWORD>(m_quadList.size() / stride);
    if (count)
    {
        D3DStats::count(CSubmit);
        Scope s{TDraw};
        m_real->DrawPrimitive(D3DPT_TRIANGLELIST, fvf, m_quadList.data(), count, 0);
    }
    return true;
}

extern "C" int __cdecl SacredBild_UiDrawQuads(IDirect3DDevice7* device, DWORD fvf, const void* strips, int quads)
{
    DeviceProxy* proxy = DeviceProxy::instance();
    return proxy && device == proxy && quads > 0 && quads < 10000 && proxy->drawUiQuads(fvf, strips, static_cast<DWORD>(quads));
}

bool DeviceProxy::drawScreenDim(D3DPRIMITIVETYPE type, DWORD fvf, DWORD count, DWORD flags, HRESULT& hr)
{
    const UiWindows::Owner owner = UiWindows::current();
    const bool dims = owner.is(UiState::Window::escapeMenu) || owner.kind == UiWindows::Kind::MessageBox ||
        (owner.object && (owner.object->flags & Sacred::cUI_Control2::dimsScreenFlag));
    if (!dims || m_texture0 || count != 4 || !(fvf & D3DFVF_DIFFUSE) ||
        m_virtMinX > 0.5f || m_virtMinY > 0.5f || m_virtMaxX < 1022.5f || m_virtMaxY < 766.5f)
    {
        return false;
    }
    const UINT stride = Fvf::stride(fvf);
    const UINT diffuse = 16 + ((fvf & D3DFVF_RESERVED1) ? 4 : 0);
    for (DWORD i = 0; i < count; ++i)
    {
        DWORD color;
        std::memcpy(&color, m_scratch.data() + size_t(i) * stride + diffuse, sizeof(color));
        if ((color & 0xFFFFFF) != 0 || (color >> 24) == 0xFF)
        {
            return false;
        }
    }
    const UiCanvas::Placement place = UiCanvas::placement();
    const float midX = place.originX + 512.0f * place.scale, midY = place.originY + 384.0f * place.scale;
    const float l = static_cast<float>(m_savedViewport.dwX), t = static_cast<float>(m_savedViewport.dwY);
    const float r = l + m_savedViewport.dwWidth, b = t + m_savedViewport.dwHeight;
    for (DWORD i = 0; i < count; ++i)
    {
        auto* p = reinterpret_cast<float*>(m_scratch.data() + size_t(i) * stride);
        p[0] = p[0] < midX ? l : r;
        p[1] = p[1] < midY ? t : b;
    }
    D3DVIEWPORT7 restore;
    m_real->GetViewport(&restore);
    m_real->SetViewport(&m_savedViewport);
    D3DStats::count(CSubmit);
    {
        Scope s{TDraw};
        hr = m_real->DrawPrimitive(type, fvf, m_scratch.data(), count, flags);
    }
    m_real->SetViewport(&restore);
    return true;
}

// The letterbox bars are the manager's own drawing (no window's call) in cinematic mode in game.
static bool cinematicBars()
{
    return UiWindows::current().kind == UiWindows::Kind::None && UiState::mode() == UiState::Mode::Cinematic &&
        (UiState::manager()->flags & Sacred::cUI_Manager::inGame);
}

bool DeviceProxy::drawScreenBar(D3DPRIMITIVETYPE type, DWORD fvf, DWORD count, DWORD flags, HRESULT& hr)
{
    const bool top = m_virtMinY < 0.5f, bottom = m_virtMaxY > 767.5f;
    if (m_texture0 || count != 4 || !(fvf & D3DFVF_DIFFUSE) || m_virtMinX > 0.5f || m_virtMaxX < 1023.5f ||
        top == bottom || !cinematicBars())
    {
        return false;
    }
    const UINT stride = Fvf::stride(fvf);
    const UINT diffuse = 16 + ((fvf & D3DFVF_RESERVED1) ? 4 : 0);
    for (DWORD i = 0; i < count; ++i)
    {
        DWORD color;
        std::memcpy(&color, m_scratch.data() + size_t(i) * stride + diffuse, sizeof(color));
        if ((color & 0xFFFFFF) != 0)
        {
            return false;
        }
    }
    const UiCanvas::Placement place = UiCanvas::placement();
    const float midX = place.originX + 512.0f * place.scale;
    const float l = static_cast<float>(m_savedViewport.dwX), t = static_cast<float>(m_savedViewport.dwY);
    const float r = l + m_savedViewport.dwWidth, b = t + m_savedViewport.dwHeight;
    // Moved against the screen's edge with its height kept.
    const float shift = top ? t - place.originY : b - (place.originY + 768.0f * place.scale);
    for (DWORD i = 0; i < count; ++i)
    {
        auto* p = reinterpret_cast<float*>(m_scratch.data() + size_t(i) * stride);
        p[0] = p[0] < midX ? l : r;
        p[1] += shift;
    }
    D3DVIEWPORT7 restore;
    m_real->GetViewport(&restore);
    m_real->SetViewport(&m_savedViewport);
    D3DStats::count(CSubmit);
    {
        Scope s{TDraw};
        hr = m_real->DrawPrimitive(type, fvf, m_scratch.data(), count, flags);
    }
    m_real->SetViewport(&restore);
    return true;
}

void DeviceProxy::traceUiDraw(const char* what, DWORD count)
{
    UiCanvas::trace(Fmt::format("{} {} vertices {:.0f},{:.0f} .. {:.0f},{:.0f} texture {}", what, count, m_virtMinX,
        m_virtMinY, m_virtMaxX, m_virtMaxY, static_cast<void*>(m_texture0)));
}

bool DeviceProxy::clipQuad(DWORD fvf, uint8_t* verts)
{
    return UiQuads::clip(verts, Fvf::stride(fvf), Fvf::texCoordOffset(fvf, 0), Fvf::texCount(fvf), UiCanvas::placement());
}

bool UiQuads::clip(uint8_t* verts, UINT stride, UINT texOffset, UINT texCount, const UiCanvas::Placement& place)
{
    float* v[4];
    float minX = 1e30f, minY = 1e30f, maxX = -1e30f, maxY = -1e30f;
    for (int i = 0; i < 4; ++i)
    {
        v[i] = reinterpret_cast<float*>(verts + i * stride);
        minX = std::min(minX, v[i][0]);
        maxX = std::max(maxX, v[i][0]);
        minY = std::min(minY, v[i][1]);
        maxY = std::max(maxY, v[i][1]);
    }
    const float l = place.clipLeft, t = place.clipTop, r = place.clipRight, b = place.clipBottom;
    if (minX >= l && maxX <= r && minY >= t && maxY <= b)
    {
        return true;
    }
    if (maxX - minX < 0.5f || maxY - minY < 0.5f)
    {
        return false;
    }
    // Only axis-aligned rectangles whose texture coordinates follow one axis each.
    for (int i = 0; i < 4; ++i)
    {
        if (!(isNear(v[i][0], minX) || isNear(v[i][0], maxX)) || !(isNear(v[i][1], minY) || isNear(v[i][1], maxY)))
        {
            return false;
        }
    }
    struct Edge { bool have = false; float value = 0; };
    auto agree = [](Edge& e, float x) {
        if (e.have && std::fabs(e.value - x) > 0.001f) return false;
        e.have = true;
        e.value = x;
        return true;
    };
    const UINT sets = std::min(texCount, 2u);
    Edge u0[2], u1[2], v0[2], v1[2];
    for (UINT set = 0; set < sets; ++set)
    {
        const UINT uv = (texOffset + set * 8) / 4;
        for (int i = 0; i < 4; ++i)
        {
            if (!agree(isNear(v[i][0], minX) ? u0[set] : u1[set], v[i][uv]) ||
                !agree(isNear(v[i][1], minY) ? v0[set] : v1[set], v[i][uv + 1]))
            {
                return false;
            }
        }
    }
    for (int i = 0; i < 4; ++i)
    {
        const float x = std::clamp(v[i][0], l, r), y = std::clamp(v[i][1], t, b);
        for (UINT set = 0; set < sets; ++set)
        {
            const UINT uv = (texOffset + set * 8) / 4;
            v[i][uv] = u0[set].value + (x - minX) / (maxX - minX) * (u1[set].value - u0[set].value);
            v[i][uv + 1] = v0[set].value + (y - minY) / (maxY - minY) * (v1[set].value - v0[set].value);
        }
        v[i][0] = x;
        v[i][1] = y;
    }
    return true;
}

void DeviceProxy::fitTexels(DWORD fvf, uint8_t* verts)
{
    if (!m_texture0 || Fvf::texCount(fvf) == 0)
    {
        return;
    }
    if (m_texture0Width == 0)
    {
        DDSURFACEDESC2 desc = {};
        desc.dwSize = sizeof(desc);
        if (FAILED(m_texture0->GetSurfaceDesc(&desc)) || !desc.dwWidth || !desc.dwHeight)
        {
            return;
        }
        m_texture0Width = desc.dwWidth;
        m_texture0Height = desc.dwHeight;
    }
    // Bilinear sampling reads half a texel around the sample position; point sampling only the texel under it.
    const bool linear = uiFilter(m_filters[0][0]) != D3DTFG_POINT || uiFilter(m_filters[0][1]) != D3DTFN_POINT;
    UiQuads::fitTexels(verts, Fvf::stride(fvf), Fvf::texCoordOffset(fvf, 0), static_cast<float>(m_texture0Width),
        static_cast<float>(m_texture0Height), linear);
}

void UiQuads::fitTexels(uint8_t* verts, UINT stride, UINT texOffset, float w, float h, bool linear)
{
    const UINT uv = texOffset / 4;
    float* v[4];
    float minX = 1e30f, minY = 1e30f, maxX = -1e30f, maxY = -1e30f;
    for (int i = 0; i < 4; ++i)
    {
        v[i] = reinterpret_cast<float*>(verts + i * stride);
        minX = std::min(minX, v[i][0]);
        maxX = std::max(maxX, v[i][0]);
        minY = std::min(minY, v[i][1]);
        maxY = std::max(maxY, v[i][1]);
    }
    if (maxX - minX < 0.5f || maxY - minY < 0.5f)
    {
        return;
    }
    // Only axis-aligned rectangles whose texture coordinates follow one axis each.
    float u[2] = {}, t[2] = {};
    bool haveU[2] = {}, haveT[2] = {};
    for (int i = 0; i < 4; ++i)
    {
        const bool left = isNear(v[i][0], minX), top = isNear(v[i][1], minY);
        if (!(left || isNear(v[i][0], maxX)) || !(top || isNear(v[i][1], maxY)))
        {
            return;
        }
        const int x = left ? 0 : 1, y = top ? 0 : 1;
        if ((haveU[x] && std::fabs(u[x] - v[i][uv]) > 0.0001f) || (haveT[y] && std::fabs(t[y] - v[i][uv + 1]) > 0.0001f))
        {
            return;
        }
        u[x] = v[i][uv];
        t[y] = v[i][uv + 1];
        haveU[x] = haveT[y] = true;
    }
    float eu[2] = {u[0] * w, u[1] * w}, ev[2] = {t[0] * h, t[1] * h};
    const float margin = linear ? 0.5f : 0.05f;
    fitTexelAxis(minX, maxX, eu[0], eu[1], margin);
    fitTexelAxis(minY, maxY, ev[0], ev[1], margin);
    for (int i = 0; i < 4; ++i)
    {
        v[i][uv] = eu[isNear(v[i][0], minX) ? 0 : 1] / w;
        v[i][uv + 1] = ev[isNear(v[i][1], minY) ? 0 : 1] / h;
    }
}

bool DeviceProxy::drawWorldSpace(D3DPRIMITIVETYPE type, DWORD fvf, const void* verts, DWORD count, DWORD flags)
{
    // The particle systems' vertices: x y z, reserved, diffuse, specular, u v (D3DLVERTEX), a few per draw, each draw
    // with its own world matrix (particle_drawSprites: SetTransform + DrawPrimitive per particle).
    constexpr DWORD kLVertex = D3DFVF_XYZ | D3DFVF_RESERVED1 | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX1;
    constexpr DWORD kOut = D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX1;
    if (!Config::ddraw.nvrhi || !Config::render.batchParticles || fvf != kLVertex || !verts || count == 0 || count > 64 ||
        (type != D3DPT_TRIANGLELIST && type != D3DPT_TRIANGLESTRIP && type != D3DPT_TRIANGLEFAN))
    {
        return false;
    }
    // Lit vertices only stand for unlit-rendered ones with lighting off (the particle drawing turns it off).
    DWORD lighting = TRUE;
    if (FAILED(m_batcher->getRenderState(D3DRENDERSTATE_LIGHTING, &lighting)) || lighting)
    {
        return false;
    }
    D3DMATRIX world;
    if (FAILED(m_batcher->getWorld(&world)))
    {
        return false;
    }
    struct In
    {
        float x, y, z;
        DWORD reserved, diffuse, specular;
        float u, v;
    };
    struct Out
    {
        float x, y, z;
        DWORD diffuse, specular;
        float u, v;
    };
    static_assert(sizeof(In) == 32 && sizeof(Out) == 28);
    m_particle.resize(sizeof(Out) * count);
    const auto* in = static_cast<const In*>(verts);
    auto* out = reinterpret_cast<Out*>(m_particle.data());
    for (DWORD i = 0; i < count; ++i)
    {
        const float x = in[i].x, y = in[i].y, z = in[i].z;
        out[i].x = x * world._11 + y * world._21 + z * world._31 + world._41;
        out[i].y = x * world._12 + y * world._22 + z * world._32 + world._42;
        out[i].z = x * world._13 + y * world._23 + z * world._33 + world._43;
        out[i].diffuse = in[i].diffuse;
        out[i].specular = in[i].specular;
        out[i].u = in[i].u;
        out[i].v = in[i].v;
    }
    static const D3DMATRIX identity = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    m_batcher->setTransform(D3DTRANSFORMSTATE_WORLD, identity);
    const bool drawn = m_batcher->drawModel(type, kOut, m_particle.data(), count, nullptr, 0, flags);
    m_batcher->setTransform(D3DTRANSFORMSTATE_WORLD, world);     // what the game set, as it set it
    if (drawn)
    {
        D3DStats::count(CModelDraw);
    }
    return drawn;
}

HRESULT DeviceProxy::QueryInterface(REFIID riid, LPVOID* ppvObj)
{
    if (ppvObj && (riid == IID_IDirect3DDevice7 || riid == IID_IUnknown))
    {
        *ppvObj = this;
        AddRef();
        return S_OK;
    }
    return m_real->QueryInterface(riid, ppvObj);
}

ULONG DeviceProxy::AddRef()
{
    return m_real->AddRef();
}

ULONG DeviceProxy::Release()
{
    const ULONG refs = m_real->Release();
    if (refs == 0)
    {
        if (g_instance == this)
        {
            g_instance = nullptr;
        }
        delete this;
    }
    return refs;
}

HRESULT DeviceProxy::GetCaps(LPD3DDEVICEDESC7 desc) { return m_real->GetCaps(desc); }
HRESULT DeviceProxy::EnumTextureFormats(LPD3DENUMPIXELFORMATSCALLBACK cb, LPVOID ctx) { return m_real->EnumTextureFormats(cb, ctx); }
HRESULT DeviceProxy::BeginScene()
{
    Scope p{TProxy};
    return m_real->BeginScene();
}

HRESULT DeviceProxy::EndScene()
{
    Scope p{TProxy};
    CallLock lock(*this, _ReturnAddress());
    if (batching())
    {
        m_batcher->sync();
    }
    return m_real->EndScene();
}

HRESULT DeviceProxy::GetDirect3D(LPDIRECT3D7* d3d) { return m_real->GetDirect3D(d3d); }

HRESULT DeviceProxy::SetRenderTarget(LPDIRECTDRAWSURFACE7 surface, DWORD flags)
{
    CallLock lock(*this, _ReturnAddress());
    if (!batching())
    {
        return m_real->SetRenderTarget(surface, flags);
    }
    m_batcher->sync();
    const HRESULT hr = m_real->SetRenderTarget(surface, flags);
    m_batcher->invalidate();    // the viewport may follow the new target
    return hr;
}

HRESULT DeviceProxy::GetRenderTarget(LPDIRECTDRAWSURFACE7* surface) { return m_real->GetRenderTarget(surface); }

HRESULT DeviceProxy::Clear(DWORD count, LPD3DRECT rects, DWORD flags, D3DCOLOR color, D3DVALUE z, DWORD stencil)
{
    Scope p{TProxy};
    D3DStats::count(CClear);
    CallLock lock(*this, _ReturnAddress());
    if (batching())
    {
        m_batcher->sync();      // clears the viewport, after everything drawn so far
    }
    if (m_ui && count && rects)
    {
        const UiCanvas::Placement place = UiCanvas::placement();
        auto mapX = [&](LONG x) { return static_cast<LONG>(std::lround(x * place.scale + place.originX)); };
        auto mapY = [&](LONG y) { return static_cast<LONG>(std::lround(y * place.scale + place.originY)); };
        std::vector<D3DRECT> mapped(rects, rects + count);
        for (D3DRECT& r : mapped)
        {
            r.x1 = mapX(r.x1);
            r.y1 = mapY(r.y1);
            r.x2 = mapX(r.x2);
            r.y2 = mapY(r.y2);
        }
        return m_real->Clear(count, mapped.data(), flags, color, z, stencil);
    }
    return m_real->Clear(count, rects, flags, color, z, stencil);
}

HRESULT DeviceProxy::SetTransform(D3DTRANSFORMSTATETYPE type, LPD3DMATRIX m)
{
    Scope p{TProxy};
    D3DStats::count(CTransform);
    CallLock lock(*this, _ReturnAddress());
    HRESULT hr;
    // A scaled pet's model: its world matrix is enlarged about the object's origin (Pets).
    D3DMATRIX scaled;
    if (m && type == D3DTRANSFORMSTATE_WORLD && Pets::any())
    {
        scaled = *m;
        Pets::scaleWorld(scaled);
        m = &scaled;
    }
    if (batching() && m)
    {
        hr = m_batcher->setTransform(type, *m);
    }
    else
    {
        Scope s{TState};
        hr = m_real->SetTransform(type, m);
    }
    if (static_cast<DWORD>(type) < kTransforms)
    {
        // While a state block records, the call may not reach the device state.
        m_transformKnown[type] = SUCCEEDED(hr) && m && !m_recording;
        if (m_transformKnown[type])
        {
            m_transforms[type] = *m;
        }
    }
    return hr;
}

HRESULT DeviceProxy::GetTransform(D3DTRANSFORMSTATETYPE type, LPD3DMATRIX m)
{
    CallLock lock(*this, _ReturnAddress());
    const DWORD i = static_cast<DWORD>(type);
    if (m && i < kTransforms && m_transformKnown[i])
    {
        *m = m_transforms[i];
        return D3D_OK;
    }
    // While batching, the device may hold an identity world matrix for a model batch.
    const HRESULT hr = batching() && type == D3DTRANSFORMSTATE_WORLD ? m_batcher->getWorld(m) : m_real->GetTransform(type, m);
    if (SUCCEEDED(hr) && m && i < kTransforms && !m_recording)
    {
        m_transforms[i] = *m;
        m_transformKnown[i] = true;
    }
    return hr;
}
HRESULT DeviceProxy::SetViewport(LPD3DVIEWPORT7 vp)
{
    Scope p{TProxy};
    CallLock lock(*this, _ReturnAddress());
    if (m_ui && vp)
    {
        m_uiViewport = *vp;
        D3DVIEWPORT7 mapped = canvasViewport(*vp);
        return m_real->SetViewport(&mapped);
    }
    if (batching() && vp)
    {
        return m_batcher->setViewport(*vp);
    }
    return m_real->SetViewport(vp);
}
HRESULT DeviceProxy::MultiplyTransform(D3DTRANSFORMSTATETYPE type, LPD3DMATRIX m)
{
    CallLock lock(*this, _ReturnAddress());
    if (static_cast<DWORD>(type) < kTransforms)
    {
        m_transformKnown[type] = false;
    }
    return m_real->MultiplyTransform(type, m);
}
HRESULT DeviceProxy::GetViewport(LPD3DVIEWPORT7 vp)
{
    Scope p{TProxy};
    CallLock lock(*this, _ReturnAddress());
    if (m_ui && vp)
    {
        *vp = m_uiViewport;
        return D3D_OK;
    }
    if (batching())
    {
        return m_batcher->getViewport(vp);
    }
    return m_real->GetViewport(vp);
}
HRESULT DeviceProxy::SetMaterial(LPD3DMATERIAL7 mat)
{
    CallLock lock(*this, _ReturnAddress());
    if (batching() && mat)
    {
        return m_batcher->setMaterial(*mat);
    }
    return m_real->SetMaterial(mat);
}

HRESULT DeviceProxy::GetMaterial(LPD3DMATERIAL7 mat) { return m_real->GetMaterial(mat); }
HRESULT DeviceProxy::SetLight(DWORD index, LPD3DLIGHT7 light)
{
    CallLock lock(*this, _ReturnAddress());
    if (batching() && light)
    {
        return m_batcher->setLight(index, *light);
    }
    return m_real->SetLight(index, light);
}

HRESULT DeviceProxy::GetLight(DWORD index, LPD3DLIGHT7 light) { return m_real->GetLight(index, light); }

void DeviceProxy::beginLineBatch()
{
    m_lineBatch = Config::ddraw.nvrhi && Config::render.batchParticles;
}

void DeviceProxy::endLineBatch()
{
    CallLock lock(*this, _ReturnAddress());
    flushLines();
    m_lineBatch = false;
}

void DeviceProxy::flushLines()
{
    if (!m_lineVerts)
    {
        return;
    }
    const DWORD count = m_lineVerts;
    m_lineVerts = 0;
    if (batching())
    {
        m_batcher->draw(D3DPT_LINELIST, m_linesFvf, m_lines.data(), count, nullptr, 0, 0);
    }
    else
    {
        m_real->DrawPrimitive(D3DPT_LINELIST, m_linesFvf, m_lines.data(), count, 0);
    }
}

HRESULT DeviceProxy::SetRenderState(D3DRENDERSTATETYPE state, DWORD value)
{
    if (m_lineVerts)
    {
        CallLock lock(*this, _ReturnAddress());
        flushLines();
    }
    Scope p{TProxy};
    D3DStats::count(CRenderState);
    D3DStats::onRenderState(state, value);
    CallLock lock(*this, _ReturnAddress());
    if (batching())
    {
        return m_batcher->setRenderState(state, value);
    }
    Scope s{TState};
    return m_real->SetRenderState(state, value);
}

HRESULT DeviceProxy::GetRenderState(D3DRENDERSTATETYPE state, LPDWORD value)
{
    Scope p{TProxy};
    CallLock lock(*this, _ReturnAddress());
    if (batching())
    {
        return m_batcher->getRenderState(state, value);
    }
    return m_real->GetRenderState(state, value);
}

HRESULT DeviceProxy::BeginStateBlock()
{
    CallLock lock(*this, _ReturnAddress());
    if (batching())
    {
        m_batcher->sync();
    }
    const HRESULT hr = m_real->BeginStateBlock();
    m_recording = SUCCEEDED(hr);    // recorded calls must reach the device
    return hr;
}

HRESULT DeviceProxy::EndStateBlock(LPDWORD handle)
{
    CallLock lock(*this, _ReturnAddress());
    const HRESULT hr = m_real->EndStateBlock(handle);
    m_recording = false;
    forgetTransforms();
    if (batching())
    {
        m_batcher->invalidate();
    }
    return hr;
}

HRESULT DeviceProxy::PreLoad(LPDIRECTDRAWSURFACE7 texture) { return m_real->PreLoad(texture); }

HRESULT DeviceProxy::DrawPrimitive(D3DPRIMITIVETYPE type, DWORD fvf, LPVOID verts, DWORD count, DWORD flags)
{
    Scope p{TProxy};
    D3DStats::count(CDraw);
    D3DStats::count(CVerts, count);
    if (fvf & D3DFVF_XYZRHW) D3DStats::count(CDrawTL);
    const bool quad = count == 4 && (type == D3DPT_TRIANGLESTRIP || type == D3DPT_TRIANGLEFAN);
    if (quad) D3DStats::count(CDrawQuad);
    D3DStats::onDraw(type, fvf, count, false);
    CallLock lock(*this, _ReturnAddress());
    // One segment each (a 2-vertex strip or list): appended to one line list.
    if (m_lineBatch && !m_ui && (type == D3DPT_LINELIST || type == D3DPT_LINESTRIP) && count == 2 && verts && Fvf::pretransformed(fvf) &&
        (!m_lineVerts || fvf == m_linesFvf) && m_lineVerts < 60000)
    {
        const UINT stride = Fvf::stride(fvf);
        m_lines.resize(size_t(m_lineVerts + count) * stride);
        std::memcpy(m_lines.data() + size_t(m_lineVerts) * stride, verts, size_t(count) * stride);
        m_linesFvf = fvf;
        m_lineVerts += count;
        return D3D_OK;
    }
    flushLines();
    if (WorldLabels::active() && verts && Fvf::pretransformed(fvf))
    {
        verts = const_cast<void*>(WorldLabels::scale(verts, count, Fvf::stride(fvf), m_texture0 != nullptr));
    }
    if (batching())
    {
        if (Fvf::pretransformed(fvf))
        {
            return m_batcher->draw(type, fvf, verts, count, nullptr, 0, flags);
        }
        if (m_batcher->drawModel(type, fvf, verts, count, nullptr, 0, flags))
        {
            return D3D_OK;
        }
        if (drawWorldSpace(type, fvf, verts, count, flags))
        {
            return D3D_OK;
        }
        D3DStats::count(CModelDirect);
        m_batcher->sync(Batcher::Reason::Direct);
    }
    if (m_ui && verts && Fvf::pretransformed(fvf))
    {
        m_site = _ReturnAddress();
        const void* mapped = nullptr;
        const bool visible = mapToCanvas(fvf, verts, count, mapped);
        if (UiCanvas::tracing())
        {
            traceUiDraw(visible ? "DrawPrimitive" : "DrawPrimitive (culled)", count);
        }
        if (!visible)
        {
            return D3D_OK;
        }
        HRESULT dimmed;
        if (quad && (drawScreenDim(type, fvf, count, flags, dimmed) || drawScreenBar(type, fvf, count, flags, dimmed)))
        {
            return dimmed;
        }
        if (quad)
        {
            fitTexels(fvf, m_scratch.data());
            if (UiCanvas::frame().confine)
            {
                clipQuad(fvf, m_scratch.data());
            }
        }
        D3DStats::count(CSubmit);
        Scope s{TDraw};
        return m_real->DrawPrimitive(type, fvf, const_cast<void*>(mapped), count, flags);
    }
    if (m_ui)
    {
        noteUiDraw(_ReturnAddress(), "3D DrawPrimitive (viewport-mapped)");
    }
    D3DStats::count(CSubmit);
    Scope s{TDraw};
    Overlay3D restore;
    const bool overlay = beginOverlay3D(restore);
    const HRESULT hr = m_real->DrawPrimitive(type, fvf, verts, count, flags);
    if (overlay)
    {
        endOverlay3D(restore);
    }
    return hr;
}

HRESULT DeviceProxy::DrawIndexedPrimitive(D3DPRIMITIVETYPE type, DWORD fvf, LPVOID verts, DWORD vertCount,
    LPWORD indices, DWORD indexCount, DWORD flags)
{
    Scope p{TProxy};
    D3DStats::count(CDrawIndexed);
    D3DStats::count(CVerts, vertCount);
    if (fvf & D3DFVF_XYZRHW) D3DStats::count(CDrawTL);
    D3DStats::onDraw(type, fvf, indexCount, true);
    CallLock lock(*this, _ReturnAddress());
    if (batching())
    {
        if (Fvf::pretransformed(fvf))
        {
            return m_batcher->draw(type, fvf, verts, vertCount, indices, indexCount, flags);
        }
        if (m_batcher->drawModel(type, fvf, verts, vertCount, indices, indexCount, flags))
        {
            return D3D_OK;
        }
        D3DStats::count(CModelDirect);
        m_batcher->sync(Batcher::Reason::Direct);
    }
    if (m_ui && verts && Fvf::pretransformed(fvf))
    {
        m_site = _ReturnAddress();
        const void* mapped = nullptr;
        const bool visible = mapToCanvas(fvf, verts, vertCount, mapped);
        if (UiCanvas::tracing())
        {
            traceUiDraw(visible ? "DrawIndexedPrimitive" : "DrawIndexedPrimitive (culled)", vertCount);
        }
        if (!visible)
        {
            return D3D_OK;
        }
        D3DStats::count(CSubmit);
        Scope s{TDraw};
        return m_real->DrawIndexedPrimitive(type, fvf, const_cast<void*>(mapped), vertCount, indices, indexCount, flags);
    }
    if (m_ui)
    {
        noteUiDraw(_ReturnAddress(), "3D DrawIndexedPrimitive (viewport-mapped)");
    }
    D3DStats::count(CSubmit);
    Scope s{TDraw};
    Overlay3D restore;
    const bool overlay = beginOverlay3D(restore);
    const HRESULT hr = m_real->DrawIndexedPrimitive(type, fvf, verts, vertCount, indices, indexCount, flags);
    if (overlay)
    {
        endOverlay3D(restore);
    }
    return hr;
}

HRESULT DeviceProxy::drawQuads(TextureLookup lookup, uint32_t texture0, uint32_t texture1, DWORD fvf, const void* verts,
    DWORD vertCount, const WORD* indices, DWORD indexCount)
{
    CallLock lock(*this, _ReturnAddress());
    if (!batching())
    {
        SetTexture(0, lookup(texture0));
        if (texture1)
        {
            SetTexture(1, lookup(texture1));
        }
        return DrawIndexedPrimitive(D3DPT_TRIANGLELIST, fvf, const_cast<void*>(verts), vertCount,
            const_cast<WORD*>(indices), indexCount, 0);
    }
    // The stage 0 lookup counts as game time, as it did inside the game's flush; the stage 1 lookup (layers only)
    // falls into the proxy time below.
    IDirectDrawSurface7* surface0 = lookup(texture0);
    // What SetTexture and DrawIndexedPrimitive count and record, once.
    Scope p{TProxy};
    D3DStats::count(CSetTexture, texture1 ? 2 : 1);
    D3DStats::count(CDrawIndexed);
    D3DStats::count(CVerts, vertCount);
    D3DStats::count(CDrawTL);
    D3DStats::onDraw(D3DPT_TRIANGLELIST, fvf, indexCount, true);
    m_texture0Width = m_texture0Height = 0;
    if (surface0 != m_texture0)
    {
        m_texture0 = surface0;
        D3DStats::count(CTexSwitch);
        D3DStats::onTexture(surface0);
    }
    m_batcher->setTexture(0, surface0);
    if (texture1)
    {
        m_batcher->setTexture(1, lookup(texture1));
    }
    return m_batcher->drawQuads(fvf, verts, vertCount, indices, indexCount);
}

bool DeviceProxy::drawDirect(DirectDrawFn draw, void* context)
{
    CallLock lock(*this, _ReturnAddress());
    {
        Scope p{TProxy};
        if (batching())
        {
            m_batcher->sync(Batcher::Reason::Direct);
        }
    }
    D3DStats::count(CSubmit);
    Scope s{TDraw};
    return draw(m_real, context);
}

HRESULT DeviceProxy::SetClipStatus(LPD3DCLIPSTATUS status)
{
    CallLock lock(*this, _ReturnAddress());
    if (batching())
    {
        m_batcher->sync();
    }
    return m_real->SetClipStatus(status);
}

HRESULT DeviceProxy::GetClipStatus(LPD3DCLIPSTATUS status)
{
    CallLock lock(*this, _ReturnAddress());
    if (batching())
    {
        m_batcher->sync();
    }
    return m_real->GetClipStatus(status);
}

HRESULT DeviceProxy::DrawPrimitiveStrided(D3DPRIMITIVETYPE type, DWORD fvf, LPD3DDRAWPRIMITIVESTRIDEDDATA data,
    DWORD count, DWORD flags)
{
    Scope p{TProxy};
    D3DStats::count(CDraw);
    D3DStats::count(CVerts, count);
    CallLock lock(*this, _ReturnAddress());
    if (batching())
    {
        if (data && m_batcher->drawModel(type, fvf, *data, count, nullptr, 0, flags))
        {
            return D3D_OK;
        }
        D3DStats::count(CModelDirect);
        m_batcher->sync(Batcher::Reason::Direct);
    }
    if (m_ui)
    {
        noteUiDraw(_ReturnAddress(), "DrawPrimitiveStrided (not mapped)");
    }
    D3DStats::count(CSubmit);
    Scope s{TDraw};
    Overlay3D restore;
    const bool overlay = beginOverlay3D(restore);
    const HRESULT hr = m_real->DrawPrimitiveStrided(type, fvf, data, count, flags);
    if (overlay)
    {
        endOverlay3D(restore);
    }
    return hr;
}

HRESULT DeviceProxy::DrawIndexedPrimitiveStrided(D3DPRIMITIVETYPE type, DWORD fvf, LPD3DDRAWPRIMITIVESTRIDEDDATA data,
    DWORD vertCount, LPWORD indices, DWORD indexCount, DWORD flags)
{
    Scope p{TProxy};
    // Only the lit model meshes (FVF 0x112 / 0x152), not shadows and effect passes (0x142).
    if (TargetGlow::drawing && !m_inGlow && !m_inTint && !m_ui && (fvf == 0x112 || fvf == 0x152))
    {
        return drawGlowing(type, fvf, data, vertCount, indices, indexCount, flags);
    }
    // A tinted or re-textured model (Pets::tintNext, Sacred Gear's creature:set_tint and set_texture). A texture of Sacred Gear's replaces the
    // mesh's texture in stage 0 for this draw; a tint is one more texture stage that multiplies what the engine's stages made by the colour
    // (stage 1 must be unused: a glow effect that uses it is left as it is).
    uint32_t tint = 0, texture = 0;
    if (!m_inTint && (!m_ui || Pets::iconTinting()) && Pets::tinting() && Pets::tintNext(tint, texture))
    {
        IDirectDrawSurface7* replacement = texture ? Pets::resolveTexture(m_real, texture) : nullptr;
        IDirectDrawSurface7* original = nullptr;
        bool swapped = false;
        if (replacement && SUCCEEDED(GetTexture(0, &original)))
        {
            SetTexture(0, replacement);
            swapped = true;
        }
        bool tinted = false;
        DWORD op1 = D3DTOP_DISABLE;
        DWORD op0 = D3DTOP_DISABLE;
        struct Saved
        {
            D3DTEXTURESTAGESTATETYPE type;
            DWORD value;
        } saved[] = {{D3DTSS_COLOROP, 0}, {D3DTSS_COLORARG1, 0}, {D3DTSS_COLORARG2, 0}, {D3DTSS_ALPHAOP, 0}, {D3DTSS_ALPHAARG1, 0}};
        DWORD factor = 0;
        if (tint && SUCCEEDED(GetTextureStageState(1, D3DTSS_COLOROP, &op1)) && op1 == D3DTOP_DISABLE &&
            SUCCEEDED(GetTextureStageState(0, D3DTSS_COLOROP, &op0)) && op0 != D3DTOP_DISABLE)
        {
            for (Saved& sv : saved)
            {
                GetTextureStageState(1, sv.type, &sv.value);
            }
            GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &factor);
            SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, tint);
            SetTextureStageState(1, D3DTSS_COLORARG1, D3DTA_CURRENT);
            SetTextureStageState(1, D3DTSS_COLORARG2, D3DTA_TFACTOR);
            SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_MODULATE);
            SetTextureStageState(1, D3DTSS_ALPHAARG1, D3DTA_CURRENT);
            SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
            tinted = true;
        }
        if (tinted || swapped)
        {
            m_inTint = true;
            const HRESULT hr = DrawIndexedPrimitiveStrided(type, fvf, data, vertCount, indices, indexCount, flags);
            m_inTint = false;
            if (tinted)
            {
                SetTextureStageState(1, D3DTSS_COLOROP, saved[0].value);
                SetTextureStageState(1, D3DTSS_COLORARG1, saved[1].value);
                SetTextureStageState(1, D3DTSS_COLORARG2, saved[2].value);
                SetTextureStageState(1, D3DTSS_ALPHAOP, saved[3].value);
                SetTextureStageState(1, D3DTSS_ALPHAARG1, saved[4].value);
                SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, factor);
            }
            if (swapped)
            {
                SetTexture(0, original);
            }
            if (original)
            {
                original->Release();
            }
            return hr;
        }
        if (original)
        {
            original->Release();
        }
    }
    D3DStats::count(CDrawIndexed);
    D3DStats::count(CVerts, vertCount);
    CallLock lock(*this, _ReturnAddress());
    if (data && GpuSkin::active())
    {
        // Vertices whose skinning was left to the GPU: drawn by the backend's shader once the batcher's recorded state
        // is applied, or skinned on the CPU after all and drawn below.
        auto prepare = [](void* self) {
            auto* proxy = static_cast<DeviceProxy*>(self);
            if (proxy->batching())
            {
                proxy->m_batcher->sync(Batcher::Reason::Direct);
            }
        };
        if (GpuSkin::draw(m_real, !m_ui, prepare, this, type, fvf, *data, vertCount, indices, indexCount))
        {
            D3DStats::count(CSubmit);
            return D3D_OK;
        }
    }
    if (batching())
    {
        if (data && m_batcher->drawModel(type, fvf, *data, vertCount, indices, indexCount, flags))
        {
            return D3D_OK;
        }
        D3DStats::count(CModelDirect);
        m_batcher->sync(Batcher::Reason::Direct);
    }
    if (m_ui)
    {
        noteUiDraw(_ReturnAddress(), "DrawIndexedPrimitiveStrided (not mapped)");
    }
    D3DStats::count(CSubmit);
    Scope s{TDraw};
    Overlay3D restore;
    const bool overlay = beginOverlay3D(restore);
    const HRESULT hr = m_real->DrawIndexedPrimitiveStrided(type, fvf, data, vertCount, indices, indexCount, flags);
    if (overlay)
    {
        endOverlay3D(restore);
    }
    return hr;
}

HRESULT DeviceProxy::drawGlowing(D3DPRIMITIVETYPE type, DWORD fvf, LPD3DDRAWPRIMITIVESTRIDEDDATA data, DWORD vertCount,
    LPWORD indices, DWORD indexCount, DWORD flags)
{
    m_inGlow = true;
    const HRESULT hr = DrawIndexedPrimitiveStrided(type, fvf, data, vertCount, indices, indexCount, flags);

    // The pulse of the game's own hovered objects (ENG 00631B86): a triangle wave between 0.2 and 1.0, 400 ms long.
    const float pulse = std::fabs(0.8f - static_cast<float>(GetTickCount64() % 400) * 0.004f) + 0.2f;
    // Added to the picture: color * (texture + 1), so dark skins light up too.
    const auto channel = [pulse](float v) { return static_cast<DWORD>(v * pulse + 0.5f); };
    const DWORD color = 0xFF000000u | channel(96.0f) << 16 | channel(72.0f) << 8 | channel(40.0f);

    struct Render
    {
        D3DRENDERSTATETYPE type;
        DWORD value, saved;
    } render[] = {{D3DRENDERSTATE_TEXTUREFACTOR, color, 0}, {D3DRENDERSTATE_ALPHABLENDENABLE, TRUE, 0},
        {D3DRENDERSTATE_SRCBLEND, D3DBLEND_ONE, 0}, {D3DRENDERSTATE_DESTBLEND, D3DBLEND_ONE, 0},
        {D3DRENDERSTATE_ZWRITEENABLE, FALSE, 0}, {D3DRENDERSTATE_ZFUNC, D3DCMP_LESSEQUAL, 0},
        {D3DRENDERSTATE_FOGENABLE, FALSE, 0}, {D3DRENDERSTATE_SPECULARENABLE, FALSE, 0}};
    struct Stage
    {
        DWORD stage;
        D3DTEXTURESTAGESTATETYPE type;
        DWORD value, saved;
    } stages[] = {{0, D3DTSS_COLOROP, D3DTOP_MODULATE, 0}, {0, D3DTSS_COLORARG1, D3DTA_TEXTURE, 0},
        {0, D3DTSS_COLORARG2, D3DTA_TFACTOR, 0}, {0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1, 0},
        {0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE, 0}, {1, D3DTSS_COLOROP, D3DTOP_ADD, 0}, {1, D3DTSS_COLORARG1, D3DTA_CURRENT, 0},
        {1, D3DTSS_COLORARG2, D3DTA_TFACTOR, 0}, {1, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1, 0},
        {1, D3DTSS_ALPHAARG1, D3DTA_CURRENT, 0}, {2, D3DTSS_COLOROP, D3DTOP_DISABLE, 0}};
    for (Render& s : render)
    {
        GetRenderState(s.type, &s.saved);
        SetRenderState(s.type, s.value);
    }
    for (Stage& s : stages)
    {
        GetTextureStageState(s.stage, s.type, &s.saved);
        SetTextureStageState(s.stage, s.type, s.value);
    }
    m_inTint = true;    // not counted as a mesh of a tinted model, and not tinted
    DrawIndexedPrimitiveStrided(type, fvf, data, vertCount, indices, indexCount, flags);
    m_inTint = false;
    for (const Stage& s : stages)
    {
        SetTextureStageState(s.stage, s.type, s.saved);
    }
    for (const Render& s : render)
    {
        SetRenderState(s.type, s.saved);
    }
    m_inGlow = false;
    return hr;
}

namespace
{
    bool pretransformedBuffer(LPDIRECT3DVERTEXBUFFER7 vb)
    {
        D3DVERTEXBUFFERDESC desc{};
        desc.dwSize = sizeof(desc);
        return vb && SUCCEEDED(vb->GetVertexBufferDesc(&desc)) && Fvf::pretransformed(desc.dwFVF);
    }
}

HRESULT DeviceProxy::DrawPrimitiveVB(D3DPRIMITIVETYPE type, LPDIRECT3DVERTEXBUFFER7 vb, DWORD start, DWORD count, DWORD flags)
{
    Scope p{TProxy};
    D3DStats::count(CDrawVB);
    D3DStats::count(CVerts, count);
    D3DStats::onDraw(type, 0xFFFFFF, count, false);
    CallLock lock(*this, _ReturnAddress());
    if (batching())
    {
        m_batcher->sync(Batcher::Reason::Direct);
    }
    // Pretransformed vertices in a vertex buffer (Sacred Gear's retained UI meshes) are in screen pixels already: no 3D overlay mapping.
    const bool screen = pretransformedBuffer(vb);
    if (m_ui && !screen)
    {
        noteUiDraw(_ReturnAddress(), "DrawPrimitiveVB (not mapped)");
    }
    D3DStats::count(CSubmit);
    Scope s{TDraw};
    Overlay3D restore;
    const bool overlay = !screen && beginOverlay3D(restore);
    const HRESULT hr = m_real->DrawPrimitiveVB(type, vb, start, count, flags);
    if (overlay)
    {
        endOverlay3D(restore);
    }
    return hr;
}

HRESULT DeviceProxy::DrawIndexedPrimitiveVB(D3DPRIMITIVETYPE type, LPDIRECT3DVERTEXBUFFER7 vb, DWORD start,
    DWORD vertCount, LPWORD indices, DWORD indexCount, DWORD flags)
{
    Scope p{TProxy};
    D3DStats::count(CDrawVB);
    D3DStats::count(CVerts, vertCount);
    D3DStats::onDraw(type, 0xFFFFFF, indexCount, true);
    CallLock lock(*this, _ReturnAddress());
    if (batching())
    {
        m_batcher->sync(Batcher::Reason::Direct);
    }
    if (m_ui)
    {
        noteUiDraw(_ReturnAddress(), "DrawIndexedPrimitiveVB (not mapped)");
    }
    D3DStats::count(CSubmit);
    Scope s{TDraw};
    Overlay3D restore;
    const bool overlay = beginOverlay3D(restore);
    const HRESULT hr = m_real->DrawIndexedPrimitiveVB(type, vb, start, vertCount, indices, indexCount, flags);
    if (overlay)
    {
        endOverlay3D(restore);
    }
    return hr;
}

HRESULT DeviceProxy::ComputeSphereVisibility(LPD3DVECTOR centers, LPD3DVALUE radii, DWORD count, DWORD flags, LPDWORD result)
{
    CallLock lock(*this, _ReturnAddress());
    if (batching())
    {
        m_batcher->sync();      // uses the device's world matrix
    }
    return m_real->ComputeSphereVisibility(centers, radii, count, flags, result);
}

HRESULT DeviceProxy::GetTexture(DWORD stage, LPDIRECTDRAWSURFACE7* texture)
{
    Scope p{TProxy};
    CallLock lock(*this, _ReturnAddress());
    if (batching())
    {
        return m_batcher->getTexture(stage, texture);
    }
    return m_real->GetTexture(stage, texture);
}

HRESULT DeviceProxy::SetTexture(DWORD stage, LPDIRECTDRAWSURFACE7 texture)
{
    Scope p{TProxy};
    D3DStats::count(CSetTexture);
    CallLock lock(*this, _ReturnAddress());
    flushLines();
    if (stage == 0)
    {
        m_texture0Width = m_texture0Height = 0;     // the pointer may name a new texture of another size
    }
    if (stage == 0 && texture != m_texture0)
    {
        m_texture0 = texture;
        D3DStats::count(CTexSwitch);
        D3DStats::onTexture(texture);
    }
    if (batching())
    {
        return m_batcher->setTexture(stage, texture);
    }
    Scope s{TState};
    return m_real->SetTexture(stage, texture);
}

HRESULT DeviceProxy::GetTextureStageState(DWORD stage, D3DTEXTURESTAGESTATETYPE type, LPDWORD value)
{
    Scope p{TProxy};
    CallLock lock(*this, _ReturnAddress());
    // The game's own filter, not the UI's bilinear stand-in: code that saves and restores states around its drawing
    // (Sacred Gear's overlay, the escape menu's Mods button) would otherwise store the stand-in as the game's filter,
    // and the world would be drawn bilinear after the UI pass (soft ground, dark seams around sprites).
    if (stage < 2 && (type == D3DTSS_MAGFILTER || type == D3DTSS_MINFILTER) && value)
    {
        *value = m_filters[stage][type == D3DTSS_MAGFILTER ? 0 : 1];
        return D3D_OK;
    }
    if (batching())
    {
        return m_batcher->getStageState(stage, type, value);
    }
    return m_real->GetTextureStageState(stage, type, value);
}

HRESULT DeviceProxy::SetTextureStageState(DWORD stage, D3DTEXTURESTAGESTATETYPE type, DWORD value)
{
    if (m_lineVerts)
    {
        CallLock lock(*this, _ReturnAddress());
        flushLines();
    }
    Scope p{TProxy};
    D3DStats::count(CStageState);
    D3DStats::onStageState(stage, type, value);
    CallLock lock(*this, _ReturnAddress());
    if (stage < 2 && (type == D3DTSS_MAGFILTER || type == D3DTSS_MINFILTER))
    {
        m_filters[stage][type == D3DTSS_MAGFILTER ? 0 : 1] = value;
        value = m_ui ? uiFilter(value) : worldFilter(value);
    }
    if (batching())
    {
        return m_batcher->setStageState(stage, type, value);
    }
    Scope s{TState};
    return m_real->SetTextureStageState(stage, type, value);
}

HRESULT DeviceProxy::ValidateDevice(LPDWORD passes)
{
    CallLock lock(*this, _ReturnAddress());
    if (batching())
    {
        m_batcher->sync();
    }
    return m_real->ValidateDevice(passes);
}

HRESULT DeviceProxy::ApplyStateBlock(DWORD handle)
{
    CallLock lock(*this, _ReturnAddress());
    forgetTransforms();
    if (!batching())
    {
        return m_real->ApplyStateBlock(handle);
    }
    m_batcher->sync();
    const HRESULT hr = m_real->ApplyStateBlock(handle);
    m_batcher->invalidate();
    return hr;
}

HRESULT DeviceProxy::CaptureStateBlock(DWORD handle)
{
    CallLock lock(*this, _ReturnAddress());
    if (batching())
    {
        m_batcher->sync();
    }
    return m_real->CaptureStateBlock(handle);
}

HRESULT DeviceProxy::DeleteStateBlock(DWORD handle) { return m_real->DeleteStateBlock(handle); }

HRESULT DeviceProxy::CreateStateBlock(D3DSTATEBLOCKTYPE type, LPDWORD handle)
{
    CallLock lock(*this, _ReturnAddress());
    if (batching())
    {
        m_batcher->sync();
    }
    return m_real->CreateStateBlock(type, handle);
}

HRESULT DeviceProxy::Load(LPDIRECTDRAWSURFACE7 dst, LPPOINT dstPoint, LPDIRECTDRAWSURFACE7 src, LPRECT srcRect, DWORD flags)
{
    CallLock lock(*this, _ReturnAddress());
    if (batching())
    {
        m_batcher->sync();      // pending draws may sample the destination
    }
    return m_real->Load(dst, dstPoint, src, srcRect, flags);
}

HRESULT DeviceProxy::LightEnable(DWORD index, BOOL enable)
{
    CallLock lock(*this, _ReturnAddress());
    if (batching())
    {
        return m_batcher->lightEnable(index, enable);
    }
    return m_real->LightEnable(index, enable);
}

HRESULT DeviceProxy::GetLightEnable(DWORD index, BOOL* enable) { return m_real->GetLightEnable(index, enable); }
HRESULT DeviceProxy::SetClipPlane(DWORD index, D3DVALUE* plane)
{
    CallLock lock(*this, _ReturnAddress());
    if (batching())
    {
        m_batcher->beforeModelStateChange();
    }
    return m_real->SetClipPlane(index, plane);
}

HRESULT DeviceProxy::GetClipPlane(DWORD index, D3DVALUE* plane) { return m_real->GetClipPlane(index, plane); }
HRESULT DeviceProxy::GetInfo(DWORD id, LPVOID info, DWORD size) { return m_real->GetInfo(id, info, size); }
