#pragma once
#include <windows.h>

#include <nvrhi/nvrhi.h>

#include <cstdint>
#include <string>

// The NVRHI device behind [DDraw] Backend=nvrhi (docs/NvrhiRenderer.md): Direct3D 12 or Vulkan, the swap chain on the game
// window and the frame's pacing. One per process. Everything that draws for the new renderer gets its device here and
// records into command lists of its own; the frame is the span between beginFrame and present.
namespace Rhi
{
    enum class Api
    {
        D3D12,
        Vulkan,
    };
    const char* apiName(Api api);

    struct Settings
    {
        Api api = Api::D3D12;
        // The API's own validation (D3D12 debug layer, VK_LAYER_KHRONOS_validation) and NVRHI's validation layer; slow.
        bool validation = false;
        // D3D12: Device Removed Extended Data (breadcrumbs, page faults), logged when the device is removed.
        bool dred = false;
        bool vsync = true;
        // Frames the CPU may queue ahead of the GPU (1 = lowest input latency).
        int maxFrameLatency = 1;
        // Pipelines kept between runs (pipeline_cache.h).
        bool pipelineCache = true;
        // Textures that allow it (nvrhi::TextureDesc::sharesMemory) placed in shared memory blocks (D3D12 Memory
        // Allocator, Vulkan Memory Allocator) instead of each getting memory of its own.
        bool placedResources = true;
        // Buffers the CPU fills and the GPU only reads (ground quads, skinned meshes) are written straight into
        // CPU-visible memory the GPU reads, without a staging copy: 0 never, 1 only on unified memory (integrated
        // GPUs: Direct3D 12 UMA, Vulkan without device-local-only memory), 2 always (for testing; a discrete GPU then
        // reads them over PCIe).
        int directUpload = 1;
        // Vulkan: CPU-writable buffers (the upload ring) in device-local, host-visible memory where there is some:
        // 0 never, 1 on unified memory only, 2 always.
        int vulkanUploadLocal = 0;
        // Vulkan, each optional and probed per device (an unsupported one is skipped, the log says which are on):
        // wait for the display of an earlier frame before the next one starts (VK_KHR_present_id + present_wait, or the
        // id2/wait2 versions); the driver's latency reduction (VK_AMD_anti_lag, VK_NV_low_latency2); the present mode
        // (0 automatic, 1 mailbox, 2 FIFO relaxed, 3 FIFO latest ready); present fences (VK_KHR/EXT_swapchain_maintenance1).
        struct VulkanOptions
        {
            bool presentPacing = false;
            bool lowLatency = false;
            int presentMode = 0;
            bool swapchainMaintenance = false;
            bool fullScreenExclusive = false;       // VK_EXT_full_screen_exclusive: exclusive full screen when the window covers its monitor
        } vk;
    };

    // Creates the device; false (and the reason in the log) if the API or a suitable GPU is not there. Nothing is left
    // behind on failure, so another API (or backend) can be tried. Needs no window: DirectDraw is created before the
    // game has one.
    bool initDevice(const Settings& settings);
    // The swap chain of width x height on `window` (once, after initDevice).
    bool attachWindow(HWND window, uint32_t width, uint32_t height);
    // Both of the above.
    bool init(HWND window, uint32_t width, uint32_t height, const Settings& settings);
    void shutdown();
    bool ready();
    HWND window();          // null until attachWindow

    Api api();
    nvrhi::IDevice* device();
    // The adapter's name as the driver reports it.
    const std::string& adapterName();
    // Whether the adapter's memory is unified (one pool for the CPU and the GPU: Direct3D 12's UMA architecture, Vulkan
    // memory types that are device-local and host-visible with no device-local-only type beside them).
    bool unifiedMemory();
    // Whether the device takes one large, partly filled table of textures that draws index (Direct3D 12: resource binding
    // tier 2; Vulkan: descriptor indexing, core in 1.2, else VK_EXT_descriptor_indexing) of at least `textures` entries.
    bool bindlessTextures(uint32_t textures);
    // Whether buffers the CPU fills once should be written directly (Settings::directUpload against unifiedMemory()).
    bool directUpload();
    // API-specific counters for [Debug] D3DStats (Vulkan: render passes begun, barrier batches, image barriers).
    bool backendStats(uint64_t& a, uint64_t& b, uint64_t& c);

    // Waits until the CPU may start the next frame (frame latency, the GPU's frames in flight) and acquires the back
    // buffer; false if there is nothing to draw into (minimized window, lost device).
    bool beginFrame();
    // The back buffer of the frame begun, as a texture and as a framebuffer with that one color target.
    nvrhi::ITexture* backBuffer();
    nvrhi::IFramebuffer* backBufferFramebuffer();
    uint32_t width();
    uint32_t height();
    nvrhi::Format backBufferFormat();
    // Presents the back buffer; every command list of the frame must have been executed.
    void present();

    // A new swap chain size (the window's client size); waits for the GPU.
    void resize(uint32_t width, uint32_t height);

    // Frames presented since init.
    uint64_t frameIndex();
    // Whether the GPU finished the frame with index `frame` (frameIndex() while it was recorded; present ends it), and
    // waiting for it. A frame not presented yet is finished only once the GPU is idle: waiting for it waits for that.
    bool frameFinished(uint64_t frame);
    void waitForFrame(uint64_t frame);

    // A shader from the bytecode tools/re/gen_rhi_shaders.py generates (the DXIL or the SPIR-V array, by the API in use).
    nvrhi::ShaderHandle createShader(nvrhi::ShaderType type, const char* entry, const void* dxil, size_t dxilSize,
        const void* spirv, size_t spirvSize);
    template <size_t D, size_t S>
    nvrhi::ShaderHandle createShader(nvrhi::ShaderType type, const char* entry, const unsigned char (&dxil)[D],
        const unsigned char (&spirv)[S])
    {
        return createShader(type, entry, dxil, D, spirv, S);
    }
}
