#pragma once

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan.h>

#include <cstdint>
#include <vector>

// OBS game capture for Vulkan. macOS: WantsComposition is false and the other functions do nothing.
namespace platform::vulkan_capture {

// Whether someone records a picture that differs from the screen. The renderer then draws a second image.
bool WantsComposition();

// Render thread, after a frame's commands were recorded.
void OnFrameRecorded(bool presentedIndirectly);
void OnSubmit(VkQueue queue, std::uint32_t commandBufferCount, const VkCommandBuffer* commandBuffers, VkFence fence);
void OnPresent(VkQueue queue, const VkPresentInfoKHR* presentInfo, const std::vector<VkImage>& presentImages);
void OnRendererShutdown();

} // namespace platform::vulkan_capture
