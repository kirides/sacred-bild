#include "granny_simd.h"

#include "granny_math.h"
#include "log.h"
#include "patch.h"
#include "render/granny_mesh.h"
#include "settings/config/render.h"

namespace
{
    uintptr_t locate(const GrannySimd::Math::Routine& routine)
    {
        return GrannyMesh::find("Granny SIMD", routine.name, routine.pattern, 0);
    }

    // Detours writes the trampoline's address through `original` when the surrounding transaction commits, so it has
    // to outlive install() (the originals are never called).
    template <class T>
    int replace(const GrannySimd::Math::Routine& routine, T& original, T replacement)
    {
        const uintptr_t target = locate(routine);
        return target && Patch::hook(original, target, replacement, routine.name) ? 1 : 0;
    }
}

void GrannySimd::install()
{
    if (!Config::render.grannySimd)
    {
        return;
    }
    static decltype(&Math::findBone) findBone;
    static decltype(&Math::localFromParts) localFromParts;
    static decltype(&Math::compose) compose;
    static decltype(&Math::blend) blend;
    int replaced = replace(Math::kFindBone, findBone, &Math::findBone)
        + replace(Math::kLocalFromParts, localFromParts, &Math::localFromParts)
        + replace(Math::kCompose, compose, &Math::compose) + replace(Math::kBlend, blend, &Math::blend);
    const uintptr_t matrices = locate(Math::kDeformMatrices);
    if (matrices && Math::patchDeformMatrices(reinterpret_cast<uint8_t*>(matrices)))
    {
        ++replaced;
    }
    LOG("Granny SIMD: {} of 5 routines replaced (bone name search, bone transforms and skinning matrices in SSE2)",
        replaced);
}
