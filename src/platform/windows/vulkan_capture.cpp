#include "platform/vulkan_capture.h"

#include "common/utils.h"
#include "platform/windows/vulkan_obs_redirect_api.h"
#include "render/vulkan/vulkan_renderer.h"

#include <Windows.h>

#include <atomic>
#include <string>

namespace {

using VulkanRenderer::ShouldLogObsCapture;

std::atomic<bool> g_loggedNativeObsCapture{ false };
std::atomic<uint64_t> g_lastObsSubmitLogTick{ 0 };
std::atomic<uint64_t> g_lastObsPresentLogTick{ 0 };
std::atomic<bool> g_obsExportReady{ false };

} // namespace

namespace platform::vulkan_capture {

bool WantsComposition() {
    return GetModuleHandleW(L"graphics-hook64.dll") &&
        GetModuleHandleW(L"Toolscreen.dll") &&
        g_obsExportReady.load(std::memory_order_acquire);
}

// OBS's Vulkan graphics hook owns the capture/export operation.  It intercepts
// vkQueuePresentKHR and copies the completed swapchain image into its shared
// texture.  Toolscreen therefore must not create a second export image or use
// the legacy OpenGL override; recording before Minecraft queues this command
// buffer is the complete native integration point.
void OnFrameRecorded(bool presentedIndirectly) {
    if (!GetModuleHandleA("graphics-hook64.dll")) return;
    if (!g_loggedNativeObsCapture.exchange(true, std::memory_order_acq_rel)) {
        if (presentedIndirectly) {
            Log("[VULKAN][OBS] OBS graphics-hook64.dll detected. The game presents through DXGI, so OBS captures what is on the "
                "screen, including what is set to be hidden from OBS.");
            return;
        }
        Log("[VULKAN][OBS] OBS graphics-hook64.dll detected. The upper OBS Vulkan hook remains untouched; the "
            "process-local lower layer will redirect only OBS's validated export copy to a completed native "
            "Toolscreen composition. The real Minecraft swapchain image is still presented, with no GL redirect, "
            "shared GL texture, or CPU capture frame.");
    }
}

void OnSubmit(VkQueue queue, uint32_t commandBufferCount, const VkCommandBuffer* commandBuffers, VkFence fence) {
    if (!GetModuleHandleA("graphics-hook64.dll")) return;
    const VulkanRenderer::OverlayFrameHandles overlay = VulkanRenderer::GetLastOverlayFrame();
    for (uint32_t i = 0; i < commandBufferCount; ++i) {
        if (reinterpret_cast<uint64_t>(commandBuffers[i]) != overlay.commandBuffer) continue;
        if (ShouldLogObsCapture(g_lastObsSubmitLogTick)) {
            Log("[VULKAN][OBS][SUBMIT] Native overlay command buffer=" + std::to_string(overlay.commandBuffer) +
                " serial=" + std::to_string(overlay.serial) +
                " is submitted on queue=" + std::to_string(reinterpret_cast<uint64_t>(queue)) +
                " fence=" + std::to_string(reinterpret_cast<uint64_t>(fence)) + ".");
        }
        break;
    }
}

void OnPresent(VkQueue queue, const VkPresentInfoKHR* presentInfo, const std::vector<VkImage>& presentImages) {
    if (!GetModuleHandleA("graphics-hook64.dll") || !presentInfo || !presentInfo->pSwapchains || !presentInfo->pImageIndices) return;
    if (!ShouldLogObsCapture(g_lastObsPresentLogTick)) return;

    const VulkanRenderer::OverlayFrameHandles overlay = VulkanRenderer::GetLastOverlayFrame();
    Log("[VULKAN][OBS][PRESENT] forwarding vkQueuePresentKHR to OBS: queue=" +
        std::to_string(reinterpret_cast<uint64_t>(queue)) + ", swapchains=" +
        std::to_string(presentInfo->swapchainCount) + ", lastOverlayCB=" +
        std::to_string(overlay.commandBuffer) + ", lastOverlayDestinationImage=" +
        std::to_string(overlay.destinationImage) + ", overlaySerial=" +
        std::to_string(overlay.serial) + ".");
    const VulkanRenderer::CompositionReadCounts reads = VulkanRenderer::GetCompositionReadCounts();
    for (uint32_t i = 0; i < presentInfo->swapchainCount; ++i) {
        Log("[VULKAN][OBS][PRESENT] item=" + std::to_string(i) + ", swapchain=" +
            std::to_string(reinterpret_cast<uint64_t>(presentInfo->pSwapchains[i])) + ", imageIndex=" +
            std::to_string(presentInfo->pImageIndices[i]) + ", trackedImage=" +
            std::to_string(i < presentImages.size() ? reinterpret_cast<uint64_t>(presentImages[i]) : 0) +
            ", matchesLastOverlayDestination=" +
            std::string(i < presentImages.size() && reinterpret_cast<uint64_t>(presentImages[i]) == overlay.destinationImage ? "true" : "false") +
            ", redirectSubmitted=" +
            std::to_string(reads.submitted) +
            ", redirectRetired=" +
            std::to_string(reads.retired) +
            ", fallback=" +
            std::to_string(reads.fallback) +
            ". The upper OBS hook remains untouched; the lower process-local layer "
            "redirects only its validated export copy while this real swapchain image is still presented.");
    }
}

void OnRendererShutdown() { g_obsExportReady.store(false, std::memory_order_release); }

} // namespace platform::vulkan_capture

extern "C" __declspec(dllexport) bool ToolscreenVulkanGetObsComposition(
    VkDevice device, VkImage presentedSwapchainImage, VkFormat format,
    VkExtent2D extent, ToolscreenVulkanObsComposition* result) {
    if (!result) return false;
    *result = {};
    VulkanRenderer::PublishedComposition composition;
    if (!VulkanRenderer::AcquirePublishedComposition(device, presentedSwapchainImage, format, extent, composition)) return false;
    result->image = composition.image;
    result->layout = composition.layout;
    result->format = composition.format;
    result->extent = composition.extent;
    result->slot = composition.slot;
    result->serial = composition.serial;
    result->frameSerial = composition.frameSerial;
    return true;
}

extern "C" __declspec(dllexport) void ToolscreenVulkanObsRedirectSubmitted(
    uint32_t slotIndex, uint64_t serial, VkFence fence) {
    VulkanRenderer::OnCompositionReadSubmitted(slotIndex, serial);
}

extern "C" __declspec(dllexport) void ToolscreenVulkanObsRedirectRetired(
    uint32_t slotIndex, uint64_t serial, VkFence fence,
    VkResult completion) {
    VulkanRenderer::OnCompositionReadRetired(slotIndex, serial, completion);
}

extern "C" __declspec(dllexport) void ToolscreenVulkanObsRedirectAbandoned(
    uint32_t slotIndex, uint64_t serial, const char* reason) {
    VulkanRenderer::OnCompositionReadAbandoned(slotIndex, serial, reason);
}

extern "C" __declspec(dllexport) void ToolscreenVulkanObsCaptureAvailability(
    VkDevice device, bool available, VkImage exportImage, VkFormat format,
    VkExtent2D extent) {
    const bool ready = available;
    g_obsExportReady.store(ready, std::memory_order_release);
    Log("[VULKAN][OBS][READY] OBS export capture " +
        std::string(ready ? "ready" : "unavailable") + ": device=" +
        std::to_string(reinterpret_cast<uint64_t>(device)) +
        ", exportImage=" +
        std::to_string(reinterpret_cast<uint64_t>(exportImage)) +
        ", extent=" + std::to_string(extent.width) + "x" +
        std::to_string(extent.height) + ", format=" +
        std::to_string(static_cast<int>(format)) +
        (ready
             ? "; native composition will begin on the next real game frame."
             : "; redirect fails closed and composition recording is disabled."));
}

extern "C" __declspec(dllexport) void
ToolscreenVulkanBeforeLowerDeviceDestroy(VkDevice device) {
    Log("[VULKAN][OBS][RING] Lower-layer device teardown reached after OBS "
        "capture cleanup; destroying cached native composition resources "
        "before the driver device.");
    VulkanRenderer::OnDeviceDestroyed(device);
}

extern "C" __declspec(dllexport) void ToolscreenVulkanLayerLog(
    const char* message) {
    if (message && *message) Log(message);
}
