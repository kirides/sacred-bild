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

    template <class T>
    int replace(const GrannySimd::Math::Routine& routine, T replacement)
    {
        const uintptr_t target = locate(routine);
        T original = nullptr;
        return target && Patch::hook(original, target, replacement, routine.name) ? 1 : 0;
    }
}

void GrannySimd::install()
{
    if (!Config::render.grannySimd)
    {
        return;
    }
    int replaced = replace(Math::kFindBone, &Math::findBone) + replace(Math::kLocalFromParts, &Math::localFromParts)
        + replace(Math::kCompose, &Math::compose) + replace(Math::kBlend, &Math::blend);
    const uintptr_t matrices = locate(Math::kDeformMatrices);
    if (matrices && Math::patchDeformMatrices(reinterpret_cast<uint8_t*>(matrices)))
    {
        ++replaced;
    }
    LOG("Granny SIMD: {} of 5 routines replaced (bone name search, bone transforms and skinning matrices in SSE2)",
        replaced);
}
