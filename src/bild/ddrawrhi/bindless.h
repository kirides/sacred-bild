#pragma once
#include <nvrhi/nvrhi.h>

#include <cstddef>
#include <cstdint>

// [Render] Bindless: the fixed-function draws' textures in one descriptor table that the pixel shader indexes with slots
// from the push constants, and their samplers in one array of the only binding set. A texture change then binds nothing.
// A texture keeps its slot until it is forgotten (Context::forget); the table holds a reference until the GPU is done
// with everything recorded up to then, and only then is the slot written again. NVRHI doesn't track what a table holds:
// the draws ask for the state themselves (Context::Cmd::sample). All calls with the Context lock held.
namespace DDrawRhi::Bindless
{
    // False if the device can't (Rhi::bindlessTextures) or a resource could not be made: textures are bound per draw.
    bool init(size_t pushConstantBytes);
    nvrhi::IBindingLayout* layout();        // set 0: the upload ring, the push constants, the samplers
    nvrhi::IBindingLayout* tableLayout();   // set 1: the textures
    nvrhi::IDescriptorTable* table();
    nvrhi::IBindingSet* bindings();         // set 0, made again when a new sampler appeared
    // The texture's slot, given on first use; the white texture's if the table is full.
    uint32_t texture(nvrhi::ITexture* texture);
    // The sampler's place in the array. A new one draws what is held back first and changes bindings().
    uint32_t sampler(nvrhi::ISampler* sampler);
    void forget(nvrhi::ITexture* texture);
}
