#include "platform/macos/cocoa.h"

#include "platform/cursor.h"

#include "common/utils.h"
#include "features/fake_cursor.h"
#include "gui/gui.h"
#include "platform/imgui_input.h"
#include "platform/macos/cursor_control.h"
#include "platform/macos/guard.h"
#include "platform/macos/input_dispatch.h"
#include "platform/macos/input_state.h"
#include "platform/macos/main_thread.h"
#include "platform/macos/method_replacement.h"
#include "platform/macos/native_event.h"
#include "platform/macos/tracked_window.h"
#include "platform/macos/window_internal.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>

// Exists since macOS 10.13.2. SDL declares it in the same way.
@interface NSWindow (ToolscreenPrivate)
@property(nonatomic) NSRect mouseConfinementRect;
@end

namespace platform::macos {
namespace {

struct PublishedPosition {
    std::int32_t x = 0;
    std::int32_t y = 0;
};
constinit std::atomic<PublishedPosition> g_position{ PublishedPosition{} };
constinit std::atomic<platform::WindowHandle> g_positionWindow{ nullptr }; // Null: unknown

// Main thread
platform::WindowHandle g_confinedWindow = nullptr;
NSSize g_confinedSize{};
bool g_isOwnCursorShown = false;
void (*g_setCursor)(id self, SEL command) = nullptr;

bool ReadCursorPosition(platform::WindowHandle handle, NSPoint& position, bool& isInside) {
    return IsListedWindow(handle) && GetPointInGame(handle, ToNSWindow(handle).mouseLocationOutsideOfEventStream, position, isInside);
}

void Confine(platform::WindowHandle handle, bool confined) {
    const TrackedWindow tracked = GetTrackedWindow();
    if (!IsListedWindow(handle)) {
        if (g_confinedWindow == handle) g_confinedWindow = nullptr;
        return;
    }
    NSWindow* const window = ToNSWindow(handle);
    const NSRect content = window.contentView.frame;
    if (tracked.window == handle && tracked.library == WindowLibrary::Sdl3) {
        SetSdlCursorConfined(tracked.libraryWindow, confined);
    } else if ([window respondsToSelector:@selector(setMouseConfinementRect:)]) {
        window.mouseConfinementRect = confined ? content : NSZeroRect;
    }
    g_confinedWindow = confined ? handle : nullptr;
    g_confinedSize = content.size;
}

void RunConfine(bool confined) {
    const auto confine = [confined] {
        RunNoThrowObjC("confining the cursor", [&] {
            if (confined) {
                Confine(GetTrackedWindow().window, true);
            } else if (g_confinedWindow) {
                Confine(g_confinedWindow, false);
            }
        });
    };
    if (IsMainThread()) {
        confine();
    } else {
        RunOnMainThread(confine);
    }
}

bool IsCursorShown() {
    if (g_showGui.load(std::memory_order_acquire)) return true;
    return IsSystemCursorShown();
}

// The cursor that the player chose for the current game state, or nil while the cursor is hidden or not over the game.
NSCursor* FindOwnCursor() {
    if (!AreInputFeaturesReady() || !IsMainThread() || !IsCursorShown()) return nil;
    const platform::WindowHandle window = GetTrackedWindow().window;
    WindowMetrics metrics;
    NSPoint position;
    bool isInside = false;
    if (!GetWindowMetrics(window, metrics) || !metrics.focused || !ReadCursorPosition(window, position, isInside) || !isInside) return nil;
    const CursorTextures::CursorData* const cursor = CursorTextures::GetSelectedCursor(GetPublishedGameState(), 64);
    return cursor && cursor->hCursor ? (__bridge NSCursor*)cursor->hCursor : nil;
}

void SetCursorReplacement(id self, SEL command) {
    NSCursor* cursor = self;
    RunNoThrowObjC("the choice of a cursor", [&] {
        if (NSCursor* const own = FindOwnCursor()) {
            cursor = own;
            g_isOwnCursorShown = true;
        }
    });
    g_setCursor(cursor, command);
}

// The settings leave their last cursor behind, for example that of a text field. AppKit asks for another one only when the mouse
// enters the view again.
void ShowGameCursorShape() {
    RunNoThrowObjC("the cursor of the game", [] {
        const TrackedWindow tracked = GetTrackedWindow();
        NSPoint position;
        bool isInside = false;
        if (!GetWindowMetrics().focused || !ReadCursorPosition(tracked.window, position, isInside) || !isInside) return;
        NSWindow* const window = ToNSWindow(tracked.window);
        NSEvent* const event = NSApp.currentEvent;
        switch (tracked.library) {
        case WindowLibrary::Glfw: [window.contentView cursorUpdate:event]; break; // GLFW's view does not look at the event.
        case WindowLibrary::Sdl3: [window invalidateCursorRectsForView:window.contentView]; break;
        case WindowLibrary::Lwjgl2: [NSCursor.arrowCursor set]; break;
        case WindowLibrary::None: break;
        }
    });
}

} // namespace

bool GetPointInGame(platform::WindowHandle handle, NSPoint inWindow, NSPoint& position, bool& isInside) {
    WindowMetrics metrics;
    if (!GetWindowMetrics(handle, metrics)) return false;
    NSWindow* const window = ToNSWindow(handle);
    // In the full screen mode of LWJGL 2 the view is not the content view, and its bounds are not in points.
    NSView* const gameView = GetTrackedWindow().library == WindowLibrary::Lwjgl2 ? GetLwjgl2View() : nil;
    NSView* const view = gameView && gameView.window == window ? gameView : window.contentView;
    const NSRect bounds = view.bounds;
    if (!view || bounds.size.width <= 0.0 || bounds.size.height <= 0.0) return false;
    const NSPoint inView = [view convertPoint:inWindow fromView:nil];
    position = NSMakePoint((inView.x - bounds.origin.x) * metrics.pointsWidth / bounds.size.width,
                           (NSMaxY(bounds) - inView.y) * metrics.pointsHeight / bounds.size.height);
    isInside = NSPointInRect(inView, bounds);
    return true;
}

bool GetGameCenter(double& x, double& y) {
    const WindowMetrics metrics = GetWindowMetrics();
    if (metrics.pointsWidth <= 0.0 || metrics.pointsHeight <= 0.0) return false;
    x = metrics.pointsWidth / 2.0;
    y = metrics.pointsHeight / 2.0;
    if (!AreInputFeaturesReady()) return true;
    const ModeViewportInfo viewport = GetCurrentModeViewport();
    if (!viewport.valid) return true;
    const double scale = metrics.PixelsPerPoint();
    // A click at the edge of the window could resize it.
    x = std::clamp((viewport.stretchX + viewport.stretchWidth / 2) / scale, (std::min)(8.0, x), (std::max)(metrics.pointsWidth - 8.0, x));
    y = std::clamp((viewport.stretchY + viewport.stretchHeight / 2) / scale, (std::min)(8.0, y), (std::max)(metrics.pointsHeight - 8.0, y));
    return true;
}

void PublishCursorPosition(platform::WindowHandle window, double x, double y) {
    const double scale = GetWindowMetrics().PixelsPerPoint();
    g_position = PublishedPosition{ static_cast<std::int32_t>(std::floor(x * scale)), static_cast<std::int32_t>(std::floor(y * scale)) };
    g_positionWindow = window;
}

void RefreshCursor() {
    RunNoThrowObjC("the cursor", [] {
        if (g_confinedWindow) {
            const bool isListed = IsListedWindow(g_confinedWindow);
            if (!isListed || !NSEqualSizes(ToNSWindow(g_confinedWindow).contentView.frame.size, g_confinedSize)) Confine(g_confinedWindow, true);
        }
        // Windows asks for the cursor at each move of the mouse. Here the system can go back to its own one, and the game state can change.
        NSCursor* const own = FindOwnCursor();
        if (own && NSCursor.currentCursor != own) {
            [own set];
        } else if (!own && g_isOwnCursorShown && IsCursorShown()) {
            g_isOwnCursorShown = false;
            [NSCursor.arrowCursor set];
        }
    });
}

void LoadOwnCursor() {
    static std::uint64_t s_version = ~std::uint64_t{ 0 };
    static std::string s_gameState;
    const std::uint64_t version = g_configSnapshotVersion.load(std::memory_order_acquire);
    std::string gameState = GetPublishedGameState();
    if (version == s_version && gameState == s_gameState) return;
    s_version = version;
    s_gameState = std::move(gameState);
    RunNoThrowObjC("loading a cursor", [] { (void)CursorTextures::GetSelectedCursor(s_gameState, 64); });
}

void InstallCursorReplacement() {
    if (!ReplaceMethod<void(id, SEL)>(NSCursor.class, @selector(set), SetCursorReplacement, g_setCursor)) {
        Log("[INPUT] ERROR: NSCursor has no method 'set'. Custom cursors do not show.");
    }
}

} // namespace platform::macos

namespace platform {

using namespace macos;

bool IsSystemCursorShown() {
    if (GetTrackedWindow().library == WindowLibrary::Sdl3) return IsSdlCursorShown();
    return GetGameCursor().mode == GameCursorMode::Normal;
}

bool GetCursorInWindow(WindowHandle window, ScreenPoint& position) {
    if (IsMainThread()) {
        NSPoint point;
        bool isInside = false;
        if (!ReadCursorPosition(window, point, isInside)) return false;
        PublishCursorPosition(window, point.x, point.y);
    } else if (!window || g_positionWindow != window) {
        return false;
    }
    const PublishedPosition published = g_position;
    position = { published.x, published.y };
    return true;
}

bool ApplyCursorConfinement() {
    if (!g_config.confineCursor || !GetWindowMetrics().focused) return false;
    RunConfine(true);
    return true;
}

void ReleaseCursorConfinement() { RunConfine(false); }

void ShowCursorForGui() {
    const TrackedWindow tracked = GetTrackedWindow();
    switch (tracked.library) {
    case WindowLibrary::Glfw: ShowGlfwCursorForGui(); break;
    case WindowLibrary::Sdl3: ShowSdlCursorForGui(); break;
    case WindowLibrary::Lwjgl2: ShowLwjgl2CursorForGui(); break;
    case WindowLibrary::None: return;
    }
    // No event says where the mouse is until it moves.
    InputEvent event;
    event.type = InputEventType::MouseMove;
    event.window = tracked.window;
    event.modifiers = GetPlayerModifiers();
    if (GetCursorInWindow(tracked.window, event.position)) imgui::QueueInput(event);
}

void RestoreCursorAfterGui() {
    switch (GetTrackedWindow().library) {
    case WindowLibrary::Glfw: RestoreGlfwCursorAfterGui(); break;
    case WindowLibrary::Sdl3: RestoreSdlCursorAfterGui(); break;
    case WindowLibrary::Lwjgl2: RestoreLwjgl2CursorAfterGui(); break;
    case WindowLibrary::None: return;
    }
    if (IsMainThread()) {
        ShowGameCursorShape();
    } else {
        RunOnMainThread([] { ShowGameCursorShape(); });
    }
}

} // namespace platform
