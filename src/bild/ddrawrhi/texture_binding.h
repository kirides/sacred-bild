#pragma once

#include "ddrawrhi/context.h"

#include <nvrhi/nvrhi.h>

#include <cstddef>
#include <cstdint>
#include <memory>

// How the fixed-function draws reach their textures: the shaders, binding layouts and binding sets that go with it. Two
// ways, picked once when the device is made: a binding set per texture and sampler pair (PerDraw), or one table of every
// texture that the pixel shader indexes with slots from the push constants (Bindless, [Render] Bindless; bindless.h).
// All calls with the Context lock held.
namespace DDrawRhi
{
    class TextureBinding
    {
    public:
        static constexpr uint32_t kStages = 2;      // texture stages the fixed-function shader does

        // What a draw reads: the white texture for no texture.
        struct Stages
        {
            nvrhi::ITexture* textures[kStages];
            nvrhi::ISampler* samplers[kStages];
        };
        struct Prepared
        {
            nvrhi::IBindingSet* set = nullptr;     // null: the draw can't be made
            uint32_t textureSlots = 0, samplerSlots = 0;   // for the push constants (Bindless)
        };

        virtual ~TextureBinding() = default;

        // The textures sit in a table and a ground vertex can name its own (ground.h).
        virtual bool bindless() const = 0;
        // `ground`: the draw is of the ground mesh's quads.
        virtual nvrhi::IShader* vertexShader(bool ground) const = 0;
        virtual nvrhi::IShader* pixelShader(bool ground) const = 0;
        // The skinned pieces' batch shaders (DrawConstants from an instance stream); null where there are none.
        virtual nvrhi::IShader* skinStreamShader(bool pixel) const { (void)pixel; return nullptr; }
        // [Render] GroundOnePass: a tile's passes in one quad (ff.hlsl's GROUND_ONEPASS).
        virtual nvrhi::IShader* groundOnePassShader(bool pixel) const = 0;
        // [Render] GroundArrays: the pixel shader of the ground quads (or one-pass tiles) with sheet arrays bound.
        virtual nvrhi::IShader* groundArrayShader(bool onePass) const = 0;
        virtual void addLayouts(nvrhi::GraphicsPipelineDesc& desc) const = 0;

        // Everything the next draw needs of `stages` bound, `owner` (the device) the binding sets belong to. The
        // textures' CPU changes are uploaded before: this may record the state changes the draw needs.
        virtual Prepared prepare(const void* owner, const Stages& stages) = 0;
        virtual void addBindings(nvrhi::GraphicsState& state, nvrhi::IBindingSet* set) const = 0;
        // Before the draw of ground quads that name their textures themselves.
        virtual void beforeGroundDraw(Context::Cmd* cmd) = 0;

        // Changes whenever what prepare() gave before may no longer hold (a texture or owner forgotten, sets made again).
        virtual uint32_t generation() const = 0;

        // A texture going away; an owner going away.
        virtual void forget(nvrhi::ITexture* texture) = 0;
        virtual void forgetOwner(const void* owner) = 0;
    };

    // `pushConstantBytes`: a draw's push constants; `flushPending` draws what the device holds back.
    // Null if the table or its shaders could not be made (Config::render.bindless off, or the device can't).
    std::unique_ptr<TextureBinding> makeBindlessBinding(size_t pushConstantBytes);
    std::unique_ptr<TextureBinding> makePerDrawBinding(size_t pushConstantBytes, void (*flushPending)());
}
