#include "platform/windows/glfw_hooks.h"

#include "common/utils.h"
#include "features/fake_cursor.h"
#include "gui/gui.h"
#include "platform/windows/cursor_hooks.h"
#include "platform/windows/game_window.h"
#include "platform/windows/glfw_module.h"
#include "platform/windows/hook_install.h"
#include "platform/windows/input_window_proc.h"
#include "platform/windows/sdl_hooks.h"
#include "platform/windows/window_attach.h"
#include "runtime/app_state.h"
#include "version.h"

#include <cstdint>
#include <mutex>
#include <string>

constexpr int kDeferredGuiGlfwCursorModeNone = 0;
std::atomic<int> g_deferredGuiGlfwCursorMode{ kDeferredGuiGlfwCursorModeNone };
std::atomic<void*> g_lastGlfwCursorWindow{ nullptr };

typedef void (*GLFWSETINPUTMODE)(void* window, int mode, int value);
GLFWSETINPUTMODE oglfwSetInputMode = NULL;
GLFWSETINPUTMODE g_oglfwSetInputModeThirdParty = NULL;
typedef void (*GLFWSETCURSOR)(void* window, void* cursor);
GLFWSETCURSOR oglfwSetCursor = NULL;
typedef void* (*GLFWCREATEWINDOW)(int width, int height, const char* title, void* monitor, void* share);
typedef void (*GLFWWINDOWHINT)(int hint, int value);
typedef void (*GLFWDESTROYWINDOW)(void* window);
GLFWCREATEWINDOW oglfwCreateWindow = NULL;
GLFWGETWIN32WINDOW glfwGetWin32WindowProc = NULL;
GLFWWINDOWHINT oglfwWindowHint = NULL;
GLFWDESTROYWINDOW oglfwDestroyWindow = NULL;
typedef int (*GLFWGETWINDOWATTRIBPROC)(void* window, int attrib);
static std::atomic<GLFWGETWINDOWATTRIBPROC> g_glfwGetWindowAttribProc{ nullptr };
typedef void (*GLFWWINDOWSIZEFUN)(void* window, int width, int height);
typedef GLFWWINDOWSIZEFUN (*GLFWSETWINDOWSIZECALLBACK)(void* window, GLFWWINDOWSIZEFUN callback);
GLFWSETWINDOWSIZECALLBACK oglfwSetWindowSizeCallback = NULL;
typedef void (*GLFWFRAMEBUFFERSIZEFUN)(void* window, int width, int height);
typedef GLFWFRAMEBUFFERSIZEFUN (*GLFWSETFRAMEBUFFERSIZECALLBACK)(void* window, GLFWFRAMEBUFFERSIZEFUN callback);
GLFWSETFRAMEBUFFERSIZECALLBACK oglfwSetFramebufferSizeCallback = NULL;
std::atomic<GLFWGETCURRENTCONTEXTPROC> glfwGetCurrentContextProc{ nullptr };
std::atomic<void*> g_glfwSetInputModeThirdPartyHookTarget{ nullptr };
// GLFW invokes all window callbacks on the owning window thread, but hooks
// and WM_APP replay requests can arrive concurrently.  Keep every identity
// used for a replay in one locked generation so a recycled HWND/window can
// never receive callbacks registered on its predecessor.
struct GlfwWindowState {
    void* window = nullptr;
    HWND hwnd = NULL;
    DWORD ownerThreadId = 0;
    uint64_t generation = 0;
    bool noApi = false;
    bool pendingNoApi = false;
    GLFWWINDOWSIZEFUN windowSizeCallback = nullptr;
    GLFWFRAMEBUFFERSIZEFUN framebufferSizeCallback = nullptr;
    bool initialResizeReplayPosted = false;
    bool replayPending = false;
    uint64_t replayGeneration = 0;
    HWND replayHwnd = NULL;
};
static GlfwWindowState g_glfwWindowState;
static std::mutex g_glfwWindowStateMutex;
std::atomic<void*> g_latestGlfwWindow{ nullptr };
static std::mutex g_glfwHookInstallMutex;
static std::atomic<bool> g_glfwHooksInstalled{ false };
// GLFW_NO_API is the authoritative pre-window signal for the native Vulkan
// client when a launcher does not provide a parseable Minecraft version.
static std::atomic<bool> g_glfwNoApiRequested{ false };

#define GLFW_CURSOR 0x00033001
#define GLFW_CURSOR_NORMAL 0x00034001
#define GLFW_CURSOR_HIDDEN 0x00034002
#define GLFW_CURSOR_DISABLED 0x00034003

static void ApplyGlfwCursorMode_Impl(GLFWSETINPUTMODE next, void* window, int value) {
    if (!next) return;

    if (value == GLFW_CURSOR_DISABLED) {
        g_nativeCursorGrabbed.store(true, std::memory_order_release);
        g_capturingMousePos.store(CapturingState::DISABLED, std::memory_order_release);
        HWND hwnd = g_minecraftHwnd.load(std::memory_order_relaxed);
        t_grabCenterOverride.active = !g_isShuttingDown.load() && IsWindowInForegroundTree(hwnd) &&
                                      TryGetViewportCenterOnScreen(hwnd, t_grabCenterOverride.center);
        next(window, GLFW_CURSOR, value);
        t_grabCenterOverride.active = false;
    } else if (value == GLFW_CURSOR_NORMAL) {
        g_nativeCursorGrabbed.store(false, std::memory_order_release);
        g_capturingMousePos.store(CapturingState::NORMAL, std::memory_order_release);
        next(window, GLFW_CURSOR, value);
    } else {
        next(window, GLFW_CURSOR, value);
    }

    g_capturingMousePos.store(CapturingState::NONE, std::memory_order_release);
}

void ApplyDeferredGuiCursorModeAfterClose() {
    const int deferredMode = g_deferredGuiGlfwCursorMode.exchange(kDeferredGuiGlfwCursorModeNone, std::memory_order_acq_rel);
    if (deferredMode != kDeferredGuiGlfwCursorModeNone) {
        void* window = g_lastGlfwCursorWindow.load(std::memory_order_acquire);
        GLFWSETINPUTMODE directProc = oglfwSetInputMode ? oglfwSetInputMode : g_oglfwSetInputModeThirdParty;
        if (window && directProc) { ApplyGlfwCursorMode_Impl(directProc, window, deferredMode); }
    }
}

static void GlfwSetInputModeHook_Impl(GLFWSETINPUTMODE next, void* window, int mode, int value) {
    if (!next) return;
    if (mode != GLFW_CURSOR) { return next(window, mode, value); }

    const bool guiOpen = g_showGui.load(std::memory_order_acquire);

    g_lastGlfwCursorWindow.store(window, std::memory_order_release);
    // Cursor traffic is useful for all modern GLFW windows, but never replace
    // the generation-bound resize/window state from this independent hook.

    if (guiOpen) {
        g_deferredGuiGlfwCursorMode.store(value, std::memory_order_release);
        UpdateGuiCursorRestoreState(value == GLFW_CURSOR_NORMAL);
        g_capturingMousePos.store(CapturingState::NONE, std::memory_order_release);
        return;
    }

    ApplyGlfwCursorMode_Impl(next, window, value);
}

void hkglfwSetInputMode(void* window, int mode, int value) { GlfwSetInputModeHook_Impl(oglfwSetInputMode, window, mode, value); }

void hkglfwSetInputMode_ThirdParty(void* window, int mode, int value) {
    GLFWSETINPUTMODE next = g_oglfwSetInputModeThirdParty ? g_oglfwSetInputModeThirdParty : oglfwSetInputMode;
    GlfwSetInputModeHook_Impl(next, window, mode, value);
}

GLFWWINDOWSIZEFUN hkglfwSetWindowSizeCallback(void* window, GLFWWINDOWSIZEFUN callback);
GLFWFRAMEBUFFERSIZEFUN hkglfwSetFramebufferSizeCallback(void* window, GLFWFRAMEBUFFERSIZEFUN callback);
void hkglfwSetCursor(void* window, void* cursor);

static constexpr int GLFW_CLIENT_API_HINT = 0x00022001;
static constexpr int GLFW_NO_API_VALUE = 0;

bool GetTrackedGlfwWindow(void*& window, HWND& hwnd, uint64_t& generation, bool& noApi) {
    std::lock_guard<std::mutex> lock(g_glfwWindowStateMutex);
    window = g_glfwWindowState.window;
    hwnd = g_glfwWindowState.hwnd;
    generation = g_glfwWindowState.generation;
    noApi = g_glfwWindowState.noApi;
    return window != nullptr && hwnd != NULL && IsWindow(hwnd);
}

bool IsTrackedGlfwNoApiWindow() {
    void* window = nullptr;
    HWND hwnd = NULL;
    uint64_t generation = 0;
    bool noApi = false;
    return GetTrackedGlfwWindow(window, hwnd, generation, noApi) && noApi;
}

bool ClearGlfwNoApiIfWindowReportsClientApi() {
    const GLFWGETWINDOWATTRIBPROC getWindowAttrib = g_glfwGetWindowAttribProc.load(std::memory_order_acquire);
    if (!getWindowAttrib) return false;
    {
        std::lock_guard<std::mutex> lock(g_glfwWindowStateMutex);
        if (!g_glfwWindowState.noApi || !g_glfwWindowState.window) return false;
        if (getWindowAttrib(g_glfwWindowState.window, GLFW_CLIENT_API_HINT) == GLFW_NO_API_VALUE) return false;
        g_glfwWindowState.noApi = false;
        g_glfwNoApiRequested.store(false, std::memory_order_release);
    }
    Log("[WINDOW] Adopted window has an OpenGL context; leaving no-API mode.");
    return true;
}

void TrackGlfwWindow(void* window, HWND hwnd, bool noApi, DWORD ownerThreadId) {
    if (!window || !hwnd) return;
    std::lock_guard<std::mutex> lock(g_glfwWindowStateMutex);
    ++g_glfwWindowState.generation;
    g_glfwWindowState.window = window;
    g_glfwWindowState.hwnd = hwnd;
    g_glfwWindowState.ownerThreadId = ownerThreadId;
    g_glfwWindowState.noApi = noApi;
    g_glfwWindowState.windowSizeCallback = nullptr;
    g_glfwWindowState.framebufferSizeCallback = nullptr;
    g_glfwWindowState.initialResizeReplayPosted = false;
    g_glfwWindowState.replayPending = false;
    g_glfwWindowState.replayGeneration = 0;
    g_glfwWindowState.replayHwnd = NULL;
    g_latestGlfwWindow.store(window, std::memory_order_release);
    g_glfwNoApiRequested.store(noApi, std::memory_order_release);
}

void ClearTrackedGlfwWindow(void* window, HWND hwnd) {
    std::lock_guard<std::mutex> lock(g_glfwWindowStateMutex);
    if (g_glfwWindowState.window != window || (hwnd && g_glfwWindowState.hwnd != hwnd)) return;
    ++g_glfwWindowState.generation;
    g_glfwWindowState.window = nullptr;
    g_glfwWindowState.hwnd = NULL;
    g_glfwWindowState.ownerThreadId = 0;
    g_glfwWindowState.noApi = false;
    g_glfwWindowState.windowSizeCallback = nullptr;
    g_glfwWindowState.framebufferSizeCallback = nullptr;
    g_glfwWindowState.initialResizeReplayPosted = false;
    g_glfwWindowState.replayPending = false;
    g_glfwWindowState.replayGeneration = 0;
    g_glfwWindowState.replayHwnd = NULL;
    g_latestGlfwWindow.store(nullptr, std::memory_order_release);
    g_lastGlfwCursorWindow.store(nullptr, std::memory_order_release);
    g_deferredGuiGlfwCursorMode.store(kDeferredGuiGlfwCursorModeNone, std::memory_order_release);
    g_nativeCursorGrabbed.store(false, std::memory_order_release);
    g_glfwNoApiRequested.store(false, std::memory_order_release);
}

void hkglfwWindowHint(int hint, int value) {
    if (hint == GLFW_CLIENT_API_HINT) {
        std::lock_guard<std::mutex> lock(g_glfwWindowStateMutex);
        g_glfwWindowState.pendingNoApi = value == GLFW_NO_API_VALUE;
    }
    if (oglfwWindowHint) oglfwWindowHint(hint, value);
}

// Mods create worker and tool windows next to the game's. The window Toolscreen renders in is subclassed, so keep that
// one for as long as it lives.
bool IsRenderedGameWindow(HWND hwnd) {
    return hwnd && hwnd == g_subclassedHwnd.load(std::memory_order_acquire) && IsWindow(hwnd);
}

// A replacement window created before the rendered one was destroyed was not tracked then, so pick it up now.
void AdoptRemainingGameWindow() {
    const HWND hwnd = FindGameWindow();
    if (!hwnd) return;
    AdoptExistingGlfwWindow(GlfwModule::FindForWindow(hwnd), hwnd);
    AdoptExistingSdlWindow(GetModuleHandleW(L"SDL3.dll"), hwnd);
}

// GLFW creates Minecraft's native window before either the legacy WGL context
// or the 26.2 Vulkan device/surface.  Capturing it here is the common,
// version-independent readiness boundary.  Do not initialize rendering or
// subclass here: this can run while Minecraft is still constructing Window.
void* hkglfwCreateWindow(int width, int height, const char* title, void* monitor, void* share) {
    void* window = oglfwCreateWindow ? oglfwCreateWindow(width, height, title, monitor, share) : nullptr;
    if (!window || !glfwGetWin32WindowProc) return window;

    HWND hwnd = glfwGetWin32WindowProc(window);
    DWORD pid = 0;
    if (hwnd && IsWindow(hwnd) && GetWindowThreadProcessId(hwnd, &pid) != 0 && pid == GetCurrentProcessId()) {
        bool noApi = false;
        {
            std::lock_guard<std::mutex> lock(g_glfwWindowStateMutex);
            // Minecraft 26.3+ uses SDL, so there a GLFW window belongs to a mod.
            if (IsRenderedGameWindow(g_subclassedHwnd.load(std::memory_order_acquire))) return window;
            noApi = g_glfwWindowState.pendingNoApi;
        }
        TrackGlfwWindow(window, hwnd, noApi, GetCurrentThreadId());
        g_minecraftHwnd.store(hwnd, std::memory_order_release);
        LogCategory("init", "[WINDOW] GLFW created the Minecraft HWND; deferring window-bound initialization until a real render backend frame.");
    }
    return window;
}

void hkglfwDestroyWindow(void* window) {
    HWND hwnd = NULL;
    {
        std::lock_guard<std::mutex> lock(g_glfwWindowStateMutex);
        if (g_glfwWindowState.window == window) hwnd = g_glfwWindowState.hwnd;
    }
    ClearTrackedGlfwWindow(window, hwnd);
    if (oglfwDestroyWindow) oglfwDestroyWindow(window);
    if (hwnd) AdoptRemainingGameWindow();
}

bool TryInstallGlfwHooks(HMODULE glfw) {
    if (!glfw || g_glfwHooksInstalled.load(std::memory_order_acquire)) return g_glfwHooksInstalled.load(std::memory_order_acquire);
    std::lock_guard<std::mutex> lock(g_glfwHookInstallMutex);
    if (g_glfwHooksInstalled.load(std::memory_order_relaxed)) return true;

    glfwGetWin32WindowProc = reinterpret_cast<GLFWGETWIN32WINDOW>(GetProcAddress(glfw, "glfwGetWin32Window"));
    void* createWindow = reinterpret_cast<void*>(GetProcAddress(glfw, "glfwCreateWindow"));
    void* windowHint = reinterpret_cast<void*>(GetProcAddress(glfw, "glfwWindowHint"));
    if (!createWindow || !glfwGetWin32WindowProc ||
        !CreateHookOrDie(createWindow, &hkglfwCreateWindow, &oglfwCreateWindow, "glfwCreateWindow")) {
        LogCategory("init", "[WINDOW] GLFW loaded without the Win32 create-window API; waiting for a compatible GLFW module.");
        return false;
    }

    if (windowHint) {
        CreateHookOrDie(windowHint, &hkglfwWindowHint, &oglfwWindowHint, "glfwWindowHint");
    }

    CreateHookOrDie(GetProcAddress(glfw, "glfwSetInputMode"), &hkglfwSetInputMode, &oglfwSetInputMode, "glfwSetInputMode");
    CreateHookOrDie(GetProcAddress(glfw, "glfwSetCursor"), &hkglfwSetCursor, &oglfwSetCursor, "glfwSetCursor");
    CreateHookOrDie(GetProcAddress(glfw, "glfwSetWindowSizeCallback"), &hkglfwSetWindowSizeCallback,
                    &oglfwSetWindowSizeCallback, "glfwSetWindowSizeCallback");
    CreateHookOrDie(GetProcAddress(glfw, "glfwSetFramebufferSizeCallback"), &hkglfwSetFramebufferSizeCallback,
                    &oglfwSetFramebufferSizeCallback, "glfwSetFramebufferSizeCallback");
    glfwGetCurrentContextProc.store(reinterpret_cast<GLFWGETCURRENTCONTEXTPROC>(GetProcAddress(glfw, "glfwGetCurrentContext")),
                                    std::memory_order_release);
    g_glfwGetWindowAttribProc.store(reinterpret_cast<GLFWGETWINDOWATTRIBPROC>(GetProcAddress(glfw, "glfwGetWindowAttrib")),
                                    std::memory_order_release);
    CreateHookOrDie(GetProcAddress(glfw, "glfwDestroyWindow"), &hkglfwDestroyWindow, &oglfwDestroyWindow, "glfwDestroyWindow");
    // InstallGameWindowHooks enables these during initial startup.
    // Once startup completed, enable them here.
    if (g_minHookEnabled.load(std::memory_order_acquire)) {
        EnableCreatedHooks();
    }
    g_glfwHooksInstalled.store(true, std::memory_order_release);
    LogCategory("init", "[WINDOW] Installed GLFW create-window readiness hook.");
    return true;
}

GLFWWINDOWSIZEFUN hkglfwSetWindowSizeCallback(void* window, GLFWWINDOWSIZEFUN callback) {
    if (!oglfwSetWindowSizeCallback) { return nullptr; }
    std::lock_guard<std::mutex> lock(g_glfwWindowStateMutex);
    const GLFWWINDOWSIZEFUN previous = oglfwSetWindowSizeCallback(window, callback);
    if (g_glfwWindowState.window == window) g_glfwWindowState.windowSizeCallback = callback;
    return previous;
}

GLFWFRAMEBUFFERSIZEFUN hkglfwSetFramebufferSizeCallback(void* window, GLFWFRAMEBUFFERSIZEFUN callback) {
    if (!oglfwSetFramebufferSizeCallback) { return nullptr; }
    std::lock_guard<std::mutex> lock(g_glfwWindowStateMutex);
    const GLFWFRAMEBUFFERSIZEFUN previous = oglfwSetFramebufferSizeCallback(window, callback);
    if (g_glfwWindowState.window == window) g_glfwWindowState.framebufferSizeCallback = callback;
    return previous;
}

void InvokeCapturedGlfwResizeCallbacks(HWND destinationHwnd, int width, int height) {
    if (width <= 0 || height <= 0 || g_isShuttingDown.load(std::memory_order_acquire)) return;
    void* window = nullptr;
    GLFWWINDOWSIZEFUN windowCallback = nullptr;
    GLFWFRAMEBUFFERSIZEFUN framebufferCallback = nullptr;
    uint64_t generation = 0;
    {
        std::lock_guard<std::mutex> lock(g_glfwWindowStateMutex);
        if (!g_glfwWindowState.replayPending || g_glfwWindowState.replayHwnd != destinationHwnd ||
            g_glfwWindowState.replayGeneration != g_glfwWindowState.generation ||
            g_glfwWindowState.ownerThreadId != GetCurrentThreadId() || !IsWindow(destinationHwnd)) return;
        g_glfwWindowState.replayPending = false;
        window = g_glfwWindowState.window;
        generation = g_glfwWindowState.generation;
        windowCallback = g_glfwWindowState.windowSizeCallback;
        framebufferCallback = g_glfwWindowState.framebufferSizeCallback;
    }
    // The message target, generation, and owning thread were validated above.
    // Revalidate immediately before *each* GLFW-owned callback; the first
    // callback is allowed to recreate/destroy the window.
    const auto stillCurrent = [&]() {
        std::lock_guard<std::mutex> lock(g_glfwWindowStateMutex);
        return generation == g_glfwWindowState.generation && window == g_glfwWindowState.window &&
               destinationHwnd == g_glfwWindowState.hwnd && IsWindow(destinationHwnd);
    };
    if (windowCallback && stillCurrent()) windowCallback(window, width, height);
    if (framebufferCallback && stillCurrent()) framebufferCallback(window, width, height);
}

void ClearCapturedGlfwResizeCallbacks(HWND destroyedHwnd) {
    void* window = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_glfwWindowStateMutex);
        if (destroyedHwnd && g_glfwWindowState.hwnd != destroyedHwnd) return;
        window = g_glfwWindowState.window;
    }
    if (window) ClearTrackedGlfwWindow(window);
}

void ReplayPendingGlfwResizeCallbacksOnWindowThread(HWND hwnd) {
    if (!hwnd) return;

    int requestedWidth = 0;
    int requestedHeight = 0;
    int previousRequestedWidth = 0;
    int previousRequestedHeight = 0;
    if (!GetRecentRequestedWindowClientResizes(requestedWidth, requestedHeight, previousRequestedWidth, previousRequestedHeight)) { return; }

    {
        std::lock_guard<std::mutex> lock(g_glfwWindowStateMutex);
        if (g_glfwWindowState.hwnd != hwnd || !g_glfwWindowState.window ||
            g_glfwWindowState.ownerThreadId != GetCurrentThreadId() || g_glfwWindowState.initialResizeReplayPosted) return;
        g_glfwWindowState.initialResizeReplayPosted = true;
        g_glfwWindowState.replayPending = true;
        g_glfwWindowState.replayGeneration = g_glfwWindowState.generation;
        g_glfwWindowState.replayHwnd = hwnd;
    }

    if (!PostMessage(hwnd, WM_TOOLSCREEN_INVOKE_GLFW_RESIZE_CALLBACKS, static_cast<WPARAM>(requestedWidth), static_cast<LPARAM>(requestedHeight))) {
        std::lock_guard<std::mutex> lock(g_glfwWindowStateMutex);
        if (g_glfwWindowState.hwnd == hwnd) {
            g_glfwWindowState.initialResizeReplayPosted = false;
            g_glfwWindowState.replayPending = false;
        }
        Log("[GLFW] Failed to defer initial resize callback replay. Error=" + std::to_string(GetLastError()));
    }
}

void hkglfwSetCursor(void* window, void* cursor) {
    if (cursor != nullptr && g_gameVersion >= GameVersion(1, 13, 0) && !g_nativeCursorGrabbed.load(std::memory_order_acquire)) {
        const std::string localGameState = GetPublishedGameState();
        const CursorTextures::CursorData* cursorData = CursorTextures::GetSelectedCursor(localGameState, 64);
        if (cursorData && cursorData->hCursor) {
            SetCursor(static_cast<HCURSOR>(cursorData->hCursor));
            return;
        }
    }
    if (oglfwSetCursor) { oglfwSetCursor(window, cursor); }
}

// Window hooks install only after the game window has existed for a while, so
// glfwCreateWindow/SDL_CreateWindow already ran without us. Rebuild the state
// those hooks would have recorded from the live window instead.
void AdoptExistingGlfwWindow(HMODULE glfw, HWND hwnd) {
    if (!glfw || !hwnd || !glfwGetWin32WindowProc) return;
    // GLFW's Win32 backend stores its window pointer in this property.
    void* window = GetPropW(hwnd, L"GLFW");
    if (!window || glfwGetWin32WindowProc(window) != hwnd) return;

    using GLFWGETWINDOWATTRIB = int (*)(void* window, int attrib);
    using GLFWGETINPUTMODE = int (*)(void* window, int mode);
    const auto getWindowAttrib = reinterpret_cast<GLFWGETWINDOWATTRIB>(GetProcAddress(glfw, "glfwGetWindowAttrib"));
    const auto getInputMode = reinterpret_cast<GLFWGETINPUTMODE>(GetProcAddress(glfw, "glfwGetInputMode"));

    const bool noApi = getWindowAttrib && getWindowAttrib(window, GLFW_CLIENT_API_HINT) == GLFW_NO_API_VALUE;
    TrackGlfwWindow(window, hwnd, noApi, GetWindowThreadProcessId(hwnd, nullptr));
    {
        // GLFW only exposes a callback through its setter, so swap it out and
        // straight back to read the one Minecraft registered.
        std::lock_guard<std::mutex> lock(g_glfwWindowStateMutex);
        if (oglfwSetWindowSizeCallback) {
            const GLFWWINDOWSIZEFUN callback = oglfwSetWindowSizeCallback(window, nullptr);
            oglfwSetWindowSizeCallback(window, callback);
            g_glfwWindowState.windowSizeCallback = callback;
        }
        if (oglfwSetFramebufferSizeCallback) {
            const GLFWFRAMEBUFFERSIZEFUN callback = oglfwSetFramebufferSizeCallback(window, nullptr);
            oglfwSetFramebufferSizeCallback(window, callback);
            g_glfwWindowState.framebufferSizeCallback = callback;
        }
    }
    g_lastGlfwCursorWindow.store(window, std::memory_order_release);
    if (getInputMode) {
        g_nativeCursorGrabbed.store(getInputMode(window, GLFW_CURSOR) == GLFW_CURSOR_DISABLED, std::memory_order_release);
    }
    g_minecraftHwnd.store(hwnd, std::memory_order_release);
    LogCategory("init", "[WINDOW] Adopted the existing GLFW window (noApi=" + std::string(noApi ? "true" : "false") + ").");
}
