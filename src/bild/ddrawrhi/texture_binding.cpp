#include "ddrawrhi/texture_binding.h"
#include "ddrawrhi/bindless.h"
#include "rhi/rhi.h"
#include "settings/config/render.h"
#include "log.h"

#include "ddrawrhi/shaders/ff_shaders.inc"

#include <unordered_map>

namespace DDrawRhi
{
    namespace
    {
        class PerDrawBinding final : public TextureBinding
        {
        public:
            PerDrawBinding(size_t pushConstantBytes, void (*flushPending)()) : m_flushPending(flushPending)
            {
                m_vs = Rhi::createShader(nvrhi::ShaderType::Vertex, "vsMain", kFixedVSDxil, kFixedVSSpirv);
                m_ps = Rhi::createShader(nvrhi::ShaderType::Pixel, "psMain", kFixedPSDxil, kFixedPSSpirv);
                m_oneVs = Rhi::createShader(nvrhi::ShaderType::Vertex, "vsMain", kFixedVSGroundOneDxil, kFixedVSGroundOneSpirv);
                m_onePs = Rhi::createShader(nvrhi::ShaderType::Pixel, "psMain", kFixedPSGroundOneDxil, kFixedPSGroundOneSpirv);
                m_arrPs = Rhi::createShader(nvrhi::ShaderType::Pixel, "psMain", kFixedPSGroundArrDxil, kFixedPSGroundArrSpirv);
                m_oneArrPs = Rhi::createShader(nvrhi::ShaderType::Pixel, "psMain", kFixedPSGroundOneArrDxil, kFixedPSGroundOneArrSpirv);
                nvrhi::BindingLayoutDesc layout;
                layout.visibility = nvrhi::ShaderType::All;
                layout.bindings = {
                    nvrhi::BindingLayoutItem::StructuredBuffer_SRV(2),      // the upload ring: the draws' constants
                    nvrhi::BindingLayoutItem::PushConstants(0, static_cast<uint32_t>(pushConstantBytes)),
                    nvrhi::BindingLayoutItem::Texture_SRV(0),
                    nvrhi::BindingLayoutItem::Texture_SRV(1),
                    nvrhi::BindingLayoutItem::Sampler(0),
                    nvrhi::BindingLayoutItem::Sampler(1),
                };
                m_layout = Context::device()->createBindingLayout(layout);
                m_pushConstantBytes = pushConstantBytes;
            }

            bool ok() const { return m_vs && m_ps && m_layout; }

            bool bindless() const override { return false; }
            nvrhi::IShader* vertexShader(bool) const override { return m_vs; }
            nvrhi::IShader* pixelShader(bool) const override { return m_ps; }
            nvrhi::IShader* groundOnePassShader(bool pixel) const override { return pixel ? m_onePs.Get() : m_oneVs.Get(); }
            nvrhi::IShader* groundArrayShader(bool onePass) const override { return onePass ? m_oneArrPs.Get() : m_arrPs.Get(); }
            void addLayouts(nvrhi::GraphicsPipelineDesc& desc) const override { desc.bindingLayouts = {m_layout}; }
            void addBindings(nvrhi::GraphicsState& state, nvrhi::IBindingSet* set) const override { state.bindings = {set}; }
            void beforeGroundDraw(Context::Cmd*) override {}

            Prepared prepare(const void* owner, const Stages& stages) override
            {
                Key key = {};
                key.owner = owner;
                for (uint32_t s = 0; s < kStages; ++s)
                {
                    key.textures[s] = stages.textures[s];
                    key.samplers[s] = stages.samplers[s];
                }
                Prepared out;
                if (m_lastSet && m_lastGeneration == m_generation && m_lastKey == key)
                {
                    out.set = m_lastSet;
                    return out;
                }
                auto it = m_sets.find(key);
                if (it != m_sets.end())
                {
                    return remember(key, it->second);
                }
                // Every set takes two slots of Direct3D 12's shader-visible sampler heap, which cannot hold more than 2048: with
                // about a thousand sets (a long game's many textures) the heap is full, NVRHI fails to allocate and the draws
                // of every new texture combination are broken or lost (text and other late textures vanish). Start the cache
                // over well before that; the sets are made again as drawn (commands recorded hold their own references).
                constexpr size_t kMaxSets = 512;
                if (m_sets.size() >= kMaxSets)
                {
                    m_flushPending();
                    LOG("NVRHI backend: {} binding sets, starting the cache over (the sampler heap holds 2048 slots)", m_sets.size());
                    m_sets.clear();
                    ++m_generation;
                }
                nvrhi::BindingSetDesc desc;
                desc.bindings = {
                    nvrhi::BindingSetItem::StructuredBuffer_SRV(2, Context::uploadRing()),
                    nvrhi::BindingSetItem::PushConstants(0, static_cast<uint32_t>(m_pushConstantBytes)),
                    nvrhi::BindingSetItem::Texture_SRV(0, key.textures[0]),
                    nvrhi::BindingSetItem::Texture_SRV(1, key.textures[1]),
                    nvrhi::BindingSetItem::Sampler(0, key.samplers[0]),
                    nvrhi::BindingSetItem::Sampler(1, key.samplers[1]),
                };
                nvrhi::BindingSetHandle set = Context::device()->createBindingSet(desc, m_layout);
                m_sets.emplace(key, set);
                return remember(key, set);
            }

            uint32_t generation() const override { return m_generation; }

            void forget(nvrhi::ITexture* texture) override
            {
                ++m_generation;
                for (auto it = m_sets.begin(); it != m_sets.end();)
                {
                    it = it->first.textures[0] == texture || it->first.textures[1] == texture ? m_sets.erase(it) : std::next(it);
                }
            }

            void forgetOwner(const void* owner) override
            {
                ++m_generation;     // a Device's last set may be gone
                for (auto it = m_sets.begin(); it != m_sets.end();)
                {
                    it = it->first.owner == owner ? m_sets.erase(it) : std::next(it);
                }
            }

        private:
            struct Key
            {
                const void* owner;
                nvrhi::ITexture* textures[kStages];
                nvrhi::ISampler* samplers[kStages];
                bool operator==(const Key&) const = default;
            };
            struct KeyHash
            {
                size_t operator()(const Key& k) const
                {
                    size_t h = reinterpret_cast<size_t>(k.owner);
                    for (const void* p : {static_cast<const void*>(k.textures[0]), static_cast<const void*>(k.textures[1]),
                             static_cast<const void*>(k.samplers[0]), static_cast<const void*>(k.samplers[1])})
                    {
                        h = h * 0x9E3779B1u ^ reinterpret_cast<size_t>(p);
                    }
                    return h;
                }
            };

            Prepared remember(const Key& key, nvrhi::IBindingSet* set)
            {
                m_lastKey = key;
                m_lastGeneration = m_generation;
                m_lastSet = set;
                Prepared out;
                out.set = set;
                return out;
            }

            nvrhi::ShaderHandle m_vs, m_ps, m_oneVs, m_onePs, m_arrPs, m_oneArrPs;
            nvrhi::BindingLayoutHandle m_layout;
            size_t m_pushConstantBytes = 0;
            void (*m_flushPending)();
            std::unordered_map<Key, nvrhi::BindingSetHandle, KeyHash> m_sets;
            uint32_t m_generation = 0;      // counts the removals from m_sets
            // The set asked for last (draw after draw mostly the same): compared before the map is asked.
            Key m_lastKey = {};
            nvrhi::IBindingSet* m_lastSet = nullptr;
            uint32_t m_lastGeneration = 0;
        };

        class BindlessBinding final : public TextureBinding
        {
        public:
            explicit BindlessBinding(size_t pushConstantBytes)
            {
                if (!DDrawRhi::Bindless::init(pushConstantBytes))
                {
                    return;
                }
                m_vs = Rhi::createShader(nvrhi::ShaderType::Vertex, "vsMain", kFixedVSDxil, kFixedVSSpirv);
                m_ps = Rhi::createShader(nvrhi::ShaderType::Pixel, "psMain", kFixedPSBindlessDxil, kFixedPSBindlessSpirv);
                // The ground's quads name their textures themselves.
                m_groundVs = Rhi::createShader(nvrhi::ShaderType::Vertex, "vsMain", kFixedVSGroundDxil, kFixedVSGroundSpirv);
                m_groundPs = Rhi::createShader(nvrhi::ShaderType::Pixel, "psMain", kFixedPSGroundDxil, kFixedPSGroundSpirv);
                m_skinVs = Rhi::createShader(nvrhi::ShaderType::Vertex, "vsMain", kFixedVSSkinStreamDxil, kFixedVSSkinStreamSpirv);
                m_skinPs = Rhi::createShader(nvrhi::ShaderType::Pixel, "psMain", kFixedPSSkinStreamDxil, kFixedPSSkinStreamSpirv);
                m_oneVs = Rhi::createShader(nvrhi::ShaderType::Vertex, "vsMain", kFixedVSGroundOneDxil, kFixedVSGroundOneSpirv);
                m_onePs = Rhi::createShader(nvrhi::ShaderType::Pixel, "psMain", kFixedPSGroundOneBindlessDxil, kFixedPSGroundOneBindlessSpirv);
                m_arrPs = Rhi::createShader(nvrhi::ShaderType::Pixel, "psMain", kFixedPSGroundArrBindlessDxil, kFixedPSGroundArrBindlessSpirv);
                m_oneArrPs = Rhi::createShader(nvrhi::ShaderType::Pixel, "psMain", kFixedPSGroundOneArrBindlessDxil,
                    kFixedPSGroundOneArrBindlessSpirv);
            }

            bool ok() const { return m_vs && m_ps && m_groundVs && m_groundPs; }

            bool bindless() const override { return true; }
            // The ground's own shaders only for quads that name their textures ([Render] GroundBindless); atlas pages are
            // bound like any texture.
            nvrhi::IShader* vertexShader(bool ground) const override
            {
                return ground && Config::render.groundBindless ? m_groundVs.Get() : m_vs.Get();
            }
            nvrhi::IShader* pixelShader(bool ground) const override
            {
                return ground && Config::render.groundBindless ? m_groundPs.Get() : m_ps.Get();
            }
            nvrhi::IShader* skinStreamShader(bool pixel) const override { return pixel ? m_skinPs.Get() : m_skinVs.Get(); }
            nvrhi::IShader* groundOnePassShader(bool pixel) const override { return pixel ? m_onePs.Get() : m_oneVs.Get(); }
            nvrhi::IShader* groundArrayShader(bool onePass) const override { return onePass ? m_oneArrPs.Get() : m_arrPs.Get(); }

            void addLayouts(nvrhi::GraphicsPipelineDesc& desc) const override
            {
                desc.bindingLayouts = {DDrawRhi::Bindless::layout(), DDrawRhi::Bindless::tableLayout()};
            }

            void addBindings(nvrhi::GraphicsState& state, nvrhi::IBindingSet* set) const override
            {
                state.bindings = {set, DDrawRhi::Bindless::table()};
            }

            Prepared prepare(const void*, const Stages& stages) override
            {
                uint32_t samplers[kStages];
                for (uint32_t s = 0; s < kStages; ++s)
                {
                    samplers[s] = DDrawRhi::Bindless::sampler(stages.samplers[s]);
                }
                // After both uploads: the state changes the draw needs.
                Context::Cmd* cmd = Context::commandsKeepPending();
                uint32_t textures[kStages];
                for (uint32_t s = 0; s < kStages; ++s)
                {
                    textures[s] = DDrawRhi::Bindless::texture(stages.textures[s]);
                    cmd->sample(stages.textures[s]);
                }
                static_assert(kStages == 2);
                Prepared out;
                out.set = DDrawRhi::Bindless::bindings();
                out.textureSlots = textures[0] | textures[1] << 16;
                out.samplerSlots = samplers[0] | samplers[1] << 16;
                return out;
            }

            void beforeGroundDraw(Context::Cmd* cmd) override
            {
                cmd->sampleMoved();     // the textures the quads name
            }

            uint32_t generation() const override { return m_generation; }

            void forget(nvrhi::ITexture* texture) override
            {
                ++m_generation;
                DDrawRhi::Bindless::forget(texture);
            }

            void forgetOwner(const void*) override {}

        private:
            nvrhi::ShaderHandle m_vs, m_ps, m_groundVs, m_groundPs, m_skinVs, m_skinPs, m_oneVs, m_onePs, m_arrPs, m_oneArrPs;
            uint32_t m_generation = 0;
        };
    }

    std::unique_ptr<TextureBinding> makeBindlessBinding(size_t pushConstantBytes)
    {
        if (!Config::render.bindless)
        {
            return nullptr;
        }
        auto binding = std::make_unique<BindlessBinding>(pushConstantBytes);
        return binding->ok() ? std::move(binding) : nullptr;
    }

    std::unique_ptr<TextureBinding> makePerDrawBinding(size_t pushConstantBytes, void (*flushPending)())
    {
        auto binding = std::make_unique<PerDrawBinding>(pushConstantBytes, flushPending);
        return binding->ok() ? std::move(binding) : nullptr;
    }
}
