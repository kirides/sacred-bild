#pragma once
#include <cstdint>

// SSE2 replacements for granny.dll's hottest x87 math and its bone name search, on the same memory layouts (granny.dll
// image base 0x10000000; the English and German installs ship the same file). Every function keeps the original's
// order of float additions, so with the x87 at 24-bit precision the results are bit-identical; at 53 or 64 bits they
// differ by rounding only. Pure functions of their arguments: Granny runs them on several threads at once.
// No dependencies, so tools/test/grannysimd can compare them with the original code.
namespace GrannySimd::Math
{
    // RVAs and the first bytes of what is replaced (granny_simd.cpp finds them by these signatures).
    struct Routine
    {
        const char* name;
        uint32_t rva;           // in the shipped granny.dll, for the test
        const char* pattern;
    };
    extern const Routine kFindBone, kDeformMatrices, kLocalFromParts, kCompose, kBlend;

    // 0x07cf0: the bone named `name` in a skeleton (case sensitive). thiscall, ret 8.
    bool __fastcall findBone(const uint8_t* skeleton, void* edx, const char* name, int32_t* index);
    // 0x21250: a local transform {quat, translation, 3x3} from {translation, quat, 3x3 scale/shear}.
    void __cdecl localFromParts(float* out, const float* src);
    // 0x20990: a bone's world transform from its local one and the parent's. thiscall, ret 4.
    void __fastcall compose(float* self, void* edx, const float* parent);
    // 0x20e10: applies a weighted control {translation, quat, 3x3} on top of a local transform. thiscall, ret 4.
    void __fastcall blend(float* accumulated, void* edx, const float* control);

    // The deform routine's per-binding matrix block (0x1e7be .. 0x1e86b): the skinning matrix and translation of one
    // binding from its bone's world matrix (`bone` = bone state + 0xEC) and its bind pose (`binding` = binding + 0x2C).
    void __cdecl deformMatrix(const uint8_t* bone, uint8_t* binding);
    // Replaces that block at `site` (its first instruction) with a call of deformMatrix; false if the code there is not
    // what is expected.
    bool patchDeformMatrices(uint8_t* site);
}
