// A stand-in vulkan-1.dll for the tests that attach Toolscreen after the loader. Like the real one, it returns the exported
// vkCreateInstance from vkGetInstanceProcAddr. Every function that needs no real behavior here only counts its calls.

#define VK_USE_PLATFORM_WIN32_KHR
#define VK_NO_PROTOTYPES
#include <windows.h>

#include <vulkan/vulkan.h>

#include <atomic>
#include <cstdint>
#include <cstring>

static std::atomic<uintptr_t> g_lastHandle{ 0x1000 };
static std::atomic<int> g_calls{ 0 };

template <typename Handle>
static VkResult Create(Handle* handle) {
    *handle = (Handle)(g_lastHandle += 0x10);
    return VK_SUCCESS;
}

static VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice, const VkDeviceCreateInfo*, const VkAllocationCallbacks*, VkDevice* device) {
    return Create(device);
}

static VkResult VKAPI_CALL CountCall() {
    ++g_calls;
    return VK_SUCCESS;
}

static PFN_vkVoidFunction VKAPI_CALL GetDeviceProcAddr(VkDevice, const char*) { return reinterpret_cast<PFN_vkVoidFunction>(&CountCall); }

extern "C" {

__declspec(dllexport) int FakeVulkanCalls() { return g_calls; }

__declspec(dllexport) VkResult VKAPI_CALL vkCreateInstance(const VkInstanceCreateInfo*, const VkAllocationCallbacks*, VkInstance* instance) {
    ++g_calls;
    return Create(instance);
}

__declspec(dllexport) PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance, const char* name) {
    if (strcmp(name, "vkCreateInstance") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&vkCreateInstance);
    if (strcmp(name, "vkGetInstanceProcAddr") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&vkGetInstanceProcAddr);
    if (!instance) return nullptr;
    if (strcmp(name, "vkCreateDevice") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&CreateDevice);
    if (strcmp(name, "vkGetDeviceProcAddr") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&GetDeviceProcAddr);
    return reinterpret_cast<PFN_vkVoidFunction>(&CountCall);
}

}
