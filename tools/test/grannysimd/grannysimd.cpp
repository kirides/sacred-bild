// Compares src/bild/perf/granny_math with the code it replaces in the real granny.dll, on made up data in the same
// memory layouts, with the x87 at 24-bit precision (results must be bit-identical) and at 53-bit (largest difference
// reported). `grannysimd <granny.dll> [bench]`; exit code 0 = passed.
#include "perf/granny_math.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <float.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

namespace Math = GrannySimd::Math;

namespace
{
    using FindBoneFn = bool(__fastcall*)(const uint8_t*, void*, const char*, int32_t*);
    using LocalFn = void(__cdecl*)(float*, const float*);
    using PairFn = void(__fastcall*)(float*, void*, const float*);
    using DeformFn = void(__fastcall*)(uint8_t*, void*, void*, uint32_t*, uint32_t, uint32_t*, uint32_t, uint32_t);

    constexpr uint32_t kDeformRva = 0x1e660;
    constexpr int kCases = 100000;
    constexpr int kBones = 90;

    int g_failures = 0;
    std::mt19937 g_random(1234);

    float uniform(float range)
    {
        return std::uniform_real_distribution<float>(-range, range)(g_random);
    }

    void precision(unsigned int bits)
    {
        unsigned int current = 0;
        _controlfp_s(&current, bits == 24 ? _PC_24 : _PC_53, _MCW_PC);
    }

    // A local transform as the originals get it: translation, a roughly unit quaternion, a matrix near a rotation.
    void parts(float* p)
    {
        for (int i = 0; i < 3; ++i)
        {
            p[i] = uniform(100.0f);
        }
        float length = 0;
        for (int i = 3; i < 7; ++i)
        {
            p[i] = uniform(1.0f);
            length += p[i] * p[i];
        }
        const float scale = (1.0f + uniform(0.01f)) / std::sqrt(length);
        for (int i = 3; i < 7; ++i)
        {
            p[i] *= scale;
        }
        for (int i = 7; i < 16; ++i)
        {
            p[i] = uniform(1.0f);
        }
    }

    // {quat, translation, matrix}
    void transformState(float* s)
    {
        float p[16];
        parts(p);
        std::memcpy(s, p + 3, 4 * sizeof(float));
        std::memcpy(s + 4, p, 3 * sizeof(float));
        std::memcpy(s + 7, p + 7, 9 * sizeof(float));
    }

    struct Difference
    {
        int differing = 0;
        float largest = 0;

        void add(const float* a, const float* b, size_t count)
        {
            if (std::memcmp(a, b, count * sizeof(float)) == 0)
            {
                return;
            }
            ++differing;
            for (size_t i = 0; i < count; ++i)
            {
                largest = std::max(largest, std::fabs(a[i] - b[i]) / std::max(1.0f, std::fabs(a[i])));
            }
        }

        void report(const char* name, unsigned int bits, int cases)
        {
            std::printf("  %-18s x87 %2u-bit: %6d of %d differ, largest relative difference %g\n", name, bits, differing,
                cases, largest);
            // At 24 bits nothing may differ; above that only rounding.
            if (bits == 24 ? differing != 0 : largest > 1e-4f)
            {
                ++g_failures;
            }
        }
    };

    template <class Fn>
    double nanoseconds(int calls, Fn&& fn)
    {
        LARGE_INTEGER frequency, start, end;
        QueryPerformanceFrequency(&frequency);
        double best = 1e30;
        for (int run = 0; run < 5; ++run)
        {
            QueryPerformanceCounter(&start);
            for (int i = 0; i < calls; ++i)
            {
                fn(i);
            }
            QueryPerformanceCounter(&end);
            best = std::min(best, 1e9 * (end.QuadPart - start.QuadPart) / frequency.QuadPart / calls);
        }
        return best;
    }

    void timing(const char* name, double original, double replacement)
    {
        std::printf("  %-18s %8.1f ns -> %7.1f ns  (%.1fx)\n", name, original, replacement, original / replacement);
    }

    // ---- bone name search ----

    struct Skeleton
    {
        std::vector<std::string> names;
        std::vector<std::vector<uint8_t>> definitions;
        std::vector<uint8_t> bones = std::vector<uint8_t>(kBones * 300);
        uint8_t header[0x20] = {};

        Skeleton()
        {
            const char* stems[] = {"Bip01", "Bip01 L ", "Bip01 R ", "bip01 ", "Dummy", ""};
            const char* ends[] = {"UpperArm", "Forearm", "Hand", "Finger0", "Finger01", "Spine", "spine", "Head", "", "Pelvis"};
            for (int i = 0; i < kBones; ++i)
            {
                names.push_back(std::string(stems[g_random() % 6]) + ends[g_random() % 10] + (i % 3 ? std::to_string(i) : ""));
            }
            for (int i = 0; i < kBones; ++i)
            {
                definitions.emplace_back(16);
                const char* name = i == 7 ? nullptr : names[i].c_str();
                std::memcpy(definitions[i].data() + 8, &name, sizeof(name));
                const uint8_t* definition = definitions[i].data();
                std::memcpy(bones.data() + i * 300, &definition, sizeof(definition));
            }
            const uint32_t count = kBones;
            const uint8_t* first = bones.data();
            std::memcpy(header + 0x10, &count, sizeof(count));
            std::memcpy(header + 0x18, &first, sizeof(first));
        }
    };

    void testFindBone(FindBoneFn original, bool bench)
    {
        Skeleton skeleton;
        std::vector<std::string> queries = skeleton.names;
        for (const std::string& name : skeleton.names)
        {
            std::string upper = name;
            if (!upper.empty())
            {
                upper[0] = static_cast<char>(toupper(upper[0]) == upper[0] ? tolower(upper[0]) : toupper(upper[0]));
            }
            queries.push_back(upper);
            queries.push_back(name + "x");
            queries.push_back(name.substr(0, name.size() / 2));
        }
        queries.push_back("not a bone");
        queries.push_back("");

        int differing = 0, found = 0;
        auto compare = [&](const char* query)
        {
            int32_t a = -1, b = -1;
            const bool x = original(skeleton.header, nullptr, query, &a);
            const bool y = Math::findBone(skeleton.header, nullptr, query, &b);
            differing += x != y || a != b;
            found += x;
        };
        for (const std::string& query : queries)
        {
            compare(query.c_str());
        }
        compare(nullptr);
        std::printf("  %-18s %6d of %zu differ (%d found)\n", "bone name search", differing, queries.size() + 1, found);
        g_failures += differing != 0;

        if (bench)
        {
            int32_t index;
            const int calls = 200000;
            const double a = nanoseconds(calls, [&](int i) { original(skeleton.header, nullptr, skeleton.names[i % kBones].c_str(), &index); });
            const double b = nanoseconds(calls, [&](int i) { Math::findBone(skeleton.header, nullptr, skeleton.names[i % kBones].c_str(), &index); });
            timing("bone name search", a, b);
        }
    }

    // ---- local transform, composition, control blend ----

    void testLocal(LocalFn original, unsigned int bits)
    {
        Difference difference;
        for (int i = 0; i < kCases; ++i)
        {
            float src[16], a[16], b[16];
            parts(src);
            original(a, src);
            Math::localFromParts(b, src);
            difference.add(a, b, 16);
        }
        difference.report("local transform", bits, kCases);
    }

    void testPair(const char* name, PairFn original, PairFn replacement, bool secondIsState, unsigned int bits)
    {
        Difference difference;
        for (int i = 0; i < kCases; ++i)
        {
            float first[16], second[16];
            if (secondIsState)
            {
                transformState(first);
                transformState(second);
            }
            else
            {
                parts(first);
                parts(second);
            }
            float a[16], b[16];
            std::memcpy(a, first, sizeof(a));
            std::memcpy(b, first, sizeof(b));
            original(a, nullptr, second);
            replacement(b, nullptr, second);
            difference.add(a, b, 16);
        }
        difference.report(name, bits, kCases);
    }

    void benchPair(const char* name, PairFn original, PairFn replacement, bool secondIsState)
    {
        std::vector<float> data(256 * 32);
        for (int i = 0; i < 256; ++i)
        {
            secondIsState ? transformState(&data[i * 32]) : parts(&data[i * 32]);
            secondIsState ? transformState(&data[i * 32 + 16]) : parts(&data[i * 32 + 16]);
        }
        float work[16];
        auto run = [&](PairFn fn)
        {
            return nanoseconds(500000, [&](int i)
            {
                std::memcpy(work, &data[(i & 255) * 32], sizeof(work));
                fn(work, nullptr, &data[(i & 255) * 32 + 16]);
            });
        };
        const double a = run(original);
        timing(name, a, run(replacement));
    }

    // ---- the deform routine's matrix block ----

    struct Mesh
    {
        static constexpr int kBindings = 4096;
        std::vector<uint8_t> bindings = std::vector<uint8_t>(kBindings * 0x7C);
        std::vector<uint8_t> bones = std::vector<uint8_t>(kBindings * 300);
        std::vector<int32_t> indices = std::vector<int32_t>(kBindings);
        uint8_t skeleton[0x20] = {};
        uint8_t mesh[0x80] = {};
        uint8_t instance[0x20] = {};

        static void put(uint8_t* at, const void* value, size_t size = 4)
        {
            std::memcpy(at, value, size);
        }

        Mesh()
        {
            for (int i = 0; i < kBindings; ++i)
            {
                indices[i] = kBindings - 1 - i;
                float binding[0x7C / 4];
                for (float& f : binding)
                {
                    f = uniform(2.0f);
                }
                std::memcpy(&bindings[i * 0x7C], binding, 0x7C);
                float bone[300 / 4];
                for (float& f : bone)
                {
                    f = uniform(2.0f);
                }
                std::memcpy(&bones[i * 300], bone, 300);
            }
            const uint32_t count = kBindings;
            const uint8_t* firstBinding = bindings.data();
            const uint8_t* firstBone = bones.data();
            const int32_t* firstIndex = indices.data();
            const uint8_t* skeletonAddress = skeleton;
            put(mesh + 0x0C, &count);
            put(mesh + 0x14, &firstBinding);
            put(skeleton + 0x18, &firstBone);
            put(instance, &skeletonAddress);
            put(instance + 0x10, &firstIndex);
        }

        void run(DeformFn deform, uint32_t bindingCount = kBindings)
        {
            put(mesh + 0x0C, &bindingCount);
            uint32_t positions[2] = {}, normals[2] = {};
            deform(mesh, nullptr, instance, positions, 0, normals, 0, 0);
        }
    };

    void benchDeform(DeformFn deform, Mesh& mesh, double& result)
    {
        result = nanoseconds(5000, [&](int) { mesh.run(deform, 80); }) / 80;
    }
}

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        std::printf("usage: grannysimd <granny.dll> [bench]\n");
        return 2;
    }
    const bool bench = argc > 2 && std::strcmp(argv[2], "bench") == 0;
    auto* base = reinterpret_cast<uint8_t*>(LoadLibraryA(argv[1]));
    if (!base)
    {
        std::printf("cannot load %s (%lu)\n", argv[1], GetLastError());
        return 2;
    }
    for (const Math::Routine* r : {&Math::kFindBone, &Math::kDeformMatrices, &Math::kLocalFromParts, &Math::kCompose, &Math::kBlend})
    {
        // The signature's bytes are at the address the tests call.
        const char* p = r->pattern;
        for (const uint8_t* code = base + r->rva; *p; ++code, p += p[2] ? 3 : 2)
        {
            if (std::strtoul(std::string(p, 2).c_str(), nullptr, 16) != *code)
            {
                std::printf("%s: not at granny.dll + %x\n", r->name, r->rva);
                return 1;
            }
        }
    }
    const auto findBone = reinterpret_cast<FindBoneFn>(base + Math::kFindBone.rva);
    const auto local = reinterpret_cast<LocalFn>(base + Math::kLocalFromParts.rva);
    const auto compose = reinterpret_cast<PairFn>(base + Math::kCompose.rva);
    const auto blend = reinterpret_cast<PairFn>(base + Math::kBlend.rva);
    const auto deform = reinterpret_cast<DeformFn>(base + kDeformRva);

    testFindBone(findBone, bench);

    Mesh mesh;
    const std::vector<uint8_t> input = mesh.bindings;
    std::vector<uint8_t> expected[2];
    double deformOriginal = 0;
    for (int mode = 0; mode < 2; ++mode)
    {
        const unsigned int bits = mode ? 53 : 24;
        precision(bits);
        testLocal(local, bits);
        testPair("composition", compose, &Math::compose, true, bits);
        testPair("control blend", blend, &Math::blend, false, bits);
        mesh.bindings.assign(input.begin(), input.end());
        mesh.run(deform);
        expected[mode] = mesh.bindings;
    }
    if (bench)
    {
        precision(24);
        {
            std::vector<float> data(256 * 16);
            for (int i = 0; i < 256; ++i)
            {
                parts(&data[i * 16]);
            }
            float out[16];
            const double a = nanoseconds(500000, [&](int i) { local(out, &data[(i & 255) * 16]); });
            const double b = nanoseconds(500000, [&](int i) { Math::localFromParts(out, &data[(i & 255) * 16]); });
            timing("local transform", a, b);
        }
        benchPair("composition", compose, &Math::compose, true);
        benchPair("control blend", blend, &Math::blend, false);
        benchDeform(deform, mesh, deformOriginal);
    }

    if (!Math::patchDeformMatrices(base + Math::kDeformMatrices.rva))
    {
        std::printf("deform matrices: the code to replace is not there\n");
        return 1;
    }
    for (int mode = 0; mode < 2; ++mode)
    {
        const unsigned int bits = mode ? 53 : 24;
        precision(bits);
        mesh.bindings.assign(input.begin(), input.end());
        mesh.run(deform);
        Difference difference;
        for (int i = 0; i < Mesh::kBindings; ++i)
        {
            float a[0x7C / 4], b[0x7C / 4];
            std::memcpy(a, &expected[mode][i * 0x7C], 0x7C);
            std::memcpy(b, &mesh.bindings[i * 0x7C], 0x7C);
            difference.add(a, b, 0x7C / 4);
        }
        difference.report("deform matrices", bits, Mesh::kBindings);
    }
    if (bench)
    {
        precision(24);
        double replacement = 0;
        benchDeform(deform, mesh, replacement);
        timing("deform, per bone", deformOriginal, replacement);
    }

    std::printf(g_failures ? "FAILED\n" : "passed\n");
    return g_failures ? 1 : 0;
}
