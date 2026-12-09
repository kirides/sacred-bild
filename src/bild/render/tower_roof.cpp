#include "tower_roof.h"
#include "engine/sacred_addr.h"
#include "log.h"
#include "patch.h"

#include <cstdint>
#include <cstring>

namespace
{
    using namespace Sacred;

    // A sprite quad of a frame (mixed.pak), relative to the static object's position at zoom 1.
    struct Quad
    {
        uint32_t texture;
        float right, bottom, left, top, u0, v0, u1, v1;
    };
    static_assert(sizeof(Quad) == 36);

    // The frame's record: the quad count and 12 bytes the draw passes don't read.
    struct Frame
    {
        uint32_t count;
        uint32_t rest[3];
    };
    static_assert(sizeof(Frame) == 16);

    // The placeholder items, the roof piece standing at the same spot (items = frame indices), and how far below the
    // placeholder's position the room's pictures begin: the roof is drawn down to there.
    struct Piece
    {
        uint32_t placeholder, roof;
        float cut;
    };
    constexpr Piece kPieces[] = {
        {24728, 28602, 764.0f},  // MTURM_0U1_01
        {24729, 28603, 134.0f},  // MTURM_0U1_02
        {24730, 28604, 400.0f},  // MTURM_0U1_03
        {24731, 28605, 400.0f},  // MTURM_0U1_04
        {24732, 28606, 346.0f},  // MTURM_0U1_05
    };
    constexpr uint32_t kMaxQuads = 64;

    struct Cut
    {
        Frame frame;
        Quad quads[kMaxQuads];
    };
    Cut g_cut[std::size(kPieces)];

    using FrameFn = Frame*(__fastcall*)(void* frames, void* edx, uint32_t index);
    using QuadsFn = Quad*(__fastcall*)(void* frames, void* edx, uint32_t index);
    FrameFn g_frame = nullptr;
    QuadsFn g_quads = nullptr;

    int piece(uint32_t index)
    {
        if (index - kPieces[0].placeholder >= std::size(kPieces))
        {
            return -1;
        }
        return static_cast<int>(index - kPieces[0].placeholder);
    }

    // The roof frame's quads above the cut; false: no such frame (the placeholder stays).
    bool build(void* frames, int i)
    {
        const Piece& p = kPieces[i];
        const Frame* frame = g_frame(frames, nullptr, p.roof);
        const Quad* quads = g_quads(frames, nullptr, p.roof);
        if (!frame || !quads || frame->count > kMaxQuads)
        {
            return false;
        }
        Cut& cut = g_cut[i];
        cut.frame = *frame;
        cut.frame.count = 0;
        for (uint32_t n = 0; n < frame->count; ++n)
        {
            Quad q = quads[n];
            if (q.top >= p.cut)
            {
                continue;
            }
            if (q.bottom > p.cut)
            {
                q.v1 = q.v0 + (q.v1 - q.v0) * (p.cut - q.top) / (q.bottom - q.top);
                q.bottom = p.cut;
            }
            cut.quads[cut.frame.count++] = q;
        }
        return true;
    }

    Frame* __fastcall frameDetour(void* frames, void* edx, uint32_t index)
    {
        const int i = piece(index);
        return i >= 0 && build(frames, i) ? &g_cut[i].frame : g_frame(frames, edx, index);
    }

    Quad* __fastcall quadsDetour(void* frames, void* edx, uint32_t index)
    {
        const int i = piece(index);
        return i >= 0 && build(frames, i) ? g_cut[i].quads : g_quads(frames, edx, index);
    }

    uintptr_t callTarget(uintptr_t at) { return at + 5 + *reinterpret_cast<const int32_t*>(at + 1); }
}

void TowerRoof::install()
{
    const uintptr_t s = Addr::objects2StaticSprite;
    if (!s)
    {
        return;
    }
    // The calls of the frame and quad lookups in objects2's static-object code.
    if (!Patch::verify(s + 0x125, {0xE8}) || !Patch::verify(s + 0x13F, {0xE8}))
    {
        LOG("Tower roof: the static objects' code is not the expected one");
        return;
    }
    if (Patch::hook(g_frame, callTarget(s + 0x125), &frameDetour, "mixed.pak frame"))
    {
        Patch::hook(g_quads, callTarget(s + 0x13F), &quadsDetour, "mixed.pak frame quads");
    }
}
