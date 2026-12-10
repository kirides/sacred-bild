// The SIMD pixel work of src/bild/ddrawrhi/pixel_ops.cpp against its plain C++: the same bytes for every size, alignment
// and alpha pattern, with and without AVX2. Exit code 0 = passed. `simdtest bench` also times them.
#include "ddrawrhi/pixel_ops.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

namespace Pixels = DDrawRhi::Pixels;

namespace
{
    std::mt19937 g_random(1);

    // Texels with alpha in runs (as sprites have): clear, opaque, or any value; `kind` 0..3 sets the mix.
    void fill(std::vector<uint8_t>& v, int kind)
    {
        uint32_t run = 0, alpha = 0;
        for (size_t i = 0; i + 4 <= v.size(); i += 4)
        {
            if (!run)
            {
                run = 1 + g_random() % (kind == 3 ? 40 : 6);
                const uint32_t what = g_random() % 10;
                alpha = kind == 0 ? g_random() % 256 : kind == 1 ? (what < 5 ? 0 : 255) : what < 4 ? 0 : what < 7 ? 255 : g_random() % 256;
            }
            --run;
            const uint32_t color = g_random();
            std::memcpy(&v[i], &color, 3);
            v[i + 3] = static_cast<uint8_t>(alpha);
        }
    }

    bool check(uint32_t w, uint32_t h, int kind)
    {
        // A pitch wider than the row now and then; the padding must stay.
        const uint32_t pitch = (w + (g_random() % 3)) * 4;
        std::vector<uint8_t> image(size_t(pitch) * h);
        fill(image, kind);
        std::vector<uint8_t> want = image, got = image;
        Pixels::Reference::fillTransparent(want.data(), pitch, w, h);
        Pixels::fillTransparent(got.data(), pitch, w, h);
        if (want != got)
        {
            std::printf("fillTransparent differs: %ux%u kind %d\n", w, h, kind);
            return false;
        }
        std::vector<uint8_t> packed(size_t(w) * h * 4);
        fill(packed, kind);
        const size_t half = size_t(std::max(1u, w / 2)) * std::max(1u, h / 2) * 4;
        std::vector<uint8_t> a(half, 1), b(half, 2);
        Pixels::Reference::halve(packed.data(), w, h, a.data());
        Pixels::halve(packed.data(), w, h, b.data());
        if (a != b)
        {
            std::printf("halve differs: %ux%u kind %d\n", w, h, kind);
            return false;
        }
        const uint32_t x = g_random() % 130;
        std::vector<uint64_t> wantBits((x + w) / 64 + 2), gotBits;
        for (uint64_t& v : wantBits)
        {
            v = (uint64_t(g_random()) << 32) | g_random();
        }
        gotBits = wantBits;
        Pixels::Reference::alphaBits(packed.data(), w, x, wantBits.data());
        Pixels::alphaBits(packed.data(), w, x, gotBits.data());
        if (wantBits != gotBits)
        {
            std::printf("alphaBits differs: %u texels at %u, kind %d\n", w, x, kind);
            return false;
        }
        return true;
    }

    double now()
    {
        LARGE_INTEGER f, c;
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&c);
        return c.QuadPart * 1000.0 / f.QuadPart;
    }

    void bench()
    {
        constexpr uint32_t size = 256;
        const char* kinds[] = {"any alpha", "cutout", "mixed", "mixed, long runs"};
        for (int kind = 0; kind < 4; ++kind)
        {
            std::vector<uint8_t> image(size * size * 4), out(size * size * 4), copy;
            fill(image, kind);
            const auto time = [&](const char* name, auto&& fn) {
                double best = 1e18;
                for (int run = 0; run < 7; ++run)
                {
                    const double a = now();
                    for (int i = 0; i < 20; ++i)
                    {
                        fn();
                    }
                    best = std::min(best, (now() - a) / 20);
                }
                std::printf("  %-28s %7.1f us\n", name, best * 1000);
            };
            std::printf("256x256, %s:\n", kinds[kind]);
            time("fillTransparent plain", [&] { copy = image; Pixels::Reference::fillTransparent(copy.data(), size * 4, size, size); });
            Pixels::limitToSse2(true);
            time("fillTransparent SSE2", [&] { copy = image; Pixels::fillTransparent(copy.data(), size * 4, size, size); });
            Pixels::limitToSse2(false);
            time("fillTransparent AVX2", [&] { copy = image; Pixels::fillTransparent(copy.data(), size * 4, size, size); });
            time("halve plain", [&] { Pixels::Reference::halve(image.data(), size, size, out.data()); });
            time("halve SSE2", [&] { Pixels::halve(image.data(), size, size, out.data()); });
            std::vector<uint64_t> bits(size / 64 * size + 2);
            time("alphaBits plain", [&] { for (uint32_t y = 0; y < size; ++y) Pixels::Reference::alphaBits(&image[size_t(y) * size * 4], size, 0, &bits[y * 4]); });
            time("alphaBits SSE2", [&] { for (uint32_t y = 0; y < size; ++y) Pixels::alphaBits(&image[size_t(y) * size * 4], size, 0, &bits[y * 4]); });
        }
    }
}

int main(int argc, char** argv)
{
    int checks = 0;
    for (int pass = 0; pass < 2; ++pass)
    {
        Pixels::limitToSse2(pass == 1);
        for (uint32_t w = 1; w <= 40; ++w)
        {
            for (uint32_t h : {1u, 2u, 3u, 5u, 8u, 17u})
            {
                for (int kind = 0; kind < 4; ++kind, ++checks)
                {
                    if (!check(w, h, kind))
                    {
                        return 1;
                    }
                }
            }
        }
        for (int i = 0; i < 300; ++i, ++checks)
        {
            if (!check(1 + g_random() % 520, 1 + g_random() % 300, i % 4))
            {
                return 1;
            }
        }
    }
    Pixels::limitToSse2(false);
    std::printf("simdtest: %d images, all the same as the plain code\n", checks);
    if (argc > 1)
    {
        bench();
    }
    return 0;
}
