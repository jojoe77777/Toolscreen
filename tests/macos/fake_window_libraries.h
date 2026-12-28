#pragma once

#include "platform/macos/glfw_types.h"
#include "platform/macos/sdl_types.h"

#include <deque>
#include <string>
#include <vector>

// Stand-ins for GLFW and SDL3, as libraries of their own, because Toolscreen looks at where a function comes from. They keep
// the state that the window code reads, and record what reaches the real functions. The test changes the state directly.

struct FakeWindow {
    void* native = nullptr; // NSWindow*
    int width = 0;          // Points
    int height = 0;
    int framebufferWidth = 0;
    int framebufferHeight = 0;
    bool visible = false;
    bool focused = false;
    bool minimized = false;
    bool openGl = true;
    bool alive = true;
};

struct GLFWwindow : FakeWindow {
    GLFWmonitor* monitor = nullptr;
    GLFWwindowsizefun windowSize = nullptr;
    GLFWframebuffersizefun framebufferSize = nullptr;
};

struct SDL_Window : FakeWindow {
    SDL_WindowID id = 0;
    bool fullscreen = false;
};

struct FakeGlfw {
    void* (*makeNativeWindow)(int width, int height) = nullptr;
    void (*showNativeWindow)(void* window, bool show) = nullptr; // GLFW has no flag of its own, it asks the NSWindow
    int density = 2;
    bool nextVisible = true;  // What the hints say
    bool nextOpenGl = true;
    GLFWwindow* current = nullptr;
    std::vector<std::string> calls; // "swap", "monitor 1280x720", ...
    void (*duringPump)() = nullptr;  // Stands for the events of one pump
    void (*duringSwap)() = nullptr;
};
extern "C" __attribute__((visibility("default"))) FakeGlfw* GetFakeGlfw();

struct FakeSdl {
    void* (*makeNativeWindow)(int width, int height) = nullptr;
    int density = 2;
    SDL_Window* current = nullptr;
    std::vector<std::string> calls;
    void (*duringPump)() = nullptr;
    std::deque<SDL_Event> queue;
    SDL_EventFilter filter = nullptr;
};
extern "C" __attribute__((visibility("default"))) FakeSdl* GetFakeSdl();
