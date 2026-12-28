#pragma once

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include <atomic>
#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

struct ImDrawList;
struct ImGuiWindow;
struct ImVec2;
struct BackgroundConfig;
struct BorderConfig;
struct KeyRebindsConfig;
struct MirrorCaptureConfig;
struct MirrorConfig;

namespace VulkanHooks {
struct DeviceDispatch;
struct ImageMetadata;
struct SwapchainMetadata;
}

namespace VulkanRenderer {

struct FinalBlitContext {
    VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkImage sourceImage = VK_NULL_HANDLE;
    VkImageLayout sourceLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImage destinationImage = VK_NULL_HANDLE;
    VkImageLayout destinationLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    uint32_t commandBufferQueueFamily = VK_QUEUE_FAMILY_IGNORED;
    uint32_t regionCount = 0;
    const VkImageBlit* regions = nullptr;
    VkFilter filter = VK_FILTER_NEAREST;
    const VulkanHooks::DeviceDispatch* dispatch = nullptr;
    const VulkanHooks::ImageMetadata* sourceMetadata = nullptr;
    const VulkanHooks::ImageMetadata* destinationMetadata = nullptr;
    const VulkanHooks::SwapchainMetadata* swapchain = nullptr;
};

// Returns true when the original blit was emitted by this function.
bool RecordAfterFinalBlit(const FinalBlitContext& context, PFN_vkCmdBlitImage originalBlit);
bool IsReady();

// GPU frame-completion tracking counters (cumulative), for diagnostics and the in-game tests.
struct FrameTrackingStats {
    uint64_t completedFrames = 0;
    // Frames whose query results read as available before their own work ran (the slot's previous use).
    uint64_t earlyAvailabilityFrames = 0;
    // Frames recorded while every timestamp slot was still in flight, so nothing tracked their resources.
    uint64_t untrackedFrames = 0;
    // Test probe: presents sampled, and how many found the just-submitted frame's slot reading as complete by
    // query availability while its own work had not finished.
    uint64_t probeSamples = 0;
    uint64_t probeStaleAvailability = 0;
};
FrameTrackingStats GetFrameTrackingStats();
void SetFrameTrackingProbeEnabled(bool enabled);

// Streaming-texture cache counts for keys starting with keyPrefix (e.g. "window:"). Render thread only.
struct StreamingTextureStats {
    size_t keys = 0;
    size_t slots = 0;
    int largestWidth = 0;
    // Texture resources (of any kind) retired and waiting for in-flight frames to finish.
    size_t retiredAwaitingGpu = 0;
};
StreamingTextureStats GetStreamingTextureStats(const std::string& keyPrefix);
// The color picker uses the current source descriptor for its live GPU
// preview. Pixel selection is a one-texel asynchronous transfer; results are
// exposed only after the frame's completion query becomes available.
bool GetColorPickerFrame(uintptr_t& textureId, int& width, int& height);
void RequestColorPickerSample(int x, int y);
bool TryGetColorPickerSample(int x, int y, std::array<float, 4>& color);
bool GetBundledGuiTexture(int resourceId, uintptr_t& textureId);
bool GetGuiRgbaTexture(const std::string& key, const unsigned char* pixels,
                       int width, int height, uint64_t generation,
                       uintptr_t& textureId);
void OnQueueSubmit(VkDevice device, VkQueue queue, uint32_t commandBufferCount,
                   const VkCommandBuffer* commandBuffers, VkFence fence);
void OnQueuePresent(VkDevice device, VkQueue queue, const VkPresentInfoKHR* presentInfo,
                    const std::vector<VkImage>& presentImages);
void OnImageDestroyed(VkDevice device, VkImage image);
void OnSwapchainDestroyed(VkDevice device, VkSwapchainKHR swapchain, const std::vector<VkImage>& images);
void OnDeviceDestroyed(VkDevice device);
void Shutdown();

// For platform/vulkan_capture.h. The renderer keeps the last completed second picture; a recorder can copy it instead of
// the image on the screen. Each acquired one must be retired or abandoned, else its image is never written again.
struct PublishedComposition {
    VkImage image = VK_NULL_HANDLE;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkExtent2D extent{};
    uint32_t slot = UINT32_MAX;
    uint64_t serial = 0;
    uint64_t frameSerial = 0;
};
bool AcquirePublishedComposition(VkDevice device, VkImage presentedSwapchainImage, VkFormat format, VkExtent2D extent,
                                 PublishedComposition& result);
void OnCompositionReadSubmitted(uint32_t slotIndex, uint64_t serial);
void OnCompositionReadRetired(uint32_t slotIndex, uint64_t serial, VkResult completion);
void OnCompositionReadAbandoned(uint32_t slotIndex, uint64_t serial, const char* reason);
struct CompositionReadCounts {
    uint64_t submitted = 0;
    uint64_t retired = 0;
    uint64_t fallback = 0;
};
CompositionReadCounts GetCompositionReadCounts();
struct OverlayFrameHandles {
    uint64_t commandBuffer = 0;
    uint64_t destinationImage = 0;
    uint64_t serial = 0;
};
OverlayFrameHandles GetLastOverlayFrame();
// True at most every two seconds for the same lastTick.
bool ShouldLogObsCapture(std::atomic<uint64_t>& lastTick);

// Render thread only. The latest content-detection result for a mirror; false if none has been read back yet.
bool GetMirrorHasContentForTests(const std::string& mirrorName, bool& hasContent);
// Render thread only. The EyeZoom snapshot's allocated slots, the size of the image a slide out would show (0x0 if
// none), and how many frames chose it as EyeZoom's source (the game pass skips drawing it while animations are hidden in
// game).
struct EyeZoomSnapshotStats {
    size_t allocatedSlots = 0;
    int latestWidth = 0;
    int latestHeight = 0;
    uint64_t framesShown = 0;
};
EyeZoomSnapshotStats GetEyeZoomSnapshotStatsForTests();
// Render thread only. Requests the presented swapchain pixel at (x, y) in window pixels; true once a sample of that
// pixel has been read back.
bool TryGetPresentedPixelForTests(int x, int y, std::array<float, 4>& color);
// Render thread only. Copies the next presented frame (RGBA, top row first) for tests instead of to the clipboard.
void RequestFrameCaptureForTests();
bool TryGetFrameCaptureForTests(std::vector<uint8_t>& rgba, int& width, int& height);

// Parts of the overlay pass that need no Vulkan device, so the GUI integration tests can run them.

// Capture pixels added on each side of a mirror for its dynamic border, as the OpenGL mirror target has.
int GetMirrorBorderPadding(const MirrorConfig& mirror);
// Draws a border around the outside of a rectangle, as the OpenGL RenderGameBorder does. radius is the inner corner radius.
void AddOutsideBorder(ImDrawList* draw, const ImVec2& minimum, const ImVec2& maximum, unsigned int color, int width,
                      int radius);
// The border of an image, window or browser overlay, and that of the game viewport or the EyeZoom clone.
void AddOverlayBorder(ImDrawList* draw, const ImVec2& minimum, const ImVec2& maximum, unsigned int color,
                      const BorderConfig& border);
void AddViewportBorder(ImDrawList* draw, const ImVec2& minimum, const ImVec2& maximum, unsigned int color,
                       const BorderConfig& border);
// The part of the game frame that a mirror input captures. False when the frame holds none of it.
bool GetMirrorCaptureRect(const MirrorConfig& mirror, const MirrorCaptureConfig& input, int sourceW, int sourceH, int& x, int& y,
                          int& width, int& height);
// The gradient color at u, v, which run from 0 to 1 from the left and the top of the screen.
unsigned int GetBackgroundGradientColor(const BackgroundConfig& background, float u, float v, float elapsedSeconds);
ImVec2 GetRebindIndicatorPosition(const KeyRebindsConfig& rebinds, float screenW, float screenH, float drawW, float drawH,
                                  float margin);
// The texture cache key of an image. Mode backgrounds have their own keys, because an image overlay can have a mode's name.
std::string GetTextureAssetKey(bool background, const std::string& id);
// The image last requested for a texture that a setting chooses, such as the cursor trail sprite. An empty path is the
// bundled image.
struct TextureSource {
    std::string path;
    int64_t writeTime = 0;
    bool loaded = false;
    std::chrono::steady_clock::time_point requestedAt{};
};
using TextureSources = std::unordered_map<std::string, TextureSource>;
// True, and records the request, when the image is new or changed, or did not load within a few seconds. With
// retryUnfinished, an image that has not loaded yet is requested again at once.
bool RequestTextureSource(TextureSources& sources, const std::string& id, const std::string& path, int64_t writeTime,
                          bool retryUnfinished, std::chrono::steady_clock::time_point now);
// Records that an image finished decoding. False when the setting names another file by now.
bool AcceptDecodedTexture(TextureSources& sources, const std::string& id, const std::string& path);
// True for the settings window, the keyboard layout window and popups or tooltips, including their child windows.
bool IsSettingsGuiWindow(const ImGuiWindow* window, const ImGuiWindow* settingsWindow,
                         const ImGuiWindow* keyboardLayoutWindow);
// Runs content between ImGui::NewFrame and ImGui::Render. If it throws, logs the exception, closes what it left open in
// ImGui and returns false.
bool RunImGuiContent(const char* stage, const std::function<void()>& content);
struct GuiHotkeyPollState {
    bool chordWasDown = false;
    bool wasForeground = false;
    std::chrono::steady_clock::time_point lastPoll{};
};
// Records one poll of the GUI hotkey's keys. True if the chord was newly pressed while the game was in front, unless the
// window procedure handled that press already.
bool UpdateGuiHotkeyPoll(GuiHotkeyPollState& state, std::chrono::steady_clock::time_point now, bool isForeground,
                         bool chordDown, bool chordPressedSinceLastPoll, bool handledByWindow);
// A left, right or middle click set as the GUI hotkey opens the GUI but keeps working as a click inside it. The side
// buttons do nothing in the GUI, so they close it again.
bool GuiHotkeyIsClickInGui(uint32_t mainKey);

} // namespace VulkanRenderer
