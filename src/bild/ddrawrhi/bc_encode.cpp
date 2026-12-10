#include "ddrawrhi/bc_encode.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <execution>
#include <immintrin.h>
#include <windows.h>
#include <numeric>
#include <vector>

namespace DDrawRhi::Bc
{
    namespace
    {
        struct Rgb
        {
            float r, g, b;
        };

        uint16_t to565(const Rgb& c)
        {
            const auto q = [](float v, int max) { return static_cast<uint16_t>(std::clamp(static_cast<int>(v * max / 255.0f + 0.5f), 0, max)); };
            return static_cast<uint16_t>(q(c.r, 31) << 11 | q(c.g, 63) << 5 | q(c.b, 31));
        }

        Rgb from565(uint16_t c)
        {
            const int r = c >> 11, g = (c >> 5) & 63, b = c & 31;
            return {float(r << 3 | r >> 2), float(g << 2 | g >> 4), float(b << 3 | b >> 2)};
        }

        float distance(const Rgb& a, const Rgb& b)
        {
            const float dr = a.r - b.r, dg = a.g - b.g, db = a.b - b.b;
            return dr * dr * 0.299f + dg * dg * 0.587f + db * db * 0.114f;     // weighted as the eye sees
        }

        // The palette as the hardware makes it (4 colors, or 3 and transparent).
        void palette(uint16_t c0, uint16_t c1, bool four, Rgb out[4])
        {
            out[0] = from565(c0);
            out[1] = from565(c1);
            if (four)
            {
                out[2] = {(2 * out[0].r + out[1].r) / 3, (2 * out[0].g + out[1].g) / 3, (2 * out[0].b + out[1].b) / 3};
                out[3] = {(out[0].r + 2 * out[1].r) / 3, (out[0].g + 2 * out[1].g) / 3, (out[0].b + 2 * out[1].b) / 3};
            }
            else
            {
                out[2] = {(out[0].r + out[1].r) / 2, (out[0].g + out[1].g) / 2, (out[0].b + out[1].b) / 2};
                out[3] = {0, 0, 0};
            }
        }

        // Indices for the texels in `use` (the others get 3: transparent in 3-color mode); the summed error. Four
        // texels at a time (SSE2) with distance()'s own operations in its order, so the choice and the sum are the same
        // as one by one (this is most of the encoder's time).
        float indices(const Rgb px[16], uint32_t use, const Rgb pal[4], bool four, uint32_t& bits)
        {
            bits = 0;
            float error = 0;
            const int count = four ? 4 : 3;
            for (int i = 0; i < 16; i += 4)
            {
                // Four {r, g, b} in a row, apart again.
                const __m128 a = _mm_loadu_ps(&px[i].r);        // r0 g0 b0 r1
                const __m128 b = _mm_loadu_ps(&px[i + 1].g);    // g1 b1 r2 g2
                const __m128 c = _mm_loadu_ps(&px[i + 2].b);    // b2 r3 g3 b3
                const __m128 r = _mm_shuffle_ps(a, _mm_shuffle_ps(b, c, _MM_SHUFFLE(1, 1, 2, 2)), _MM_SHUFFLE(2, 0, 3, 0));
                const __m128 g = _mm_shuffle_ps(_mm_shuffle_ps(a, b, _MM_SHUFFLE(0, 0, 1, 1)), _mm_shuffle_ps(b, c, _MM_SHUFFLE(2, 2, 3, 3)),
                    _MM_SHUFFLE(2, 0, 2, 0));
                const __m128 bl = _mm_shuffle_ps(_mm_shuffle_ps(a, b, _MM_SHUFFLE(1, 1, 2, 2)), c, _MM_SHUFFLE(3, 0, 2, 0));
                __m128 best = _mm_set1_ps(1e30f);
                __m128i which = _mm_set1_epi32(3);
                for (int k = 0; k < count; ++k)
                {
                    const __m128 dr = _mm_sub_ps(r, _mm_set1_ps(pal[k].r)), dg = _mm_sub_ps(g, _mm_set1_ps(pal[k].g)),
                        db = _mm_sub_ps(bl, _mm_set1_ps(pal[k].b));
                    const __m128 e = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_mul_ps(dr, dr), _mm_set1_ps(0.299f)),
                        _mm_mul_ps(_mm_mul_ps(dg, dg), _mm_set1_ps(0.587f))), _mm_mul_ps(_mm_mul_ps(db, db), _mm_set1_ps(0.114f)));
                    const __m128 nearer = _mm_cmplt_ps(e, best);
                    best = _mm_or_ps(_mm_and_ps(nearer, e), _mm_andnot_ps(nearer, best));
                    which = _mm_or_si128(_mm_and_si128(_mm_castps_si128(nearer), _mm_set1_epi32(k)),
                        _mm_andnot_si128(_mm_castps_si128(nearer), which));
                }
                alignas(16) float d[4];
                alignas(16) uint32_t w[4];
                _mm_store_ps(d, best);
                _mm_store_si128(reinterpret_cast<__m128i*>(w), which);
                for (int j = 0; j < 4; ++j)
                {
                    const bool used = (use & (1u << (i + j))) != 0;
                    if (used)
                    {
                        error += d[j];
                    }
                    bits |= (used ? w[j] : 3u) << (2 * (i + j));
                }
            }
            return error;
        }

        // Endpoints (as colors) from the principal axis of the used texels: the two extremes along it.
        void endpoints(const Rgb px[16], uint32_t use, Rgb& hi, Rgb& lo)
        {
            Rgb mean = {0, 0, 0};
            int n = 0;
            Rgb mn = {255, 255, 255}, mx = {0, 0, 0};
            for (int i = 0; i < 16; ++i)
            {
                if (use & (1u << i))
                {
                    mean.r += px[i].r;
                    mean.g += px[i].g;
                    mean.b += px[i].b;
                    mn = {std::min(mn.r, px[i].r), std::min(mn.g, px[i].g), std::min(mn.b, px[i].b)};
                    mx = {std::max(mx.r, px[i].r), std::max(mx.g, px[i].g), std::max(mx.b, px[i].b)};
                    ++n;
                }
            }
            mean = {mean.r / n, mean.g / n, mean.b / n};
            float cov[6] = {};
            for (int i = 0; i < 16; ++i)
            {
                if (use & (1u << i))
                {
                    const float r = px[i].r - mean.r, g = px[i].g - mean.g, b = px[i].b - mean.b;
                    cov[0] += r * r;
                    cov[1] += r * g;
                    cov[2] += r * b;
                    cov[3] += g * g;
                    cov[4] += g * b;
                    cov[5] += b * b;
                }
            }
            Rgb axis = {mx.r - mn.r, mx.g - mn.g, mx.b - mn.b};
            for (int it = 0; it < 4; ++it)
            {
                const Rgb next = {cov[0] * axis.r + cov[1] * axis.g + cov[2] * axis.b, cov[1] * axis.r + cov[3] * axis.g + cov[4] * axis.b,
                    cov[2] * axis.r + cov[4] * axis.g + cov[5] * axis.b};
                const float len = std::max({std::fabs(next.r), std::fabs(next.g), std::fabs(next.b)});
                if (len < 1e-6f)
                {
                    break;
                }
                axis = {next.r / len, next.g / len, next.b / len};
            }
            float pmin = 1e30f, pmax = -1e30f;
            for (int i = 0; i < 16; ++i)
            {
                if (use & (1u << i))
                {
                    const float p = px[i].r * axis.r + px[i].g * axis.g + px[i].b * axis.b;
                    if (p < pmin)
                    {
                        pmin = p;
                        lo = px[i];
                    }
                    if (p > pmax)
                    {
                        pmax = p;
                        hi = px[i];
                    }
                }
            }
        }

        // Least squares endpoints for the indices chosen (four-color weights); false if they can't be solved.
        bool refine(const Rgb px[16], uint32_t use, uint32_t bits, bool four, Rgb& a, Rgb& b)
        {
            static const float w4[4] = {1.0f, 0.0f, 2.0f / 3.0f, 1.0f / 3.0f};
            static const float w3[4] = {1.0f, 0.0f, 0.5f, 0.0f};
            const float* w = four ? w4 : w3;
            float aa = 0, bb = 0, ab = 0;
            Rgb ax = {0, 0, 0}, bx = {0, 0, 0};
            for (int i = 0; i < 16; ++i)
            {
                const uint32_t k = (bits >> (2 * i)) & 3;
                if (!(use & (1u << i)) || (!four && k == 3))
                {
                    continue;
                }
                const float s = w[k], t = 1.0f - s;
                aa += s * s;
                bb += t * t;
                ab += s * t;
                ax = {ax.r + s * px[i].r, ax.g + s * px[i].g, ax.b + s * px[i].b};
                bx = {bx.r + t * px[i].r, bx.g + t * px[i].g, bx.b + t * px[i].b};
            }
            const float det = aa * bb - ab * ab;
            if (std::fabs(det) < 1e-6f)
            {
                return false;
            }
            const float f = 1.0f / det;
            a = {(ax.r * bb - bx.r * ab) * f, (ax.g * bb - bx.g * ab) * f, (ax.b * bb - bx.b * ab) * f};
            b = {(bx.r * aa - ax.r * ab) * f, (bx.g * aa - ax.g * ab) * f, (bx.b * aa - ax.b * ab) * f};
            return true;
        }

        // A color block (8 bytes). `use`: texels that count (the rest transparent, 3-color mode, unless `forceFour`).
        void colorBlock(const Rgb px[16], uint32_t use, bool forceFour, uint8_t* out)
        {
            const bool four = forceFour || use == 0xFFFF;
            uint16_t c0 = 0, c1 = 0;
            uint32_t bits = 0;
            if (!use)
            {
                c0 = 0;
                c1 = 0xFFFF;    // 3-color mode, all transparent
                bits = 0xFFFFFFFF;
            }
            else
            {
                Rgb hi = {}, lo = {};
                endpoints(px, use, hi, lo);
                float bestError = 1e30f;
                for (int pass = 0; pass < 2; ++pass)
                {
                    uint16_t e0 = to565(hi), e1 = to565(lo);
                    if (four ? e0 < e1 : e0 > e1)
                    {
                        std::swap(e0, e1);
                    }
                    if (four && e0 == e1 && !forceFour)
                    {
                        // One color: 4-color mode needs c0 > c1; the second endpoint one step lower, index 0 only.
                        if (e0 > 0)
                        {
                            e1 = static_cast<uint16_t>(e0 - 1);
                        }
                        else
                        {
                            e0 = 1;
                        }
                    }
                    Rgb pal[4];
                    palette(e0, e1, four, pal);
                    uint32_t b = 0;
                    const float error = indices(px, use, pal, four, b);
                    if (error < bestError)
                    {
                        bestError = error;
                        c0 = e0;
                        c1 = e1;
                        bits = b;
                    }
                    if (error == 0 || !refine(px, use, b, four, hi, lo))
                    {
                        break;
                    }
                }
            }
            out[0] = static_cast<uint8_t>(c0);
            out[1] = static_cast<uint8_t>(c0 >> 8);
            out[2] = static_cast<uint8_t>(c1);
            out[3] = static_cast<uint8_t>(c1 >> 8);
            std::memcpy(out + 4, &bits, 4);
        }

        // Texel (x, y) of the 4x4 block at (bx, by), the image's last column and row repeated past its edge.
        const uint8_t* texel(const uint8_t* bgra, uint32_t w, uint32_t h, uint32_t x, uint32_t y)
        {
            return bgra + (size_t(std::min(y, h - 1)) * w + std::min(x, w - 1)) * 4;
        }
    }

    namespace
    {
        // Eight texels a step: stops at the first alpha that is neither 0 nor 255, else notes any 0.
        Alpha classifyAvx2(const uint8_t* bgra, uint32_t texels, uint32_t& done)
        {
            const __m256i mask = _mm256_set1_epi32(int(0xFF000000u));
            __m256i not255 = _mm256_setzero_si256();
            uint32_t i = 0;
            for (; i + 8 <= texels; i += 8)
            {
                const __m256i a = _mm256_and_si256(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(bgra + size_t(i) * 4)), mask);
                const __m256i full = _mm256_cmpeq_epi32(a, mask), none = _mm256_cmpeq_epi32(a, _mm256_setzero_si256());
                if (_mm256_movemask_epi8(_mm256_or_si256(full, none)) != -1)
                {
                    done = texels;
                    return Alpha::Graded;
                }
                not255 = _mm256_or_si256(not255, none);
            }
            done = i;
            return _mm256_testz_si256(not255, not255) ? Alpha::Opaque : Alpha::Binary;
        }

        Alpha classifySse2(const uint8_t* bgra, uint32_t texels, uint32_t& done)
        {
            const __m128i mask = _mm_set1_epi32(int(0xFF000000u));
            __m128i not255 = _mm_setzero_si128();
            uint32_t i = 0;
            for (; i + 4 <= texels; i += 4)
            {
                const __m128i a = _mm_and_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(bgra + size_t(i) * 4)), mask);
                const __m128i full = _mm_cmpeq_epi32(a, mask), none = _mm_cmpeq_epi32(a, _mm_setzero_si128());
                if (_mm_movemask_epi8(_mm_or_si128(full, none)) != 0xFFFF)
                {
                    done = texels;
                    return Alpha::Graded;
                }
                not255 = _mm_or_si128(not255, none);
            }
            done = i;
            return _mm_movemask_epi8(not255) ? Alpha::Binary : Alpha::Opaque;
        }

        const bool g_avx2 = IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE) != FALSE;
    }

    Alpha classify(const uint8_t* bgra, uint32_t texels)
    {
        // Eight texels at a time with AVX2, else four with SSE2; the tail one by one.
        uint32_t i = 0;
        Alpha a = g_avx2 ? classifyAvx2(bgra, texels, i) : classifySse2(bgra, texels, i);
        if (a == Alpha::Graded)
        {
            return a;
        }
        for (; i < texels; ++i)
        {
            const uint8_t v = bgra[i * 4 + 3];
            if (v != 255)
            {
                if (v != 0)
                {
                    return Alpha::Graded;
                }
                a = Alpha::Binary;
            }
        }
        return a;
    }

    namespace
    {
        // Block rows on several threads (the ground's sheets come in while the frame waits).
        template <class Fn>
        void rows(uint32_t h, Fn&& fn)
        {
            const uint32_t n = (h + 3) / 4;
            if (n < 4)
            {
                for (uint32_t r = 0; r < n; ++r)
                {
                    fn(r);
                }
                return;
            }
            thread_local std::vector<uint32_t> index;
            index.resize(n);
            std::iota(index.begin(), index.end(), 0u);
            std::for_each(std::execution::par, index.begin(), index.end(), fn);
        }
    }

    void encodeBc1(const uint8_t* bgra, uint32_t w, uint32_t h, uint8_t* blocks, bool binary)
    {
        const uint32_t bw = (w + 3) / 4;
        rows(h, [&](uint32_t row) {
            const uint32_t by = row * 4;
            uint8_t* out = blocks + size_t(row) * bw * 8;
            for (uint32_t bx = 0; bx < w; bx += 4, out += 8)
            {
                Rgb px[16];
                uint32_t use = 0;
                for (uint32_t i = 0; i < 16; ++i)
                {
                    const uint8_t* p = texel(bgra, w, h, bx + (i & 3), by + (i >> 2));
                    px[i] = {float(p[2]), float(p[1]), float(p[0])};
                    use |= (!binary || p[3] >= 128) ? 1u << i : 0u;
                }
                colorBlock(px, use, false, out);
            }
        });
    }

    void encodeBc2(const uint8_t* bgra, uint32_t w, uint32_t h, uint8_t* blocks)
    {
        const uint32_t bw = (w + 3) / 4;
        rows(h, [&](uint32_t row) {
            const uint32_t by = row * 4;
            uint8_t* out = blocks + size_t(row) * bw * 16;
            for (uint32_t bx = 0; bx < w; bx += 4, out += 16)
            {
                Rgb px[16];
                uint64_t alpha = 0;
                for (uint32_t i = 0; i < 16; ++i)
                {
                    const uint8_t* p = texel(bgra, w, h, bx + (i & 3), by + (i >> 2));
                    px[i] = {float(p[2]), float(p[1]), float(p[0])};
                    alpha |= uint64_t((p[3] * 15u + 127u) / 255u) << (4 * i);
                }
                std::memcpy(out, &alpha, 8);
                colorBlock(px, 0xFFFF, true, out + 8);  // BC2's colors are always the 4-color kind
            }
        });
    }
}
