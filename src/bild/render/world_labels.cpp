#include "world_labels.h"
#include "display/resolution.h"
#include "engine/sacred_addr.h"
#include "log.h"
#include "patch.h"
#include "sacred/world.h"
#include "settings/config/ui.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

namespace
{
    using namespace Sacred;

    decltype(Addr::cWorldView_drawOverheadLabels)::Ptr g_orig = nullptr;

    thread_local bool t_active = false;
    thread_local bool t_anchored = false;
    thread_local float t_anchorX = 0.0f, t_anchorY = 0.0f;
    thread_local std::vector<uint8_t> t_buffer;

    float factor()
    {
        if (Config::ui.labelScale > 0.0f)
        {
            return std::clamp(Config::ui.labelScale, 1.0f, 8.0f);
        }
        return std::clamp(static_cast<float>(Resolution::height()) / 1080.0f, 1.0f, 8.0f);
    }

    void __fastcall hookLabels(cWorldView* self, void* edx, IDirect3DDevice7* device)
    {
        const bool outer = !t_active;
        t_active = outer && factor() > 1.001f;
        t_anchored = false;
        g_orig(self, edx, device);
        if (outer)
        {
            t_active = false;
        }
    }
}

void WorldLabels::install()
{
    if (!Addr::cWorldView_drawOverheadLabels)
    {
        return;
    }
    Patch::hook(g_orig, Addr::cWorldView_drawOverheadLabels, &hookLabels, "cWorldView::drawOverheadLabels");
    LOG("WorldLabels: scale {:.2f}", factor());
}

bool WorldLabels::active()
{
    return t_active;
}

const void* WorldLabels::scale(const void* verts, DWORD count, DWORD stride, bool textured)
{
    if (!t_active || !verts || count == 0 || stride < 8)
    {
        return verts;
    }
    t_buffer.resize(size_t(stride) * count);
    std::memcpy(t_buffer.data(), verts, t_buffer.size());
    float minX = 1e30f, maxX = -1e30f, maxY = -1e30f;
    for (DWORD i = 0; i < count; ++i)
    {
        const auto* p = reinterpret_cast<const float*>(t_buffer.data() + size_t(i) * stride);
        minX = std::min(minX, p[0]);
        maxX = std::max(maxX, p[0]);
        maxY = std::max(maxY, p[1]);
    }
    if (!textured || !t_anchored)
    {
        t_anchorX = (minX + maxX) * 0.5f;
        t_anchorY = maxY;
        t_anchored = true;
    }
    const float s = factor();
    for (DWORD i = 0; i < count; ++i)
    {
        auto* p = reinterpret_cast<float*>(t_buffer.data() + size_t(i) * stride);
        p[0] = t_anchorX + (p[0] - t_anchorX) * s;
        p[1] = t_anchorY + (p[1] - t_anchorY) * s;
    }
    return t_buffer.data();
}
