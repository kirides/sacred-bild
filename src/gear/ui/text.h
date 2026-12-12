#pragma once
#include <cstdint>
#include <string>

struct IDirect3DDevice7;

// Mod text in a vector font, rasterized for the screen's pixels: the UI's layout is drawn scaled to the screen
// (SacredBild's canvas), so text in the game's bitmap fonts comes out stretched and soft. Here each font is rasterized
// (GDI, grayscale antialiasing) at its size times the canvas scale into glyph atlases, and every glyph is drawn 1:1 on
// the screen's pixel grid. Sizes and positions stay in layout units.
namespace Text
{
    enum Flags : uint32_t
    {
        Bold = 1,
        Italic = 2,
        Shadow = 4,     // a 1-pixel dark shadow down and right
        Outline = 8,    // a 1-pixel dark outline
    };

    struct Style
    {
        std::wstring face;          // empty: the default UI face
        float size = 13.0f;         // the em height in layout units
        uint32_t flags = 0;
    };

    // Screen pixels per layout unit and where layout (0, 0) lies on the screen, for the frame the caller draws in.
    // Without SacredBild 1, 0, 0.
    struct Placement
    {
        float scale = 1.0f, originX = 0.0f, originY = 0.0f;

        float toLayoutX(float px) const { return (px - originX) / scale; }
        float toLayoutY(float py) const { return (py - originY) / scale; }
        float toScreenX(float x) const { return x * scale + originX; }
        float toScreenY(float y) const { return y * scale + originY; }
    };

    // The widest line and the lines' height, in layout units, at the canvas scale `scale`. Any thread.
    bool measure(const Style& style, const std::wstring& text, float scale, float& width, float& height);

    // A copy of the text drawn under it (a shadow, an outline): offset in screen pixels, in its own color. One layout
    // serves the text and its copies.
    struct Under
    {
        int dx, dy;
        uint32_t color;
    };

    // A white opaque spot in a glyph atlas page: untextured quads sampled there batch with the glyphs. The page's
    // surface and the spot's texture coordinates; nullptr when no page could be made. Render thread; like draw,
    // `flush` draws what names the old pages before they are released.
    void* whiteTexel(IDirect3DDevice7* device, float& u, float& v);

    // Draws `text` with its top-left at (x, y); a width > 0 aligns each line in it (0 left, 1 center, 2 right); a
    // height > 0 places the lines in it (valign 0 top, 1 middle: the capitals centred, 2 bottom); valign 3: y is the
    // first line's baseline.
    // Render thread. Hands each glyph to `emit` as a quad (a strip of 4 vertices) of its page's surface; `flush` draws
    // what was emitted before the pages are packed anew.
    using EmitFn = void (*)(void* ctx, void* surface, const void* strip);
    using FlushFn = void (*)(void* ctx);
    void draw(IDirect3DDevice7* device, const Placement& placement, const Style& style, const std::wstring& text,
              float x, float y, float width, float height, int align, int valign, uint32_t color,
              EmitFn emit, FlushFn flush, void* ctx, const Under* under = nullptr, int underCount = 0);

    // A clip rectangle (layout units) for the glyphs the calling thread draws; nullptr: none. Glyphs are cut at it,
    // their texture coordinates with them.
    void setClip(const float* rect);
    // Cuts the quad (x0, y0)-(x1, y1) with texture coordinates (u0, v0)-(u1, v1) to `clip` (x, y, w, h); false if
    // nothing is left.
    bool clipQuad(const float* clip, float& x0, float& y0, float& x1, float& y1, float& u0, float& v0, float& u1, float& v1);

    // Snaps a layout coordinate to the screen's pixel grid.
    inline float snap(float screen) { return static_cast<float>(static_cast<int>(screen + (screen >= 0 ? 0.5f : -0.5f))); }
    inline float snapX(const Placement& p, float x) { return p.toLayoutX(snap(p.toScreenX(x))); }
    inline float snapY(const Placement& p, float y) { return p.toLayoutY(snap(p.toScreenY(y))); }
}
