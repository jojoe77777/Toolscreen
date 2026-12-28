// The way of Minecraft's Vulkan calls through the real hooks of Toolscreen to a fake MoltenVK.
#include "platform/macos/cocoa.h"

#include "platform/macos/import_rebinding.h"
#include "platform/vulkan_capture.h"
#include "render/vulkan/vulkan_hooks.h"
#include "vulkan_test_support.h"

namespace {

struct Game {
    explicit Game(const char* file) {
        platform::macos::InstallImportRebinding();
        const Caller lwjgl("hook_test_caller_1.dylib");
        const Caller sdl("hook_test_caller_2.dylib");
        library = OpenTestLibrary(file);
        getInstanceProcAddr = lwjgl.Find<PFN_vkGetInstanceProcAddr>(library, "vkGetInstanceProcAddr");
        Check(getInstanceProcAddr && reinterpret_cast<void*>(getInstanceProcAddr) != dlsym(library, "vkGetInstanceProcAddr"), "the game gets a wrapper");
        Check(sdl.lookup(library, "vkGetInstanceProcAddr") == reinterpret_cast<void*>(getInstanceProcAddr), "SDL gets the same address");
        const VkInstanceCreateInfo info{ VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
        Check(Find<PFN_vkCreateInstance>("vkCreateInstance")(&info, nullptr, &instance) == VK_SUCCESS, "vkCreateInstance");
    }

    template <typename Function> Function Find(const char* name) const { return reinterpret_cast<Function>(getInstanceProcAddr(instance, name)); }
    template <typename Function> Function FindInDevice(const char* name) const {
        return reinterpret_cast<Function>(Find<PFN_vkGetDeviceProcAddr>("vkGetDeviceProcAddr")(device, name));
    }

    VkResult CreateDevice() {
        const char* const extensions[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
        VkDeviceCreateInfo info{ VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
        info.enabledExtensionCount = 1;
        info.ppEnabledExtensionNames = extensions;
        return Find<PFN_vkCreateDevice>("vkCreateDevice")(reinterpret_cast<VkPhysicalDevice>(0x10), &info, nullptr, &device);
    }

    void* library = nullptr;
    PFN_vkGetInstanceProcAddr getInstanceProcAddr = nullptr;
    VkInstance instance = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
};

void DeviceAndSwapchainTracked() {
    Game game("libMoltenVK.dylib");
    const FakeVulkanState& state = StateOf(game.library);
    Check(game.CreateDevice() == VK_SUCCESS, "vkCreateDevice");
    Check(state.hostMemoryEnabled, "external host memory is on, for the virtual camera");
    Check(state.dynamicRenderingEnabled, "dynamic rendering is on");
    const auto snapshot = VulkanHooks::GetSnapshot();
    Check(snapshot->instance == game.instance && snapshot->devices.contains(game.device), "instance and device are tracked");
    Check(VulkanHooks::LoadRealFunction("vkCreateDevice", nullptr) != game.Find<PFN_vkVoidFunction>("vkCreateDevice"),
          "Toolscreen's own calls do not come back to its hooks");

    VkSwapchainCreateInfoKHR info{ VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
    info.imageFormat = VK_FORMAT_B8G8R8A8_UNORM;
    info.imageExtent = { 640, 480 };
    info.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    Check(game.FindInDevice<PFN_vkCreateSwapchainKHR>("vkCreateSwapchainKHR")(game.device, &info, nullptr, &swapchain) == VK_SUCCESS, "vkCreateSwapchainKHR");
    Check((state.swapchainUsage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) != 0, "Toolscreen may draw into the swapchain");
    std::uint32_t count = 3;
    VkImage images[3]{};
    game.FindInDevice<PFN_vkGetSwapchainImagesKHR>("vkGetSwapchainImagesKHR")(game.device, swapchain, &count, images);
    Check(VulkanHooks::GetSnapshot()->images.contains(images[2]), "its images are tracked");

    // Before a window is visible the hooks only pass calls on.
    VkQueue queue = VK_NULL_HANDLE;
    game.FindInDevice<PFN_vkGetDeviceQueue>("vkGetDeviceQueue")(game.device, 0, 0, &queue);
    const VkPresentInfoKHR present{ VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
    Check(game.FindInDevice<PFN_vkQueuePresentKHR>("vkQueuePresentKHR")(queue, &present) == VK_SUCCESS && state.presentCalls == 1, "a present arrives once");
    Check(!platform::vulkan_capture::WantsComposition(), "there is no second picture for OBS");
}

void DeviceWithoutExtras() {
    Game game("libMoltenVK.dylib");
    FakeVulkanState& state = StateOf(game.library);
    state.refuseNextDevice = true;
    Check(game.CreateDevice() == VK_SUCCESS && state.createDeviceCalls == 2, "a refused device is made again");
    Check(!state.hostMemoryEnabled && !state.dynamicRenderingEnabled, "with what the game asked for");
}

void ThroughALoader() {
    Game game("libvulkan.1.dylib");
    Check(!StateOf(game.library).recursion, "the loader did not reach itself");
    Check(game.CreateDevice() == VK_SUCCESS, "vkCreateDevice");
    Check(VulkanHooks::GetSnapshot()->devices.contains(game.device), "the device is tracked");
}

} // namespace

int main(int argc, char** argv) {
    @autoreleasepool {
        return RunTests(argc, argv, {
            { "device_and_swapchain_tracked", &DeviceAndSwapchainTracked },
            { "device_without_extras", &DeviceWithoutExtras },
            { "through_a_loader", &ThroughALoader },
        });
    }
}
