#include "window/sdl_game_window.h"

#include "common/utils.h"
#include "gui/gui.h"
#include "input/mouse_mapping.h"
#include "input/mouse_sensitivity.h"
#include "platform/game_window.h"
#include "runtime/app_state.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <optional>
#include <string>
#include <utility>

platform::sdl::Api g_sdlApi;

struct SdlTranslatedMousePoint {
    bool active = false;
    float x = 0.0f;
    float y = 0.0f;
};
static thread_local SdlTranslatedMousePoint t_sdlTranslatedMousePoint;

bool TryGetSdlTranslatedMousePoint(float& x, float& y) {
    if (!t_sdlTranslatedMousePoint.active) { return false; }
    x = t_sdlTranslatedMousePoint.x;
    y = t_sdlTranslatedMousePoint.y;
    return true;
}

void SetSdlTranslatedMousePoint(float x, float y) { t_sdlTranslatedMousePoint = { true, x, y }; }

void ClearSdlTranslatedMousePoint() { t_sdlTranslatedMousePoint.active = false; }

ScopedSdlGameMousePoint::ScopedSdlGameMousePoint(float x, float y)
    : m_previousActive(t_sdlTranslatedMousePoint.active), m_previousX(t_sdlTranslatedMousePoint.x), m_previousY(t_sdlTranslatedMousePoint.y) {
    t_sdlTranslatedMousePoint = { true, x, y };
}

ScopedSdlGameMousePoint::~ScopedSdlGameMousePoint() { t_sdlTranslatedMousePoint = { m_previousActive, m_previousX, m_previousY }; }

// Minecraft places the mouse in the size it renders at: in its center when it grabs or releases the mouse and, from 26.4 on,
// after every resize too. In a mode larger than the window that point can lie outside the window. SDL keeps it as it is,
// decides at the next click that the mouse left the window, and sends clicks and movement without a window from then on,
// which Minecraft ignores. So SDL gets the matching point of the real window, and the game gets its own point back in the
// events. The last point the game asked for. Only used on the thread that handles the game's window.
static std::optional<std::pair<float, float>> s_sdlGameMousePoint;

// SDL counts mouse positions in its own units, the mapping functions count pixels.
static float GetPixelsPerSdlUnit(void* window) {
    const float density = g_sdlApi.getWindowPixelDensity ? g_sdlApi.getWindowPixelDensity(window) : 1.0f;
    return density > 0.0f ? density : 1.0f; // SDL returns 0 on failure
}

static void WarpSdlMouseToGamePoint(void* window, float x, float y) {
    s_sdlGameMousePoint = { x, y };
    float windowX = x;
    float windowY = y;
    const float density = GetPixelsPerSdlUnit(window);
    const int gameX = static_cast<int>(x * density);
    const int gameY = static_cast<int>(y * density);
    int mappedX = gameX;
    int mappedY = gameY;
    const platform::WindowHandle gameWindow = platform::GetGameWindow();
    if (gameWindow && MapGamePointToWindow(gameWindow, mappedX, mappedY) && (mappedX != gameX || mappedY != gameY)) {
        windowX = static_cast<float>(mappedX) / density;
        windowY = static_cast<float>(mappedY) / density;
    }

    int width = 0;
    int height = 0;
    if (g_nativeCursorGrabbed.load(std::memory_order_acquire) && g_sdlApi.getWindowSize && g_sdlApi.getWindowSize(window, &width, &height) &&
        width > 0 && height > 0 &&
        (windowX < 0.0f || windowY < 0.0f || windowX >= static_cast<float>(width) || windowY >= static_cast<float>(height))) {
        windowX = static_cast<float>(width) / 2.0f;
        windowY = static_cast<float>(height) / 2.0f;
    }

    ScopedSdlGameMousePoint gamePoint(x, y);
    g_sdlApi.warpMouseInWindow(window, windowX, windowY);
}

static bool ApplySdlRelativeMouseMode_Impl(decltype(g_sdlApi.setWindowRelativeMouseMode) next, void* window, bool enabled) {
    if (!next) return false;
    const bool previous = g_nativeCursorGrabbed.load(std::memory_order_acquire);
    // Leaving relative mode puts the cursor at SDL's own mouse position.
    std::optional<ScopedSdlGameMousePoint> gamePoint;
    if (!enabled && previous && s_sdlGameMousePoint && g_sdlApi.warpMouseInWindow) {
        WarpSdlMouseToGamePoint(window, s_sdlGameMousePoint->first, s_sdlGameMousePoint->second);
        gamePoint.emplace(s_sdlGameMousePoint->first, s_sdlGameMousePoint->second);
    }
    g_nativeCursorGrabbed.store(enabled, std::memory_order_release);
    g_capturingMousePos.store(enabled ? CapturingState::DISABLED : CapturingState::NORMAL, std::memory_order_release);
    const bool result = next(window, enabled);
    gamePoint.reset();
    g_capturingMousePos.store(CapturingState::NONE, std::memory_order_release);
    if (!result) g_nativeCursorGrabbed.store(previous, std::memory_order_release);
    // The point from before the grab may have been outside the window.
    if (result && enabled && !previous && s_sdlGameMousePoint && g_sdlApi.warpMouseInWindow) {
        WarpSdlMouseToGamePoint(window, s_sdlGameMousePoint->first, s_sdlGameMousePoint->second);
    }
    return result;
}

void ApplyDeferredSdlRelativeMouseMode() {
    const int deferredSdlMode =
        g_deferredGuiSdlRelativeMouseMode.exchange(kDeferredGuiSdlRelativeMouseModeNone, std::memory_order_acq_rel);
    void* sdlWindow = g_lastSdlCursorWindow.load(std::memory_order_acquire);
    if (deferredSdlMode != kDeferredGuiSdlRelativeMouseModeNone && sdlWindow && g_sdlApi.setWindowRelativeMouseMode) {
        ApplySdlRelativeMouseMode_Impl(g_sdlApi.setWindowRelativeMouseMode, sdlWindow, deferredSdlMode != 0);
    }
}

bool hkSdlSetWindowRelativeMouseMode(void* window, bool enabled) {
    if (!g_sdlApi.setWindowRelativeMouseMode) return false;
    g_lastSdlCursorWindow.store(window, std::memory_order_release);

    if (g_showGui.load(std::memory_order_acquire)) {
        g_deferredGuiSdlRelativeMouseMode.store(enabled ? 1 : 0, std::memory_order_release);
        UpdateGuiCursorRestoreState(!enabled);
        g_capturingMousePos.store(CapturingState::NONE, std::memory_order_release);
        return true;
    }

    return ApplySdlRelativeMouseMode_Impl(g_sdlApi.setWindowRelativeMouseMode, window, enabled);
}

void hkSdlWarpMouseInWindow(void* window, float x, float y) {
    if (!g_sdlApi.warpMouseInWindow) return;
    WarpSdlMouseToGamePoint(window, x, y);
}

// Minecraft 26.x asks for the cursor's screen position when a screen opens, and takes its distance from the window's corner
// for a point in the size it renders at. Without this the first click lands there until the mouse moves.
uint32_t hkSdlGetGlobalMouseState(float* x, float* y) {
    if (!g_sdlApi.getGlobalMouseState) return 0;
    const uint32_t buttons = g_sdlApi.getGlobalMouseState(x, y);
    const platform::WindowHandle window = platform::GetGameWindow();
    ScreenRect client;
    if (!x || !y || g_isShuttingDown.load() || g_nativeCursorGrabbed.load(std::memory_order_acquire) || !window ||
        !platform::IsWindowThread(window) || !platform::GetClientRectOnScreen(window, client)) {
        return buttons;
    }
    platform::sdl::TrackedWindow tracked;
    const float density =
        g_sdlApi.getWindowPixelDensity && platform::sdl::GetTrackedWindow(tracked) ? GetPixelsPerSdlUnit(tracked.window) : 1.0f;
    const int windowX = static_cast<int>(*x * density) - client.left;
    const int windowY = static_cast<int>(*y * density) - client.top;
    int gameX = windowX;
    int gameY = windowY;
    if (MapWindowPointToGame(window, gameX, gameY) && (gameX != windowX || gameY != windowY)) {
        *x = static_cast<float>(client.left + gameX) / density;
        *y = static_cast<float>(client.top + gameY) / density;
    }
    return buttons;
}

// Minecraft 26.3 leaves the grabbed mouse where it is when the window changes size, which can be outside a smaller window.
static void KeepGrabbedSdlMouseInWindow(void* window) {
    if (g_nativeCursorGrabbed.load(std::memory_order_acquire) && s_sdlGameMousePoint && g_sdlApi.warpMouseInWindow) {
        WarpSdlMouseToGamePoint(window, s_sdlGameMousePoint->first, s_sdlGameMousePoint->second);
    }
}

// While the settings GUI is open the game must not see input. For GLFW that
// happens in the window procedure, but SDL3's relative mouse mode reads raw
// input on its own thread and never touches the game window's messages. Drop
// input at the SDL event queue instead, which every SDL input path feeds.
// Releases still pass so keys and buttons held when the GUI opens do not stick.
bool ShouldBlockSdlEventWhileGuiOpen(uint32_t type) {
    switch (type) {
    case 0x300: // SDL_EVENT_KEY_DOWN
    case 0x302: // SDL_EVENT_TEXT_EDITING
    case 0x303: // SDL_EVENT_TEXT_INPUT
    case 0x307: // SDL_EVENT_TEXT_EDITING_CANDIDATES
    case 0x400: // SDL_EVENT_MOUSE_MOTION
    case 0x401: // SDL_EVENT_MOUSE_BUTTON_DOWN
    case 0x403: // SDL_EVENT_MOUSE_WHEEL
        return true;
    default:
        return false;
    }
}

// SDL3's SDL_MouseMotionEvent: the float deltas Minecraft turns the camera by.
struct SdlMouseMotionEventCompat {
    uint32_t type;
    uint32_t reserved;
    uint64_t timestamp;
    uint32_t windowID;
    uint32_t which;
    uint32_t state;
    float x;
    float y;
    float xrel;
    float yrel;
};
static_assert(offsetof(SdlMouseMotionEventCompat, xrel) == 36 && offsetof(SdlMouseMotionEventCompat, yrel) == 40,
              "SDL_MouseMotionEvent layout");
static_assert(offsetof(SdlMouseMotionEventCompat, x) == 28 && offsetof(SdlMouseMotionEventCompat, y) == 32,
              "SDL_MouseMotionEvent layout");

// GLFW's disabled cursor reads WM_INPUT through GetRawInputData, which hkGetRawInputData scales. SDL3's relative
// mode reads raw input on its own thread through GetRawInputBuffer, so scale the deltas it queues instead.
// Floats need no remainder carried between events.
void ApplySensitivityToSdlMotion(void* event) {
    if (!g_nativeCursorGrabbed.load(std::memory_order_acquire)) return;
    float sensitivityX = 1.0f;
    float sensitivityY = 1.0f;
    ResolveMouseSensitivity(sensitivityX, sensitivityY);
    if (sensitivityX == 1.0f && sensitivityY == 1.0f) return;
    auto* motion = static_cast<SdlMouseMotionEventCompat*>(event);
    motion->xrel *= sensitivityX;
    motion->yrel *= sensitivityY;
}

// SDL_MouseMotionEvent and SDL_MouseButtonEvent both keep the cursor position at offsets 28 and 32.
void ApplyTranslatedSdlMousePoint(void* event) {
    float x = 0.0f;
    float y = 0.0f;
    if (!TryGetSdlTranslatedMousePoint(x, y)) return;
    auto* bytes = static_cast<char*>(event);
    std::memcpy(bytes + offsetof(SdlMouseMotionEventCompat, x), &x, sizeof(x));
    std::memcpy(bytes + offsetof(SdlMouseMotionEventCompat, y), &y, sizeof(y));
}

// SDL3 has no WM_SIZE handling: it learns sizes from GetClientRect on
// WM_WINDOWPOSCHANGED, and Minecraft 26.x sets its framebuffer size only from
// SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED. Faking GetClientRect would also change
// SDL_GetWindowSizeInPixels, which Minecraft uses to size the swapchain, and a
// Vulkan swapchain must match the real window. So queue the window events
// directly: the swapchain stays physical while the game renders at the mode size.
static constexpr uint32_t SDL_EVENT_WINDOW_RESIZED_TYPE = 0x206;
static constexpr uint32_t SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED_TYPE = 0x207;

// Layout of SDL3's SDL_WindowEvent inside the 128-byte SDL_Event union.
union SdlWindowEventCompat {
    struct {
        uint32_t type;
        uint32_t reserved;
        uint64_t timestamp;
        uint32_t windowID;
        int32_t data1;
        int32_t data2;
    } window;
    uint8_t padding[128];
};

// Must run on the SDL window's thread (the subclassed window procedure).
// SDL logical units per client pixel of the tracked SDL3 window, or false when window is not that one. Mode sizes
// reach Minecraft scaled by the same ratio (see PushSdlGameWindowResize).
bool GetSdlWindowUnitsPerClientPixel(platform::WindowHandle window, int clientWidth, int clientHeight, float& outX, float& outY) {
    if (!g_sdlApi.getWindowSize || clientWidth <= 0 || clientHeight <= 0) return false;
    platform::sdl::TrackedWindow tracked;
    if (!platform::sdl::GetTrackedWindow(tracked) || tracked.handle != window) return false;
    int windowWidth = 0;
    int windowHeight = 0;
    if (!g_sdlApi.getWindowSize(tracked.window, &windowWidth, &windowHeight) || windowWidth <= 0 || windowHeight <= 0) return false;
    outX = static_cast<float>(windowWidth) / static_cast<float>(clientWidth);
    outY = static_cast<float>(windowHeight) / static_cast<float>(clientHeight);
    return true;
}

// The last size queued for the SDL window. Only used on that window's thread.
struct LastSdlPush {
    uint64_t generation = 0;
    int width = 0, height = 0, clientWidth = 0, clientHeight = 0;
    int logicalWidth = 0, logicalHeight = 0;
};
static LastSdlPush s_lastSdlPush;

// Makes the next PushSdlGameWindowResize queue its size even if it is the same, for when Minecraft may have dropped the last
// one. False if window is not the tracked SDL window.
bool ForgetLastSdlGameWindowResize(platform::WindowHandle window) {
    platform::sdl::TrackedWindow tracked;
    if (!platform::sdl::GetTrackedWindow(tracked) || tracked.handle != window) return false;
    s_lastSdlPush = {};
    return true;
}

static thread_local bool t_pushingSdlGameWindowResize = false;

bool IsPushingSdlGameWindowResize() { return t_pushingSdlGameWindowResize; }

static bool PushWindowEvent(SdlWindowEventCompat& event) {
    t_pushingSdlGameWindowResize = true;
    const bool queued = g_sdlApi.pushEvent(&event);
    t_pushingSdlGameWindowResize = false;
    return queued;
}

bool PushSdlGameWindowResize(platform::WindowHandle window, int width, int height, int clientWidth, int clientHeight) {
    if (!g_sdlApi.pushEvent || !g_sdlApi.getWindowId || width <= 0 || height <= 0) return false;

    platform::sdl::TrackedWindow tracked;
    if (!platform::sdl::GetTrackedWindow(tracked) || tracked.handle != window) return false;

    // Minecraft's borderless fullscreen window is one pixel wider than the
    // monitor, and Window.onFramebufferResize subtracts that pixel again.
    int padding = 0;
    if (!platform::HasWindowFrame(window)) {
        ScreenRect display;
        if (platform::GetDisplayRect(window, display) && clientWidth == display.right - display.left + 1 &&
            clientHeight == display.bottom - display.top) {
            padding = 1;
        }
    }

    // SDL_EVENT_WINDOW_RESIZED carries the logical size Minecraft uses to map
    // mouse coordinates; scale the mode size by the window's pixel density.
    int logicalWidth = width;
    int logicalHeight = height;
    int windowWidth = 0;
    int windowHeight = 0;
    if (g_sdlApi.getWindowSize && g_sdlApi.getWindowSize(tracked.window, &windowWidth, &windowHeight) && windowWidth > 0 && windowHeight > 0 &&
        clientWidth > 0 && clientHeight > 0) {
        logicalWidth = (std::max)(1, static_cast<int>(std::lround(static_cast<double>(width) * windowWidth / clientWidth)));
        logicalHeight = (std::max)(1, static_cast<int>(std::lround(static_cast<double>(height) * windowHeight / clientHeight)));
    }

    // Every framebuffer event makes Minecraft reconfigure its surface (a full
    // Vulkan swapchain rebuild), so skip repeats that change nothing.
    if (s_lastSdlPush.generation == tracked.generation && s_lastSdlPush.width == width && s_lastSdlPush.height == height &&
        s_lastSdlPush.clientWidth == clientWidth && s_lastSdlPush.clientHeight == clientHeight) {
        return true;
    }

    const uint32_t windowId = g_sdlApi.getWindowId(tracked.window);
    if (windowId == 0) return false;
    KeepGrabbedSdlMouseInWindow(tracked.window);

    SdlWindowEventCompat event{};
    event.window.type = SDL_EVENT_WINDOW_RESIZED_TYPE;
    event.window.windowID = windowId;
    event.window.data1 = logicalWidth;
    event.window.data2 = logicalHeight;
    const bool resizedQueued = PushWindowEvent(event);

    event = {};
    event.window.type = SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED_TYPE;
    event.window.windowID = windowId;
    event.window.data1 = width + padding;
    event.window.data2 = height;
    const bool pixelSizeQueued = PushWindowEvent(event);

    if (!resizedQueued || !pixelSizeQueued) {
        Log("[WINDOW] Failed to queue SDL resize events for " + std::to_string(width) + "x" + std::to_string(height) + ".");
        return false;
    }
    s_lastSdlPush = { tracked.generation, width, height, clientWidth, clientHeight, logicalWidth, logicalHeight };
    return true;
}

// Minecraft remembers the last size it was sent as its windowed size when it goes fullscreen. After
// PushSdlGameWindowResize that is the mode size, so keep the real one beside it. Only used on the SDL window's thread.
struct SdlWindowedSize {
    uint64_t generation = 0;
    int width = 0, height = 0;
    int gameWidth = 0, gameHeight = 0;
    bool borderless = false; // Minecraft went into borderless fullscreen and has not left fullscreen since
};
static SdlWindowedSize s_sdlWindowedSize;
static thread_local bool t_sdlGameSizesWindow = false;

// True while Minecraft 26.x itself sets the size of its window.
bool IsSdlGameSizingWindow() { return t_sdlGameSizesWindow; }

static void RememberSdlWindowedSize(void* window) {
    platform::sdl::TrackedWindow tracked;
    if (!platform::sdl::GetTrackedWindow(tracked) || tracked.window != window) return;

    // Going from one kind of fullscreen to the other: the size from before the first one still counts.
    if (s_sdlWindowedSize.generation == tracked.generation && s_sdlWindowedSize.borderless) return;
    if (!g_sdlApi.getWindowFlags || (g_sdlApi.getWindowFlags(window) & platform::sdl::kWindowFullscreen) != 0) return;

    s_sdlWindowedSize = {};
    int width = 0;
    int height = 0;
    if (s_lastSdlPush.generation != tracked.generation || !g_sdlApi.getWindowSize || !g_sdlApi.getWindowSize(window, &width, &height)) return;
    s_sdlWindowedSize = { tracked.generation, width, height, s_lastSdlPush.logicalWidth, s_lastSdlPush.logicalHeight };
}

// Minecraft 26.x calls this first when it goes fullscreen, borderless or exclusive, and never when it leaves.
bool hkSdlSetWindowFullscreenMode(void* window, const void* mode) {
    RememberSdlWindowedSize(window);
    return g_sdlApi.setWindowFullscreenMode && g_sdlApi.setWindowFullscreenMode(window, mode);
}

// Minecraft 26.x sizes its window to go borderless fullscreen and to get its windowed size back.
bool hkSdlSetWindowSize(void* window, int width, int height) {
    if (!g_sdlApi.setWindowSize) return false;

    platform::sdl::TrackedWindow tracked;
    if (!platform::sdl::GetTrackedWindow(tracked) || tracked.window != window) {
        return g_sdlApi.setWindowSize(window, width, height);
    }

    if (g_sdlApi.getWindowFlags && (g_sdlApi.getWindowFlags(window) & platform::sdl::kWindowBorderless) != 0) {
        s_sdlWindowedSize.generation = tracked.generation;
        s_sdlWindowedSize.borderless = true;
    } else {
        const SdlWindowedSize windowed = std::exchange(s_sdlWindowedSize, {});
        const auto cfg = GetConfigSnapshot();
        // Window.allowedWindowMinSize raises the remembered size to at least 320x240.
        if (windowed.generation == tracked.generation && windowed.gameWidth > 0 && cfg && cfg->restoreWindowedModeOnFullscreenExit &&
            width == (std::max)(windowed.gameWidth, 320) && height == (std::max)(windowed.gameHeight, 240) &&
            (width != windowed.width || height != windowed.height)) {
            Log("[WINDOW] Restoring the " + std::to_string(windowed.width) + "x" + std::to_string(windowed.height) +
                " window after fullscreen instead of the mode size " + std::to_string(width) + "x" + std::to_string(height) + ".");
            width = windowed.width;
            height = windowed.height;
        }
    }

    t_sdlGameSizesWindow = true;
    const bool result = g_sdlApi.setWindowSize(window, width, height);
    t_sdlGameSizesWindow = false;
    return result;
}
