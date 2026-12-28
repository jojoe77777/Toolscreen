#include "platform/vulkan_capture.h"

// OBS records the window on macOS, so there is no second picture to draw.
namespace platform::vulkan_capture {

bool WantsComposition() { return false; }

void OnFrameRecorded(bool) {}
void OnSubmit(VkQueue, std::uint32_t, const VkCommandBuffer*, VkFence) {}
void OnPresent(VkQueue, const VkPresentInfoKHR*, const std::vector<VkImage>&) {}
void OnRendererShutdown() {}

} // namespace platform::vulkan_capture
