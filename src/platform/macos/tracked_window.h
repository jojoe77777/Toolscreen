#pragma once

#include "platform/macos/glfw_types.h"
#include "platform/platform_types.h"

#include <cstdint>

#ifdef __OBJC__
@class NSWindow;
#endif

union SDL_Event;

// Every window that the game or a mod creates, and which of them is the game's. Writes happen on the main thread. Any thread
// can call the functions of the first group and gets values that belong together. They do not wait for the main thread.
namespace platform::macos {

enum class WindowLibrary { None, Glfw, Sdl3, Lwjgl2 };

struct TrackedWindow {
    WindowLibrary library = WindowLibrary::None;
    void* libraryWindow = nullptr;           // GLFWwindow* or SDL_Window*. LWJGL 2: the same as window
    platform::WindowHandle window = nullptr; // NSWindow*, not retained
    std::uint32_t sdlWindowId = 0;           // SDL_WindowID, as in SDL's events
    bool noApi = false;                      // Created without OpenGL, for Vulkan
    bool chosen = false;                     // A frame was drawn in it. False: only the newest candidate
    std::uint64_t generation = 0;            // Changes whenever another window becomes the tracked one
};
// The chosen window, else the newest candidate. library is None when there is no window.
TrackedWindow GetTrackedWindow();
inline bool IsTrackedWindow(const void* libraryWindow) {
    return libraryWindow != nullptr && GetTrackedWindow().libraryWindow == libraryWindow;
}
// False for windows that are gone or that neither GLFW, SDL nor LWJGL 2 created.
bool IsListedWindow(platform::WindowHandle window);
// A window without OpenGL: the chosen one, else the newest. Null when there is none.
platform::WindowHandle FindVulkanWindow();
// For g_gameWindowHooksReady. Asks every listed window, because the visible one need not be the candidate.
bool IsAnyWindowVisible();

struct WindowMetrics {
    int framebufferWidth = 0; // The real size, whatever size the game was told
    int framebufferHeight = 0;
    double pointsWidth = 0.0; // The same area in the units of GLFW, SDL and AppKit
    double pointsHeight = 0.0;
    ScreenRect clientOnScreen; // Both in pixels of this window's density, from the top left corner of the main display
    ScreenRect display;
    bool focused = false;
    bool visible = false;
    bool minimized = false;
    bool hasFrame = true; // Title bar

    // 1 when the game turned the Retina framebuffer off, whatever the display can do
    double PixelsPerPoint() const { return framebufferWidth > 0 && pointsWidth > 0.0 ? framebufferWidth / pointsWidth : 1.0; }
};
WindowMetrics GetWindowMetrics();
// False when the window is not listed.
bool GetWindowMetrics(platform::WindowHandle window, WindowMetrics& metrics);

// What the game believes about its window. Starts with the real size, which the game asks for itself after it made the window.
struct ToldSize {
    int framebufferWidth = 0;
    int framebufferHeight = 0;
    int windowWidth = 0; // The game divides mouse positions by these
    int windowHeight = 0;
};
ToldSize GetToldSize();

// --- Main thread ---

// The create wrapper calls it before it returns to the game. Lists the window, reads its state once and calls
// InstallInputCallbacks. generation and chosen are set here, not by the caller.
void OnWindowCreated(const TrackedWindow& created);
// Before the real destroy function.
void OnWindowDestroyed(void* libraryWindow);

// At an OpenGL swap, once the hooks are ready. LWJGL 2 swaps on its render thread, so this one is allowed there too.
// False: do not draw, because the window is hidden, has no OpenGL or is not the game's.
bool ChooseGameWindow(void* libraryWindow);

// Reads size, position, focus and visibility of all listed windows again. The pump wrappers call it.
void RefreshWindowMetrics();
// For the focus callback, which runs before the next refresh.
void PublishWindowFocus(void* libraryWindow, bool focused);
// sdl_input.mm passes each window and display event on from its filter, unless IsPushingSdlGameWindowResize(). It takes
// care of sizes and never changes the event. Focus events stay with the filter.
void HandleSdlWindowEvent(const SDL_Event& event);

// The callbacks that the game set on a GLFW window. GLFW itself has Toolscreen's. A setter wrapper stores the new pointer
// here and returns the old one: LWJGL frees what it gets back, so it must never see a function of Toolscreen.
struct GlfwGameCallbacks {
    GLFWkeyfun key = nullptr;
    GLFWcharfun character = nullptr;
    GLFWcharmodsfun charMods = nullptr;
    GLFWmousebuttonfun mouseButton = nullptr;
    GLFWcursorposfun cursorPos = nullptr;
    GLFWscrollfun scroll = nullptr;
    GLFWwindowfocusfun windowFocus = nullptr;
    GLFWwindowsizefun windowSize = nullptr;
    GLFWframebuffersizefun framebufferSize = nullptr;
};
// Null when the window is not listed. Valid until the window is destroyed, which can happen inside any of the callbacks.
GlfwGameCallbacks* FindGlfwGameCallbacks(GLFWwindow* window);

#ifdef __OBJC__
// Main thread, for a window that is still listed.
inline NSWindow* ToNSWindow(platform::WindowHandle window) { return (__bridge NSWindow*)window; }
#endif

} // namespace platform::macos
