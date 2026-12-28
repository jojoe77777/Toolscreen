#include "platform/macos/cocoa.h"

#include "common/utils.h"
#include "gui/gui.h"
#include "platform/macos/cursor_control.h"
#include "platform/macos/guard.h"
#include "platform/macos/main_thread.h"
#include "platform/macos/sdl_types.h"
#include "platform/macos/symbol_hooks.h"
#include "platform/macos/tracked_window.h"
#include "platform/macos/window_internal.h"
#include "platform/sdl_window.h"
#include "version.h"
#include "window/mode_resize.h"
#include "window/sdl_game_window.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <type_traits>

namespace platform::macos {
namespace {

template <typename Pointer> using Function = std::remove_pointer_t<Pointer>;

Function<sdl3::CreateWindowFn>* s_createWindow;
Function<sdl3::CreateWindowWithPropertiesFn>* s_createWindowWithProperties;
Function<sdl3::DestroyWindowFn>* s_destroyWindow;
void (*s_quit)();
void (*s_warpMouseInWindow)(void* window, float x, float y);
Function<sdl3::PumpEventsFn>* s_pumpEvents;
Function<sdl3::PollEventFn>* s_pollEvent;
Function<sdl3::WaitEventFn>* s_waitEvent;
Function<sdl3::WaitEventTimeoutFn>* s_waitEventTimeout;
Function<sdl3::RegisterEventsFn>* s_registerEvents;
Function<sdl3::GetWindowPropertiesFn>* s_getWindowProperties;
Function<sdl3::GetPointerPropertyFn>* s_getPointerProperty;

// Minecraft's limits in Window.allowedWindowMinSize
constexpr int kMinWindowWidth = 320;
constexpr int kMinWindowHeight = 240;

// --- Windows ---

// For shared code, in the place of SDL's own function.
void WarpMouse(void* window, float x, float y) {
    if (!KeepSdlWarpForGrab(window, x, y)) { s_warpMouseInWindow(window, x, y); }
}

void ListWindow(SDL_Window* window) {
    if (!window) { return; }
    if (s_warpMouseInWindow) { g_sdlApi.warpMouseInWindow = WarpMouse; }
    @autoreleasepool {
        RunNoThrowObjC("SDL_CreateWindow", [&] {
            TrackedWindow created;
            created.library = WindowLibrary::Sdl3;
            created.libraryWindow = window;
            if (s_getWindowProperties && s_getPointerProperty) {
                created.window = s_getPointerProperty(s_getWindowProperties(window), "SDL.window.cocoa.window", nullptr);
            }
            created.sdlWindowId = g_sdlApi.getWindowId ? g_sdlApi.getWindowId(window) : 0;
            created.noApi = g_sdlApi.getWindowFlags && (g_sdlApi.getWindowFlags(window) & platform::sdl::kWindowOpenGl) == 0;
            OnWindowCreated(created);
        });
    }
}

SDL_Window* CreateWindowWrapper(const char* title, int width, int height, SDL_WindowFlags flags) {
    SDL_Window* const window = s_createWindow(title, width, height, flags);
    ListWindow(window);
    return window;
}

SDL_Window* CreateWindowWithPropertiesWrapper(SDL_PropertiesID properties) {
    SDL_Window* const window = s_createWindowWithProperties(properties);
    ListWindow(window);
    return window;
}

void DestroyWindowWrapper(SDL_Window* window) {
    @autoreleasepool {
        RunNoThrowObjC("SDL_DestroyWindow", [&] { OnWindowDestroyed(window); });
    }
    s_destroyWindow(window);
}

void QuitWrapper() {
    @autoreleasepool {
        RunNoThrowObjC("SDL_Quit", [] { ForgetWindowsOf(WindowLibrary::Sdl3); });
    }
    s_quit();
}

// --- The game changes its window. Windows of mods keep SDL's own functions. ---

bool SetWindowRelativeMouseModeWrapper(void* window, bool enabled) {
    if (!IsTrackedWindow(window)) { return g_sdlApi.setWindowRelativeMouseMode(window, enabled); }
    bool result = false;
    RunNoThrow("SDL_SetWindowRelativeMouseMode", [&] { result = hkSdlSetWindowRelativeMouseMode(window, enabled); });
    return result;
}

void WarpMouseInWindowWrapper(void* window, float x, float y) {
    if (!IsTrackedWindow(window)) { return s_warpMouseInWindow(window, x, y); }
    RunNoThrow("SDL_WarpMouseInWindow", [&] { hkSdlWarpMouseInWindow(window, x, y); });
}

std::uint32_t GetGlobalMouseStateWrapper(float* x, float* y) {
    std::uint32_t buttons = 0;
    RunNoThrow("SDL_GetGlobalMouseState", [&] { buttons = hkSdlGetGlobalMouseState(x, y); });
    return buttons;
}

void QueueResync();

// Minecraft calls this first when it goes fullscreen, and never when it leaves.
bool SetWindowFullscreenModeWrapper(void* window, const void* mode) {
    if (!IsTrackedWindow(window)) { return g_sdlApi.setWindowFullscreenMode(window, mode); }
    bool result = false;
    @autoreleasepool {
        RunNoThrowObjC("SDL_SetWindowFullscreenMode", [&] {
            RememberWindowedSize(window);
            EndBorderless(GetTrackedWindow().window);
            result = hkSdlSetWindowFullscreenMode(window, mode);
            // The game asks for the real size after the change, also when the window keeps its size and SDL reports nothing.
            QueueResync();
        });
    }
    return result;
}

bool SetWindowSizeWrapper(void* window, int width, int height) {
    if (!IsTrackedWindow(window)) { return g_sdlApi.setWindowSize(window, width, height); }
    bool result = false;
    @autoreleasepool {
        RunNoThrowObjC("SDL_SetWindowSize", [&] {
            // Shared code knows the size only when the game went fullscreen itself. The player can do it with the green button too.
            RestoreRealWindowedSize(window, kMinWindowWidth, kMinWindowHeight, width, height);
            result = hkSdlSetWindowSize(window, width, height);
        });
    }
    return result;
}

// --- Events ---

// Ends a wait of the game, which never sees the event itself. 0: not registered.
std::atomic<std::uint32_t> g_wakeEventType{ 0 };

bool IsWakeEvent(const SDL_Event* event) {
    const std::uint32_t type = g_wakeEventType.load(std::memory_order_relaxed);
    return event && type != 0 && event->type == type;
}

void WakeGame() {
    const std::uint32_t type = g_wakeEventType.load(std::memory_order_relaxed);
    if (type == 0 || !g_sdlApi.pushEvent) { return; }
    SDL_Event event{};
    event.type = type;
    (void)g_sdlApi.pushEvent(&event);
}

void PumpEventsWrapper() {
    BeginEventPump();
    s_pumpEvents();
    FinishEventPump();
}

bool PollEventWrapper(SDL_Event* event) {
    BeginEventPump();
    bool found = false;
    do {
        found = s_pollEvent(event);
    } while (found && IsWakeEvent(event));
    FinishEventPump(!found);
    return found;
}

// wait gets the milliseconds that are left. Below 0: without a limit.
template <typename Wait> bool WaitForGameEvent(SDL_Event* event, std::int32_t timeoutMs, Wait&& wait) {
    using Clock = std::chrono::steady_clock;
    if (g_wakeEventType.load(std::memory_order_relaxed) == 0 && s_registerEvents) { g_wakeEventType.store(s_registerEvents(1)); }
    const Clock::time_point end = Clock::now() + std::chrono::milliseconds(timeoutMs);
    std::int32_t leftMs = timeoutMs;
    for (;;) {
        bool found = false;
        BeginEventPump();
        {
            const EventWaitScope scope(WakeGame);
            found = wait(leftMs);
        }
        FinishEventPump();
        if (!found || !IsWakeEvent(event)) { return found; }
        if (timeoutMs >= 0) {
            const auto left = std::chrono::ceil<std::chrono::milliseconds>(end - Clock::now()).count();
            leftMs = static_cast<std::int32_t>(std::max<std::int64_t>(left, 0));
        }
    }
}

bool WaitEventWrapper(SDL_Event* event) {
    return WaitForGameEvent(event, -1, [&](std::int32_t) { return s_waitEvent(event); });
}

bool WaitEventTimeoutWrapper(SDL_Event* event, std::int32_t timeoutMs) {
    return WaitForGameEvent(event, timeoutMs, [&](std::int32_t leftMs) { return s_waitEventTimeout(event, leftMs); });
}

// --- Sizes ---

bool g_resyncQueued = false; // Main thread

// SDL queued the real size, or an event that makes the game ask for it. The size of the mode has to follow.
void ResyncGameSize() {
    g_resyncQueued = false;
    const TrackedWindow window = GetTrackedWindow();
    const WindowMetrics metrics = GetWindowMetrics();
    if (window.library != WindowLibrary::Sdl3 || !window.chosen || !AreWindowHooksReady() || g_isShuttingDown.load() || metrics.minimized) { return; }
    if (!IsResolutionChangeSupported(g_gameVersion)) { return; }
    int width = 0;
    int height = 0;
    if (!GetModeSizeForRealResize(GetPublishedCurrentModeId(), metrics.framebufferWidth, metrics.framebufferHeight, width, height)) { return; }
    RememberRequestedWindowClientResize(width, height);
    (void)ForgetLastSdlGameWindowResize(window.window);
    TellSdlGameSize(window, width, height);
}

void QueueResync() {
    if (g_resyncQueued) { return; }
    g_resyncQueued = true;
    RunOnMainThread([] { ResyncGameSize(); });
}

void HandleWindowEvent(const SDL_WindowEvent& event) {
    TrackedWindow window;
    if (!FindListedSdlWindow(event.windowID, window)) { return; }
    const bool isTracked = IsTrackedWindow(window.libraryWindow);
    switch (event.type) {
    case SDL_EVENT_WINDOW_RESIZED:
        SetToldWindowSize(window.libraryWindow, event.data1, event.data2);
        break;
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        SetToldFramebufferSize(window.libraryWindow, event.data1, event.data2);
        break;
    case SDL_EVENT_WINDOW_MINIMIZED:
        if (isTracked) { (void)ForgetLastSdlGameWindowResize(window.window); }
        return;
    case SDL_EVENT_WINDOW_RESTORED: // Requests of the time in the Dock were dropped
    case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
        break;
    case SDL_EVENT_WINDOW_DESTROYED: // SDL destroys the children of a window itself
        OnWindowDestroyed(window.libraryWindow);
        return;
    default: return;
    }
    if (!isTracked) { return; }
    // In this order, so that the request that the new size causes finds nothing left to send. Each size that the game gets makes
    // it build its swapchain again.
    QueueResync();
    RefreshWindowMetrics();
}

const SymbolHook kHooks[] = {
    WrapSymbol("SDL_CreateWindow", CreateWindowWrapper, s_createWindow),
    WrapSymbol("SDL_CreateWindowWithProperties", CreateWindowWithPropertiesWrapper, s_createWindowWithProperties),
    WrapSymbol("SDL_DestroyWindow", DestroyWindowWrapper, s_destroyWindow),
    WrapSymbol("SDL_Quit", QuitWrapper, s_quit),
    WrapSymbol("SDL_SetWindowRelativeMouseMode", SetWindowRelativeMouseModeWrapper, g_sdlApi.setWindowRelativeMouseMode),
    WrapSymbol("SDL_WarpMouseInWindow", WarpMouseInWindowWrapper, s_warpMouseInWindow),
    WrapSymbol("SDL_GetGlobalMouseState", GetGlobalMouseStateWrapper, g_sdlApi.getGlobalMouseState),
    WrapSymbol("SDL_SetWindowFullscreenMode", SetWindowFullscreenModeWrapper, g_sdlApi.setWindowFullscreenMode),
    WrapSymbol("SDL_SetWindowSize", SetWindowSizeWrapper, g_sdlApi.setWindowSize),
    WrapSymbol("SDL_PumpEvents", PumpEventsWrapper, s_pumpEvents),
    WrapSymbol("SDL_PollEvent", PollEventWrapper, s_pollEvent),
    WrapSymbol("SDL_WaitEvent", WaitEventWrapper, s_waitEvent),
    WrapSymbol("SDL_WaitEventTimeout", WaitEventTimeoutWrapper, s_waitEventTimeout),
    ImportSymbol("SDL_GetWindowSize", g_sdlApi.getWindowSize),
    ImportSymbol("SDL_GetWindowFlags", g_sdlApi.getWindowFlags),
    ImportSymbol("SDL_GetWindowID", g_sdlApi.getWindowId),
    ImportSymbol("SDL_PushEvent", g_sdlApi.pushEvent),
    ImportSymbol("SDL_GetWindowPixelDensity", g_sdlApi.getWindowPixelDensity),
    ImportSymbol("SDL_RegisterEvents", s_registerEvents),
    ImportSymbol("SDL_GetWindowProperties", s_getWindowProperties),
    ImportSymbol("SDL_GetPointerProperty", s_getPointerProperty),
};
const SymbolHookGroup kHookGroup(HookLibrary::Sdl3, kHooks);

} // namespace

void HandleSdlWindowEvent(const SDL_Event& event) {
    const bool isDisplayEvent = event.type >= SDL_EVENT_DISPLAY_ORIENTATION && event.type <= SDL_EVENT_DISPLAY_USABLE_BOUNDS_CHANGED;
    const bool isWindowEvent = event.type >= SDL_EVENT_WINDOW_SHOWN && event.type <= SDL_EVENT_WINDOW_HDR_STATE_CHANGED;
    if (!isDisplayEvent && !isWindowEvent) { return; }
    if (!IsMainThread()) { // A mod pushed it
        RunOnMainThread([event] { HandleSdlWindowEvent(event); });
        return;
    }
    @autoreleasepool {
        RunNoThrowObjC("a window event of SDL", [&] {
            if (isWindowEvent) {
                HandleWindowEvent(event.window);
            } else if (GetTrackedWindow().library == WindowLibrary::Sdl3) {
                QueueResync();
                RefreshWindowMetrics();
            }
        });
    }
}

void TellSdlGameSize(const TrackedWindow& window, int width, int height) {
    WindowMetrics metrics;
    if (!GetWindowMetrics(window.window, metrics) || metrics.minimized) { return; }
    if (metrics.framebufferWidth <= 0 || metrics.framebufferHeight <= 0) { return; }
    if (!PushSdlGameWindowResize(window.window, width, height, metrics.framebufferWidth, metrics.framebufferHeight)) { return; }
    // As PushSdlGameWindowResize calculates them. The game reads the events before it reads any input that comes later.
    SetToldFramebufferSize(window.libraryWindow, width, height);
    SetToldWindowSize(window.libraryWindow,
                      std::max(1, static_cast<int>(std::lround(width * metrics.pointsWidth / metrics.framebufferWidth))),
                      std::max(1, static_cast<int>(std::lround(height * metrics.pointsHeight / metrics.framebufferHeight))));
    InvalidateTrackedGameTextureId(false, false);
}

bool IsSdlWindowFullscreen(const TrackedWindow& window) {
    return window.library == WindowLibrary::Sdl3 && g_sdlApi.getWindowFlags &&
           (g_sdlApi.getWindowFlags(window.libraryWindow) & platform::sdl::kWindowFullscreen) != 0;
}

} // namespace platform::macos
