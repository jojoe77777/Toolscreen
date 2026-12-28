#include "platform/windows/sdl_hooks.h"

#include "common/utils.h"
#include "gui/gui.h"
#include "platform/windows/game_window.h"
#include "platform/windows/glfw_hooks.h"
#include "platform/windows/hook_install.h"
#include "platform/windows/input_sdl_mouse.h"
#include "runtime/app_state.h"
#include "window/sdl_game_window.h"

#include <cstdint>
#include <mutex>
#include <string>
#include <utility>

using SDLPROPERTIESID = uint32_t;
using SDLCREATEWINDOW = void* (*)(const char* title, int width, int height, uint64_t flags);
using SDLCREATEWINDOWWITHPROPERTIES = void* (*)(SDLPROPERTIESID properties);
using SDLDESTROYWINDOW = void (*)(void* window);
using SDLGETWINDOWPROPERTIES = SDLPROPERTIESID (*)(void* window);
using SDLGETPOINTERPROPERTY = void* (*)(SDLPROPERTIESID properties, const char* name, void* defaultValue);
using SDLGETWINDOWFLAGS = uint64_t (*)(void* window);
using SDLGETWINDOWRELATIVEMOUSEMODE = bool (*)(void* window);

static SDLCREATEWINDOW oSdlCreateWindow = nullptr;
static SDLCREATEWINDOWWITHPROPERTIES oSdlCreateWindowWithProperties = nullptr;
static SDLDESTROYWINDOW oSdlDestroyWindow = nullptr;
static SDLGETWINDOWPROPERTIES sdlGetWindowPropertiesProc = nullptr;
static SDLGETPOINTERPROPERTY sdlGetPointerPropertyProc = nullptr;
static SDLGETWINDOWRELATIVEMOUSEMODE sdlGetWindowRelativeMouseModeProc = nullptr;
std::atomic<SDLGLGETCURRENTWINDOW> sdlGlGetCurrentWindowProc{ nullptr };
using SDLPUSHEVENT = bool (*)(void* event);
using SDLGETWINDOWID = uint32_t (*)(void* window);
using SDLGETWINDOWSIZE = bool (*)(void* window, int* w, int* h);
using SDLEVENTFILTER = bool (*)(void* userdata, void* event);
using SDLSETEVENTFILTER = void (*)(SDLEVENTFILTER filter, void* userdata);
using SDLGETEVENTFILTER = bool (*)(SDLEVENTFILTER* filter, void** userdata);
static SDLEVENTFILTER g_previousSdlEventFilter = nullptr;
static void* g_previousSdlEventFilterUserdata = nullptr;
// Set once ToolscreenSdlEventFilter scales SDL3 mouse motion, which takes over from the raw input hook.
std::atomic<bool> g_sdlMotionScalingInstalled{ false };

struct SdlWindowState {
    void* window = nullptr;
    HWND hwnd = NULL;
    DWORD ownerThreadId = 0;
    uint64_t generation = 0;
    bool noApi = false;
};
static SdlWindowState g_sdlWindowState;
static std::mutex g_sdlWindowStateMutex;
static std::mutex g_sdlHookInstallMutex;
static std::atomic<bool> g_sdlHooksInstalled{ false };

static constexpr const char* SDL_PROP_WINDOW_WIN32_HWND = "SDL.window.win32.hwnd";

HWND ResolveSdlWindowHwnd(void* window) {
    if (!window || !sdlGetWindowPropertiesProc || !sdlGetPointerPropertyProc) return NULL;
    const SDLPROPERTIESID properties = sdlGetWindowPropertiesProc(window);
    if (!properties) return NULL;
    return static_cast<HWND>(sdlGetPointerPropertyProc(properties, SDL_PROP_WINDOW_WIN32_HWND, nullptr));
}

bool GetTrackedSdlWindow(void*& window, HWND& hwnd, uint64_t& generation, bool& noApi) {
    std::lock_guard<std::mutex> lock(g_sdlWindowStateMutex);
    window = g_sdlWindowState.window;
    hwnd = g_sdlWindowState.hwnd;
    generation = g_sdlWindowState.generation;
    noApi = g_sdlWindowState.noApi;
    return window != nullptr && hwnd != NULL && IsWindow(hwnd);
}

bool platform::sdl::GetTrackedWindow(TrackedWindow& tracked) {
    HWND hwnd = NULL;
    const bool usable = GetTrackedSdlWindow(tracked.window, hwnd, tracked.generation, tracked.noApi);
    tracked.handle = hwnd;
    return usable;
}

bool IsTrackedSdlNoApiWindow() {
    void* window = nullptr;
    HWND hwnd = NULL;
    uint64_t generation = 0;
    bool noApi = false;
    return GetTrackedSdlWindow(window, hwnd, generation, noApi) && noApi;
}

bool TrackSdlWindow(void* window, HWND hwnd, bool noApi, DWORD ownerThreadId) {
    if (!window || !hwnd) return false;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(g_sdlWindowStateMutex);
        if (g_sdlWindowState.window != window || g_sdlWindowState.hwnd != hwnd) {
            ++g_sdlWindowState.generation;
            changed = true;
        }
        g_sdlWindowState.window = window;
        g_sdlWindowState.hwnd = hwnd;
        g_sdlWindowState.ownerThreadId = ownerThreadId;
        g_sdlWindowState.noApi = noApi;
    }
    g_lastSdlCursorWindow.store(window, std::memory_order_release);
    if (sdlGetWindowRelativeMouseModeProc) {
        g_nativeCursorGrabbed.store(sdlGetWindowRelativeMouseModeProc(window), std::memory_order_release);
    }
    return changed;
}

static void TrackSdlWindowFromHandle(void* window) {
    const HWND hwnd = ResolveSdlWindowHwnd(window);
    DWORD pid = 0;
    const DWORD ownerThreadId = hwnd && IsWindow(hwnd) ? GetWindowThreadProcessId(hwnd, &pid) : 0;
    if (ownerThreadId == 0 || pid != GetCurrentProcessId()) return;

    const uint64_t flags = g_sdlApi.getWindowFlags ? g_sdlApi.getWindowFlags(window) : 0;
    const bool noApi = (flags & platform::sdl::kWindowVulkan) != 0 && (flags & platform::sdl::kWindowOpenGl) == 0;
    const bool changed = TrackSdlWindow(window, hwnd, noApi, ownerThreadId);
    g_minecraftHwnd.store(hwnd, std::memory_order_release);
    if (changed) {
        LogCategory("init", "[WINDOW] SDL3 created the Minecraft HWND; deferring window-bound initialization until a real render backend frame.");
    }
}

// Minecraft 26.3+ keeps a hidden OpenGL utility window open next to the real one, which stays hidden as well until the
// game has started. When that takes longer than the startup wait, the utility window is the one that was adopted. The
// first frame of a visible window shows which one the game draws in.
bool ReplaceHiddenSdlHelperWindow(HWND trackedHwnd, HWND swapHwnd) {
    if (!swapHwnd || !IsWindowVisible(swapHwnd) || IsWindowVisible(trackedHwnd) || IsRenderedGameWindow(trackedHwnd)) return false;
    const auto getCurrentWindow = sdlGlGetCurrentWindowProc.load(std::memory_order_acquire);
    void* window = getCurrentWindow ? getCurrentWindow() : nullptr;
    if (!window || ResolveSdlWindowHwnd(window) != swapHwnd) return false;
    Log("[WINDOW] The game draws in another window than the hidden one found at startup; switching to it.");
    // A mod's hidden GLFW window would otherwise stay the preferred one.
    void* glfwWindow = nullptr;
    HWND glfwHwnd = NULL;
    uint64_t generation = 0;
    bool noApi = false;
    if (GetTrackedGlfwWindow(glfwWindow, glfwHwnd, generation, noApi)) ClearTrackedGlfwWindow(glfwWindow, glfwHwnd);
    TrackSdlWindowFromHandle(window);
    return true;
}

static void TrackCreatedSdlWindow(void* window) {
    {
        std::lock_guard<std::mutex> lock(g_sdlWindowStateMutex);
        if (IsRenderedGameWindow(g_sdlWindowState.hwnd)) return;
    }
    TrackSdlWindowFromHandle(window);
}

static void ClearTrackedSdlWindow(void* window, HWND hwnd = NULL) {
    std::lock_guard<std::mutex> lock(g_sdlWindowStateMutex);
    if (g_sdlWindowState.window != window || (hwnd && g_sdlWindowState.hwnd != hwnd)) return;
    ++g_sdlWindowState.generation;
    g_sdlWindowState.window = nullptr;
    g_sdlWindowState.hwnd = NULL;
    g_sdlWindowState.ownerThreadId = 0;
    g_sdlWindowState.noApi = false;
    g_lastSdlCursorWindow.store(nullptr, std::memory_order_release);
    g_deferredGuiSdlRelativeMouseMode.store(kDeferredGuiSdlRelativeMouseModeNone, std::memory_order_release);
    g_nativeCursorGrabbed.store(false, std::memory_order_release);
}

void ClearCapturedSdlWindow(HWND destroyedHwnd) {
    void* window = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_sdlWindowStateMutex);
        if (destroyedHwnd && g_sdlWindowState.hwnd != destroyedHwnd) return;
        window = g_sdlWindowState.window;
    }
    if (window) ClearTrackedSdlWindow(window, destroyedHwnd);
}

void* hkSdlCreateWindow(const char* title, int width, int height, uint64_t flags) {
    void* window = oSdlCreateWindow ? oSdlCreateWindow(title, width, height, flags) : nullptr;
    if (window) TrackCreatedSdlWindow(window);
    return window;
}

void* hkSdlCreateWindowWithProperties(SDLPROPERTIESID properties) {
    void* window = oSdlCreateWindowWithProperties ? oSdlCreateWindowWithProperties(properties) : nullptr;
    if (window) TrackCreatedSdlWindow(window);
    return window;
}

void hkSdlDestroyWindow(void* window) {
    HWND hwnd = NULL;
    {
        std::lock_guard<std::mutex> lock(g_sdlWindowStateMutex);
        if (g_sdlWindowState.window == window) hwnd = g_sdlWindowState.hwnd;
    }
    ClearTrackedSdlWindow(window, hwnd);
    if (oSdlDestroyWindow) oSdlDestroyWindow(window);
    if (hwnd) AdoptRemainingGameWindow();
}

// Runs on whichever thread queues the event, including SDL's raw input thread.
static bool ToolscreenSdlEventFilter(void* userdata, void* event) {
    if (event && g_showGui.load(std::memory_order_acquire) &&
        ShouldBlockSdlEventWhileGuiOpen(*static_cast<const uint32_t*>(event))) {
        return false;
    }
    if (ShouldHideSdlMouseEventFromGame(event)) return false;
    if (event) {
        const uint32_t type = *static_cast<const uint32_t*>(event);
        // SDL_EVENT_MOUSE_MOTION, SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_UP
        if (type == 0x400 || type == 0x401 || type == 0x402) ApplyTranslatedSdlMousePoint(event);
    }
    if (event && *static_cast<const uint32_t*>(event) == 0x400) { // SDL_EVENT_MOUSE_MOTION
        ApplySensitivityToSdlMotion(event);
    }
    return g_previousSdlEventFilter ? g_previousSdlEventFilter(g_previousSdlEventFilterUserdata, event) : true;
}

static void InstallSdlGuiInputFilter(HMODULE sdl) {
    const auto setEventFilter = reinterpret_cast<SDLSETEVENTFILTER>(GetProcAddress(sdl, "SDL_SetEventFilter"));
    const auto getEventFilter = reinterpret_cast<SDLGETEVENTFILTER>(GetProcAddress(sdl, "SDL_GetEventFilter"));
    if (!setEventFilter) {
        Log("[WINDOW] SDL3 has no SDL_SetEventFilter; game input will not be blocked behind the settings GUI.");
        return;
    }
    // Chain any filter the game already installed.
    SDLEVENTFILTER previous = nullptr;
    void* previousUserdata = nullptr;
    if (getEventFilter && getEventFilter(&previous, &previousUserdata) && previous != &ToolscreenSdlEventFilter) {
        g_previousSdlEventFilter = previous;
        g_previousSdlEventFilterUserdata = previousUserdata;
    }
    setEventFilter(&ToolscreenSdlEventFilter, nullptr);
    g_sdlMotionScalingInstalled.store(true, std::memory_order_release);
}

bool TryInstallSdlHooks(HMODULE sdl) {
    if (!sdl || g_sdlHooksInstalled.load(std::memory_order_acquire)) return g_sdlHooksInstalled.load(std::memory_order_acquire);
    std::lock_guard<std::mutex> lock(g_sdlHookInstallMutex);
    if (g_sdlHooksInstalled.load(std::memory_order_relaxed)) return true;

    sdlGetWindowPropertiesProc = reinterpret_cast<SDLGETWINDOWPROPERTIES>(GetProcAddress(sdl, "SDL_GetWindowProperties"));
    sdlGetPointerPropertyProc = reinterpret_cast<SDLGETPOINTERPROPERTY>(GetProcAddress(sdl, "SDL_GetPointerProperty"));
    g_sdlApi.getWindowFlags = reinterpret_cast<SDLGETWINDOWFLAGS>(GetProcAddress(sdl, "SDL_GetWindowFlags"));
    sdlGetWindowRelativeMouseModeProc =
        reinterpret_cast<SDLGETWINDOWRELATIVEMOUSEMODE>(GetProcAddress(sdl, "SDL_GetWindowRelativeMouseMode"));
    sdlGlGetCurrentWindowProc.store(reinterpret_cast<SDLGLGETCURRENTWINDOW>(GetProcAddress(sdl, "SDL_GL_GetCurrentWindow")),
                                    std::memory_order_release);
    g_sdlApi.pushEvent = reinterpret_cast<SDLPUSHEVENT>(GetProcAddress(sdl, "SDL_PushEvent"));
    g_sdlApi.getWindowId = reinterpret_cast<SDLGETWINDOWID>(GetProcAddress(sdl, "SDL_GetWindowID"));
    g_sdlApi.getWindowSize = reinterpret_cast<SDLGETWINDOWSIZE>(GetProcAddress(sdl, "SDL_GetWindowSize"));

    if (!sdlGetWindowPropertiesProc || !sdlGetPointerPropertyProc) {
        LogCategory("init", "[WINDOW] SDL3 loaded without the Win32 window-property API; waiting for a compatible SDL3 module.");
        return false;
    }

    void* createWindow = reinterpret_cast<void*>(GetProcAddress(sdl, "SDL_CreateWindow"));
    void* createWindowWithProperties = reinterpret_cast<void*>(GetProcAddress(sdl, "SDL_CreateWindowWithProperties"));
    bool createHookInstalled = false;
    if (createWindow) {
        createHookInstalled = CreateHookOrDie(createWindow, &hkSdlCreateWindow, &oSdlCreateWindow, "SDL_CreateWindow");
    }
    if (createWindowWithProperties) {
        createHookInstalled =
            CreateHookOrDie(createWindowWithProperties, &hkSdlCreateWindowWithProperties, &oSdlCreateWindowWithProperties,
                            "SDL_CreateWindowWithProperties") || createHookInstalled;
    }
    if (!createHookInstalled) {
        LogCategory("init", "[WINDOW] SDL3 loaded without a hookable create-window API.");
        return false;
    }

    CreateHookOrDie(GetProcAddress(sdl, "SDL_DestroyWindow"), &hkSdlDestroyWindow, &oSdlDestroyWindow, "SDL_DestroyWindow");
    CreateHookOrDie(GetProcAddress(sdl, "SDL_SetWindowRelativeMouseMode"), &hkSdlSetWindowRelativeMouseMode,
                    &g_sdlApi.setWindowRelativeMouseMode, "SDL_SetWindowRelativeMouseMode");
    CreateHookOrDie(GetProcAddress(sdl, "SDL_WarpMouseInWindow"), &hkSdlWarpMouseInWindow, &g_sdlApi.warpMouseInWindow,
                    "SDL_WarpMouseInWindow");
    CreateHookOrDie(GetProcAddress(sdl, "SDL_GetGlobalMouseState"), &hkSdlGetGlobalMouseState, &g_sdlApi.getGlobalMouseState,
                    "SDL_GetGlobalMouseState");
    CreateHookOrDie(GetProcAddress(sdl, "SDL_SetWindowFullscreenMode"), &hkSdlSetWindowFullscreenMode, &g_sdlApi.setWindowFullscreenMode,
                    "SDL_SetWindowFullscreenMode");
    CreateHookOrDie(GetProcAddress(sdl, "SDL_SetWindowSize"), &hkSdlSetWindowSize, &g_sdlApi.setWindowSize, "SDL_SetWindowSize");

    if (g_minHookEnabled.load(std::memory_order_acquire)) {
        EnableCreatedHooks();
    }
    InstallSdlGuiInputFilter(sdl);
    g_sdlHooksInstalled.store(true, std::memory_order_release);
    LogCategory("init", "[WINDOW] Installed SDL3 window lifecycle and relative-mouse hooks.");
    return true;
}

void AdoptExistingSdlWindow(HMODULE sdl, HWND hwnd) {
    if (!sdl || !hwnd || !sdlGetWindowPropertiesProc || !sdlGetPointerPropertyProc) return;
    using SDLGETWINDOWS = void** (*)(int* count);
    using SDLFREE = void (*)(void* memory);
    const auto getWindows = reinterpret_cast<SDLGETWINDOWS>(GetProcAddress(sdl, "SDL_GetWindows"));
    const auto sdlFree = reinterpret_cast<SDLFREE>(GetProcAddress(sdl, "SDL_free"));
    if (!getWindows) return;

    int count = 0;
    void** windows = getWindows(&count);
    if (!windows) return;
    for (int i = 0; i < count; ++i) {
        if (ResolveSdlWindowHwnd(windows[i]) == hwnd) {
            TrackSdlWindowFromHandle(windows[i]);
            break;
        }
    }
    if (sdlFree) sdlFree(windows);
}

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
// Where a stand-in for SDL3 last put the mouse, and the point its events gave the game. As in SDL3, nothing keeps the mouse
// inside the window.
std::pair<float, float> g_sdlMouseForTest;
std::pair<float, float> g_sdlMouseEventForTest;
static void RecordSdlMouseEventForTest() {
    g_sdlMouseEventForTest = g_sdlMouseForTest;
    (void)TryGetSdlTranslatedMousePoint(g_sdlMouseEventForTest.first, g_sdlMouseEventForTest.second);
}

static float GetSdlDensityForTest() { return g_sdlApi.getWindowPixelDensity ? g_sdlApi.getWindowPixelDensity(nullptr) : 1.0f; }

// Stands in for SDL3 with hwnd as the game window, which is also its SDL window. NULL goes back to no SDL window. With a
// density above 1, SDL counts in points as on macOS.
void SetSdlGameWindowForTest(HWND hwnd, bool (*pushEvent)(void* event), float (*getWindowPixelDensity)(void* window)) {
    g_sdlApi.getWindowPixelDensity = hwnd ? getWindowPixelDensity : nullptr;
    g_sdlApi.pushEvent = hwnd ? pushEvent : nullptr;
    g_sdlApi.getWindowId = hwnd ? +[](void*) -> uint32_t { return 1; } : nullptr;
    g_sdlApi.getWindowSize = hwnd ? +[](void* window, int* width, int* height) {
        RECT client{};
        if (!GetClientRect(static_cast<HWND>(window), &client)) return false;
        *width = static_cast<int>(client.right / GetSdlDensityForTest());
        *height = static_cast<int>(client.bottom / GetSdlDensityForTest());
        return true;
    } : nullptr;
    g_sdlApi.getWindowFlags = hwnd ? +[](void* window) -> uint64_t {
        return (GetWindowLongPtrW(static_cast<HWND>(window), GWL_STYLE) & WS_CAPTION) == WS_CAPTION ? 0 : platform::sdl::kWindowBorderless;
    } : nullptr;
    g_sdlApi.warpMouseInWindow = hwnd ? +[](void*, float x, float y) {
        g_sdlMouseForTest = { x, y };
        RecordSdlMouseEventForTest();
    } : nullptr;
    g_sdlApi.getGlobalMouseState = hwnd ? +[](float* x, float* y) -> uint32_t {
        const float density = GetSdlDensityForTest();
        POINT point{ static_cast<LONG>(g_sdlMouseForTest.first * density), static_cast<LONG>(g_sdlMouseForTest.second * density) };
        ClientToScreen(g_minecraftHwnd.load(), &point);
        *x = static_cast<float>(point.x) / density;
        *y = static_cast<float>(point.y) / density;
        return 0;
    } : nullptr;
    g_sdlApi.setWindowRelativeMouseMode = hwnd ? +[](void*, bool enabled) {
        if (!enabled) RecordSdlMouseEventForTest(); // SDL warps the cursor when it lets the mouse go
        return true;
    } : nullptr;
    g_sdlApi.setWindowFullscreenMode = hwnd ? +[](void*, const void*) { return true; } : nullptr;
    g_sdlApi.setWindowSize = hwnd ? +[](void* window, int width, int height) {
        const HWND target = static_cast<HWND>(window);
        RECT rect{ 0, 0, width, height };
        AdjustWindowRectEx(&rect, static_cast<DWORD>(GetWindowLongPtrW(target, GWL_STYLE)), FALSE,
                           static_cast<DWORD>(GetWindowLongPtrW(target, GWL_EXSTYLE)));
        return SetWindowPos(target, NULL, 0, 0, rect.right - rect.left, rect.bottom - rect.top,
                            SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE) != FALSE;
    } : nullptr;
    if (hwnd) {
        (void)TrackSdlWindow(hwnd, hwnd, false, GetCurrentThreadId());
    } else {
        std::lock_guard<std::mutex> lock(g_sdlWindowStateMutex);
        g_sdlWindowState = {};
    }
}
#endif
