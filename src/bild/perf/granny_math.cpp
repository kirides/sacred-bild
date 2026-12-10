#include "granny_math.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <emmintrin.h>

#include <cstring>

namespace GrannySimd::Math
{
    const Routine kFindBone{"granny bone name search", 0x07cf0,
        "8B 44 24 08 53 55 56 57 8B F9 C7 00 00 00 00 00 32 DB 8B 47 10 33 F6 85 C0 76"};
    const Routine kDeformMatrices{"granny deform matrices", 0x1e7be,
        "D9 46 0C D8 48 08 D9 40 04 D8 0E 83 C0 0C 83 C1 0C 4F DE C1 D9 40 F4 D8 4E F4"};
    const Routine kLocalFromParts{"granny local transform", 0x21250,
        "83 EC 50 8B 54 24 54 53 55 8B 6C 24 60 56 8B CA 8D 45 0C 57 8B 30 89 31"};
    const Routine kCompose{"granny transform composition", 0x20990,
        "D9 01 D9 41 04 D9 41 08 D9 41 0C 8B 44 24 04 83 EC 24 D9 C1 D8 48 04"};
    const Routine kBlend{"granny control blend", 0x20e10,
        "83 EC 7C 53 55 8B E9 8B 9C 24 88 00 00 00 56 57 D9 45 0C D9 45 10 D9 45 14"};

    namespace
    {
        template <class T>
        T read(const void* p)
        {
            T v;
            std::memcpy(&v, p, sizeof(v));
            return v;
        }

        // Three floats, the fourth lane zero; never reads past them.
        __forceinline __m128 load3(const float* p)
        {
            const __m128 xy = _mm_castpd_ps(_mm_load_sd(reinterpret_cast<const double*>(p)));
            return _mm_movelh_ps(xy, _mm_load_ss(p + 2));
        }

        __forceinline void store3(float* p, __m128 v)
        {
            _mm_store_sd(reinterpret_cast<double*>(p), _mm_castps_pd(v));
            _mm_store_ss(p + 2, _mm_movehl_ps(v, v));
        }

        template <int N0, int N1, int N2>
        __forceinline __m128 lanes(__m128 v0, __m128 v1, __m128 v2)
        {
            // Lane i from the vector number Ni.
            const __m128 take1 = _mm_castsi128_ps(_mm_set_epi32(0, N2 == 1 ? -1 : 0, N1 == 1 ? -1 : 0, N0 == 1 ? -1 : 0));
            const __m128 take2 = _mm_castsi128_ps(_mm_set_epi32(0, N2 == 2 ? -1 : 0, N1 == 2 ? -1 : 0, N0 == 2 ? -1 : 0));
            const __m128 not0 = _mm_or_ps(take1, take2);
            return _mm_or_ps(_mm_andnot_ps(not0, v0), _mm_or_ps(_mm_and_ps(take1, v1), _mm_and_ps(take2, v2)));
        }

        // t0 + t1 + t2 per lane, lane i adding the term number Li last.
        template <int L0, int L1, int L2>
        __forceinline __m128 sum3(__m128 t0, __m128 t1, __m128 t2)
        {
            if constexpr (L0 == L1 && L1 == L2)
            {
                if constexpr (L0 == 0)
                {
                    return _mm_add_ps(_mm_add_ps(t1, t2), t0);
                }
                else if constexpr (L0 == 1)
                {
                    return _mm_add_ps(_mm_add_ps(t0, t2), t1);
                }
                else
                {
                    return _mm_add_ps(_mm_add_ps(t0, t1), t2);
                }
            }
            else
            {
                const __m128 first = lanes<L0, L1, L2>(_mm_add_ps(t1, t2), _mm_add_ps(t0, t2), _mm_add_ps(t0, t1));
                return _mm_add_ps(first, lanes<L0, L1, L2>(t0, t1, t2));
            }
        }

        // c = a * b (row major 3x3); in column j the product with b's row Lj is added last. c may be a or b.
        template <int L0, int L1, int L2>
        __forceinline void mul(const float* a, const float* b, float* c)
        {
            const __m128 b0 = load3(b), b1 = load3(b + 3), b2 = load3(b + 6);
            __m128 rows[3];
            for (int k = 0; k < 3; ++k)
            {
                rows[k] = sum3<L0, L1, L2>(_mm_mul_ps(_mm_set1_ps(a[3 * k]), b0), _mm_mul_ps(_mm_set1_ps(a[3 * k + 1]), b1),
                    _mm_mul_ps(_mm_set1_ps(a[3 * k + 2]), b2));
            }
            for (int k = 0; k < 3; ++k)
            {
                store3(c + 3 * k, rows[k]);
            }
        }

        // c = transpose(a) * b.
        template <int L0, int L1, int L2>
        __forceinline void mulTransposed(const float* a, const float* b, float* c)
        {
            const float transposed[9] = {a[0], a[3], a[6], a[1], a[4], a[7], a[2], a[5], a[8]};
            mul<L0, L1, L2>(transposed, b, c);
        }

        // m * v, each component (m2 v2 + m1 v1) + m0 v0.
        __forceinline __m128 transform(const float* m, const float* v)
        {
            const __m128 c0 = _mm_set_ps(0, m[6], m[3], m[0]);
            const __m128 c1 = _mm_set_ps(0, m[7], m[4], m[1]);
            const __m128 c2 = _mm_set_ps(0, m[8], m[5], m[2]);
            return sum3<0, 0, 0>(_mm_mul_ps(c0, _mm_set1_ps(v[0])), _mm_mul_ps(c1, _mm_set1_ps(v[1])),
                _mm_mul_ps(c2, _mm_set1_ps(v[2])));
        }

        __forceinline void quatMatrix(const float* q, float* r)
        {
            const float x = q[0], y = q[1], z = q[2], w = q[3];
            const float xx = x * x, yy = y * y, zz = z * z;
            const float xy = y * x, xz = x * z, yz = y * z, xw = x * w, yw = y * w, zw = w * z;
            r[0] = 1.0f - ((zz + yy) + (zz + yy));
            r[1] = (xy - zw) + (xy - zw);
            r[2] = (yw + xz) + (yw + xz);
            r[3] = (zw + xy) + (zw + xy);
            r[4] = 1.0f - ((zz + xx) + (zz + xx));
            r[5] = (yz - xw) + (yz - xw);
            r[6] = (xz - yw) + (xz - yw);
            r[7] = (xw + yz) + (xw + yz);
            r[8] = 1.0f - ((yy + xx) + (yy + xx));
        }

    }

    bool __fastcall findBone(const uint8_t* skeleton, void*, const char* name, int32_t* index)
    {
        *index = 0;
        const uint32_t count = read<uint32_t>(skeleton + 0x10);
        const uint8_t* bone = read<const uint8_t*>(skeleton + 0x18);
        const char* wanted = name ? name : "";
        for (uint32_t i = 0; i < count; ++i, bone += 300)
        {
            const char* candidate = read<const char*>(read<const uint8_t*>(bone) + 8);
            if (!candidate)
            {
                candidate = "";
            }
            if (std::strcmp(candidate, wanted) == 0)
            {
                *index = static_cast<int32_t>(i);
                return true;
            }
        }
        return false;
    }

    void __cdecl localFromParts(float* out, const float* src)
    {
        float q[4] = {src[3], src[4], src[5], src[6]};
        const float s = (3.0f - (((q[0] * q[0] + q[1] * q[1]) + q[2] * q[2]) + q[3] * q[3])) * 0.5f;
        for (float& c : q)
        {
            c *= s;
        }
        float rotation[9], matrix[9];
        quatMatrix(q, rotation);
        mul<2, 2, 2>(rotation, src + 7, matrix);
        const float t[3] = {src[0], src[1], src[2]};
        std::memcpy(out, q, sizeof(q));
        std::memcpy(out + 4, t, sizeof(t));
        std::memcpy(out + 7, matrix, sizeof(matrix));
    }

    void __fastcall compose(float* self, void*, const float* parent)
    {
        {
            const float a0 = self[0], a1 = self[1], a2 = self[2], a3 = self[3];
            const float b0 = parent[0], b1 = parent[1], b2 = parent[2], b3 = parent[3];
            self[0] = ((a2 * b1 - a1 * b2) + a3 * b0) + a0 * b3;
            self[1] = ((a0 * b2 - a2 * b0) + a3 * b1) + a1 * b3;
            self[2] = ((a1 * b0 - a0 * b1) + a3 * b2) + a2 * b3;
            self[3] = a3 * b3 - ((a2 * b2 + a1 * b1) + a0 * b0);
        }

        const float* pm = parent + 7;
        float t[3];
        store3(t, transform(pm, self + 4));
        for (int k = 0; k < 3; ++k)
        {
            self[4 + k] = parent[4 + k] + t[k];
        }
        mul<0, 0, 2>(pm, self + 7, self + 7);
    }

    void __fastcall blend(float* accumulated, void*, const float* control)
    {
        float* t = accumulated;
        float* q = accumulated + 3;
        float* m = accumulated + 7;
        const float* controlQ = control + 3;
        const float* controlM = control + 7;

        // The same product as in compose(), its terms added in another order.
        const float a0 = q[0], a1 = q[1], a2 = q[2], a3 = q[3];
        const float b0 = controlQ[0], b1 = controlQ[1], b2 = controlQ[2], b3 = controlQ[3];
        const float composed[4] = {
            ((a2 * b1 - a1 * b2) + a0 * b3) + a3 * b0,
            ((a0 * b2 - a2 * b0) + a1 * b3) + a3 * b1,
            ((a1 * b0 - a0 * b1) + a2 * b3) + a3 * b2,
            a3 * b3 - ((a0 * b0 + a2 * b2) + a1 * b1),
        };
        // The original adds the squares from the last component down here.
        const float s = (3.0f - (((composed[3] * composed[3] + composed[2] * composed[2]) + composed[1] * composed[1])
            + composed[0] * composed[0])) * 0.5f;
        for (int k = 0; k < 4; ++k)
        {
            q[k] = composed[k] * s;
        }

        float controlRotation[9], rotation[9], rotated[9];
        quatMatrix(controlQ, controlRotation);
        quatMatrix(q, rotation);
        mul<0, 0, 2>(rotation, m, rotated);               // rotation * m
        mul<2, 1, 0>(controlM, rotated, m);               // control's matrix * that
        mulTransposed<2, 1, 0>(rotation, m, rotated);     // back by the new rotation
        std::memcpy(m, rotated, sizeof(rotated));

        float v[3];
        store3(v, transform(controlM, t));
        float w[3];
        store3(w, transform(controlRotation, v));
        for (int k = 0; k < 3; ++k)
        {
            t[k] = control[k] + w[k];
        }
    }

    void __cdecl deformMatrix(const uint8_t* bone, uint8_t* binding)
    {
        const float* world = reinterpret_cast<const float*>(bone + 0x1C);            // bone state + 0x108
        const float* bind = reinterpret_cast<const float*>(binding - 0x0C);          // binding + 0x20
        const float* point = reinterpret_cast<const float*>(binding - 0x18);         // binding + 0x14
        float* matrix = reinterpret_cast<float*>(binding + 0x20);                    // binding + 0x4C
        float* translation = reinterpret_cast<float*>(binding + 0x44);               // binding + 0x70

        mul<0, 1, 0>(world, bind, matrix);
        const __m128 offset = transform(matrix, point);
        store3(translation, _mm_add_ps(load3(reinterpret_cast<const float*>(bone + 0x10)), offset));
    }

    namespace
    {
        void* g_afterMatrices = nullptr;

        // At 0x1e7be: edx = bone state + 0xEC, esi = binding + 0x2C, the x87 stack empty. eax, ecx and edx are not read
        // again; edi, ebp and the flags are set as the replaced block leaves them.
        __declspec(naked) void matrixStub()
        {
            __asm
            {
                push esi
                push edx
                call deformMatrix
                add esp, 8
                lea edi, [esi + 0x44]
                mov ebp, [esp + 0x28]
                test ebp, ebp
                jmp dword ptr [g_afterMatrices]
            }
        }
    }

    bool patchDeformMatrices(uint8_t* site)
    {
        constexpr uint8_t kFirst[6] = {0xD9, 0x46, 0x0C, 0xD8, 0x48, 0x08};   // fld [esi + 0xC]; fmul [eax + 8]
        uint8_t* after = site + (0x1e86b - 0x1e7be);
        if (std::memcmp(site, kFirst, sizeof(kFirst)) != 0 || after[0] != 0x74 || after[1] != 0x4E)
        {
            return false;
        }
        uint8_t jump[6] = {0xE9, 0, 0, 0, 0, 0x90};
        const int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&matrixStub)
            - reinterpret_cast<uintptr_t>(site + 5));
        std::memcpy(jump + 1, &rel, sizeof(rel));
        DWORD protect = 0;
        if (!VirtualProtect(site, sizeof(jump), PAGE_EXECUTE_READWRITE, &protect))
        {
            return false;
        }
        g_afterMatrices = after;
        std::memcpy(site, jump, sizeof(jump));
        VirtualProtect(site, sizeof(jump), protect, &protect);
        FlushInstructionCache(GetCurrentProcess(), site, sizeof(jump));
        return true;
    }
}
