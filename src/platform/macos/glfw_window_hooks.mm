#include "platform/macos/cocoa.h"

#include "platform/macos/guard.h"
#include "platform/macos/main_thread.h"
#include "platform/macos/symbol_hooks.h"
#include "platform/macos/tracked_window.h"
#include "platform/macos/window_internal.h"

#include <algorithm>
#include <cmath>
#include <type_traits>
#include <utility>

namespace platform::macos {
namespace {

template <typename Pointer> using Function = std::remove_pointer_t<Pointer>;

Function<glfw::CreateWindowFn>* s_createWindow;
Function<glfw::DestroyWindowFn>* s_destroyWindow;
void (*s_terminate)();
Function<glfw::SetWindowSizeCallbackFn>* s_setWindowSizeCallback;
Function<glfw::SetFramebufferSizeCallbackFn>* s_setFramebufferSizeCallback;
Function<glfw::SetWindowMonitorFn>* s_setWindowMonitor;
Function<glfw::PollEventsFn>* s_pollEvents;
Function<glfw::WaitEventsFn>* s_waitEvents;
Function<glfw::WaitEventsTimeoutFn>* s_waitEventsTimeout;
Function<glfw::PostEmptyEventFn>* s_postEmptyEvent;
Function<glfw::GetCocoaWindowFn>* s_getCocoaWindow;
Function<glfw::GetWindowAttribFn>* s_getWindowAttrib;
Function<glfw::GetWindowMonitorFn>* s_getWindowMonitor;

// --- Sizes ---

int ToPoints(int pixels, double pixelsPerPoint) { return std::max(1, static_cast<int>(std::lround(pixels / pixelsPerPoint))); }

void TellFramebufferSize(GLFWwindow* window, int width, int height) {
    const GlfwGameCallbacks* const game = FindGlfwGameCallbacks(window);
    if (!game) { return; }
    SetToldFramebufferSize(window, width, height);
    if (game->framebufferSize) { game->framebufferSize(window, width, height); }
}

void TellWindowSize(GLFWwindow* window, int width, int height) {
    const GlfwGameCallbacks* const game = FindGlfwGameCallbacks(window);
    if (!game) { return; }
    SetToldWindowSize(window, width, height);
    if (game->windowSize) { game->windowSize(window, width, height); }
}

// GLFW reports the real sizes to these two, the framebuffer first. The game gets the size of the current mode.
void OnFramebufferSize(GLFWwindow* window, int width, int height) {
    RunNoThrowObjC("the framebuffer size callback", [&] {
        RefreshWindowMetrics();
        TrackedWindow listed;
        if (width > 0 && height > 0 && FindListedWindow(window, listed)) { (void)GetGameSizeForRealSize(listed, width, height); }
    });
    TellFramebufferSize(window, width, height);
}

void OnWindowSize(GLFWwindow* window, int width, int height) {
    RunNoThrowObjC("the window size callback", [&] {
        RefreshWindowMetrics();
        TrackedWindow listed;
        WindowMetrics metrics;
        if (width <= 0 || height <= 0 || !FindListedWindow(window, listed) || !GetWindowMetrics(listed.window, metrics)) { return; }
        int gameWidth = metrics.framebufferWidth;
        int gameHeight = metrics.framebufferHeight;
        if (gameWidth <= 0 || gameHeight <= 0 || !GetGameSizeForRealSize(listed, gameWidth, gameHeight)) { return; }
        if (gameWidth == metrics.framebufferWidth && gameHeight == metrics.framebufferHeight) { return; }
        width = ToPoints(gameWidth, metrics.PixelsPerPoint());
        height = ToPoints(gameHeight, metrics.PixelsPerPoint());
    });
    TellWindowSize(window, width, height);
}

// --- Wrappers ---

GLFWwindow* CreateWindowWrapper(int width, int height, const char* title, GLFWmonitor* monitor, GLFWwindow* share) {
    GLFWwindow* const window = s_createWindow(width, height, title, monitor, share);
    if (!window) { return nullptr; }
    @autoreleasepool {
        RunNoThrowObjC("glfwCreateWindow", [&] {
            TrackedWindow created;
            created.library = WindowLibrary::Glfw;
            created.libraryWindow = window;
            created.window = s_getCocoaWindow ? s_getCocoaWindow(window) : nullptr;
            // The attribute and not the hint, which stays set for the windows of mods.
            created.noApi = s_getWindowAttrib && s_getWindowAttrib(window, GLFW_CLIENT_API) == GLFW_NO_API;
            OnWindowCreated(created);
            if (!FindGlfwGameCallbacks(window)) { return; }
            s_setFramebufferSizeCallback(window, OnFramebufferSize);
            s_setWindowSizeCallback(window, OnWindowSize);
        });
    }
    return window;
}

void DestroyWindowWrapper(GLFWwindow* window) {
    @autoreleasepool {
        RunNoThrowObjC("glfwDestroyWindow", [&] { OnWindowDestroyed(window); });
    }
    s_destroyWindow(window);
}

void TerminateWrapper() {
    @autoreleasepool {
        RunNoThrowObjC("glfwTerminate", [] { ForgetWindowsOf(WindowLibrary::Glfw); });
    }
    s_terminate();
}

GLFWwindowsizefun SetWindowSizeCallbackWrapper(GLFWwindow* window, GLFWwindowsizefun callback) {
    GlfwGameCallbacks* const game = FindGlfwGameCallbacks(window);
    return game ? std::exchange(game->windowSize, callback) : s_setWindowSizeCallback(window, callback);
}

GLFWframebuffersizefun SetFramebufferSizeCallbackWrapper(GLFWwindow* window, GLFWframebuffersizefun callback) {
    GlfwGameCallbacks* const game = FindGlfwGameCallbacks(window);
    return game ? std::exchange(game->framebufferSize, callback) : s_setFramebufferSizeCallback(window, callback);
}

// The real function pumps events and calls the callbacks above.
void SetWindowMonitorWrapper(GLFWwindow* window, GLFWmonitor* monitor, int x, int y, int width, int height, int refreshRate) {
    @autoreleasepool {
        RunNoThrowObjC("glfwSetWindowMonitor", [&] {
            TrackedWindow listed;
            if (!FindListedWindow(window, listed)) { return; }
            if (monitor) {
                RememberWindowedSize(window);
                EndBorderless(listed.window);
            } else if (IsGlfwWindowFullscreen(listed)) {
                RestoreRealWindowedSize(window, 0, 0, width, height);
            }
        });
        s_setWindowMonitor(window, monitor, x, y, width, height, refreshRate);
        RunNoThrowObjC("the size after glfwSetWindowMonitor", [] { RefreshWindowMetrics(); });
    }
}

void PollEventsWrapper() {
    BeginEventPump();
    s_pollEvents();
    FinishEventPump();
}

void WakeGame() {
    if (s_postEmptyEvent) { s_postEmptyEvent(); }
}

void WaitEventsWrapper() {
    BeginEventPump();
    {
        const EventWaitScope wait(WakeGame);
        s_waitEvents();
    }
    FinishEventPump();
}

void WaitEventsTimeoutWrapper(double seconds) {
    BeginEventPump();
    {
        const EventWaitScope wait(WakeGame);
        s_waitEventsTimeout(seconds);
    }
    FinishEventPump();
}

const SymbolHook kHooks[] = {
    WrapSymbol("glfwCreateWindow", CreateWindowWrapper, s_createWindow),
    WrapSymbol("glfwDestroyWindow", DestroyWindowWrapper, s_destroyWindow),
    WrapSymbol("glfwTerminate", TerminateWrapper, s_terminate),
    WrapSymbol("glfwSetWindowSizeCallback", SetWindowSizeCallbackWrapper, s_setWindowSizeCallback),
    WrapSymbol("glfwSetFramebufferSizeCallback", SetFramebufferSizeCallbackWrapper, s_setFramebufferSizeCallback),
    WrapSymbol("glfwSetWindowMonitor", SetWindowMonitorWrapper, s_setWindowMonitor),
    WrapSymbol("glfwPollEvents", PollEventsWrapper, s_pollEvents),
    WrapSymbol("glfwWaitEvents", WaitEventsWrapper, s_waitEvents),
    WrapSymbol("glfwWaitEventsTimeout", WaitEventsTimeoutWrapper, s_waitEventsTimeout),
    ImportSymbol("glfwPostEmptyEvent", s_postEmptyEvent),
    ImportSymbol("glfwGetCocoaWindow", s_getCocoaWindow),
    ImportSymbol("glfwGetWindowAttrib", s_getWindowAttrib),
    ImportSymbol("glfwGetWindowMonitor", s_getWindowMonitor),
};
const SymbolHookGroup kHookGroup(HookLibrary::Glfw, kHooks);

} // namespace

void TellGlfwGameSize(const TrackedWindow& window, int width, int height) {
    WindowMetrics metrics;
    if (!GetWindowMetrics(window.window, metrics)) { return; }
    const double pixelsPerPoint = metrics.PixelsPerPoint();
    const auto glfwWindow = static_cast<GLFWwindow*>(window.libraryWindow);
    TellFramebufferSize(glfwWindow, width, height);
    // The first callback can destroy the window. Then this does nothing.
    TellWindowSize(glfwWindow, ToPoints(width, pixelsPerPoint), ToPoints(height, pixelsPerPoint));
}

bool IsGlfwWindowFullscreen(const TrackedWindow& window) {
    return window.library == WindowLibrary::Glfw && s_getWindowMonitor &&
           s_getWindowMonitor(static_cast<GLFWwindow*>(window.libraryWindow)) != nullptr;
}

} // namespace platform::macos
