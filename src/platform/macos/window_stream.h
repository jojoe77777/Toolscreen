#pragma once

#import <CoreGraphics/CoreGraphics.h>

#include <cstddef>
#include <functional>
#include <memory>

// Live picture of one window through ScreenCaptureKit, for window overlays and for the hidden windows of browser overlays.
// For Objective-C++ files only.
namespace platform::macos {

// 100 MiB, the limit of the shared frame buffers
inline constexpr std::size_t kMaxCapturedFrameBytes = 100u * 1024u * 1024u;
inline bool IsCapturedFrameTooLarge(int width, int height) {
    return static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4 >= kMaxCapturedFrameBytes;
}

// Premultiplied BGRA, top row first. Only valid inside the handler.
struct WindowStreamFrame {
    const unsigned char* pixels = nullptr;
    std::size_t bytesPerRow = 0;
    int width = 0;
    int height = 0;
};

enum class PixelOrder { Bgra, Rgba };
// Writes the frame without row padding and with straight alpha. opaque: alpha becomes 255.
void CopyStraightAlpha(const WindowStreamFrame& frame, PixelOrder sourceOrder, PixelOrder order, bool opaque, unsigned char* out);

enum class WindowStreamState {
    Starting,
    Running,
    Hidden, // The window is minimised or its program is hidden
    TooLarge,
    Denied, // No Screen Recording permission, or the player ended the capture in the menu bar
    Failed
};

struct WindowStreamSettings {
    int fps = 30;
    // Pixels of the picture. 0 x 0: the real size of the window, also after it changes.
    int width = 0;
    int height = 0;
    bool operator==(const WindowStreamSettings&) const = default;
};

// ScreenCaptureKit came with macOS 12.3. Without it, every stream fails.
bool IsWindowCaptureAvailable();
// Windows of this process need no permission since macOS 14.4.
bool CanCaptureOwnWindows();

// Any thread. Nothing here waits. A stream that ended (TooLarge, Denied, Failed) stays ended: make a new one.
class WindowStream {
  public:
    // Runs on a serial queue that all streams share. A last call can still run after the stream was destroyed, so the handler
    // must own what it uses.
    using FrameHandler = std::function<void(const WindowStreamFrame&)>;

    WindowStream(CGWindowID window, bool ownWindow, const WindowStreamSettings& settings, FrameHandler handler);
    ~WindowStream();
    WindowStream(const WindowStream&) = delete;
    WindowStream& operator=(const WindowStream&) = delete;

    void SetSettings(const WindowStreamSettings& settings);
    WindowStreamState GetState() const;
    // The size of the window in pixels. For TooLarge.
    void GetWindowSize(int& width, int& height) const;

  private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace platform::macos
