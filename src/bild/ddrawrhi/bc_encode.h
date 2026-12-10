#pragma once
#include <cstdint>

// [Render] GroundCompression: BC1 and BC2 blocks made on the CPU from BGRA8 images (the ground's sheet arrays).
namespace DDrawRhi::Bc
{
    // How much alpha an image has: none (all 255), only 0 or 255, or levels in between.
    enum class Alpha
    {
        Opaque,
        Binary,
        Graded,
    };
    Alpha classify(const uint8_t* bgra, uint32_t texels);

    // The blocks of a BGRA8 image (rows of `w` texels; w and h are padded up to 4 by repeating the last column and
    // row), block rows one after another: BC1 8 bytes a block (`binary`: texels with alpha < 128 transparent), BC2 16.
    void encodeBc1(const uint8_t* bgra, uint32_t w, uint32_t h, uint8_t* out, bool binary);
    void encodeBc2(const uint8_t* bgra, uint32_t w, uint32_t h, uint8_t* out);
}
