#include "rhi/backend.h"

#include "log.h"

#include <nvrhi/vulkan.h>
#include <vulkan/vulkan.hpp>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <string>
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
            }
            FeatureChain(const FeatureChain&) = delete;
            FeatureChain& operator=(const FeatureChain&) = delete;

            // The four features, whichever structure carries them for this plan.
            bool dynamicRenderingOn(const Plan& p) const { return p.dynamicRenderingExt ? dynamicRendering.dynamicRendering : f13.dynamicRendering; }
            bool synchronization2On(const Plan& p) const { return p.synchronization2Ext ? synchronization2.synchronization2 : f13.synchronization2; }
            bool timelineOn(const Plan& p) const { return p.timelineExt ? timeline.timelineSemaphore : f12.timelineSemaphore; }
            bool demoteOn(const Plan& p) const { return p.demoteExt ? demote.shaderDemoteToHelperInvocation : f13.shaderDemoteToHelperInvocation; }

            void enable(const Plan& p)
            {
                (p.dynamicRenderingExt ? dynamicRendering.dynamicRendering : f13.dynamicRendering) = VK_TRUE;
                (p.synchronization2Ext ? synchronization2.synchronization2 : f13.synchronization2) = VK_TRUE;
                (p.timelineExt ? timeline.timelineSemaphore : f12.timelineSemaphore) = VK_TRUE;
                (p.demoteExt ? demote.shaderDemoteToHelperInvocation : f13.shaderDemoteToHelperInvocation) = VK_TRUE;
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
                m_acquireIndex = (m_acquireIndex + 1) % m_acquire.size();
                const vk::Semaphore semaphore = m_acquire[m_acquireIndex];
                const vk::Result res = m_device.acquireNextImageKHR(m_swapchain, UINT64_MAX, semaphore, vk::Fence(), &m_image);
                if (res != vk::Result::eSuccess && res != vk::Result::eSuboptimalKHR)
                {
                    logOnce("vkAcquireNextImageKHR", res);
                    return false;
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
                const vk::PresentInfoKHR info = vk::PresentInfoKHR().setWaitSemaphores(done).setSwapchains(m_swapchain).setImageIndices(m_image);
                const vk::Result res = m_queue.presentKHR(&info);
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
                    FeatureChain chain(plan);
                    gpu.getFeatures2(&chain.f2);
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
                m_swapchain = m_device.createSwapchainKHR(vk::SwapchainCreateInfoKHR()
                    .setSurface(m_surface).setMinImageCount(count).setImageFormat(vk::Format::eB8G8R8A8Unorm)
                    .setImageColorSpace(vk::ColorSpaceKHR::eSrgbNonlinear).setImageExtent(extent).setImageArrayLayers(1)
                    .setImageUsage(vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferDst)
                    .setImageSharingMode(vk::SharingMode::eExclusive).setPreTransform(caps.currentTransform)
                    .setCompositeAlpha(vk::CompositeAlphaFlagBitsKHR::eOpaque).setPresentMode(m_mode).setClipped(true));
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
                }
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
                    for (vk::Semaphore s : m_presentDone)
                    {
                        m_device.destroySemaphore(s);
                    }
                }
                m_presentDone.clear();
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
            bool m_vsync = true;
            bool m_failed = false;
        };
    }

    std::unique_ptr<Backend> makeVulkan()
    {
        return std::make_unique<VulkanBackend>();
    }
}
