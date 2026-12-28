#pragma once

#include "platform/platform_types.h"

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan.h>

namespace VulkanHooks {
struct SwapchainMetadata;
}

// What the shared Vulkan hooks need from the system. Called on the game's threads.
namespace platform::vulkan {

// Returns Toolscreen's wrapper for a function that creates a VkSurfaceKHR for a window, and real for any other name.
// The wrapper reports the window through VulkanHooks::TrackSurface.
PFN_vkVoidFunction WrapSurfaceFunction(const char* name, PFN_vkVoidFunction real);

// Device functions below OBS's capture layer, for Toolscreen's own work. Null: use the game's.
PFN_vkGetDeviceProcAddr GetRendererDeviceProcAddr(VkDevice device);
// True when another component calls VulkanRenderer::OnDeviceDestroyed later.
bool DefersRendererTeardown(VkDevice device);

// True for an image that the game presents without a VkSwapchainKHR (DXGI). Fills target. macOS: false.
bool DescribeIndirectPresentImage(VkDevice device, const VkImageCreateInfo& info, VulkanHooks::SwapchainMetadata& target);
WindowHandle GetIndirectPresentWindow();

// Around the work on one frame, on the thread that does it. False: the process ends, so the game's call goes on unchanged. When it
// returned true, EndFrameWork has to follow. Windows: always true, as no other thread is left when the process ends.
bool BeginFrameWork();
void EndFrameWork();

// Whether a Vulkan library is in the process, for the "Vulkan was missed" warning.
bool IsLibraryLoaded();
void Shutdown();

} // namespace platform::vulkan
