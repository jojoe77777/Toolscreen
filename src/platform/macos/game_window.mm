#include "platform/macos/cocoa.h"

#include "platform/game_window.h"

#include "common/resize_perf.h"
#include "common/utils.h"
#include "gui/gui.h"
#include "gui/imgui_cache.h"
#include "platform/cursor.h"
#include "platform/input_settings.h"
#include "platform/macos/cursor_control.h"
#include "platform/macos/guard.h"
#include "platform/macos/main_thread.h"
#include "platform/macos/tracked_window.h"
#include "platform/macos/window_internal.h"
#include "platform/timing.h"
#include "render/render.h"
#include "runtime/app_state.h"
#include "runtime/logic_thread.h"
#include "version.h"
#include "window/mode_resize.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

namespace platform::macos {
namespace {

std::string DescribeSize(int width, int height) { return std::to_string(width) + "x" + std::to_string(height); }

// AppKit takes the confinement on the main thread only, and LWJGL 2 draws on another one.
void ConfineCursorOnMainThread() {
    if (IsMainThread()) {
        (void)platform::ApplyCursorConfinement();
    } else {
        RunOnMainThread([] { (void)platform::ApplyCursorConfinement(); });
    }
}

// --- Sizes ---

struct ResizeRequest {
    platform::WindowHandle window = nullptr;
    int width = 0;
    int height = 0;
};
std::optional<ResizeRequest> g_waitingRequest; // Main thread

void DeliverRequest(const ResizeRequest& request) {
    if (g_isShuttingDown.load()) { return; }
    if (!AreWindowHooksReady()) {
        g_waitingRequest = request;
        return;
    }
    const TrackedWindow tracked = GetTrackedWindow();
    if (tracked.window != request.window) { return; }
    if (tracked.library == WindowLibrary::Glfw) { TellGlfwGameSize(tracked, request.width, request.height); }
    if (tracked.library == WindowLibrary::Sdl3) { TellSdlGameSize(tracked, request.width, request.height); }
    // LWJGL 2 belongs to versions that cannot change their resolution.
}

// What shared code was told about the tracked window. Main thread.
struct FollowedWindow {
    std::uint64_t generation = 0;
    int width = 0;
    int height = 0;
    ScreenRect client;
    ScreenRect display;
    bool hasFrame = true;
};
FollowedWindow g_followed;

bool IsSameRect(const ScreenRect& a, const ScreenRect& b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

// --- Attaching. Render thread. ---

std::uint64_t g_attachedGeneration = 0;
// The focus events of a window can come before its first frame, or not at all.
std::atomic<bool> g_inputStatePending{ false };

// input_dispatch.cpp keeps g_isGameFocused and g_gameWindowActive.
void ApplyInputState() {
    platform::ApplyKeyRepeat();
    ConfineCursorOnMainThread();
}

void AttachOnce(const TrackedWindow& tracked, bool focused) {
    if (tracked.generation == g_attachedGeneration) { return; }
    const bool isFirst = g_attachedGeneration == 0;
    g_attachedGeneration = tracked.generation;
    if (!isFirst) {
        Log("[WINDOW] The game draws in another window now.");
        InvalidateTrackedGameTextureId(false);
    }
    // The new window has not shown a frame that this size could belong to.
    InvalidateLatestGameViewportSize();
    g_inputStatePending.store(!focused, std::memory_order_release);
    if (focused) { ApplyInputState(); }

    // The game got the real size when it created the window.
    int width = 0;
    int height = 0;
    int previousWidth = 0;
    int previousHeight = 0;
    if (GetRecentRequestedWindowClientResizes(width, height, previousWidth, previousHeight)) {
        (void)platform::RequestGameResize(tracked.window, width, height, "window:attached");
    }
}

// --- Borderless. Main thread. ---

struct BorderlessWindow {
    platform::WindowHandle window = nullptr; // Null: no window is borderless
    NSWindowStyleMask style = 0;
    NSWindowLevel level = NSNormalWindowLevel;
    NSApplicationPresentationOptions presentation = NSApplicationPresentationDefault;
    bool hasShadow = true;
    NSString* title = nil;
    bool hidesDock = false;
};
BorderlessWindow g_borderless;

// Without NSWindowStyleMaskMiniaturizable neither the game nor the player could minimise the window.
constexpr NSWindowStyleMask kFrameStyles =
    NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable | NSWindowStyleMaskFullSizeContentView;

void HideDockAndMenuBar(bool hidden) {
    if (g_borderless.hidesDock == hidden) { return; }
    g_borderless.hidesDock = hidden;
    NSApp.presentationOptions =
        hidden ? NSApplicationPresentationHideDock | NSApplicationPresentationHideMenuBar : g_borderless.presentation;
}

// Changing the style can clear the first responder, and with it the game's keyboard.
void SetStyle(NSWindow* window, NSWindowStyleMask style) {
    NSResponder* const responder = window.firstResponder;
    NSResponder* next = window.contentView.nextResponder;
    if (next == window || next == window.contentView.superview) { next = nil; } // AppKit's own link. It deletes this frame view.
    window.styleMask = style;
    if (responder && window.firstResponder != responder) { [window makeFirstResponder:responder]; }
    // SDL gets its mouse events through this link.
    if (next && window.contentView.nextResponder != next) { window.contentView.nextResponder = next; }
}

// Everything but style and size
void GiveBackScreen(NSWindow* window) {
    HideDockAndMenuBar(false);
    window.level = g_borderless.level;
    window.hasShadow = g_borderless.hasShadow;
    g_borderless = {};
}

void GiveBackFrame(NSWindow* window, NSWindowStyleMask style) {
    NSString* const title = g_borderless.title;
    GiveBackScreen(window);
    SetStyle(window, style);
    // A window without a title bar forgets its title. The one for the Dock stays, and GLFW keeps it up to date.
    NSString* const dockTitle = window.miniwindowTitle;
    window.title = dockTitle.length > 0 ? dockTitle : title ?: @"";
}

NSScreen* GetScreen(NSWindow* window) {
    if (NSScreen* const screen = window.screen) { return screen; }
    return NSScreen.mainScreen ?: NSScreen.screens.firstObject;
}

bool IsGameFullscreen(const TrackedWindow& tracked, NSWindow* window) {
    if ((window.styleMask & NSWindowStyleMaskFullScreen) != 0) { return true; }
    if (tracked.library == WindowLibrary::Lwjgl2) { return GetLwjgl2View().inFullScreenMode; }
    return IsGlfwWindowFullscreen(tracked) || IsSdlWindowFullscreen(tracked);
}

void AfterBorderlessChange(const TrackedWindow& tracked, const char* source) {
    InvalidateTrackedGameTextureId(false, false);
    RefreshWindowMetrics();
    RequestScreenMetricsRecalculation();
    RequestCurrentModeSize(tracked.window, source);
}

void SwitchBorderlessOn(const TrackedWindow& tracked, NSWindow* window) {
    ResizePerf::Trigger("borderless_on");
    g_borderless = { tracked.window, window.styleMask, window.level, NSApp.presentationOptions, window.hasShadow != NO, window.title };
    // AppKit moves a window with a title bar out from under the menu bar, so the style comes first.
    SetStyle(window, window.styleMask & ~kFrameStyles);
    window.level = NSNormalWindowLevel;
    window.hasShadow = NO;
    HideDockAndMenuBar(true);
    const NSRect screen = GetScreen(window).frame;
    [window setFrame:screen display:YES];
    AfterBorderlessChange(tracked, "window:borderless_on");
    Log("[WINDOW] Toggled borderless ON (" + DescribeSize(static_cast<int>(screen.size.width), static_cast<int>(screen.size.height)) + " points)");
}

void SwitchBorderlessOff(const TrackedWindow& tracked, NSWindow* window) {
    ResizePerf::Trigger("borderless_off");
    const NSWindowStyleMask style =
        g_borderless.style | NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
    GiveBackFrame(window, style);
    const NSRect screen = GetScreen(window).frame;
    const NSSize size = NSMakeSize(std::floor(screen.size.width / 2.0), std::floor(screen.size.height / 2.0));
    [window setFrame:NSMakeRect(screen.origin.x + std::floor((screen.size.width - size.width) / 2.0),
                                screen.origin.y + std::floor((screen.size.height - size.height) / 2.0), size.width, size.height)
             display:YES];
    AfterBorderlessChange(tracked, "window:borderless_off");
    Log("[WINDOW] Toggled borderless OFF -> windowed centered (" + DescribeSize(static_cast<int>(size.width), static_cast<int>(size.height)) +
        " points)");
}

void ToggleBorderlessNow(platform::WindowHandle handle) {
    const TrackedWindow tracked = GetTrackedWindow();
    if (tracked.window != handle || !IsListedWindow(handle)) { return; }
    NSWindow* const window = ToNSWindow(handle);
    if (IsGameFullscreen(tracked, window)) {
        Log("[WINDOW] The game is fullscreen, so its window cannot become borderless.");
        return;
    }
    if (window.miniaturized) { [window deminiaturize:nil]; }
    CheckBorderless();
    if (g_borderless.window == handle) {
        SwitchBorderlessOff(tracked, window);
    } else {
        SwitchBorderlessOn(tracked, window);
    }
}

} // namespace

bool GetGameSizeForRealSize(const TrackedWindow& window, int& width, int& height) {
    if (!AreWindowHooksReady() || g_isShuttingDown.load() || !window.chosen) { return false; }
    int gameWidth = 0;
    int gameHeight = 0;
    if (!GetModeSizeForRealResize(GetPublishedCurrentModeId(), width, height, gameWidth, gameHeight)) { return false; }
    RememberRequestedWindowClientResize(gameWidth, gameHeight);
    if (gameWidth != width || gameHeight != height) { InvalidateTrackedGameTextureId(false, false); }
    width = gameWidth;
    height = gameHeight;
    return true;
}

void FollowTrackedWindow(const TrackedWindow& window, const WindowMetrics& metrics) {
    // A window that the game does not draw in can be a small hidden helper.
    if (!AreWindowHooksReady() || g_isShuttingDown.load() || !window.chosen) { return; }
    if (metrics.minimized) {
        g_followed = {}; // Shared code gets no size meanwhile, so it is told everything again afterwards.
        return;
    }
    if (metrics.framebufferWidth <= 0 || metrics.framebufferHeight <= 0) { return; }
    const bool isNew = window.generation != g_followed.generation;
    const bool sizeChanged = isNew || metrics.framebufferWidth != g_followed.width || metrics.framebufferHeight != g_followed.height;
    const bool areaChanged = sizeChanged || !IsSameRect(metrics.clientOnScreen, g_followed.client) ||
                             !IsSameRect(metrics.display, g_followed.display) || metrics.hasFrame != g_followed.hasFrame;
    if (!areaChanged) { return; }
    g_followed = { window.generation,      metrics.framebufferWidth, metrics.framebufferHeight,
                   metrics.clientOnScreen, metrics.display,          metrics.hasFrame };

    if (sizeChanged) {
        ResizePerf::Trigger("resize");
        UpdateCachedWindowMetricsFromSize(metrics.framebufferWidth, metrics.framebufferHeight);
        InvalidateImGuiCache();
        InvalidateTrackedGameTextureId(false, false);
        // It belongs to the old size. Until the next frame, input is mapped with the size of the mode.
        InvalidateLatestGameViewportSize();
        g_guiNeedsRecenter.store(true);
        RequestCurrentModeSize(window.window, "window:external_resize");
    }
    InvalidateCachedScreenMetrics();
    RequestScreenMetricsRecalculation();
    (void)platform::ApplyCursorConfinement();
}

void ResyncAfterFocus(const TrackedWindow& window, const WindowMetrics& metrics) {
    if (!AreWindowHooksReady() || g_isShuttingDown.load() || !window.chosen || metrics.minimized) { return; }
    UpdateCachedWindowMetricsFromSize(metrics.framebufferWidth, metrics.framebufferHeight);
    RequestScreenMetricsRecalculation();
    InvalidateImGuiCache();
    g_guiNeedsRecenter.store(true);
    const platform::WindowHandle handle = window.window;
    RunOnMainThread([handle] { RequestCurrentModeSize(handle, "window:focus_regain"); });
}

void DeliverWaitingResize() {
    if (!IsMainThread()) { return; }
    if (const std::optional<ResizeRequest> request = std::exchange(g_waitingRequest, std::nullopt)) { DeliverRequest(*request); }
}

void RequestCurrentModeSize(platform::WindowHandle window, const char* source) {
    const std::shared_ptr<const Config> config = GetConfigSnapshot();
    if (!config) { return; }
    const ModeConfig* const mode = GetModeFromSnapshotOrFallback(*config, GetPublishedCurrentModeId());
    if (!mode || mode->width <= 0 || mode->height <= 0) { return; }
    // The logic thread calculates this size again after a change of the window and then asks for it itself.
    if (EqualsIgnoreCase(mode->id, "Fullscreen") && mode->useRelativeSize) { return; }
    (void)platform::RequestGameResize(window, mode->width, mode->height, source);
}

void RestoreRealWindowedSize(const void* libraryWindow, int minWidth, int minHeight, int& width, int& height) {
    const std::shared_ptr<const Config> config = GetConfigSnapshot();
    if (!config || !config->restoreWindowedModeOnFullscreenExit) { return; }
    const WindowedSize windowed = GetWindowedSize(libraryWindow);
    if (windowed.width <= 0 || windowed.height <= 0 || windowed.toldWidth <= 0 || windowed.toldHeight <= 0) { return; }
    if (width != std::max(windowed.toldWidth, minWidth) || height != std::max(windowed.toldHeight, minHeight)) { return; }
    if (width == windowed.width && height == windowed.height) { return; }
    Log("[WINDOW] Restoring the " + DescribeSize(windowed.width, windowed.height) + " window after fullscreen instead of the mode size " +
        DescribeSize(width, height) + ".");
    width = windowed.width;
    height = windowed.height;
}

void EndBorderless(platform::WindowHandle window) {
    if (!window || g_borderless.window != window) { return; }
    NSWindow* const native = ToNSWindow(window);
    GiveBackFrame(native, g_borderless.style);
}

void ForgetBorderless(platform::WindowHandle window) {
    if (!window || g_borderless.window != window) { return; }
    HideDockAndMenuBar(false);
    g_borderless = {};
}

void CheckBorderless() {
    if (!g_borderless.window || !IsListedWindow(g_borderless.window)) { return; }
    NSWindow* const window = ToNSWindow(g_borderless.window);
    if ((window.styleMask & (NSWindowStyleMaskTitled | NSWindowStyleMaskFullScreen)) != 0) {
        GiveBackScreen(window);
    } else {
        // A minimised window is in the Dock, where the player has to reach it.
        HideDockAndMenuBar(!window.miniaturized);
    }
}

} // namespace platform::macos

namespace platform {

// --- Any thread ---

bool IsWindowUsable(WindowHandle window) { return macos::IsListedWindow(window); }

bool IsWindowOfThisProcess(WindowHandle window) { return macos::IsListedWindow(window); }

bool IsWindowThread(WindowHandle) { return macos::IsMainThread(); }

bool HasWindowFrame(WindowHandle window) {
    macos::WindowMetrics metrics;
    return macos::GetWindowMetrics(window, metrics) && metrics.hasFrame;
}

bool IsWindowFocused(WindowHandle window) {
    macos::WindowMetrics metrics;
    return macos::GetWindowMetrics(window, metrics) && metrics.focused;
}

bool GetClientSize(WindowHandle window, int& width, int& height) {
    macos::WindowMetrics metrics;
    const bool isListed = macos::GetWindowMetrics(window, metrics);
    width = metrics.minimized ? 0 : metrics.framebufferWidth;
    height = metrics.minimized ? 0 : metrics.framebufferHeight;
    return isListed;
}

bool GetClientRectOnScreen(WindowHandle window, ScreenRect& rect) {
    macos::WindowMetrics metrics;
    if (!macos::GetWindowMetrics(window, metrics) || metrics.minimized) { return false; }
    rect = metrics.clientOnScreen;
    return rect.right > rect.left && rect.bottom > rect.top;
}

bool GetDisplayRect(WindowHandle window, ScreenRect& rect) {
    macos::WindowMetrics metrics;
    if (!macos::GetWindowMetrics(window, metrics)) { return false; }
    rect = metrics.display;
    return rect.right > rect.left && rect.bottom > rect.top;
}

void GetMainDisplaySize(int& width, int& height) {
    const CGDirectDisplayID display = CGMainDisplayID();
    if (const CGDisplayModeRef mode = CGDisplayCopyDisplayMode(display)) {
        width = static_cast<int>(CGDisplayModeGetPixelWidth(mode));
        height = static_cast<int>(CGDisplayModeGetPixelHeight(mode));
        CGDisplayModeRelease(mode);
        return;
    }
    width = static_cast<int>(CGDisplayPixelsWide(display));
    height = static_cast<int>(CGDisplayPixelsHigh(display));
}

bool RequestGameResize(WindowHandle window, int width, int height, const char*) {
    if (width <= 0 || height <= 0 || !macos::IsListedWindow(window)) { return false; }
    if (!IsResolutionChangeSupported(g_gameVersion)) { return false; }

    static constinit std::mutex s_mutex;
    static constinit macos::ResizeRequest s_last;
    static constinit std::uint64_t s_lastMs = 0;
    {
        const std::lock_guard<std::mutex> lock(s_mutex);
        RememberRequestedWindowClientResize(width, height);
        const std::uint64_t nowMs = GetTickMs();
        const bool isRepeated = s_last.window == window && s_last.width == width && s_last.height == height && nowMs - s_lastMs <= 50;
        if (isRepeated) { return true; }
        s_last = { window, width, height };
        s_lastMs = nowMs;
    }
    macos::RunOnMainThread([request = macos::ResizeRequest{ window, width, height }] { macos::DeliverRequest(request); });
    InvalidateTrackedGameTextureId(false, false);
    return true;
}

// Not at once: the settings call this in the middle of a frame, and a new size runs the game's callbacks.
void ToggleBorderless(WindowHandle window) {
    if (!macos::IsListedWindow(window)) { return; }
    macos::RunOnMainThread([window] { macos::ToggleBorderlessNow(window); });
}

bool QueueBorderlessToggle(WindowHandle window) {
    if (!macos::AreWindowHooksReady() || !macos::IsListedWindow(window)) { return false; }
    ToggleBorderless(window);
    return true;
}

// --- Render thread ---

void BeginGameFrame(WindowHandle window) {
    if (GetGameWindow() != window) { SetGameWindow(window); }
    (void)AttachToGameWindow(window);
    if (!macos::IsMainThread()) { macos::LoadOwnCursor(); }
}

bool AttachToGameWindow(WindowHandle window) {
    if (g_isShuttingDown.load()) { return false; }
    const macos::TrackedWindow tracked = macos::GetTrackedWindow();
    macos::WindowMetrics metrics;
    if (tracked.window != window || !macos::GetWindowMetrics(window, metrics)) { return false; }
    macos::AttachOnce(tracked, metrics.focused);
    return true;
}

// Toolscreen's callbacks stay in place from the moment the window exists, and AttachToGameWindow has seen it.
void CheckGameWindowAttachment(WindowHandle) {}

void ApplyPendingInputState(WindowHandle window) {
    if (!macos::g_inputStatePending.load(std::memory_order_acquire) || !IsWindowFocused(window)) { return; }
    if (!macos::g_inputStatePending.exchange(false, std::memory_order_acq_rel)) { return; }
    macos::ApplyInputState();
    Log("[WINDOW] Applied the input settings: the game window has the focus now.");
}

} // namespace platform
