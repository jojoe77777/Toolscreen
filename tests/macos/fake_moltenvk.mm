// Stands in for the libMoltenVK.dylib that Minecraft brings. With FAKE_VULKAN_LOADER it is a Vulkan loader instead: it opens the
// libMoltenVK.dylib next to it on first use, looks that library's functions up with dlsym and passes calls on, as Khronos's does.
#include "platform/macos/cocoa.h"

#include "fake_moltenvk.h"

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <vulkan/vulkan_macos.h>
#include <vulkan/vulkan_metal.h>

#include <cstdint>
#include <cstring>
#include <string>

#define EXPORT extern "C" __attribute__((visibility("default")))

static FakeVulkanState g_state;
EXPORT FakeVulkanState* GetFakeVulkanState() { return &g_state; }

EXPORT PFN_vkVoidFunction vkGetInstanceProcAddr(VkInstance instance, const char* name);

template <typename Function> static PFN_vkVoidFunction Erase(Function* function) { return reinterpret_cast<PFN_vkVoidFunction>(function); }

#ifdef FAKE_VULKAN_LOADER

#include <dlfcn.h>

static void* OpenDriver() {
    static void* const driver = [] {
        Dl_info info{};
        dladdr(reinterpret_cast<const void*>(&vkGetInstanceProcAddr), &info);
        const std::string path = info.dli_fname;
        return dlopen((path.substr(0, path.rfind('/') + 1) + "libMoltenVK.dylib").c_str(), RTLD_LAZY | RTLD_LOCAL);
    }();
    return driver;
}

template <typename Function> static Function FindInDriver(const char* name) {
    return reinterpret_cast<Function>(dlsym(OpenDriver(), name));
}

EXPORT VkResult vkCreateInstance(const VkInstanceCreateInfo* info, const VkAllocationCallbacks* allocator, VkInstance* instance) {
    static int depth = 0;
    ++g_state.createInstanceCalls;
    if (depth > 0) {
        g_state.recursion = true;
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    ++depth;
    const VkResult result = FindInDriver<PFN_vkCreateInstance>("vkCreateInstance")(info, allocator, instance);
    --depth;
    return result;
}

EXPORT VkResult vkEnumerateInstanceVersion(uint32_t* version) {
    return FindInDriver<PFN_vkEnumerateInstanceVersion>("vkEnumerateInstanceVersion")(version);
}

EXPORT PFN_vkVoidFunction vkGetInstanceProcAddr(VkInstance instance, const char* name) {
    if (std::strcmp(name, "vkGetInstanceProcAddr") == 0) return Erase(&vkGetInstanceProcAddr);
    if (std::strcmp(name, "vkCreateInstance") == 0) return Erase(&vkCreateInstance);
    if (std::strcmp(name, "vkEnumerateInstanceVersion") == 0) return Erase(&vkEnumerateInstanceVersion);
    return FindInDriver<PFN_vkGetInstanceProcAddr>("vkGetInstanceProcAddr")(instance, name);
}

#else

template <typename Handle> static Handle NewHandle() {
    static std::uintptr_t last = 0x1000;
    return (Handle)(last += 0x10);
}

static VkResult DoNothing() { return VK_SUCCESS; }

EXPORT VkResult vkCreateInstance(const VkInstanceCreateInfo*, const VkAllocationCallbacks*, VkInstance* instance) {
    ++g_state.createInstanceCalls;
    *instance = NewHandle<VkInstance>();
    return VK_SUCCESS;
}

EXPORT VkResult vkEnumerateInstanceVersion(uint32_t* version) {
    *version = VK_API_VERSION_1_2;
    return VK_SUCCESS;
}

static VkResult EnumerateDeviceExtensions(VkPhysicalDevice, const char*, uint32_t* count, VkExtensionProperties* properties) {
    const char* const names[] = { VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME, VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME, VK_KHR_SWAPCHAIN_EXTENSION_NAME };
    if (properties) {
        for (uint32_t i = 0; i < *count && i < 3; ++i) strlcpy(properties[i].extensionName, names[i], VK_MAX_EXTENSION_NAME_SIZE);
    }
    *count = 3;
    return VK_SUCCESS;
}

static void GetProperties(VkPhysicalDevice, VkPhysicalDeviceProperties* properties) {
    *properties = {};
    properties->apiVersion = VK_API_VERSION_1_2;
}

static void GetFeatures2(VkPhysicalDevice, VkPhysicalDeviceFeatures2* features) {
    for (auto* next = static_cast<VkBaseOutStructure*>(features->pNext); next; next = next->pNext) {
        if (next->sType != VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES) continue;
        reinterpret_cast<VkPhysicalDeviceDynamicRenderingFeatures*>(next)->dynamicRendering = VK_TRUE;
    }
}

static VkResult CreateDevice(VkPhysicalDevice, const VkDeviceCreateInfo* info, const VkAllocationCallbacks*, VkDevice* device) {
    ++g_state.createDeviceCalls;
    g_state.hostMemoryEnabled = g_state.dynamicRenderingEnabled = false;
    if (g_state.refuseNextDevice) {
        g_state.refuseNextDevice = false;
        return VK_ERROR_EXTENSION_NOT_PRESENT;
    }
    for (uint32_t i = 0; i < info->enabledExtensionCount; ++i) {
        const char* const name = info->ppEnabledExtensionNames[i];
        g_state.hostMemoryEnabled = g_state.hostMemoryEnabled || std::strcmp(name, VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME) == 0;
        g_state.dynamicRenderingEnabled = g_state.dynamicRenderingEnabled || std::strcmp(name, VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME) == 0;
    }
    *device = NewHandle<VkDevice>();
    return VK_SUCCESS;
}

static void GetDeviceQueue(VkDevice, uint32_t, uint32_t, VkQueue* queue) { *queue = NewHandle<VkQueue>(); }

static VkResult CreateMetalSurface(VkInstance, const VkMetalSurfaceCreateInfoEXT*, const VkAllocationCallbacks*, VkSurfaceKHR* surface) {
    ++g_state.metalSurfaces;
    *surface = NewHandle<VkSurfaceKHR>();
    return VK_SUCCESS;
}

static VkResult CreateMacOSSurface(VkInstance, const VkMacOSSurfaceCreateInfoMVK*, const VkAllocationCallbacks*, VkSurfaceKHR* surface) {
    ++g_state.macosSurfaces;
    *surface = NewHandle<VkSurfaceKHR>();
    return VK_SUCCESS;
}

static VkResult GetSurfaceCapabilities(VkPhysicalDevice, VkSurfaceKHR, VkSurfaceCapabilitiesKHR* capabilities) {
    *capabilities = {};
    capabilities->supportedUsageFlags =
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    return VK_SUCCESS;
}

static VkResult CreateSwapchain(VkDevice, const VkSwapchainCreateInfoKHR* info, const VkAllocationCallbacks*, VkSwapchainKHR* swapchain) {
    ++g_state.createSwapchainCalls;
    g_state.swapchainUsage = info->imageUsage;
    *swapchain = NewHandle<VkSwapchainKHR>();
    return VK_SUCCESS;
}

static VkResult GetSwapchainImages(VkDevice, VkSwapchainKHR, uint32_t* count, VkImage* images) {
    for (uint32_t i = 0; images && i < *count && i < 3; ++i) images[i] = NewHandle<VkImage>();
    *count = 3;
    return VK_SUCCESS;
}

static VkResult AllocateCommandBuffers(VkDevice, const VkCommandBufferAllocateInfo* info, VkCommandBuffer* buffers) {
    for (uint32_t i = 0; i < info->commandBufferCount; ++i) buffers[i] = NewHandle<VkCommandBuffer>();
    return VK_SUCCESS;
}

static void CmdBlitImage(VkCommandBuffer, VkImage, VkImageLayout, VkImage, VkImageLayout, uint32_t, const VkImageBlit*, VkFilter) {
    ++g_state.blitCalls;
}

static VkResult QueuePresent(VkQueue, const VkPresentInfoKHR*) {
    ++g_state.presentCalls;
    return VK_SUCCESS;
}

static PFN_vkVoidFunction GetDeviceProcAddr(VkDevice, const char* name);

struct NamedFunction {
    const char* name;
    PFN_vkVoidFunction function;
};

static PFN_vkVoidFunction FindFunction(const char* name) {
    static const NamedFunction functions[] = {
        { "vkEnumerateDeviceExtensionProperties", Erase(&EnumerateDeviceExtensions) },
        { "vkGetPhysicalDeviceProperties", Erase(&GetProperties) },
        { "vkGetPhysicalDeviceFeatures2", Erase(&GetFeatures2) },
        { "vkCreateDevice", Erase(&CreateDevice) },
        { "vkGetDeviceProcAddr", Erase(&GetDeviceProcAddr) },
        { "vkGetDeviceQueue", Erase(&GetDeviceQueue) },
        { "vkCreateMetalSurfaceEXT", Erase(&CreateMetalSurface) },
        { "vkCreateMacOSSurfaceMVK", Erase(&CreateMacOSSurface) },
        { "vkGetPhysicalDeviceSurfaceCapabilitiesKHR", Erase(&GetSurfaceCapabilities) },
        { "vkCreateSwapchainKHR", Erase(&CreateSwapchain) },
        { "vkGetSwapchainImagesKHR", Erase(&GetSwapchainImages) },
        { "vkAllocateCommandBuffers", Erase(&AllocateCommandBuffers) },
        { "vkCmdBlitImage", Erase(&CmdBlitImage) },
        { "vkQueuePresentKHR", Erase(&QueuePresent) },
    };
    for (const NamedFunction& entry : functions) {
        if (std::strcmp(name, entry.name) == 0) return entry.function;
    }
    return Erase(&DoNothing);
}

static PFN_vkVoidFunction GetDeviceProcAddr(VkDevice, const char* name) { return FindFunction(name); }

EXPORT PFN_vkVoidFunction vkGetInstanceProcAddr(VkInstance instance, const char* name) {
    if (std::strcmp(name, "vkGetInstanceProcAddr") == 0) return Erase(&vkGetInstanceProcAddr);
    if (std::strcmp(name, "vkCreateInstance") == 0) return Erase(&vkCreateInstance);
    if (std::strcmp(name, "vkEnumerateInstanceVersion") == 0) return Erase(&vkEnumerateInstanceVersion);
    return instance ? FindFunction(name) : nullptr; // MoltenVK knows only the global functions without an instance
}

#endif
