// Per-pixel work on BGRA8 images done on the CPU as textures come in: SSE2, and AVX2 where the CPU has it. Each gives
// exactly the bytes of its plain C++ reference (tools/test/simdtest compares them).
#pragma once

#include <cstdint>

namespace DDrawRhi::Pixels
{
    // Fully transparent texels take the color of their visible neighbors. The game's sprites keep white (or any color)
    // under alpha 0; bilinear filtering blends that into the edge of what is visible once a texel no longer lands on a
    // pixel center (zoomed): a light line along cutouts (a wall ending where the piece below begins). Alpha stays:
    // nothing that was hidden shows, only the color blended in at the edges changes.
    void fillTransparent(uint8_t* dst, uint32_t pitch, uint32_t width, uint32_t height);

    // The next mip level (max(1, w / 2) x max(1, h / 2), rows packed) of a BGRA8 image: 2x2 boxes weighted by alpha (a
    // transparent texel's color, often black, doesn't darken the edge of what is opaque next to it; the blend masks'
    // alpha stays a plain mean).
    void halve(const uint8_t* src, uint32_t w, uint32_t h, uint8_t* dst);

    // Bits x .. x + count - 1 of a row of bits (64 a word): set where the texel's alpha isn't 0.
    void alphaBits(const uint8_t* bgra, uint32_t count, uint32_t x, uint64_t* bits);

    // The same in plain C++, for the test. Which instruction set the functions above use: 0 SSE2, 1 AVX2 (the test
    // lowers it).
    namespace Reference
    {
        void fillTransparent(uint8_t* dst, uint32_t pitch, uint32_t width, uint32_t height);
        void halve(const uint8_t* src, uint32_t w, uint32_t h, uint8_t* dst);
        void alphaBits(const uint8_t* bgra, uint32_t count, uint32_t x, uint64_t* bits);
    }
    void limitToSse2(bool sse2Only);
}
