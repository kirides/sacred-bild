#pragma once
#include "rhi/rhi.h"
#include "rhi/pipeline_cache.h"

#include <memory>
#include <vector>

// What rhi.cpp needs from each API: the device and the swap chain. rhi_d3d12.cpp and rhi_vulkan.cpp implement it.
namespace Rhi::Detail
{
    class Backend
    {
    public:
        virtual ~Backend() = default;

        // Device and queue; false with the reason logged. `messages` receives NVRHI's messages.
        virtual bool createDevice(const Settings& settings, nvrhi::IMessageCallback* messages) = 0;
        // The swap chain on `window` (once).
        virtual bool attachWindow(HWND window, uint32_t width, uint32_t height) = 0;
        virtual nvrhi::IDevice* device() = 0;
        virtual const std::string& adapterName() const = 0;
        // Whether the adapter has unified memory (see Rhi::unifiedMemory); known once the device exists.
        virtual bool unifiedMemory() const { return false; }
        // The most textures a bindless table may hold (see Rhi::bindlessTextures); 0: no bindless textures.
        virtual uint32_t bindlessTextureLimit() const { return 0; }

        // The swap chain's images, wrapped for NVRHI; recreated by resize.
        virtual uint32_t imageCount() const = 0;
        virtual nvrhi::ITexture* image(uint32_t index) = 0;
        virtual nvrhi::Format format() const = 0;

        // Before the frame's first draw: waits for the frame latency and acquires the next image (its index in `index`).
        virtual bool acquire(uint32_t& index) = 0;
        // After the frame's last command list.
        virtual bool present() = 0;
        // Resizes the swap chain; the caller made sure the GPU is idle and released its framebuffers.
        virtual bool resize(uint32_t width, uint32_t height) = 0;

        // [Debug] D3DStats: API-specific counters (Vulkan: render passes begun, barrier batches, image barriers); false: none.
        virtual bool stats(uint64_t& a, uint64_t& b, uint64_t& c)
        {
            (void)a; (void)b; (void)c;
            return false;
        }

        // The pipeline cache (pipeline_cache.h): who it is for, and its contents now (size only with `out` null).
        // False: the backend keeps none.
        virtual bool pipelineCache(PipelineCache::Identity& id, std::vector<uint8_t>* out, size_t& size)
        {
            (void)id; (void)out; (void)size;
            return false;
        }
    };

    std::unique_ptr<Backend> makeD3D12();
    std::unique_ptr<Backend> makeVulkan();
}
