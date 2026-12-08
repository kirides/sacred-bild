#include "ddrawrhi/bindless.h"
#include "ddrawrhi/context.h"
#include "rhi/rhi.h"
#include "log.h"

#include <deque>
#include <memory>
#include <unordered_map>
#include <vector>

namespace DDrawRhi::Bindless
{
    namespace
    {
        // ff.hlsl's array sizes.
        constexpr uint32_t kTextures = 8192;
        constexpr uint32_t kSamplers = 32;
        constexpr uint32_t kWhiteSlot = 0;

        struct Retired
        {
            uint32_t slot;
            uint64_t serial;
        };

        struct Table
        {
            nvrhi::BindingLayoutHandle layout, tableLayout;
            nvrhi::DescriptorTableHandle table;
            nvrhi::BindingSetHandle set;
            uint32_t pushConstantBytes = 0;
            std::unordered_map<nvrhi::ITexture*, uint32_t> slots;
            std::vector<nvrhi::TextureHandle> held;     // by slot
            std::vector<uint32_t> free;
            std::deque<Retired> retired;                // oldest first
            std::vector<nvrhi::ISampler*> samplers;     // by place (Context keeps them)
            // The two textures asked for last: draw after draw mostly the same.
            nvrhi::ITexture* last[2] = {};
            uint32_t lastSlot[2] = {};
            bool fullLogged = false;
        };

        Table* g = nullptr;

        // Slots whose last use the GPU has finished.
        void reclaim()
        {
            while (!g->retired.empty() && Context::serialDone(g->retired.front().serial))
            {
                const uint32_t slot = g->retired.front().slot;
                g->retired.pop_front();
                g->held[slot] = nullptr;
                g->free.push_back(slot);
            }
        }

        bool write(Table& t, uint32_t slot, nvrhi::ITexture* texture)
        {
            if (!Context::device()->writeDescriptorTable(t.table, nvrhi::BindingSetItem::Texture_SRV(slot, texture)))
            {
                return false;
            }
            t.held[slot] = texture;
            t.slots.emplace(texture, slot);
            return true;
        }
    }

    bool init(size_t pushConstantBytes)
    {
        if (!Rhi::bindlessTextures(kTextures))
        {
            LOG("NVRHI backend: this GPU has no bindless texture table of {} entries", kTextures);
            return false;
        }
        nvrhi::IDevice* device = Context::device();
        auto t = std::make_unique<Table>();
        t->pushConstantBytes = static_cast<uint32_t>(pushConstantBytes);

        nvrhi::BindingLayoutDesc layout;
        layout.visibility = nvrhi::ShaderType::All;
        layout.bindings = {
            nvrhi::BindingLayoutItem::StructuredBuffer_SRV(2),      // the upload ring: the draws' constants
            nvrhi::BindingLayoutItem::PushConstants(0, t->pushConstantBytes),
            nvrhi::BindingLayoutItem::Sampler(0).setSize(kSamplers),
        };
        t->layout = device->createBindingLayout(layout);

        nvrhi::BindlessLayoutDesc bindless;
        bindless.visibility = nvrhi::ShaderType::Pixel;
        bindless.maxCapacity = kTextures;
        bindless.addRegisterSpace(nvrhi::BindingLayoutItem::Texture_SRV(1));    // register space 1
        t->tableLayout = device->createBindlessLayout(bindless);
        t->table = t->tableLayout ? device->createDescriptorTable(t->tableLayout) : nullptr;
        if (!t->layout || !t->table)
        {
            LOG("NVRHI backend: the bindless texture table could not be created");
            return false;
        }
        device->resizeDescriptorTable(t->table, kTextures, false);      // Direct3D 12: its range of the heap

        t->held.resize(kTextures);
        t->free.reserve(kTextures);
        for (uint32_t slot = kTextures - 1; slot > kWhiteSlot; --slot)
        {
            t->free.push_back(slot);
        }
        if (!write(*t, kWhiteSlot, Context::whiteTexture()))
        {
            LOG("NVRHI backend: the bindless texture table could not be written");
            return false;
        }
        g = t.release();
        return true;
    }

    nvrhi::IBindingLayout* layout()
    {
        return g->layout;
    }

    nvrhi::IBindingLayout* tableLayout()
    {
        return g->tableLayout;
    }

    nvrhi::IDescriptorTable* table()
    {
        return g->table;
    }

    nvrhi::IBindingSet* bindings()
    {
        if (!g->set && !g->samplers.empty())
        {
            nvrhi::BindingSetDesc desc;
            desc.bindings = {
                nvrhi::BindingSetItem::StructuredBuffer_SRV(2, Context::uploadRing()),
                nvrhi::BindingSetItem::PushConstants(0, g->pushConstantBytes),
            };
            for (uint32_t i = 0; i < kSamplers; ++i)
            {
                desc.bindings.push_back(nvrhi::BindingSetItem::Sampler(0, g->samplers[i < g->samplers.size() ? i : 0]).setArrayElement(i));
            }
            g->set = Context::device()->createBindingSet(desc, g->layout);
        }
        return g->set;
    }

    uint32_t texture(nvrhi::ITexture* texture)
    {
        for (int i = 0; i < 2; ++i)
        {
            if (g->last[i] == texture)
            {
                return g->lastSlot[i];
            }
        }
        uint32_t slot = kWhiteSlot;
        if (const auto it = g->slots.find(texture); it != g->slots.end())
        {
            slot = it->second;
        }
        else
        {
            reclaim();
            if (!g->free.empty() && write(*g, g->free.back(), texture))
            {
                slot = g->free.back();
                g->free.pop_back();
            }
            else if (!g->fullLogged)
            {
                g->fullLogged = true;
                LOG("NVRHI backend: the bindless texture table is full ({} entries); further textures draw white", kTextures);
            }
        }
        g->last[1] = g->last[0];
        g->lastSlot[1] = g->lastSlot[0];
        g->last[0] = texture;
        g->lastSlot[0] = slot;
        return slot;
    }

    uint32_t sampler(nvrhi::ISampler* sampler)
    {
        for (size_t i = 0; i < g->samplers.size(); ++i)
        {
            if (g->samplers[i] == sampler)
            {
                return static_cast<uint32_t>(i);
            }
        }
        if (g->samplers.size() == kSamplers || !sampler)
        {
            return 0;
        }
        Context::commands();    // held draws go with the set they were made with
        g->samplers.push_back(sampler);
        g->set = nullptr;
        return static_cast<uint32_t>(g->samplers.size() - 1);
    }

    void forget(nvrhi::ITexture* texture)
    {
        g->last[0] = g->last[1] = nullptr;
        if (const auto it = g->slots.find(texture); it != g->slots.end())
        {
            // Context::forget drew what was held back: everything that reads the slot is recorded.
            g->retired.push_back({it->second, Context::recordingSerial()});
            g->slots.erase(it);
        }
        reclaim();      // lets go of the textures of earlier slots
    }
}
