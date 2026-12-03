#pragma once
#include "bindings.h"
#include "gamepad.h"

#include <cstdint>

namespace d9
{
    struct IDirect3DDevice9Ex;
}

namespace nvrhi
{
    class ITexture;
}

// Controller button prompts drawn over the game: icons of the pad's buttons (in the labels of its maker, from the
// atlas tools/re/gen_prompts.py builds into src/bild/controller/prompts.png) at screen positions, all in one draw call right
// before the frame is presented (SacredBild's own backends, Direct3D 9 and NVRHI). The presenting thread collects a frame's prompts after
// presenting it (Controller), the next present draws them.
namespace Prompts
{
    // Besides Gamepad::Button: the sticks themselves (moved, not clicked).
    constexpr uint32_t LeftStick = 1u << 16;
    constexpr uint32_t RightStick = 1u << 17;

    // Starts a frame's prompts, in the labels of `style`.
    void begin(Gamepad::Style style);
    // A binding's icons (modifier, "+", button) `size` pixels high, placed so that (x, y) lies at (ax, ay) of their
    // bounds (0, 0 top-left, 1, 1 bottom-right); `alpha` 0..1. Returns their width, 0 for an empty binding.
    float add(Bindings::Binding binding, float x, float y, float size, float ax, float ay, float alpha = 1.0f);
    // A binding stacked upright (modifier on top, "+", button), centered on x with its bottom at y; for slots too
    // close together for side by side.
    void addStacked(Bindings::Binding binding, float x, float bottom, float size, float alpha = 1.0f);
    // Plain shapes in the same draw call (aim reticle, radial menu); `color` is straight 0xAARRGGBB.
    void triangle(float x0, float y0, float x1, float y1, float x2, float y2, uint32_t color);
    // An elliptic ring around (x, y): radii rx, ry at the middle of the `thickness` wide line.
    void ring(float x, float y, float rx, float ry, float thickness, uint32_t color);
    // A line of text (printable ASCII), centered on (x, y), `size` pixels high.
    void text(const char* line, float x, float y, float size, uint32_t color);
    // How wide add would draw `binding`.
    float width(Bindings::Binding binding, float size);
    // Hands the frame's prompts to the next present.
    void end();

    // The overlay: draws the latest prompts (unless they are stale) into the current render target.
    void draw(d9::IDirect3DDevice9Ex* device, float width, float height);
    // The same on the NVRHI backend, into `target` (DDrawRhi::Context lock held).
    void drawRhi(nvrhi::ITexture* target);
    bool pending();

    // The 64x64 icon of one button (a Gamepad::Button bit) in the labels of `style`, as 4096 premultiplied ARGB pixels
    // (any thread; decodes the atlas on first use). False if there is no such icon.
    bool glyph(Gamepad::Style style, uint32_t button, uint32_t* pixels);
}
