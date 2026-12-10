#include "ddrawrhi/pixel_ops.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <immintrin.h>

#include <algorithm>

namespace DDrawRhi::Pixels
{
    namespace
    {
        const bool g_cpuAvx2 = IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE) != FALSE;
        bool g_avx2 = g_cpuAvx2;

        // fillTransparent's one texel: the 8 neighbors weighted by their alpha (the half-visible count less), the
        // transparent ones not. Only the neighbors visible before the pass count (the ones filled keep alpha 0), so the
        // order the texels are filled in doesn't matter.
        void fillOne(const uint32_t* up, uint32_t* out, const uint32_t* down, uint32_t x, uint32_t width)
        {
            if (out[x] >> 24)
            {
                return;
            }
            uint32_t r = 0, g = 0, b = 0, sum = 0;
            const auto add = [&](uint32_t p) {
                const uint32_t a = p >> 24;
                r += ((p >> 16) & 255) * a;
                g += ((p >> 8) & 255) * a;
                b += (p & 255) * a;
                sum += a;
            };
            for (const uint32_t* line : {up, static_cast<const uint32_t*>(out), down})
            {
                if (!line)
                {
                    continue;
                }
                if (x)
                {
                    add(line[x - 1]);
                }
                if (line != out)
                {
                    add(line[x]);
                }
                if (x + 1 < width)
                {
                    add(line[x + 1]);
                }
            }
            if (sum)
            {
                out[x] = (r / sum) << 16 | (g / sum) << 8 | (b / sum);
            }
        }

        // Four texels from x (1 <= x, x + 4 < width; `up` and `down` may be `out` itself at the image's edge, where
        // `upRow`/`downRow` are 0 and the line doesn't count).
        // Quotients: sums of at most 8 * 255 * 255 over at most 8 * 255; a float division truncated is the integer one
        // (the nearest a quotient comes below a whole number is 1/2040, far more than the division's rounding).
        void fillFour(const uint32_t* up, uint32_t* out, const uint32_t* down, uint32_t x, bool upRow, bool downRow)
        {
            const __m128i zero = _mm_setzero_si128();
            const __m128i center = _mm_loadu_si128(reinterpret_cast<const __m128i*>(out + x));
            const __m128i clear = _mm_cmpeq_epi32(_mm_srli_epi32(center, 24), zero);
            if (!_mm_movemask_epi8(clear))
            {
                return;     // none of the four is transparent
            }
            __m128i n[8];
            int count = 0;
            const auto load = [&](const uint32_t* p) { n[count++] = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p)); };
            if (upRow)
            {
                load(up + x - 1);
                load(up + x);
                load(up + x + 1);
            }
            load(out + x - 1);
            load(out + x + 1);
            if (downRow)
            {
                load(down + x - 1);
                load(down + x);
                load(down + x + 1);
            }
            __m128i any = zero;
            for (int i = 0; i < count; ++i)
            {
                any = _mm_or_si128(any, n[i]);
            }
            // Nothing visible around any of the transparent ones: they stay as they are.
            const __m128i none = _mm_cmpeq_epi32(_mm_srli_epi32(any, 24), zero);
            if (_mm_movemask_epi8(_mm_andnot_si128(none, clear)) == 0)
            {
                return;
            }
            const __m128i low = _mm_set1_epi32(255);
            __m128i r = zero, g = zero, b = zero, sum = zero;
            for (int i = 0; i < count; ++i)
            {
                const __m128i a = _mm_srli_epi32(n[i], 24);
                // Both factors below 256 in each 32-bit lane: pmaddwd is their product.
                r = _mm_add_epi32(r, _mm_madd_epi16(_mm_and_si128(_mm_srli_epi32(n[i], 16), low), a));
                g = _mm_add_epi32(g, _mm_madd_epi16(_mm_and_si128(_mm_srli_epi32(n[i], 8), low), a));
                b = _mm_add_epi32(b, _mm_madd_epi16(_mm_and_si128(n[i], low), a));
                sum = _mm_add_epi32(sum, a);
            }
            const __m128 d = _mm_cvtepi32_ps(sum);
            const auto quotient = [&](__m128i v) { return _mm_cvttps_epi32(_mm_div_ps(_mm_cvtepi32_ps(v), d)); };
            const __m128i value = _mm_or_si128(_mm_or_si128(_mm_slli_epi32(quotient(r), 16), _mm_slli_epi32(quotient(g), 8)), quotient(b));
            // Written where the texel is transparent and something visible is next to it.
            const __m128i write = _mm_andnot_si128(_mm_cmpeq_epi32(sum, zero), clear);
            _mm_storeu_si128(reinterpret_cast<__m128i*>(out + x),
                _mm_or_si128(_mm_and_si128(write, value), _mm_andnot_si128(write, center)));
        }

        // The same eight at a time (1 <= x, x + 8 < width).
        void fillEight(const uint32_t* up, uint32_t* out, const uint32_t* down, uint32_t x, bool upRow, bool downRow)
        {
            const __m256i zero = _mm256_setzero_si256();
            const __m256i center = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(out + x));
            const __m256i clear = _mm256_cmpeq_epi32(_mm256_srli_epi32(center, 24), zero);
            if (_mm256_testz_si256(clear, clear))
            {
                return;
            }
            __m256i n[8];
            int count = 0;
            const auto load = [&](const uint32_t* p) { n[count++] = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p)); };
            if (upRow)
            {
                load(up + x - 1);
                load(up + x);
                load(up + x + 1);
            }
            load(out + x - 1);
            load(out + x + 1);
            if (downRow)
            {
                load(down + x - 1);
                load(down + x);
                load(down + x + 1);
            }
            __m256i any = zero;
            for (int i = 0; i < count; ++i)
            {
                any = _mm256_or_si256(any, n[i]);
            }
            const __m256i none = _mm256_cmpeq_epi32(_mm256_srli_epi32(any, 24), zero);
            if (_mm256_testc_si256(none, clear))     // every transparent one has nothing visible around
            {
                return;
            }
            const __m256i low = _mm256_set1_epi32(255);
            __m256i r = zero, g = zero, b = zero, sum = zero;
            for (int i = 0; i < count; ++i)
            {
                const __m256i a = _mm256_srli_epi32(n[i], 24);
                r = _mm256_add_epi32(r, _mm256_madd_epi16(_mm256_and_si256(_mm256_srli_epi32(n[i], 16), low), a));
                g = _mm256_add_epi32(g, _mm256_madd_epi16(_mm256_and_si256(_mm256_srli_epi32(n[i], 8), low), a));
                b = _mm256_add_epi32(b, _mm256_madd_epi16(_mm256_and_si256(n[i], low), a));
                sum = _mm256_add_epi32(sum, a);
            }
            const __m256 d = _mm256_cvtepi32_ps(sum);
            const auto quotient = [&](__m256i v) { return _mm256_cvttps_epi32(_mm256_div_ps(_mm256_cvtepi32_ps(v), d)); };
            const __m256i value = _mm256_or_si256(_mm256_or_si256(_mm256_slli_epi32(quotient(r), 16), _mm256_slli_epi32(quotient(g), 8)), quotient(b));
            const __m256i write = _mm256_andnot_si256(_mm256_cmpeq_epi32(sum, zero), clear);
            _mm256_storeu_si256(reinterpret_cast<__m256i*>(out + x), _mm256_blendv_epi8(center, value, write));
        }

        // halve's one texel from the four at p and q (two rows, `step` 0 where the image is one texel wide).
        void halveOne(const uint8_t* p, const uint8_t* q, size_t step, uint8_t* dst)
        {
            const uint8_t* const t[4] = {p, p + step, q, q + step};
            uint32_t c[3] = {}, plain[3] = {}, a = 0;
            for (const uint8_t* s : t)
            {
                for (int k = 0; k < 3; ++k)
                {
                    c[k] += s[k] * uint32_t(s[3]);
                    plain[k] += s[k];
                }
                a += s[3];
            }
            for (int k = 0; k < 3; ++k)
            {
                dst[k] = static_cast<uint8_t>(a ? (c[k] + a / 2) / a : (plain[k] + 2) / 4);
            }
            dst[3] = static_cast<uint8_t>((a + 2) / 4);
        }

        // One texel of unequal alphas: c = sum p * a, (c + a/2) / a per color channel, in 32 bits and a float division
        // (c below 2^19 over a up to 1020: truncated, it is the integer quotient).
        uint32_t halveWeighted(__m128i top, __m128i bottom)
        {
            const __m128i zero = _mm_setzero_si128();
            const __m128i rows[2] = {_mm_unpacklo_epi8(top, zero), _mm_unpacklo_epi8(bottom, zero)};     // 2 texels each
            __m128i c = zero, plain = zero;
            for (const __m128i t : rows)
            {
                const __m128i a = _mm_shufflehi_epi16(_mm_shufflelo_epi16(t, 0xFF), 0xFF);
                const __m128i product = _mm_mullo_epi16(t, a);      // at most 65025: exact in 16 bits, unsigned
                c = _mm_add_epi32(c, _mm_add_epi32(_mm_unpacklo_epi16(product, zero), _mm_unpackhi_epi16(product, zero)));
                plain = _mm_add_epi32(plain, _mm_add_epi32(_mm_unpacklo_epi16(t, zero), _mm_unpackhi_epi16(t, zero)));
            }
            const __m128i a = _mm_shuffle_epi32(plain, 0xFF);       // the alphas' sum in every lane, not 0 here
            const __m128i n = _mm_add_epi32(c, _mm_srli_epi32(a, 1));
            const __m128i color = _mm_cvttps_epi32(_mm_div_ps(_mm_cvtepi32_ps(n), _mm_cvtepi32_ps(a)));
            const __m128i alpha = _mm_srli_epi32(_mm_add_epi32(plain, _mm_set1_epi32(2)), 2);
            const __m128i keep = _mm_set_epi32(-1, 0, 0, 0);
            const __m128i v = _mm_or_si128(_mm_andnot_si128(keep, color), _mm_and_si128(keep, alpha));
            return static_cast<uint32_t>(_mm_cvtsi128_si32(_mm_packus_epi16(_mm_packs_epi32(v, v), zero)));
        }

        // The plain means of two 2x2 boxes from four texels of each row: (s + 2) / 4 per channel, as two texels' words.
        __m128i boxMeans(__m128i top, __m128i bottom)
        {
            const __m128i zero = _mm_setzero_si128();
            const __m128i left = _mm_add_epi16(_mm_unpacklo_epi8(top, zero), _mm_unpacklo_epi8(bottom, zero));
            const __m128i right = _mm_add_epi16(_mm_unpackhi_epi8(top, zero), _mm_unpackhi_epi8(bottom, zero));
            const __m128i sum = _mm_add_epi16(_mm_unpacklo_epi64(left, right), _mm_unpackhi_epi64(left, right));
            return _mm_srli_epi16(_mm_add_epi16(sum, _mm_set1_epi16(2)), 2);
        }
    }

    void limitToSse2(bool sse2Only)
    {
        g_avx2 = g_cpuAvx2 && !sse2Only;
    }

    void fillTransparent(uint8_t* dst, uint32_t pitch, uint32_t width, uint32_t height)
    {
        const auto row = [&](uint32_t y) { return reinterpret_cast<uint32_t*>(dst + size_t(pitch) * y); };
        for (uint32_t y = 0; y < height; ++y)
        {
            uint32_t* out = row(y);
            const uint32_t* up = y ? row(y - 1) : nullptr;
            const uint32_t* down = y + 1 < height ? row(y + 1) : nullptr;
            uint32_t x = 0;
            if (width >= 6)
            {
                fillOne(up, out, down, 0, width);
                x = 1;
                if (g_avx2)
                {
                    for (; x + 8 < width; x += 8)
                    {
                        fillEight(up ? up : out, out, down ? down : out, x, up != nullptr, down != nullptr);
                    }
                    _mm256_zeroupper();
                }
                for (; x + 4 < width; x += 4)
                {
                    fillFour(up ? up : out, out, down ? down : out, x, up != nullptr, down != nullptr);
                }
            }
            for (; x < width; ++x)
            {
                fillOne(up, out, down, x, width);
            }
        }
    }

    void halve(const uint8_t* src, uint32_t w, uint32_t h, uint8_t* dst)
    {
        const uint32_t dw = std::max(1u, w >> 1), dh = std::max(1u, h >> 1);
        const size_t step = w > 1 ? 4 : 0, line = size_t(w) * 4;
        for (uint32_t y = 0; y < dh; ++y)
        {
            const uint8_t* p = src + line * (size_t(y) * 2);
            const uint8_t* q = h > 1 ? p + line : p;
            uint8_t* out = dst + size_t(y) * dw * 4;
            uint32_t x = 0;
            // Four texels a step. Where the four alphas of a box are equal (opaque ground, empty parts), the weighted
            // mean is the plain one: v * s + 2v over 4v is (s + 2) / 4.
            if (w > 1)
            {
                for (; x + 4 <= dw; x += 4)
                {
                    const __m128i t0 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p + size_t(x) * 8));
                    const __m128i t1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p + size_t(x) * 8 + 16));
                    const __m128i b0 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(q + size_t(x) * 8));
                    const __m128i b1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(q + size_t(x) * 8 + 16));
                    // Each alpha against its box's first one: the next texel and both below.
                    const auto uneven = [](__m128i t, __m128i b) {
                        const __m128i first = _mm_shuffle_epi32(t, _MM_SHUFFLE(2, 2, 0, 0));
                        return _mm_or_si128(_mm_xor_si128(t, first), _mm_xor_si128(b, first));
                    };
                    const __m128i differ = _mm_or_si128(uneven(t0, b0), uneven(t1, b1));
                    const __m128i same = _mm_cmpeq_epi32(_mm_srli_epi32(differ, 24), _mm_setzero_si128());
                    if (_mm_movemask_epi8(same) == 0xFFFF)
                    {
                        _mm_storeu_si128(reinterpret_cast<__m128i*>(out + size_t(x) * 4), _mm_packus_epi16(boxMeans(t0, b0), boxMeans(t1, b1)));
                        continue;
                    }
                    uint32_t* o = reinterpret_cast<uint32_t*>(out) + x;
                    for (int i = 0; i < 4; ++i)
                    {
                        const __m128i top = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(p + size_t(x + i) * 8));
                        const __m128i bottom = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(q + size_t(x + i) * 8));
                        // All four transparent: the plain mean (the weighted one has nothing to divide by).
                        const __m128i alphas = _mm_srli_epi32(_mm_or_si128(top, bottom), 24);
                        o[i] = (_mm_movemask_epi8(_mm_cmpeq_epi32(alphas, _mm_setzero_si128())) == 0xFFFF)
                            ? static_cast<uint32_t>(_mm_cvtsi128_si32(_mm_packus_epi16(boxMeans(top, bottom), _mm_setzero_si128())))
                            : halveWeighted(top, bottom);
                    }
                }
            }
            for (; x < dw; ++x)
            {
                halveOne(p + size_t(x) * 2 * step, q + size_t(x) * 2 * step, step, out + size_t(x) * 4);
            }
        }
    }

    void alphaBits(const uint8_t* bgra, uint32_t count, uint32_t x, uint64_t* bits)
    {
        uint32_t i = 0;
        const __m128i zero = _mm_setzero_si128();
        for (; i + 16 <= count; i += 16)
        {
            const __m128i* p = reinterpret_cast<const __m128i*>(bgra + size_t(i) * 4);
            const __m128i a = _mm_packs_epi32(_mm_srli_epi32(_mm_loadu_si128(p), 24), _mm_srli_epi32(_mm_loadu_si128(p + 1), 24));
            const __m128i b = _mm_packs_epi32(_mm_srli_epi32(_mm_loadu_si128(p + 2), 24), _mm_srli_epi32(_mm_loadu_si128(p + 3), 24));
            const uint64_t set = ~_mm_movemask_epi8(_mm_cmpeq_epi8(_mm_packus_epi16(a, b), zero)) & 0xFFFFu;
            const uint32_t at = x + i, shift = at & 63;
            uint64_t& low = bits[at >> 6];
            low = (low & ~(uint64_t(0xFFFF) << shift)) | set << shift;
            if (shift > 48)
            {
                uint64_t& high = bits[(at >> 6) + 1];
                high = (high & ~(uint64_t(0xFFFF) >> (64 - shift))) | set >> (64 - shift);
            }
        }
        Reference::alphaBits(bgra + size_t(i) * 4, count - i, x + i, bits);
    }

    namespace Reference
    {
        void fillTransparent(uint8_t* dst, uint32_t pitch, uint32_t width, uint32_t height)
        {
            const auto row = [&](uint32_t y) { return reinterpret_cast<uint32_t*>(dst + size_t(pitch) * y); };
            for (uint32_t y = 0; y < height; ++y)
            {
                for (uint32_t x = 0; x < width; ++x)
                {
                    fillOne(y ? row(y - 1) : nullptr, row(y), y + 1 < height ? row(y + 1) : nullptr, x, width);
                }
            }
        }

        void halve(const uint8_t* src, uint32_t w, uint32_t h, uint8_t* dst)
        {
            const uint32_t dw = std::max(1u, w >> 1), dh = std::max(1u, h >> 1);
            for (uint32_t y = 0; y < dh; ++y)
            {
                for (uint32_t x = 0; x < dw; ++x)
                {
                    const uint8_t* p = src + (size_t(std::min(y * 2, h - 1)) * w + std::min(x * 2, w - 1)) * 4;
                    const uint8_t* q = src + (size_t(std::min(y * 2 + 1, h - 1)) * w + std::min(x * 2, w - 1)) * 4;
                    halveOne(p, q, w > 1 ? 4 : 0, dst + (size_t(y) * dw + x) * 4);
                }
            }
        }

        void alphaBits(const uint8_t* bgra, uint32_t count, uint32_t x, uint64_t* bits)
        {
            for (uint32_t i = 0; i < count; ++i)
            {
                const uint32_t at = x + i;
                const uint64_t bit = uint64_t(1) << (at & 63);
                if (bgra[size_t(i) * 4 + 3])
                {
                    bits[at >> 6] |= bit;
                }
                else
                {
                    bits[at >> 6] &= ~bit;
                }
            }
        }
    }
}
