#include "fake_window_libraries.h"

#include <condition_variable>
#include <chrono>
#include <mutex>
#include <utility>

#define EXPORT extern "C" __attribute__((visibility("default")))

static FakeGlfw g_glfw;
static std::mutex g_mutex;
static std::condition_variable g_posted;
static bool g_isPosted = false;

EXPORT FakeGlfw* GetFakeGlfw() { return &g_glfw; }

EXPORT GLFWwindow* glfwCreateWindow(int width, int height, const char*, GLFWmonitor* monitor, GLFWwindow*) {
    auto* const window = new GLFWwindow;
    window->native = g_glfw.makeNativeWindow(width, height);
    window->width = width;
    window->height = height;
    window->framebufferWidth = width * g_glfw.density;
    window->framebufferHeight = height * g_glfw.density;
    window->visible = window->focused = g_glfw.nextVisible;
    g_glfw.showNativeWindow(window->native, window->visible);
    window->openGl = g_glfw.nextOpenGl;
    window->monitor = monitor;
    return window;
}

EXPORT void glfwDestroyWindow(GLFWwindow* window) {
    window->alive = false; // The test looks at it later
    g_glfw.showNativeWindow(window->native, false);
    g_glfw.calls.push_back("destroy");
}
EXPORT void glfwShowWindow(GLFWwindow* window) {
    window->visible = true;
    g_glfw.showNativeWindow(window->native, true);
}
EXPORT void glfwTerminate() { g_glfw.calls.push_back("terminate"); }

EXPORT void* glfwGetCocoaWindow(GLFWwindow* window) { return window->native; }
EXPORT int glfwGetWindowAttrib(GLFWwindow* window, int attribute) {
    switch (attribute) {
    case GLFW_CLIENT_API: return window->openGl ? GLFW_OPENGL_API : GLFW_NO_API;
    case GLFW_VISIBLE: return window->visible;
    case GLFW_FOCUSED: return window->focused;
    case GLFW_ICONIFIED: return window->minimized;
    default: return 0;
    }
}
EXPORT void glfwGetWindowSize(GLFWwindow* window, int* width, int* height) {
    *width = window->width;
    *height = window->height;
}
EXPORT void glfwGetFramebufferSize(GLFWwindow* window, int* width, int* height) {
    *width = window->framebufferWidth;
    *height = window->framebufferHeight;
}
EXPORT int glfwGetInputMode(GLFWwindow*, int) { return GLFW_CURSOR_NORMAL; }
EXPORT GLFWmonitor* glfwGetWindowMonitor(GLFWwindow* window) { return window->monitor; }

EXPORT GLFWwindowsizefun glfwSetWindowSizeCallback(GLFWwindow* window, GLFWwindowsizefun callback) {
    return std::exchange(window->windowSize, callback);
}
EXPORT GLFWframebuffersizefun glfwSetFramebufferSizeCallback(GLFWwindow* window, GLFWframebuffersizefun callback) {
    return std::exchange(window->framebufferSize, callback);
}

// As windowDidResize in GLFW's cocoa_window.m: first the framebuffer, then the window, each only when it changed
EXPORT void FakeGlfwResize(GLFWwindow* window, int width, int height) {
    if (window->width == width && window->height == height) { return; }
    window->width = width;
    window->height = height;
    window->framebufferWidth = width * g_glfw.density;
    window->framebufferHeight = height * g_glfw.density;
    if (window->framebufferSize) { window->framebufferSize(window, window->framebufferWidth, window->framebufferHeight); }
    if (window->windowSize) { window->windowSize(window, width, height); }
}

EXPORT void glfwSetWindowMonitor(GLFWwindow* window, GLFWmonitor* monitor, int, int, int width, int height, int) {
    g_glfw.calls.push_back((monitor ? "fullscreen " : "windowed ") + std::to_string(width) + "x" + std::to_string(height));
    window->monitor = monitor;
    FakeGlfwResize(window, width, height);
}

EXPORT void glfwPollEvents() {
    if (g_glfw.duringPump) { g_glfw.duringPump(); }
}
EXPORT void glfwWaitEventsTimeout(double seconds) {
    std::unique_lock<std::mutex> lock(g_mutex);
    const bool woken = g_posted.wait_for(lock, std::chrono::duration<double>(seconds), [] { return g_isPosted; });
    g_isPosted = false;
    g_glfw.calls.push_back(woken ? "woken" : "timeout");
}
EXPORT void glfwWaitEvents() { glfwWaitEventsTimeout(60.0); }
EXPORT void glfwPostEmptyEvent() {
    const std::lock_guard<std::mutex> lock(g_mutex);
    g_isPosted = true;
    g_posted.notify_all();
}

EXPORT GLFWwindow* glfwGetCurrentContext() { return g_glfw.current; }
EXPORT void glfwSwapBuffers(GLFWwindow*) {
    g_glfw.calls.push_back("swap");
    if (g_glfw.duringSwap) { g_glfw.duringSwap(); }
}
