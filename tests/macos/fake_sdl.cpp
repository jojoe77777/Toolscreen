#include "fake_window_libraries.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>

#define EXPORT extern "C" __attribute__((visibility("default")))

static FakeSdl g_sdl;
static std::vector<SDL_Window*> g_windows;
static std::mutex g_mutex;
static std::condition_variable g_pushed;

EXPORT FakeSdl* GetFakeSdl() { return &g_sdl; }

EXPORT bool SDL_PushEvent(SDL_Event* event) {
    if (g_sdl.filter && !g_sdl.filter(nullptr, event)) { return false; }
    const std::lock_guard<std::mutex> lock(g_mutex);
    g_sdl.queue.push_back(*event);
    g_pushed.notify_all();
    return true;
}

EXPORT void FakeSdlWindowEvent(SDL_Window* window, std::uint32_t type, int data1, int data2) {
    SDL_Event event{};
    event.window = { type, 0, 0, window->id, data1, data2 };
    // As SDL_SendWindowEvent, which drops older sizes that the game has not read
    if (type == SDL_EVENT_WINDOW_RESIZED || type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
        std::erase_if(g_sdl.queue, [&](const SDL_Event& old) { return old.type == type && old.window.windowID == window->id; });
    }
    SDL_PushEvent(&event);
}

EXPORT void FakeSdlResize(SDL_Window* window, int width, int height) {
    window->width = width;
    window->height = height;
    window->framebufferWidth = width * g_sdl.density;
    window->framebufferHeight = height * g_sdl.density;
    FakeSdlWindowEvent(window, SDL_EVENT_WINDOW_RESIZED, width, height);
    FakeSdlWindowEvent(window, SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED, window->framebufferWidth, window->framebufferHeight);
}

EXPORT SDL_Window* SDL_CreateWindow(const char*, int width, int height, SDL_WindowFlags flags) {
    auto* const window = new SDL_Window;
    window->native = g_sdl.makeNativeWindow(width, height);
    window->width = width;
    window->height = height;
    window->framebufferWidth = width * g_sdl.density;
    window->framebufferHeight = height * g_sdl.density;
    window->visible = window->focused = (flags & SDL_WINDOW_HIDDEN) == 0;
    window->openGl = (flags & SDL_WINDOW_OPENGL) != 0;
    g_windows.push_back(window);
    window->id = static_cast<SDL_WindowID>(g_windows.size());
    return window;
}
EXPORT SDL_Window* SDL_CreateWindowWithProperties(SDL_PropertiesID) { return SDL_CreateWindow("", 640, 480, 0); }
EXPORT void SDL_DestroyWindow(SDL_Window* window) {
    window->alive = false;
    g_sdl.calls.push_back("destroy");
}
EXPORT void SDL_Quit() { g_sdl.calls.push_back("quit"); }

EXPORT SDL_PropertiesID SDL_GetWindowProperties(SDL_Window* window) { return window->id; }
EXPORT void* SDL_GetPointerProperty(SDL_PropertiesID properties, const char* name, void* defaultValue) {
    if (std::strcmp(name, "SDL.window.cocoa.window") != 0 || properties == 0 || properties > g_windows.size()) { return defaultValue; }
    return g_windows[properties - 1]->native;
}
EXPORT SDL_WindowID SDL_GetWindowID(SDL_Window* window) { return window->id; }
EXPORT SDL_WindowFlags SDL_GetWindowFlags(SDL_Window* window) {
    return (window->visible ? 0 : SDL_WINDOW_HIDDEN) | (window->minimized ? SDL_WINDOW_MINIMIZED : 0) |
           (window->openGl ? SDL_WINDOW_OPENGL : SDL_WINDOW_VULKAN) | (window->focused ? SDL_WINDOW_INPUT_FOCUS : 0) |
           (window->fullscreen ? SDL_WINDOW_FULLSCREEN : 0);
}
EXPORT bool SDL_GetWindowSize(SDL_Window* window, int* width, int* height) {
    *width = window->width;
    *height = window->height;
    return true;
}
EXPORT bool SDL_GetWindowSizeInPixels(SDL_Window* window, int* width, int* height) {
    *width = window->framebufferWidth;
    *height = window->framebufferHeight;
    return true;
}
EXPORT float SDL_GetWindowPixelDensity(SDL_Window*) { return static_cast<float>(g_sdl.density); }
EXPORT bool SDL_GetWindowRelativeMouseMode(SDL_Window*) { return false; }

EXPORT bool SDL_SetWindowRelativeMouseMode(SDL_Window*, bool enabled) {
    g_sdl.calls.push_back(enabled ? "grab" : "release");
    return true;
}
EXPORT void SDL_WarpMouseInWindow(SDL_Window*, float, float) { g_sdl.calls.push_back("warp"); }
EXPORT SDL_MouseButtonFlags SDL_GetGlobalMouseState(float*, float*) { return 0; }
EXPORT bool SDL_SetWindowFullscreenMode(SDL_Window*, const void*) {
    g_sdl.calls.push_back("fullscreen mode");
    return true;
}
EXPORT bool SDL_SetWindowSize(SDL_Window* window, int width, int height) {
    g_sdl.calls.push_back("size " + std::to_string(width) + "x" + std::to_string(height));
    FakeSdlResize(window, width, height);
    return true;
}

EXPORT std::uint32_t SDL_RegisterEvents(int) { return SDL_EVENT_USER; }
EXPORT void SDL_PumpEvents() {
    if (g_sdl.duringPump) { g_sdl.duringPump(); }
}
EXPORT bool SDL_WaitEventTimeout(SDL_Event* event, std::int32_t timeoutMs) {
    if (g_sdl.queue.empty()) { SDL_PumpEvents(); }
    std::unique_lock<std::mutex> lock(g_mutex);
    if (!g_pushed.wait_for(lock, std::chrono::milliseconds(timeoutMs < 0 ? 60000 : timeoutMs), [] { return !g_sdl.queue.empty(); })) { return false; }
    *event = g_sdl.queue.front();
    g_sdl.queue.pop_front();
    return true;
}
EXPORT bool SDL_WaitEvent(SDL_Event* event) { return SDL_WaitEventTimeout(event, -1); }
EXPORT bool SDL_PollEvent(SDL_Event* event) { return SDL_WaitEventTimeout(event, 0); }

EXPORT SDL_Window* SDL_GL_GetCurrentWindow() { return g_sdl.current; }
EXPORT bool SDL_GL_SwapWindow(SDL_Window*) {
    g_sdl.calls.push_back("swap");
    return true;
}
