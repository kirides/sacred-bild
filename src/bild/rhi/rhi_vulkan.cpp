#include "rhi/backend.h"

#include "log.h"

#include <nvrhi/vulkan.h>
#include <vulkan/vulkan.hpp>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <string>
#include <type_traits>
#include <vector>

// The one definition of Vulkan-Hpp's dynamic dispatcher, which NVRHI's Vulkan backend calls through (third_party/CMakeLists.txt).
VULKAN_HPP_DEFAULT_DISPATCH_LOADER_DYNAMIC_STORAGE

// Vulkan 1.1 and up for Rhi (the 1.2 and 1.3 features NVRHI needs come from their extensions below that, see Plan): vulkan-1.dll loaded by hand (never linked), an instance with the Win32 surface, a GPU with a graphics
// queue that presents to the window and the features NVRHI needs (dynamic rendering, synchronization2, timeline semaphores),
// and a swap chain. In 32-bit builds the non-dispatchable handles are uint64_t (third_party/README.md).
namespace Rhi::Detail
{
    namespace
    {
        VKAPI_ATTR VkBool32 VKAPI_CALL debugMessage(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
            VkDebugUtilsMessageTypeFlagsEXT, const VkDebugUtilsMessengerCallbackDataEXT* data, void*)
        {
            if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT && data && data->pMessage)
            {
                static int logged = 0;
                if (logged++ < 200)
                {
                    LOG("RHI: Vulkan validation: {}", data->pMessage);
                }
            }
            return VK_FALSE;
        }

        bool hasExtension(const std::vector<vk::ExtensionProperties>& list, const char* name)
        {
            return std::any_of(list.begin(), list.end(), [&](const vk::ExtensionProperties& e) { return std::strcmp(e.extensionName, name) == 0; });
        }

        // What a GPU gets by version. NVRHI needs dynamic rendering and synchronization2 (core in 1.3), timeline semaphores (core
        // in 1.2) and, for HLSL's discard in dxc's SPIR-V, demote to helper invocation (core in 1.3). A device that has less
        // than the version that made one of them core gets it from its extension (same structures and functions): so Vulkan 1.1
        // with those extensions is enough, and 1.3 needs none.
        struct Plan
        {
            uint32_t version = 0;
            bool dynamicRenderingExt = false;
            bool synchronization2Ext = false;
            bool timelineExt = false;
            bool demoteExt = false;
            // Optional (Settings::VulkanOptions): wanted by a setting, offered by the device and its features, else false.
            bool presentId = false;         // VK_KHR_present_id and VK_KHR_present_wait
            bool presentId2 = false;        // VK_KHR_present_id2 and VK_KHR_present_wait2
            bool antiLag = false;           // VK_AMD_anti_lag
            bool nvLatency = false;         // VK_NV_low_latency2
            bool swapMaint = false;         // VK_KHR_swapchain_maintenance1
            bool swapMaintExt = false;      //   ... its EXT name (same structures and functions)
            bool fifoLatest = false;        // VK_KHR_present_mode_fifo_latest_ready
            bool fifoLatestExt = false;     //   ... its EXT name
            bool fullScreenExclusive = false;   // VK_EXT_full_screen_exclusive (device), with VK_KHR_get_surface_capabilities2 (instance)
            bool descriptorIndexing = false;    // bindless textures: core features from 1.2, else the extension's
            bool descriptorIndexingExt = false; //   ... from VK_EXT_descriptor_indexing
        };

        // The feature structures of a plan chained for vkGetPhysicalDeviceFeatures2 / vkCreateDevice. Not copyable: it points at itself.
        struct FeatureChain
        {
            vk::PhysicalDeviceFeatures2 f2;
            vk::PhysicalDeviceVulkan12Features f12;
            vk::PhysicalDeviceVulkan13Features f13;
            vk::PhysicalDeviceDynamicRenderingFeaturesKHR dynamicRendering;
            vk::PhysicalDeviceSynchronization2FeaturesKHR synchronization2;
            vk::PhysicalDeviceTimelineSemaphoreFeaturesKHR timeline;
            vk::PhysicalDeviceShaderDemoteToHelperInvocationFeaturesEXT demote;
            vk::PhysicalDevicePresentIdFeaturesKHR presentId;
            vk::PhysicalDevicePresentWaitFeaturesKHR presentWait;
            vk::PhysicalDevicePresentId2FeaturesKHR presentId2;
            vk::PhysicalDevicePresentWait2FeaturesKHR presentWait2;
            vk::PhysicalDeviceAntiLagFeaturesAMD antiLag;
            vk::PhysicalDeviceSwapchainMaintenance1FeaturesKHR swapMaint;
            vk::PhysicalDevicePresentModeFifoLatestReadyFeaturesKHR fifoLatest;
            vk::PhysicalDeviceDescriptorIndexingFeaturesEXT indexing;

            explicit FeatureChain(const Plan& plan)
            {
                void** tail = &f2.pNext;
                auto link = [&](auto& s) { *tail = &s; tail = &s.pNext; };
                if (plan.version >= VK_API_VERSION_1_3)
                {
                    link(f13);
                }
                if (plan.version >= VK_API_VERSION_1_2)
                {
                    link(f12);
                }
                if (plan.dynamicRenderingExt)
                {
                    link(dynamicRendering);
                }
                if (plan.synchronization2Ext)
                {
                    link(synchronization2);
                }
                if (plan.timelineExt)
                {
                    link(timeline);
                }
                if (plan.demoteExt)
                {
                    link(demote);
                }
                if (plan.presentId)
                {
                    link(presentId);
                    link(presentWait);
                }
                if (plan.presentId2)
                {
                    link(presentId2);
                    link(presentWait2);
                }
                if (plan.antiLag)
                {
                    link(antiLag);
                }
                if (plan.swapMaint)
                {
                    link(swapMaint);
                }
                if (plan.fifoLatest)
                {
                    link(fifoLatest);
                }
                if (plan.descriptorIndexingExt)
                {
                    link(indexing);
                }
            }
            FeatureChain(const FeatureChain&) = delete;
            FeatureChain& operator=(const FeatureChain&) = delete;

            // The four features, whichever structure carries them for this plan.
            bool dynamicRenderingOn(const Plan& p) const { return p.dynamicRenderingExt ? dynamicRendering.dynamicRendering : f13.dynamicRendering; }
            bool synchronization2On(const Plan& p) const { return p.synchronization2Ext ? synchronization2.synchronization2 : f13.synchronization2; }
            bool timelineOn(const Plan& p) const { return p.timelineExt ? timeline.timelineSemaphore : f12.timelineSemaphore; }
            bool demoteOn(const Plan& p) const { return p.demoteExt ? demote.shaderDemoteToHelperInvocation : f13.shaderDemoteToHelperInvocation; }

            // Drops from `p` the optional features the device's features do not include (after vkGetPhysicalDeviceFeatures2).
            void prune(Plan& p) const
            {
                p.presentId = p.presentId && presentId.presentId && presentWait.presentWait;
                p.presentId2 = p.presentId2 && presentId2.presentId2 && presentWait2.presentWait2;
                p.antiLag = p.antiLag && antiLag.antiLag;
                p.swapMaint = p.swapMaint && swapMaint.swapchainMaintenance1;
                p.fifoLatest = p.fifoLatest && fifoLatest.presentModeFifoLatestReady;
                // What NVRHI's bindless layout asks for, and indexing the array by a push constant or (the ground) per pixel.
                const bool table = p.descriptorIndexingExt
                    ? indexing.descriptorBindingPartiallyBound && indexing.descriptorBindingSampledImageUpdateAfterBind && indexing.descriptorBindingUpdateUnusedWhilePending
                    : f12.descriptorBindingPartiallyBound && f12.descriptorBindingSampledImageUpdateAfterBind && f12.descriptorBindingUpdateUnusedWhilePending;
                const bool perPixel = p.descriptorIndexingExt ? indexing.shaderSampledImageArrayNonUniformIndexing : f12.shaderSampledImageArrayNonUniformIndexing;
                p.descriptorIndexing = p.descriptorIndexing && table && perPixel && f2.features.shaderSampledImageArrayDynamicIndexing;
                p.descriptorIndexingExt = p.descriptorIndexingExt && p.descriptorIndexing;
            }

            void enable(const Plan& p)
            {
                presentId.presentId = presentWait.presentWait = presentId2.presentId2 = presentWait2.presentWait2 = VK_TRUE;
                antiLag.antiLag = swapMaint.swapchainMaintenance1 = fifoLatest.presentModeFifoLatestReady = VK_TRUE;
                (p.dynamicRenderingExt ? dynamicRendering.dynamicRendering : f13.dynamicRendering) = VK_TRUE;
                (p.synchronization2Ext ? synchronization2.synchronization2 : f13.synchronization2) = VK_TRUE;
                (p.timelineExt ? timeline.timelineSemaphore : f12.timelineSemaphore) = VK_TRUE;
                (p.demoteExt ? demote.shaderDemoteToHelperInvocation : f13.shaderDemoteToHelperInvocation) = VK_TRUE;
                if (p.descriptorIndexing)
                {
                    f2.features.shaderSampledImageArrayDynamicIndexing = VK_TRUE;
                    if (p.descriptorIndexingExt)
                    {
                        indexing.descriptorBindingPartiallyBound = indexing.descriptorBindingSampledImageUpdateAfterBind =
                            indexing.descriptorBindingUpdateUnusedWhilePending = VK_TRUE;
                        indexing.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
                    }
                    else
                    {
                        f12.descriptorBindingPartiallyBound = f12.descriptorBindingSampledImageUpdateAfterBind =
                            f12.descriptorBindingUpdateUnusedWhilePending = VK_TRUE;
                        f12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
                    }
                }
            }
        };

        class VulkanBackend final : public Backend
        {
        public:
            ~VulkanBackend() override
            {
                if (m_device)
                {
                    m_device.waitIdle();
                }
                destroySwapchain();
                m_nvrhi = nullptr;
                for (vk::Semaphore s : m_acquire)
                {
                    m_device.destroySemaphore(s);
                }
                if (m_device)
                {
                    m_device.destroy();
                }
                if (m_surface)
                {
                    m_instance.destroySurfaceKHR(m_surface);
                }
                if (m_messenger)
                {
                    m_instance.destroyDebugUtilsMessengerEXT(m_messenger);
                }
                if (m_instance)
                {
                    m_instance.destroy();
                }
                // vulkan-1.dll stays loaded: drivers may keep threads.
            }

            bool createDevice(const Settings& settings, nvrhi::IMessageCallback* messages) override
            {
                m_vsync = settings.vsync;
                m_usePipelineCache = settings.pipelineCache;
                m_placedResources = settings.placedResources;
                m_uploadLocal = settings.vulkanUploadLocal;
                m_opts = settings.vk;
                m_maxLatency = std::max(1, settings.maxFrameLatency);
                HMODULE lib = LoadLibraryW(L"vulkan-1.dll");
                if (!lib)
                {
                    LOG("RHI: Vulkan: vulkan-1.dll missing (no Vulkan driver installed)");
                    return false;
                }
                const auto getInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(lib, "vkGetInstanceProcAddr"));
                if (!getInstanceProcAddr)
                {
                    LOG("RHI: Vulkan: vkGetInstanceProcAddr missing");
                    return false;
                }
                VULKAN_HPP_DEFAULT_DISPATCHER.init(getInstanceProcAddr);
                try
                {
                    return createInstance(settings) && pickDevice() && createLogicalDevice(messages);
                }
                catch (const vk::SystemError& e)
                {
                    LOG("RHI: Vulkan: {}", e.what());
                    return false;
                }
            }

            nvrhi::IDevice* device() override { return m_nvrhi; }
            const std::string& adapterName() const override { return m_adapterName; }
            bool unifiedMemory() const override { return m_unified; }
            uint32_t bindlessTextureLimit() const override { return m_bindless; }
            bool stats(uint64_t& a, uint64_t& b, uint64_t& c) override
            {
                nvrhi::vulkan::getStats(a, b, c);
                return true;
            }
            uint32_t imageCount() const override { return static_cast<uint32_t>(m_images.size()); }
            nvrhi::ITexture* image(uint32_t index) override { return index < m_images.size() ? m_images[index].Get() : nullptr; }
            nvrhi::Format format() const override { return nvrhi::Format::BGRA8_UNORM; }

            bool acquire(uint32_t& index) override
            {
                if (!m_swapchain)
                {
                    return false;
                }
                paceFrame();
                tryExclusive();
                m_acquireIndex = (m_acquireIndex + 1) % m_acquire.size();
                const vk::Semaphore semaphore = m_acquire[m_acquireIndex];
                const vk::Result res = m_device.acquireNextImageKHR(m_swapchain, UINT64_MAX, semaphore, vk::Fence(), &m_image);
                if (res != vk::Result::eSuccess && res != vk::Result::eSuboptimalKHR)
                {
                    logOnce("vkAcquireNextImageKHR", res);
                    return false;
                }
                if (m_image < m_presentFenceArmed.size() && m_presentFenceArmed[m_image])
                {
                    // The presentation engine is done with this image's semaphore once its fence signals.
                    m_presentFenceArmed[m_image] = false;
                    (void)m_device.waitForFences(m_presentFences[m_image], VK_TRUE, 1000000000);
                    m_device.resetFences(m_presentFences[m_image]);
                }
                // The frame's first command list waits for the image.
                vulkanDevice()->queueWaitForSemaphore(nvrhi::CommandQueue::Graphics, VkSemaphore(semaphore), 0);
                index = m_image;
                return true;
            }

            bool present() override
            {
                const vk::Semaphore done = m_presentDone[m_image];
                vulkanDevice()->queueSignalSemaphore(nvrhi::CommandQueue::Graphics, VkSemaphore(done), 0);
                // NVRHI submits waits and signals with the next command list: an empty one carries them.
                m_flush->open();
                m_flush->close();
                m_nvrhi->executeCommandList(m_flush);
                const void* chain = nullptr;
                auto link = [&](auto& st) { st.pNext = const_cast<std::remove_const_t<std::remove_pointer_t<decltype(st.pNext)>>*>(chain); chain = &st; };
                ++m_presentId;
                VkPresentIdKHR id1 = {VK_STRUCTURE_TYPE_PRESENT_ID_KHR};
                VkPresentId2KHR id2 = {VK_STRUCTURE_TYPE_PRESENT_ID_2_KHR};
                const uint64_t id = m_presentId;
                if (m_pacing == 1)
                {
                    id1.swapchainCount = 1;
                    id1.pPresentIds = &id;
                    link(id1);
                }
                else if (m_pacing == 2)
                {
                    id2.swapchainCount = 1;
                    id2.pPresentIds = &id;
                    link(id2);
                }
                VkAntiLagPresentationInfoAMD lag = {VK_STRUCTURE_TYPE_ANTI_LAG_PRESENTATION_INFO_AMD};
                if (m_antiLag)
                {
                    lag.stage = VK_ANTI_LAG_STAGE_PRESENT_AMD;
                    lag.frameIndex = m_presentId;
                    link(lag);
                }
                VkSwapchainPresentFenceInfoKHR fenceInfo = {VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_KHR};
                VkFence fence = m_presentFences.empty() ? VkFence() : VkFence(m_presentFences[m_image]);
                if (!m_presentFences.empty())
                {
                    fenceInfo.swapchainCount = 1;
                    fenceInfo.pFences = &fence;
                    link(fenceInfo);
                    m_presentFenceArmed[m_image] = true;
                }
                const vk::PresentInfoKHR info = vk::PresentInfoKHR().setPNext(chain).setWaitSemaphores(done).setSwapchains(m_swapchain).setImageIndices(m_image);
                const vk::Result res = m_queue.presentKHR(&info);
                if (static_cast<VkResult>(res) == VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT)
                {
                    // Alt-Tab or another window took the display: the swap chain still works windowed; take exclusive again when possible.
                    m_fseHeld = false;
                    m_fseFailures = 0;
                    return true;
                }
                if (res != vk::Result::eSuccess && res != vk::Result::eSuboptimalKHR)
                {
                    logOnce("vkQueuePresentKHR", res);
                    return false;
                }
                return true;
            }

            bool attachWindow(HWND window, uint32_t width, uint32_t height) override
            {
                try
                {
                    if (!createSurface(window))
                    {
                        return false;
                    }
                    if (!m_gpu.getSurfaceSupportKHR(static_cast<uint32_t>(m_family), m_surface))
                    {
                        LOG("RHI: Vulkan: the GPU's graphics queue cannot present to the window");
                        return false;
                    }
                    return createSwapchain(width, height);
                }
                catch (const vk::SystemError& e)
                {
                    LOG("RHI: Vulkan: {}", e.what());
                    return false;
                }
            }

            bool resize(uint32_t width, uint32_t height) override
            {
                m_device.waitIdle();
                destroySwapchain();
                try
                {
                    return createSwapchain(width, height);
                }
                catch (const vk::SystemError& e)
                {
                    LOG("RHI: Vulkan: {}", e.what());
                    return false;
                }
            }

        private:
            nvrhi::vulkan::IDevice* vulkanDevice() const { return static_cast<nvrhi::vulkan::IDevice*>(m_nvrhi.Get()); }

            bool createInstance(const Settings& settings)
            {
                const auto available = vk::enumerateInstanceExtensionProperties();
                m_instanceExtensions = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
                std::vector<const char*> layers;
                const bool debugUtils = settings.validation && hasExtension(available, VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
                if (debugUtils)
                {
                    m_instanceExtensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
                }
                if (settings.vk.presentPacing || settings.vk.swapchainMaintenance || settings.vk.fullScreenExclusive)
                {
                    // Surface queries the present id/wait 2 and swapchain maintenance 1 extensions use.
                    m_surfaceCaps2 = hasExtension(available, VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME);
                    if (m_surfaceCaps2)
                    {
                        m_instanceExtensions.push_back(VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME);
                    }
                }
                if (m_surfaceCaps2 && settings.vk.swapchainMaintenance)
                {
                    if (hasExtension(available, VK_KHR_SURFACE_MAINTENANCE_1_EXTENSION_NAME))
                    {
                        m_instanceExtensions.push_back(VK_KHR_SURFACE_MAINTENANCE_1_EXTENSION_NAME);
                        m_surfaceMaint = true;
                    }
                    else if (hasExtension(available, VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME))
                    {
                        m_instanceExtensions.push_back(VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME);
                        m_surfaceMaint = true;
                    }
                }
                if (settings.validation)
                {
                    const auto installed = vk::enumerateInstanceLayerProperties();
                    const bool found = std::any_of(installed.begin(), installed.end(),
                        [](const vk::LayerProperties& l) { return std::strcmp(l.layerName, "VK_LAYER_KHRONOS_validation") == 0; });
                    if (found)
                    {
                        layers.push_back("VK_LAYER_KHRONOS_validation");
                    }
                    else
                    {
                        LOG("RHI: Vulkan: VK_LAYER_KHRONOS_validation not installed (Vulkan SDK)");
                    }
                }
                const vk::ApplicationInfo app = vk::ApplicationInfo().setPApplicationName("Sacred").setPEngineName("SacredBild")
                    .setApiVersion(VK_API_VERSION_1_3);     // an older driver takes the request and reports what it has
                m_instance = vk::createInstance(vk::InstanceCreateInfo().setPApplicationInfo(&app)
                    .setPEnabledExtensionNames(m_instanceExtensions).setPEnabledLayerNames(layers));
                VULKAN_HPP_DEFAULT_DISPATCHER.init(m_instance);
                if (debugUtils)
                {
                    m_messenger = m_instance.createDebugUtilsMessengerEXT(vk::DebugUtilsMessengerCreateInfoEXT()
                        .setMessageSeverity(vk::DebugUtilsMessageSeverityFlagBitsEXT::eWarning | vk::DebugUtilsMessageSeverityFlagBitsEXT::eError)
                        .setMessageType(vk::DebugUtilsMessageTypeFlagBitsEXT::eGeneral | vk::DebugUtilsMessageTypeFlagBitsEXT::eValidation
                            | vk::DebugUtilsMessageTypeFlagBitsEXT::ePerformance)
                        .setPfnUserCallback(reinterpret_cast<vk::PFN_DebugUtilsMessengerCallbackEXT>(&debugMessage)));
                }
                return true;
            }

            bool createSurface(HWND window)
            {
                m_window = window;
                m_surface = m_instance.createWin32SurfaceKHR(vk::Win32SurfaceCreateInfoKHR()
                    .setHinstance(GetModuleHandleW(nullptr)).setHwnd(window));
                return true;
            }

            // Unified: an integrated GPU, or one whose device-local memory is all host-visible. A discrete GPU always has
            // device-local memory the CPU cannot map, even with resizable BAR (that adds host-visible types beside it).
            static bool detectUnified(const vk::PhysicalDevice& gpu, const vk::PhysicalDeviceProperties& props)
            {
                const vk::PhysicalDeviceMemoryProperties memory = gpu.getMemoryProperties();
                bool deviceLocalOnly = false;
                bool deviceLocalVisible = false;
                for (uint32_t i = 0; i < memory.memoryTypeCount; ++i)
                {
                    const vk::MemoryPropertyFlags flags = memory.memoryTypes[i].propertyFlags;
                    if (flags & vk::MemoryPropertyFlagBits::eDeviceLocal)
                    {
                        const bool visible = (flags & vk::MemoryPropertyFlagBits::eHostVisible) && (flags & vk::MemoryPropertyFlagBits::eHostCoherent);
                        (visible ? deviceLocalVisible : deviceLocalOnly) = true;
                    }
                }
                if (!deviceLocalVisible)
                {
                    return false;
                }
                return props.deviceType == vk::PhysicalDeviceType::eIntegratedGpu || !deviceLocalOnly;
            }

            // The version the device reports decides what comes from extensions; false if the GPU lacks the swapchain or one
            // of the extensions it then needs (the features themselves are queried by the caller).
            static bool planFor(const vk::PhysicalDevice& gpu, const vk::PhysicalDeviceProperties& props, Plan& plan)
            {
                plan = Plan();
                plan.version = props.apiVersion;
                // For tests: SACREDBILD_VULKAN_MAX_MINOR=1 (or 2) makes a newer GPU take the extension path of an older one.
                if (const char* cap = std::getenv("SACREDBILD_VULKAN_MAX_MINOR"))
                {
                    plan.version = std::min(plan.version, VK_MAKE_API_VERSION(0, 1, static_cast<uint32_t>(std::atoi(cap)), 0));
                }
                if (plan.version < VK_API_VERSION_1_1)
                {
                    return false;
                }
                const auto available = gpu.enumerateDeviceExtensionProperties();
                if (!hasExtension(available, VK_KHR_SWAPCHAIN_EXTENSION_NAME))
                {
                    return false;
                }
                plan.dynamicRenderingExt = plan.version < VK_API_VERSION_1_3;
                plan.synchronization2Ext = plan.version < VK_API_VERSION_1_3;
                plan.demoteExt = plan.version < VK_API_VERSION_1_3;
                plan.timelineExt = plan.version < VK_API_VERSION_1_2;
                // VK_KHR_dynamic_rendering needs VK_KHR_depth_stencil_resolve (and VK_KHR_create_renderpass2) below 1.2.
                const bool dynamicRendering = !plan.dynamicRenderingExt || (hasExtension(available, VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME)
                    && (plan.version >= VK_API_VERSION_1_2 || (hasExtension(available, VK_KHR_DEPTH_STENCIL_RESOLVE_EXTENSION_NAME)
                        && hasExtension(available, VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME))));
                return dynamicRendering
                    && (!plan.synchronization2Ext || hasExtension(available, VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME))
                    && (!plan.timelineExt || hasExtension(available, VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME))
                    && (!plan.demoteExt || hasExtension(available, VK_EXT_SHADER_DEMOTE_TO_HELPER_INVOCATION_EXTENSION_NAME));
            }

            // The optional extensions the settings ask for and the device lists (their features are checked by the caller).
            void planOptional(const vk::PhysicalDevice& gpu, Plan& plan) const
            {
                const auto available = gpu.enumerateDeviceExtensionProperties();
                auto has = [&](const char* name) { return hasExtension(available, name); };
                plan.descriptorIndexingExt = plan.version < VK_API_VERSION_1_2 && has(VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME);
                plan.descriptorIndexing = plan.version >= VK_API_VERSION_1_2 || plan.descriptorIndexingExt;
                if (m_opts.presentPacing)
                {
                    plan.presentId = has(VK_KHR_PRESENT_ID_EXTENSION_NAME) && has(VK_KHR_PRESENT_WAIT_EXTENSION_NAME);
                    plan.presentId2 = !plan.presentId && m_surfaceCaps2 && has(VK_KHR_PRESENT_ID_2_EXTENSION_NAME)
                        && has(VK_KHR_PRESENT_WAIT_2_EXTENSION_NAME);
                }
                if (m_opts.lowLatency)
                {
                    plan.antiLag = has(VK_AMD_ANTI_LAG_EXTENSION_NAME);
                    plan.nvLatency = !plan.antiLag && has(VK_NV_LOW_LATENCY_2_EXTENSION_NAME);
                }
                if (m_opts.swapchainMaintenance && m_surfaceMaint)
                {
                    plan.swapMaint = has(VK_KHR_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME);
                    plan.swapMaintExt = !plan.swapMaint && has(VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME);
                    plan.swapMaint = plan.swapMaint || plan.swapMaintExt;
                }
                plan.fullScreenExclusive = m_opts.fullScreenExclusive && m_surfaceCaps2 && has(VK_EXT_FULL_SCREEN_EXCLUSIVE_EXTENSION_NAME);
                if (m_opts.presentMode == 3)
                {
                    plan.fifoLatest = has(VK_KHR_PRESENT_MODE_FIFO_LATEST_READY_EXTENSION_NAME);
                    plan.fifoLatestExt = !plan.fifoLatest && has(VK_EXT_PRESENT_MODE_FIFO_LATEST_READY_EXTENSION_NAME);
                    plan.fifoLatest = plan.fifoLatest || plan.fifoLatestExt;
                }
            }

            bool pickDevice()
            {
                int best = -1;
                for (const vk::PhysicalDevice& gpu : m_instance.enumeratePhysicalDevices())
                {
                    const vk::PhysicalDeviceProperties props = gpu.getProperties();
                    Plan plan;
                    if (!planFor(gpu, props, plan))
                    {
                        continue;
                    }
                    planOptional(gpu, plan);
                    FeatureChain chain(plan);
                    gpu.getFeatures2(&chain.f2);
                    chain.prune(plan);
                    if (!chain.dynamicRenderingOn(plan) || !chain.synchronization2On(plan) || !chain.demoteOn(plan) || !chain.timelineOn(plan))
                    {
                        continue;
                    }
                    const auto families = gpu.getQueueFamilyProperties();
                    int family = -1;
                    for (uint32_t i = 0; i < families.size(); ++i)
                    {
                        if ((families[i].queueFlags & vk::QueueFlagBits::eGraphics) && gpu.getWin32PresentationSupportKHR(i))
                        {
                            family = static_cast<int>(i);
                            break;
                        }
                    }
                    if (family < 0)
                    {
                        continue;
                    }
                    const int score = props.deviceType == vk::PhysicalDeviceType::eDiscreteGpu ? 3
                        : props.deviceType == vk::PhysicalDeviceType::eIntegratedGpu ? 2 : 1;
                    if (score > best)
                    {
                        best = score;
                        m_gpu = gpu;
                        m_plan = plan;
                        m_family = family;
                        m_adapterName = props.deviceName.data();
                    }
                }
                if (best < 0)
                {
                    LOG("RHI: Vulkan: no GPU with Vulkan 1.1 and dynamic rendering, synchronization2, timeline semaphores and demote to helper "
                        "invocation (core in 1.3, else as extensions) that presents to windows");
                    return false;
                }
                const vk::PhysicalDeviceProperties props = m_gpu.getProperties();
                m_unified = detectUnified(m_gpu, props);
                {
                    const vk::PhysicalDeviceMemoryProperties mem = m_gpu.getMemoryProperties();
                    for (uint32_t i = 0; i < mem.memoryHeapCount; ++i)
                    {
                        LOG("RHI: Vulkan: heap {}: {} MB{}", i, mem.memoryHeaps[i].size >> 20,
                            (mem.memoryHeaps[i].flags & vk::MemoryHeapFlagBits::eDeviceLocal) ? ", device-local" : "");
                    }
                    for (uint32_t i = 0; i < mem.memoryTypeCount; ++i)
                    {
                        const vk::MemoryPropertyFlags f = mem.memoryTypes[i].propertyFlags;
                        LOG("RHI: Vulkan: memory type {}: heap {}{}{}{}{}", i, mem.memoryTypes[i].heapIndex,
                            (f & vk::MemoryPropertyFlagBits::eDeviceLocal) ? ", device-local" : "",
                            (f & vk::MemoryPropertyFlagBits::eHostVisible) ? ", host-visible" : "",
                            (f & vk::MemoryPropertyFlagBits::eHostCoherent) ? ", host-coherent" : "",
                            (f & vk::MemoryPropertyFlagBits::eHostCached) ? ", host-cached" : "");
                    }
                }
                LOG("RHI: Vulkan: adapter {} (Vulkan {}.{}.{}, driver {:08x}); dynamic rendering {}, synchronization2 {}, timeline semaphores {}, "
                    "demote to helper invocation {}", m_adapterName, VK_API_VERSION_MAJOR(props.apiVersion),
                    VK_API_VERSION_MINOR(props.apiVersion), VK_API_VERSION_PATCH(props.apiVersion), props.driverVersion,
                    m_plan.dynamicRenderingExt ? "by extension" : "core", m_plan.synchronization2Ext ? "by extension" : "core",
                    m_plan.timelineExt ? "by extension" : "core", m_plan.demoteExt ? "by extension" : "core");
                LOG("RHI: Vulkan: optional: present pacing {} (settings {}), latency reduction {} ({}), swap chain maintenance {} (settings {}), FIFO latest ready {}",
                    m_plan.presentId ? "present_wait" : m_plan.presentId2 ? "present_wait2" : "off", m_opts.presentPacing ? "on" : "off",
                    m_plan.antiLag ? "AMD anti-lag" : m_plan.nvLatency ? "NV low latency 2" : "off", m_opts.lowLatency ? "on" : "off",
                    m_plan.swapMaint ? "on" : "off", m_opts.swapchainMaintenance ? "on" : "off", m_plan.fifoLatest ? "on" : "off");
                m_bindless = 0;
                if (m_plan.descriptorIndexing)
                {
                    vk::PhysicalDeviceDescriptorIndexingPropertiesEXT indexing;
                    vk::PhysicalDeviceProperties2 props2;
                    props2.pNext = &indexing;
                    m_gpu.getProperties2(&props2);
                    m_bindless = std::min(indexing.maxPerStageDescriptorUpdateAfterBindSampledImages,
                        indexing.maxDescriptorSetUpdateAfterBindSampledImages);
                }
                LOG("RHI: Vulkan: bindless textures {} (up to {})",
                    !m_bindless ? "not available" : m_plan.descriptorIndexingExt ? "by extension" : "core", m_bindless);
                LOG("RHI: Vulkan: exclusive full screen {} (settings {})", m_plan.fullScreenExclusive ? "available" : "off", m_opts.fullScreenExclusive ? "on" : "off");
                return true;
            }

            bool createLogicalDevice(nvrhi::IMessageCallback* messages)
            {
                m_deviceExtensions = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
                if (m_plan.dynamicRenderingExt)
                {
                    m_deviceExtensions.push_back(VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME);
                    if (m_plan.version < VK_API_VERSION_1_2)
                    {
                        m_deviceExtensions.push_back(VK_KHR_DEPTH_STENCIL_RESOLVE_EXTENSION_NAME);
                        m_deviceExtensions.push_back(VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME);
                    }
                }
                if (m_plan.synchronization2Ext)
                {
                    m_deviceExtensions.push_back(VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME);
                }
                if (m_plan.timelineExt)
                {
                    m_deviceExtensions.push_back(VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME);
                }
                if (m_plan.demoteExt)
                {
                    m_deviceExtensions.push_back(VK_EXT_SHADER_DEMOTE_TO_HELPER_INVOCATION_EXTENSION_NAME);     // HLSL's discard (dxc's SPIR-V)
                }
                if (m_plan.descriptorIndexingExt)
                {
                    m_deviceExtensions.push_back(VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME);
                }
                if (m_plan.presentId)
                {
                    m_deviceExtensions.push_back(VK_KHR_PRESENT_ID_EXTENSION_NAME);
                    m_deviceExtensions.push_back(VK_KHR_PRESENT_WAIT_EXTENSION_NAME);
                }
                if (m_plan.presentId2)
                {
                    m_deviceExtensions.push_back(VK_KHR_PRESENT_ID_2_EXTENSION_NAME);
                    m_deviceExtensions.push_back(VK_KHR_PRESENT_WAIT_2_EXTENSION_NAME);
                }
                if (m_plan.antiLag)
                {
                    m_deviceExtensions.push_back(VK_AMD_ANTI_LAG_EXTENSION_NAME);
                }
                if (m_plan.nvLatency)
                {
                    m_deviceExtensions.push_back(VK_NV_LOW_LATENCY_2_EXTENSION_NAME);
                }
                if (m_plan.swapMaint)
                {
                    m_deviceExtensions.push_back(m_plan.swapMaintExt ? VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME : VK_KHR_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME);
                }
                if (m_plan.fullScreenExclusive)
                {
                    m_deviceExtensions.push_back(VK_EXT_FULL_SCREEN_EXCLUSIVE_EXTENSION_NAME);
                }
                if (m_plan.fifoLatest)
                {
                    m_deviceExtensions.push_back(m_plan.fifoLatestExt ? VK_EXT_PRESENT_MODE_FIFO_LATEST_READY_EXTENSION_NAME : VK_KHR_PRESENT_MODE_FIFO_LATEST_READY_EXTENSION_NAME);
                }
                FeatureChain chain(m_plan);
                chain.enable(m_plan);
                const float priority = 1.0f;
                const vk::DeviceQueueCreateInfo queue = vk::DeviceQueueCreateInfo().setQueueFamilyIndex(static_cast<uint32_t>(m_family))
                    .setQueuePriorities(priority);
                m_device = m_gpu.createDevice(vk::DeviceCreateInfo().setPNext(&chain.f2).setQueueCreateInfos(queue)
                    .setPEnabledExtensionNames(m_deviceExtensions));
                VULKAN_HPP_DEFAULT_DISPATCHER.init(m_device);
                // NVRHI calls the core names. Below the version that made a function core the device only has its extension's
                // (Vulkan-Hpp aliases a missing one itself, but a driver may also hand out a stub for a core name).
                auto& d = VULKAN_HPP_DEFAULT_DISPATCHER;
                if (m_plan.dynamicRenderingExt)
                {
                    d.vkCmdBeginRendering = d.vkCmdBeginRenderingKHR;
                    d.vkCmdEndRendering = d.vkCmdEndRenderingKHR;
                }
                if (m_plan.synchronization2Ext)
                {
                    d.vkCmdPipelineBarrier2 = d.vkCmdPipelineBarrier2KHR;
                    d.vkCmdWriteTimestamp2 = d.vkCmdWriteTimestamp2KHR;
                    d.vkCmdSetEvent2 = d.vkCmdSetEvent2KHR;
                    d.vkCmdResetEvent2 = d.vkCmdResetEvent2KHR;
                    d.vkCmdWaitEvents2 = d.vkCmdWaitEvents2KHR;
                    d.vkQueueSubmit2 = d.vkQueueSubmit2KHR;
                }
                if (m_plan.timelineExt)
                {
                    d.vkGetSemaphoreCounterValue = d.vkGetSemaphoreCounterValueKHR;
                    d.vkWaitSemaphores = d.vkWaitSemaphoresKHR;
                    d.vkSignalSemaphore = d.vkSignalSemaphoreKHR;
                }
                m_queue = m_device.getQueue(static_cast<uint32_t>(m_family), 0);

                // The saved pipeline cache, if its header is this device's (the driver checks it again).
                std::vector<uint8_t> cacheData;
                if (m_usePipelineCache)
                {
                    const vk::PhysicalDeviceProperties props = m_gpu.getProperties();
                    m_identity.api = static_cast<uint32_t>(Api::Vulkan);
                    m_identity.vendor = props.vendorID;
                    m_identity.device = props.deviceID;
                    m_identity.driver = props.driverVersion;
                    m_identity.extra = PipelineCache::hash(props.pipelineCacheUUID.data(), VK_UUID_SIZE);
                    cacheData = PipelineCache::load(m_identity);
                    VkPipelineCacheHeaderVersionOne header = {};
                    if (cacheData.size() >= sizeof(header))
                    {
                        std::memcpy(&header, cacheData.data(), sizeof(header));
                    }
                    if (!cacheData.empty() && (cacheData.size() < sizeof(header) || header.headerSize < sizeof(header) ||
                        header.headerVersion != VK_PIPELINE_CACHE_HEADER_VERSION_ONE || header.vendorID != props.vendorID ||
                        header.deviceID != props.deviceID ||
                        std::memcmp(header.pipelineCacheUUID, props.pipelineCacheUUID.data(), VK_UUID_SIZE) != 0))
                    {
                        LOG("RHI: Vulkan: the saved pipeline cache is not this device's, starting an empty one");
                        cacheData.clear();
                    }
                }
                nvrhi::vulkan::DeviceDesc desc;
                desc.pipelineCacheData = cacheData.empty() ? nullptr : cacheData.data();
                desc.placedResources = m_placedResources;
                desc.uploadInDeviceLocal = m_uploadLocal >= 2 || (m_uploadLocal == 1 && m_unified);
                desc.pipelineCacheSize = cacheData.size();
                desc.errorCB = messages;
                desc.instance = m_instance;
                desc.physicalDevice = m_gpu;
                desc.device = m_device;
                desc.graphicsQueue = m_queue;
                desc.graphicsQueueIndex = m_family;
                desc.instanceExtensions = m_instanceExtensions.data();
                desc.numInstanceExtensions = m_instanceExtensions.size();
                desc.deviceExtensions = m_deviceExtensions.data();
                desc.numDeviceExtensions = m_deviceExtensions.size();
                m_nvrhi = nvrhi::vulkan::createDevice(desc);
                if (!m_nvrhi)
                {
                    LOG("RHI: Vulkan: NVRHI device creation failed");
                    return false;
                }
                m_flush = m_nvrhi->createCommandList();
                return true;
            }

            // Takes (or takes back) exclusive full screen when the window covers its monitor: every half second at most, since the
            // call fails while the window is smaller than the monitor, minimized or not in front.
            void tryExclusive()
            {
                if (!m_plan.fullScreenExclusive || m_fseHeld || m_fseOff)
                {
                    return;
                }
                const ULONGLONG now = GetTickCount64();
                if (now < m_fseNextTry)
                {
                    return;
                }
                m_fseNextTry = now + 500;
                RECT rect = {};
                MONITORINFO monitor = {sizeof(monitor)};
                if (!GetWindowRect(m_window, &rect) || !GetMonitorInfoW(MonitorFromWindow(m_window, MONITOR_DEFAULTTOPRIMARY), &monitor)
                    || rect.left > monitor.rcMonitor.left || rect.top > monitor.rcMonitor.top
                    || rect.right < monitor.rcMonitor.right || rect.bottom < monitor.rcMonitor.bottom)
                {
                    if (!m_fseLogged)
                    {
                        m_fseLogged = true;
                        LOG("RHI: Vulkan: exclusive full screen waits for the window to cover its monitor (window {},{} - {},{}, monitor {},{} - {},{})",
                            rect.left, rect.top, rect.right, rect.bottom, monitor.rcMonitor.left, monitor.rcMonitor.top, monitor.rcMonitor.right, monitor.rcMonitor.bottom);
                    }
                    return;     // not covering the monitor
                }
                const VkResult r = VULKAN_HPP_DEFAULT_DISPATCHER.vkAcquireFullScreenExclusiveModeEXT(VkDevice(m_device), VkSwapchainKHR(m_swapchain));
                if (r == VK_SUCCESS)
                {
                    m_fseHeld = true;
                    LOG("RHI: Vulkan: exclusive full screen acquired");
                }
                else if (++m_fseFailures == 1 || m_fseFailures == 20)
                {
                    LOG("RHI: Vulkan: exclusive full screen not acquired ({}), trying again", static_cast<int>(r));
                    if (m_fseFailures >= 20)
                    {
                        m_fseOff = true;
                        LOG("RHI: Vulkan: exclusive full screen given up");
                    }
                }
            }

            // Start of a frame: the optional pacing (wait for the display of an earlier frame, the driver's latency reduction).
            void paceFrame()
            {
                auto& d = VULKAN_HPP_DEFAULT_DISPATCHER;
                // Only where presents queue (FIFO modes): with immediate or mailbox there is nothing to hold back, and in a window the
                // desktop compositor shows a frame two or three refreshes after its present (measured: 575 -> 49 fps with VSync off).
                const uint64_t depth = m_maxLatency + 1;
                if (m_pacing && m_queued && m_presentId > depth)
                {
                    // Frame N starts when frame N-depth is on the screen: with a frame latency of 1 the frame before the last two.
                    const uint64_t wait = m_presentId - depth;
                    VkResult r;
                    if (m_pacing == 1)
                    {
                        r = d.vkWaitForPresentKHR(VkDevice(m_device), VkSwapchainKHR(m_swapchain), wait, 100000000);
                    }
                    else
                    {
                        const VkPresentWait2InfoKHR info = {VK_STRUCTURE_TYPE_PRESENT_WAIT_2_INFO_KHR, nullptr, wait, 100000000};
                        r = d.vkWaitForPresent2KHR(VkDevice(m_device), VkSwapchainKHR(m_swapchain), &info);
                    }
                    if (r != VK_SUCCESS && r != VK_TIMEOUT && r != VK_SUBOPTIMAL_KHR)
                    {
                        LOG("RHI: Vulkan: present wait failed ({}), pacing off", static_cast<int>(r));
                        m_pacing = 0;
                    }
                }
                if (m_antiLag)
                {
                    VkAntiLagPresentationInfoAMD stage = {VK_STRUCTURE_TYPE_ANTI_LAG_PRESENTATION_INFO_AMD};
                    stage.stage = VK_ANTI_LAG_STAGE_INPUT_AMD;
                    stage.frameIndex = m_presentId + 1;
                    VkAntiLagDataAMD data = {VK_STRUCTURE_TYPE_ANTI_LAG_DATA_AMD};
                    data.mode = VK_ANTI_LAG_MODE_ON_AMD;
                    data.pPresentationInfo = &stage;
                    d.vkAntiLagUpdateAMD(VkDevice(m_device), &data);
                }
                if (m_nvSemaphore)
                {
                    const uint64_t value = ++m_nvValue;
                    VkLatencySleepInfoNV sleep = {VK_STRUCTURE_TYPE_LATENCY_SLEEP_INFO_NV};
                    sleep.signalSemaphore = VkSemaphore(m_nvSemaphore);
                    sleep.value = value;
                    if (d.vkLatencySleepNV(VkDevice(m_device), VkSwapchainKHR(m_swapchain), &sleep) == VK_SUCCESS)
                    {
                        (void)m_device.waitSemaphores(vk::SemaphoreWaitInfo().setSemaphores(m_nvSemaphore).setValues(value), 100000000);
                    }
                }
            }

            bool createSwapchain(uint32_t width, uint32_t height)
            {
                const vk::SurfaceCapabilitiesKHR caps = m_gpu.getSurfaceCapabilitiesKHR(m_surface);
                const auto formats = m_gpu.getSurfaceFormatsKHR(m_surface);
                const bool hasBgra = std::any_of(formats.begin(), formats.end(), [](const vk::SurfaceFormatKHR& f) {
                    return f.format == vk::Format::eB8G8R8A8Unorm && f.colorSpace == vk::ColorSpaceKHR::eSrgbNonlinear; });
                if (!hasBgra)
                {
                    LOG("RHI: Vulkan: the surface has no B8G8R8A8_UNORM format");
                    return false;
                }
                const auto modes = m_gpu.getSurfacePresentModesKHR(m_surface);
                auto has = [&](vk::PresentModeKHR m) { return std::find(modes.begin(), modes.end(), m) != modes.end(); };
                // VSync off: tearing (immediate) where the driver offers it, else mailbox (no tearing, newest frame wins).
                m_mode = m_vsync ? vk::PresentModeKHR::eFifo
                    : has(vk::PresentModeKHR::eImmediate) ? vk::PresentModeKHR::eImmediate
                    : has(vk::PresentModeKHR::eMailbox) ? vk::PresentModeKHR::eMailbox : vk::PresentModeKHR::eFifo;
                if (m_opts.presentMode == 1 && has(vk::PresentModeKHR::eMailbox))
                {
                    m_mode = vk::PresentModeKHR::eMailbox;
                }
                else if (m_opts.presentMode == 2 && m_vsync && has(vk::PresentModeKHR::eFifoRelaxed))
                {
                    m_mode = vk::PresentModeKHR::eFifoRelaxed;
                }
                else if (m_opts.presentMode == 3 && m_vsync && m_plan.fifoLatest && has(vk::PresentModeKHR::eFifoLatestReady))
                {
                    m_mode = vk::PresentModeKHR::eFifoLatestReady;
                }
                else if (m_opts.presentMode != 0)
                {
                    LOG("RHI: Vulkan: present mode setting {} not available here (VSync {}), using the default", m_opts.presentMode, m_vsync ? "on" : "off");
                }
                m_queued = m_mode != vk::PresentModeKHR::eImmediate && m_mode != vk::PresentModeKHR::eMailbox;
                LOG("RHI: Vulkan: present mode {}", vk::to_string(m_mode));
                uint32_t count = std::max(3u, caps.minImageCount);
                if (caps.maxImageCount)
                {
                    count = std::min(count, caps.maxImageCount);
                }
                vk::Extent2D extent(width, height);
                if (caps.currentExtent.width != UINT32_MAX)
                {
                    extent = caps.currentExtent;
                }
                // Optional per-swapchain features, probed with the surface: present id/wait 2 want a flag at creation.
                m_pacing = 0;
                vk::SwapchainCreateFlagsKHR flags;
                if (m_plan.presentId)
                {
                    m_pacing = 1;
                }
                else if (m_plan.presentId2 && m_surfaceCaps2)
                {
                    VkPhysicalDeviceSurfaceInfo2KHR surfaceInfo = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SURFACE_INFO_2_KHR};
                    surfaceInfo.surface = VkSurfaceKHR(m_surface);
                    VkSurfaceCapabilitiesPresentId2KHR idCaps = {VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_PRESENT_ID_2_KHR};
                    VkSurfaceCapabilitiesPresentWait2KHR waitCaps = {VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_PRESENT_WAIT_2_KHR};
                    idCaps.pNext = &waitCaps;
                    VkSurfaceCapabilities2KHR caps2 = {VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_2_KHR};
                    caps2.pNext = &idCaps;
                    if (VULKAN_HPP_DEFAULT_DISPATCHER.vkGetPhysicalDeviceSurfaceCapabilities2KHR(VkPhysicalDevice(m_gpu), &surfaceInfo, &caps2) == VK_SUCCESS
                        && idCaps.presentId2Supported && waitCaps.presentWait2Supported)
                    {
                        m_pacing = 2;
                        flags = vk::SwapchainCreateFlagsKHR(static_cast<VkFlags>(VK_SWAPCHAIN_CREATE_PRESENT_ID_2_BIT_KHR | VK_SWAPCHAIN_CREATE_PRESENT_WAIT_2_BIT_KHR));
                    }
                }
                if (m_opts.presentPacing && !m_pacing)
                {
                    LOG("RHI: Vulkan: present pacing not available (needs present_id and present_wait, or their version 2, on this surface)");
                }
                m_antiLag = m_plan.antiLag;
                const void* chain = nullptr;
                auto link = [&](auto& st) { st.pNext = const_cast<std::remove_const_t<std::remove_pointer_t<decltype(st.pNext)>>*>(chain); chain = &st; };
                VkSwapchainLatencyCreateInfoNV latency = {VK_STRUCTURE_TYPE_SWAPCHAIN_LATENCY_CREATE_INFO_NV};
                if (m_plan.nvLatency)
                {
                    latency.latencyModeEnable = VK_TRUE;
                    link(latency);
                }
                VkSurfaceFullScreenExclusiveInfoEXT fseInfo = {VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_INFO_EXT};
                VkSurfaceFullScreenExclusiveWin32InfoEXT fseWin32 = {VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_WIN32_INFO_EXT};
                if (m_plan.fullScreenExclusive)
                {
                    fseInfo.fullScreenExclusive = VK_FULL_SCREEN_EXCLUSIVE_APPLICATION_CONTROLLED_EXT;
                    fseWin32.hmonitor = MonitorFromWindow(m_window, MONITOR_DEFAULTTOPRIMARY);
                    fseInfo.pNext = &fseWin32;
                    link(fseInfo);
                }
                m_fseHeld = false;
                m_fseNextTry = 0;
                m_swapchain = m_device.createSwapchainKHR(vk::SwapchainCreateInfoKHR().setPNext(chain).setFlags(flags)
                    .setSurface(m_surface).setMinImageCount(count).setImageFormat(vk::Format::eB8G8R8A8Unorm)
                    .setImageColorSpace(vk::ColorSpaceKHR::eSrgbNonlinear).setImageExtent(extent).setImageArrayLayers(1)
                    .setImageUsage(vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferDst)
                    .setImageSharingMode(vk::SharingMode::eExclusive).setPreTransform(caps.currentTransform)
                    .setCompositeAlpha(vk::CompositeAlphaFlagBitsKHR::eOpaque).setPresentMode(m_mode).setClipped(true));
                if (m_plan.nvLatency)
                {
                    const vk::SemaphoreTypeCreateInfo timeline = vk::SemaphoreTypeCreateInfo().setSemaphoreType(vk::SemaphoreType::eTimeline);
                    m_nvSemaphore = m_device.createSemaphore(vk::SemaphoreCreateInfo().setPNext(&timeline));
                    m_nvValue = 0;
                    VkLatencySleepModeInfoNV mode = {VK_STRUCTURE_TYPE_LATENCY_SLEEP_MODE_INFO_NV};
                    mode.lowLatencyMode = VK_TRUE;
                    if (VULKAN_HPP_DEFAULT_DISPATCHER.vkSetLatencySleepModeNV(VkDevice(m_device), VkSwapchainKHR(m_swapchain), &mode) != VK_SUCCESS)
                    {
                        m_device.destroySemaphore(m_nvSemaphore);
                        m_nvSemaphore = nullptr;
                    }
                }
                LOG("RHI: Vulkan: pacing {}, latency reduction {}, present fences {}", m_pacing == 1 ? "present_wait" : m_pacing == 2 ? "present_wait2" : "off",
                    m_antiLag ? "AMD anti-lag" : m_nvSemaphore ? "NV low latency 2" : "off", m_plan.swapMaint ? "on" : "off");
                const auto images = m_device.getSwapchainImagesKHR(m_swapchain);
                for (const vk::Image& img : images)
                {
                    nvrhi::TextureDesc desc;
                    desc.width = extent.width;
                    desc.height = extent.height;
                    desc.format = nvrhi::Format::BGRA8_UNORM;
                    desc.debugName = "swap chain image";
                    desc.isRenderTarget = true;
                    desc.initialState = nvrhi::ResourceStates::Present;
                    desc.keepInitialState = true;
                    m_images.push_back(m_nvrhi->createHandleForNativeTexture(nvrhi::ObjectTypes::VK_Image,
                        nvrhi::Object(static_cast<uint64_t>(VkImage(img))), desc));
                    m_presentDone.push_back(m_device.createSemaphore(vk::SemaphoreCreateInfo()));
                    if (m_plan.swapMaint)
                    {
                        m_presentFences.push_back(m_device.createFence(vk::FenceCreateInfo()));
                    }
                }
                m_presentFenceArmed.assign(images.size(), false);
                while (m_acquire.size() < images.size() + 1)
                {
                    m_acquire.push_back(m_device.createSemaphore(vk::SemaphoreCreateInfo()));
                }
                return true;
            }

            void destroySwapchain()
            {
                m_images.clear();
                if (m_device)
                {
                    for (size_t i = 0; i < m_presentFences.size(); ++i)
                    {
                        if (m_presentFenceArmed[i])
                        {
                            (void)m_device.waitForFences(m_presentFences[i], VK_TRUE, 1000000000);
                        }
                        m_device.destroyFence(m_presentFences[i]);
                    }
                    if (m_nvSemaphore)
                    {
                        m_device.destroySemaphore(m_nvSemaphore);
                    }
                    for (vk::Semaphore s : m_presentDone)
                    {
                        m_device.destroySemaphore(s);
                    }
                }
                m_presentDone.clear();
                m_presentFences.clear();
                m_presentFenceArmed.clear();
                m_nvSemaphore = nullptr;
                if (m_swapchain && m_fseHeld)
                {
                    (void)VULKAN_HPP_DEFAULT_DISPATCHER.vkReleaseFullScreenExclusiveModeEXT(VkDevice(m_device), VkSwapchainKHR(m_swapchain));
                    m_fseHeld = false;
                }
                if (m_swapchain)
                {
                    m_device.destroySwapchainKHR(m_swapchain);
                    m_swapchain = nullptr;
                }
            }

            void logOnce(const char* call, vk::Result res)
            {
                if (!m_failed)
                {
                    m_failed = true;
                    LOG("RHI: Vulkan: {} failed ({})", call, vk::to_string(res));
                }
            }

        public:
            bool pipelineCache(PipelineCache::Identity& id, std::vector<uint8_t>* out, size_t& size) override
            {
                if (!m_usePipelineCache || !m_nvrhi)
                {
                    return false;
                }
                id = m_identity;
                std::vector<uint8_t> data;
                if (!nvrhi::vulkan::getPipelineCacheData(m_nvrhi.Get(), out ? *out : data))
                {
                    return false;
                }
                size = out ? out->size() : data.size();
                return true;
            }

        private:
            Settings::VulkanOptions m_opts;
            uint64_t m_maxLatency = 1;
            bool m_surfaceCaps2 = false;        // instance: VK_KHR_get_surface_capabilities2
            bool m_surfaceMaint = false;        // instance: VK_KHR/EXT_surface_maintenance1
            int m_pacing = 0;                   // 0 off, 1 present_id + present_wait, 2 their version 2
            bool m_antiLag = false;
            HWND m_window = nullptr;
            bool m_fseHeld = false;             // exclusive full screen acquired
            bool m_fseOff = false;              // gave up after repeated failures
            int m_fseFailures = 0;
            bool m_fseLogged = false;
            ULONGLONG m_fseNextTry = 0;
            bool m_queued = false;              // the present mode queues frames (FIFO family)
            uint64_t m_presentId = 0;
            std::vector<vk::Fence> m_presentFences;     // per image, with swapchain maintenance: signaled when its presentation is done with the semaphore
            std::vector<bool> m_presentFenceArmed;
            vk::Semaphore m_nvSemaphore;                // VK_NV_low_latency2's timeline semaphore
            uint64_t m_nvValue = 0;
            bool m_usePipelineCache = false;
            bool m_placedResources = true;
            int m_uploadLocal = 0;
            PipelineCache::Identity m_identity;
            vk::Instance m_instance;
            vk::DebugUtilsMessengerEXT m_messenger;
            vk::SurfaceKHR m_surface;
            vk::PhysicalDevice m_gpu;
            int m_family = -1;
            vk::Device m_device;
            vk::Queue m_queue;
            vk::SwapchainKHR m_swapchain;
            vk::PresentModeKHR m_mode = vk::PresentModeKHR::eFifo;
            std::vector<nvrhi::TextureHandle> m_images;
            std::vector<vk::Semaphore> m_presentDone;     // per image: rendering done, presentation may start
            std::vector<vk::Semaphore> m_acquire;         // ring: image acquired, rendering may start
            size_t m_acquireIndex = 0;
            uint32_t m_image = 0;
            std::vector<const char*> m_instanceExtensions;
            std::vector<const char*> m_deviceExtensions;
            nvrhi::DeviceHandle m_nvrhi;
            nvrhi::CommandListHandle m_flush;
            Plan m_plan;
            std::string m_adapterName;
            bool m_unified = false;
            uint32_t m_bindless = 0;      // bindlessTextureLimit()
            bool m_vsync = true;
            bool m_failed = false;
        };
    }

    std::unique_ptr<Backend> makeVulkan()
    {
        return std::make_unique<VulkanBackend>();
    }
}
