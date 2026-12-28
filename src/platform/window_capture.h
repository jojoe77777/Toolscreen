#pragma once

#include "platform/input_event.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

// Windows of other programs, for window overlays.
namespace platform {

// HWND value on Windows, CGWindowID on macOS.
using ForeignWindowId = std::uintptr_t;
inline constexpr ForeignWindowId kNoForeignWindow = 0;

struct ForeignWindowInfo {
    ForeignWindowId id = kNoForeignWindow;
    std::string title;
    std::string className; // The window class on Windows, the bundle identifier on macOS
    std::string executableName;
};

// Any thread. Both lists leave out the windows of this process.
using ForeignWindowVisitor = std::function<bool(ForeignWindowId id, const std::string& title, const std::string& className)>;
void VisitForeignWindows(const ForeignWindowVisitor& visit); // Front to back, until visit returns false
std::vector<ForeignWindowInfo> ListSelectableWindows(); // For the settings, without helper windows of the system
std::string GetForeignWindowExecutable(ForeignWindowId id);
bool IsForeignWindowAlive(ForeignWindowId id); // Must not wait: callers hold the overlay cache lock
bool IsForeignWindowShown(ForeignWindowId id);
// The game window or another window of this process. Such a window must not be captured.
bool IsForeignWindowOfThisProcess(ForeignWindowId id);
// The text in the system's old 8-bit code page, which old versions saved. macOS returns it unchanged.
std::string ToLegacyText(const std::string& utf8);

enum class WindowCaptureResult {
    Captured,
    Unchanged, // The window drew nothing new, so the last frame is still right
    Pending,   // The capture is starting
    NotShown,
    NotResponding,
    TooLarge, // width and height say how large
    PermissionDenied,
    NothingToCapture, // An empty window or no memory. Keep the last frame. The status is still "failed".
    Failed            // The pixels could not be read. Show the error frame.
};

struct WindowCaptureOptions {
    std::string method; // WindowOverlayConfig::captureMethod
    bool includeFrame = false;
    bool forceUpdate = false;
    int fps = 30;
};

struct WindowCaptureImage {
    const unsigned char* bgra = nullptr; // Top row first, no padding. Valid until the next call on this capturer.
    int width = 0;
    int height = 0;
    bool drawn = false;     // False: the window did not draw, the pixels are a plain fill
    bool minimized = false; // The pixels are old
    bool hasAlpha = false;  // Straight alpha
};

// One per overlay, used by the capture thread.
class WindowCapturer {
  public:
    // Must not wait: it can run on the render thread while the overlay cache is locked.
    virtual ~WindowCapturer() = default;
    virtual WindowCaptureResult Capture(ForeignWindowId id, const WindowCaptureOptions& options, WindowCaptureImage& image) = 0;
    // The overlays were hidden.
    virtual void Suspend() = 0;
};
std::unique_ptr<WindowCapturer> CreateWindowCapturer();

// Windows needs no permission: the questions return true and the requests do nothing. The questions are cheap enough for every
// frame. A request can open a window of the system, so make it for a click in the settings only.
bool HasWindowCapturePermission();
void RequestWindowCapturePermission();
// For the input functions below
bool HasWindowInputPermission();
void RequestWindowInputPermission();

// Input for a focused overlay. Best effort on macOS. contentX and contentY are pixels of the captured window's content.
void GetForeignWindowContentOffset(ForeignWindowId id, int& x, int& y);
void NotifyForeignWindowFocus(ForeignWindowId id, bool focused);
bool ForwardMouseToWindow(ForeignWindowId id, const InputEvent& event, int contentX, int contentY);
bool ForwardScrollToWindow(ForeignWindowId id, const InputEvent& event, const ScreenPoint* contentPosition);
bool ForwardKeyToWindow(ForeignWindowId id, const InputEvent& event);

} // namespace platform
