// Runs the window and frame files against stand-ins for GLFW and SDL3. The game's lookups go through FindWrapper, as they do in
// the game. Each case is a process of its own, because the files keep their state. The shared code is replaced by the stand-ins below.
#include "window_tests.h"

#include "common/resize_perf.h"
#include "common/utils.h"
#include "fake_window_libraries.h"
#include "gui/gui.h"
#include "gui/imgui_cache.h"
#include "platform/cursor.h"
#include "platform/game_window.h"
#include "platform/input_settings.h"
#include "platform/lifecycle.h"
#include "platform/macos/cursor_control.h"
#include "platform/macos/distant_viewport.h"
#include "platform/macos/import_rebinding.h"
#include "platform/macos/input_callbacks.h"
#include "platform/macos/main_thread.h"
#include "platform/macos/symbol_hooks.h"
#include "platform/macos/tracked_window.h"
#include "platform/paths.h"
#include "platform/sdl_window.h"
#include "render/opengl_frame.h"
#include "render/render.h"
#include "render/vulkan/vulkan_hooks.h"
#include "runtime/app_state.h"
#include "runtime/logic_thread.h"
#include "version.h"
#include "window/mode_resize.h"
#include "window/sdl_game_window.h"

#include <dlfcn.h>
#include <mach-o/dyld.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace platform::macos;

namespace window_tests {

Mode g_mode;
std::vector<std::string> g_events;
static int g_failures = 0;
static std::vector<std::string> g_log;
static std::atomic<int> g_heldConfigRetries{ 0 };
static bool g_throwInFrame = false;
static bool g_isPushingResize = false;

void Check(bool condition, const char* label) {
    if (condition) { return; }
    std::cerr << "  ASSERT FAILED: " << label << '\n';
    ++g_failures;
}

static void Event(const std::string& event) { g_events.push_back(event); }
static std::string Size(int width, int height) { return std::to_string(width) + "x" + std::to_string(height); }

static bool CheckEvents(const std::vector<std::string>& expected, const char* label) {
    const bool same = g_events == expected;
    Check(same, label);
    if (!same) {
        for (const std::string& event : g_events) { std::cerr << "    got: " << event << '\n'; }
    }
    g_events.clear();
    return same;
}

} // namespace window_tests

using namespace window_tests;

// --- Stand-ins for shared code ---

std::atomic<bool> g_isShuttingDown{ false };
std::atomic<bool> g_gameWindowHooksReady{ false };
std::atomic<bool> g_configLoaded{ true };
std::atomic<bool> g_configLoadFailed{ false };
std::atomic<bool> g_gameWindowActive{ false };
std::atomic<bool> g_isGameFocused{ false };
std::atomic<bool> g_guiNeedsRecenter{ false };
std::atomic<bool> g_nativeCursorGrabbed{ false };
std::atomic<void*> g_lastSdlCursorWindow{ nullptr };
std::atomic<int> g_deferredGuiSdlRelativeMouseMode{ -1 };
GameVersion g_gameVersion;
platform::sdl::Api g_sdlApi;
ImGuiDrawDataCache g_imguiCache;
ImGuiDrawDataCache::ImGuiDrawDataCache() = default;
ImGuiDrawDataCache::~ImGuiDrawDataCache() = default;
void ImGuiDrawDataCache::Invalidate() {}

void Log(const std::string& message) { g_log.push_back(message); }
void LogCategory(const char*, const std::string& message) { Log(message); }
void ResizePerf::Trigger(const char*) {}
bool EqualsIgnoreCase(const std::string& a, const std::string& b) { return a == b; }
int GetConfigVersion() { return 0; }
const std::string& platform::GetDefaultFontPath() {
    static const std::string s_path;
    return s_path;
}
bool IsResolutionChangeSupported(const GameVersion&) { return true; }
void InvalidateTrackedGameTextureId(bool, bool) {}
void InvalidateLatestGameViewportSize() {}
void InvalidateCachedScreenMetrics() {}
void RequestScreenMetricsRecalculation() {}
static int g_cachedWidth = 0;
void UpdateCachedWindowMetricsFromSize(int width, int) { g_cachedWidth = width; }

static int g_requested[4];
void RememberRequestedWindowClientResize(int width, int height) {
    if (g_requested[0] == width && g_requested[1] == height) { return; }
    g_requested[2] = std::exchange(g_requested[0], width);
    g_requested[3] = std::exchange(g_requested[1], height);
}
bool GetRecentRequestedWindowClientResizes(int& width, int& height, int& previousWidth, int& previousHeight) {
    width = g_requested[0];
    height = g_requested[1];
    previousWidth = g_requested[2];
    previousHeight = g_requested[3];
    return width > 0 && height > 0;
}

std::string GetPublishedCurrentModeId() { return g_mode.id; }
std::shared_ptr<const Config> GetConfigSnapshot() {
    auto config = std::make_shared<Config>();
    config->restoreWindowedModeOnFullscreenExit = true;
    ModeConfig mode;
    mode.id = g_mode.id;
    mode.width = g_mode.width;
    mode.height = g_mode.height;
    mode.useRelativeSize = g_mode.width == 0;
    config->modes.push_back(mode);
    return config;
}
const ModeConfig* GetModeFromSnapshotOrFallback(const Config& config, const std::string&, std::string*) { return &config.modes.front(); }
bool GetModeSizeForRealResize(const std::string&, int clientWidth, int clientHeight, int& width, int& height) {
    width = g_mode.width > 0 ? g_mode.width : clientWidth;
    height = g_mode.height > 0 ? g_mode.height : clientHeight;
    return true;
}

void lifecycle::RetryHeldConfig(bool lastAttempt) {
    ++g_heldConfigRetries;
    if (lastAttempt) { Event("config"); }
}
bool VulkanHooks::WarnIfGameVulkanWasMissed(bool, std::chrono::steady_clock::time_point) { return false; }

void StartOpenGlFrame(OpenGlFrame&) { Event("start"); }
void platform::macos::ForgetGameViewport() {}
bool platform::macos::HasDistantGameViewport() { return false; }
void platform::macos::FixDistantGameViewport() {}
bool PrepareOpenGlRenderer() { return true; }
bool DrawOpenGlFrame(OpenGlFrame&, platform::WindowHandle window) {
    if (g_throwInFrame) { throw std::runtime_error("frame"); }
    platform::BeginGameFrame(window);
    Event("draw");
    return true;
}
void MarkOpenGlPresent(OpenGlFrame&) {}
void FinishOpenGlFrame(OpenGlFrame&) { Event("finish"); }

bool hkSdlSetWindowRelativeMouseMode(void* window, bool enabled) { return g_sdlApi.setWindowRelativeMouseMode(window, enabled); }
void hkSdlWarpMouseInWindow(void* window, float x, float y) { g_sdlApi.warpMouseInWindow(window, x, y); }
std::uint32_t hkSdlGetGlobalMouseState(float* x, float* y) { return g_sdlApi.getGlobalMouseState(x, y); }
bool hkSdlSetWindowFullscreenMode(void* window, const void* mode) { return g_sdlApi.setWindowFullscreenMode(window, mode); }
bool hkSdlSetWindowSize(void* window, int width, int height) { return g_sdlApi.setWindowSize(window, width, height); }

static std::string g_lastPush;
bool ForgetLastSdlGameWindowResize(platform::WindowHandle) {
    g_lastPush.clear();
    return true;
}
bool PushSdlGameWindowResize(platform::WindowHandle, int width, int height, int clientWidth, int clientHeight) {
    platform::sdl::TrackedWindow tracked;
    if (!platform::sdl::GetTrackedWindow(tracked)) { return false; }
    const std::string push = Size(width, height) + " " + Size(clientWidth, clientHeight);
    if (g_lastPush == push) { return true; }
    g_lastPush = push;
    const float density = g_sdlApi.getWindowPixelDensity(tracked.window);
    g_isPushingResize = true;
    SDL_Event event{};
    event.window = { SDL_EVENT_WINDOW_RESIZED, 0, 0, g_sdlApi.getWindowId(tracked.window), static_cast<int>(std::lround(width / density)),
                     static_cast<int>(std::lround(height / density)) };
    g_sdlApi.pushEvent(&event);
    event.window = { SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED, 0, 0, g_sdlApi.getWindowId(tracked.window), width, height };
    g_sdlApi.pushEvent(&event);
    g_isPushingResize = false;
    return true;
}
bool IsPushingSdlGameWindowResize() { return g_isPushingResize; }

// --- Stand-ins for the other macOS files ---

void platform::macos::LogReboundImages() {}

static int g_installed = 0;
static FakeSdl* g_fakeSdl = nullptr;
static std::vector<TrackedWindow> g_trackedChanges;
void platform::macos::InstallInputCallbacks(const TrackedWindow& window) {
    ++g_installed;
    if (window.library != WindowLibrary::Sdl3) { return; }
    g_fakeSdl->filter = [](void*, SDL_Event* event) {
        if (!IsPushingSdlGameWindowResize()) { HandleSdlWindowEvent(*event); }
        return true;
    };
}
void platform::macos::LoadOwnCursor() {}
static bool g_keepsWarps = false;
bool platform::macos::KeepSdlWarpForGrab(void*, float, float) { return g_keepsWarps; }
void platform::macos::OnTrackedWindowChanged(const TrackedWindow& window) { g_trackedChanges.push_back(window); }
void platform::macos::OnEventPumpStart() {}
void platform::macos::OnEventPumpEnd() {}
bool platform::ApplyCursorConfinement() { return false; }
void platform::ApplyKeyRepeat() {}

static void* LookUp(const char* library, const char* name) {
    static const std::filesystem::path s_folder = [] {
        char path[PATH_MAX];
        std::uint32_t size = sizeof(path);
        return _NSGetExecutablePath(path, &size) == 0 ? std::filesystem::path(path).parent_path() : std::filesystem::path();
    }();
    void* const handle = dlopen((s_folder / library).string().c_str(), RTLD_NOW | RTLD_LOCAL);
    void* const function = handle ? dlsym(handle, name) : nullptr;
    if (!function) { std::cerr << "  " << library << " has no " << name << '\n'; }
    return FindWrapper(name, function, reinterpret_cast<const void*>(&LookUp));
}

namespace {

// The game's functions
template <typename Function> Function Glfw(const char* name) { return reinterpret_cast<Function>(LookUp("fake_glfw.dylib", name)); }
template <typename Function> Function Sdl(const char* name) { return reinterpret_cast<Function>(LookUp("fake_sdl.dylib", name)); }

struct GlfwGame {
    FakeGlfw* fake = Glfw<FakeGlfw* (*)()>("GetFakeGlfw")();
    glfw::CreateWindowFn create = Glfw<glfw::CreateWindowFn>("glfwCreateWindow");
    glfw::DestroyWindowFn destroy = Glfw<glfw::DestroyWindowFn>("glfwDestroyWindow");
    glfw::SetWindowSizeCallbackFn setWindowSizeCallback = Glfw<glfw::SetWindowSizeCallbackFn>("glfwSetWindowSizeCallback");
    glfw::SetFramebufferSizeCallbackFn setFramebufferSizeCallback =
        Glfw<glfw::SetFramebufferSizeCallbackFn>("glfwSetFramebufferSizeCallback");
    glfw::SetWindowMonitorFn setMonitor = Glfw<glfw::SetWindowMonitorFn>("glfwSetWindowMonitor");
    glfw::PollEventsFn poll = Glfw<glfw::PollEventsFn>("glfwPollEvents");
    glfw::WaitEventsTimeoutFn waitTimeout = Glfw<glfw::WaitEventsTimeoutFn>("glfwWaitEventsTimeout");
    glfw::SwapBuffersFn swap = Glfw<glfw::SwapBuffersFn>("glfwSwapBuffers");
    void (*resizeByPlayer)(GLFWwindow*, int, int) = Glfw<void (*)(GLFWwindow*, int, int)>("FakeGlfwResize");

    void (*show)(GLFWwindow*) = Glfw<void (*)(GLFWwindow*)>("glfwShowWindow");

    GlfwGame() {
        fake->makeNativeWindow = MakeNativeWindow;
        fake->showNativeWindow = ShowNativeWindow;
    }

    static void OnWindowSize(GLFWwindow*, int width, int height) { Event("window " + Size(width, height)); }
    static void OnFramebufferSize(GLFWwindow*, int width, int height) { Event("framebuffer " + Size(width, height)); }

    GLFWwindow* CreateGameWindow() {
        GLFWwindow* const window = create(1000, 500, "", nullptr, nullptr);
        setFramebufferSizeCallback(window, OnFramebufferSize);
        setWindowSizeCallback(window, OnWindowSize);
        return window;
    }
    // Until the first frame is drawn
    GLFWwindow* Start() {
        GLFWwindow* const window = CreateGameWindow();
        poll();
        Present(window);
        poll();
        g_events.clear();
        fake->calls.clear();
        return window;
    }
    void Present(GLFWwindow* window) {
        fake->current = window;
        swap(window);
    }
};

struct SdlGame {
    FakeSdl* fake = Sdl<FakeSdl* (*)()>("GetFakeSdl")();
    sdl3::CreateWindowFn create = Sdl<sdl3::CreateWindowFn>("SDL_CreateWindow");
    sdl3::DestroyWindowFn destroy = Sdl<sdl3::DestroyWindowFn>("SDL_DestroyWindow");
    sdl3::PollEventFn poll = Sdl<sdl3::PollEventFn>("SDL_PollEvent");
    sdl3::WaitEventTimeoutFn waitTimeout = Sdl<sdl3::WaitEventTimeoutFn>("SDL_WaitEventTimeout");
    bool (*swap)(SDL_Window*) = Sdl<bool (*)(SDL_Window*)>("SDL_GL_SwapWindow");
    bool (*setSize)(SDL_Window*, int, int) = Sdl<bool (*)(SDL_Window*, int, int)>("SDL_SetWindowSize");
    bool (*setFullscreenMode)(SDL_Window*, const void*) = Sdl<bool (*)(SDL_Window*, const void*)>("SDL_SetWindowFullscreenMode");
    void (*warp)(SDL_Window*, float, float) = Sdl<void (*)(SDL_Window*, float, float)>("SDL_WarpMouseInWindow");
    void (*resizeByPlayer)(SDL_Window*, int, int) = Sdl<void (*)(SDL_Window*, int, int)>("FakeSdlResize");
    void (*sendWindowEvent)(SDL_Window*, std::uint32_t, int, int) =
        Sdl<void (*)(SDL_Window*, std::uint32_t, int, int)>("FakeSdlWindowEvent");

    SdlGame() {
        g_fakeSdl = fake;
        fake->makeNativeWindow = MakeNativeWindow;
    }

    // One turn of Minecraft's SDLEventHandler.pollEvents
    void ReadEvents() {
        SDL_Event event;
        while (poll(&event)) {
            if (event.type == SDL_EVENT_WINDOW_RESIZED) { Event("window " + Size(event.window.data1, event.window.data2)); }
            if (event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) { Event("framebuffer " + Size(event.window.data1, event.window.data2)); }
            if (event.type >= SDL_EVENT_USER) { Event("user event"); }
        }
    }
    void Present(SDL_Window* window) {
        fake->current = window;
        swap(window);
    }
    // Until the first frame is drawn
    SDL_Window* Start() {
        SDL_Window* const window = create("", 1000, 500, SDL_WINDOW_OPENGL);
        ReadEvents();
        Present(window);
        ReadEvents();
        ReadEvents();
        g_events.clear();
        fake->calls.clear();
        return window;
    }
};

// --- GLFW ---

void CallbacksBeforeTheFirstPump() {
    GlfwGame game;
    game.fake->nextVisible = false;
    GLFWwindow* const window = game.create(1000, 500, "", nullptr, nullptr);
    Check(g_installed == 1, "the input callbacks are installed");
    Check(game.setWindowSizeCallback(window, GlfwGame::OnWindowSize) == nullptr, "the game had no callback");
    Check(game.setFramebufferSizeCallback(window, GlfwGame::OnFramebufferSize) == nullptr, "the game had no framebuffer callback");
    Check(game.setWindowSizeCallback(window, GlfwGame::OnWindowSize) == GlfwGame::OnWindowSize, "the game gets its own callback back");
    Check(window->windowSize != GlfwGame::OnWindowSize && window->windowSize != nullptr, "GLFW has Toolscreen's callback");
    Check(GetToldSize().framebufferWidth == 2000 && GetToldSize().windowWidth == 1000, "the told size starts with the real one");

    game.resizeByPlayer(window, 800, 400);
    CheckEvents({ "framebuffer 1600x800", "window 800x400" }, "sizes pass unchanged before the hooks are ready");
    game.poll();
    Check(!g_gameWindowHooksReady && g_heldConfigRetries == 1, "a hidden window does not start Toolscreen");
    Check(!platform::GetGameWindow(), "no game window before the first frame");

    game.show(window);
    game.poll();
    Check(g_gameWindowHooksReady, "a visible window does");
    CheckEvents({ "config" }, "the config is loaded once before that");
    game.poll();
    CheckEvents({}, "and never again");
}

void ModeResizeReachesTheCallbacks() {
    GlfwGame game;
    GLFWwindow* const window = game.Start();
    g_mode = { "Tall", 768, 3276 };
    Check(platform::RequestGameResize(window->native, 768, 3276, "test"), "the request is taken");
    Check(platform::RequestGameResize(window->native, 768, 3276, "test"), "a repeat too");
    CheckEvents({}, "nothing happens before the pump");
    game.poll();
    CheckEvents({ "framebuffer 768x3276", "window 384x1638" }, "both callbacks run once, in Cocoa's order and in their units");
    const ToldSize told = GetToldSize();
    Check(told.framebufferWidth == 768 && told.framebufferHeight == 3276 && told.windowWidth == 384 && told.windowHeight == 1638, "told size");
    int width = 0;
    int height = 0;
    Check(platform::GetClientSize(window->native, width, height) && width == 2000 && height == 1000, "the real size stays");
    Check(!platform::RequestGameResize(&width, 10, 10, "test"), "an unknown window is refused");

    game.setFramebufferSizeCallback(window, [](GLFWwindow* resized, int, int) {
        Event("destroying");
        Glfw<glfw::DestroyWindowFn>("glfwDestroyWindow")(resized);
    });
    Check(platform::RequestGameResize(window->native, 500, 500, "test"), "another size");
    game.poll();
    CheckEvents({ "destroying" }, "no second callback when the first one destroys the window");
}

void RealResizeKeepsTheModeSize() {
    GlfwGame game;
    GLFWwindow* const window = game.Start();
    g_mode = { "Tall", 768, 3276 };
    game.resizeByPlayer(window, 800, 400);
    CheckEvents({ "framebuffer 768x3276", "window 384x1638" }, "the game gets the mode size at once");
    Check(g_cachedWidth == 1600, "shared code gets the real one");
    game.poll();
    CheckEvents({ "framebuffer 768x3276", "window 384x1638" }, "and the mode size again after the pump");

    g_mode = {};
    game.resizeByPlayer(window, 900, 450);
    CheckEvents({ "framebuffer 1800x900", "window 900x450" }, "without a mode the real size");

    // Another display: the same window in points with half the pixels
    game.fake->density = 1;
    window->framebufferWidth = 900;
    window->framebufferHeight = 450;
    window->framebufferSize(window, 900, 450);
    game.poll();
    CheckEvents({ "framebuffer 900x450" }, "a change of the density alone");
    Check(GetWindowMetrics().PixelsPerPoint() == 1.0, "the density follows");
}

void RequestBeforeReadyIsKept() {
    GlfwGame game;
    game.fake->nextVisible = false;
    GLFWwindow* const window = game.CreateGameWindow();
    game.poll();
    Check(platform::RequestGameResize(window->native, 600, 400, "test"), "an early request is taken");
    Check(platform::RequestGameResize(window->native, 700, 400, "test"), "and a second one");
    game.poll();
    CheckEvents({}, "it waits for the hooks");
    game.show(window);
    game.poll();
    CheckEvents({ "config", "framebuffer 700x400", "window 350x200" }, "then the last one arrives");
}

void FullscreenExitRestoresTheRealSize() {
    GlfwGame game;
    GLFWwindow* const window = game.Start();
    auto* const monitor = reinterpret_cast<GLFWmonitor*>(&game);
    g_mode = { "Thin", 400, 1000 };
    platform::RequestGameResize(window->native, 400, 1000, "test");
    game.poll();
    game.setMonitor(window, monitor, 0, 0, 1512, 982, 60);
    game.poll();
    game.setMonitor(window, nullptr, 10, 10, 200, 500, -1); // What the game was told
    Check(game.fake->calls == std::vector<std::string>{ "fullscreen 1512x982", "windowed 1000x500" }, "the window gets its real size back");
    game.poll();
    g_events.clear();
    game.setMonitor(window, monitor, 0, 0, 1512, 982, 60);
    game.setMonitor(window, nullptr, 10, 10, 640, 480, -1);
    Check(game.fake->calls.back() == "windowed 640x480", "another size is the game's own wish");
}

void SwapDrawsOnce() {
    GlfwGame game;
    GLFWwindow* const window = game.CreateGameWindow();
    game.Present(window);
    CheckEvents({}, "nothing is drawn before the hooks are ready");
    game.poll();
    game.poll();
    g_events.clear();
    Check(!GetTrackedWindow().chosen, "only a candidate so far");
    Check(g_cachedWidth == 0, "whose size shared code does not use");
    game.Present(window);
    CheckEvents({ "start", "draw", "finish" }, "one frame");
    game.poll();
    Check(g_cachedWidth == 2000, "now it does");
    g_events.clear();
    Check(GetTrackedWindow().chosen && platform::GetGameWindow() == window->native, "the first frame makes the choice");

    static GlfwGame* s_game = nullptr;
    s_game = &game;
    game.fake->duringSwap = [] {
        s_game->fake->duringSwap = nullptr;
        s_game->swap(s_game->fake->current);
    };
    game.Present(window);
    CheckEvents({ "start", "draw", "finish" }, "a nested swap draws nothing");

    game.fake->calls.clear();
    g_throwInFrame = true;
    game.Present(window);
    Check(game.fake->calls == std::vector<std::string>{ "swap" }, "an exception does not cost or repeat the present");
    g_throwInFrame = false;
    g_events.clear();

    game.fake->current = nullptr;
    game.swap(window);
    CheckEvents({}, "no drawing without the window's context");
    std::thread([&] { game.Present(window); }).join();
    CheckEvents({}, "nor on another thread");
    g_isShuttingDown = true;
    game.Present(window);
    CheckEvents({}, "nor while the game ends");
}

void HiddenGlfwHelper() {
    for (const bool helperFirst : { true, false }) {
        GlfwGame game;
        GLFWwindow* window = helperFirst ? nullptr : game.CreateGameWindow();
        game.fake->nextVisible = false;
        GLFWwindow* const helper = game.create(1, 1, "", nullptr, nullptr);
        game.fake->nextVisible = true;
        if (helperFirst) { window = game.CreateGameWindow(); }
        game.poll();
        g_events.clear();
        game.Present(helper);
        CheckEvents({}, "nothing is drawn in the hidden window");
        game.Present(window);
        CheckEvents({ "start", "draw", "finish" }, "but in the visible one");
        Check(GetTrackedWindow().libraryWindow == window, "the visible window wins");

        const std::uint64_t generation = GetTrackedWindow().generation;
        GLFWwindow* const tool = game.create(300, 300, "", nullptr, nullptr);
        Check(GetTrackedWindow().generation == generation, "a window of a mod changes nothing");
        game.Present(tool);
        CheckEvents({}, "nor is it drawn in");
        game.destroy(window);
        Check(GetTrackedWindow().libraryWindow == tool && !GetTrackedWindow().chosen, "the newest one that is left is the candidate");
        Check(!platform::GetGameWindow() && !platform::IsWindowUsable(window->native), "the old one is gone");
        Check(GetTrackedWindow().generation != generation && g_trackedChanges.back().libraryWindow == tool, "and the others know");
        game.destroy(tool);
        game.destroy(helper);
        Check(GetTrackedWindow().library == WindowLibrary::None, "no window is left");
    }
}

void NewWindowGetsTheLastSize() {
    GlfwGame game;
    GLFWwindow* const first = game.Start();
    g_mode = { "Thin", 400, 1000 };
    platform::RequestGameResize(first->native, 400, 1000, "test");
    game.poll();
    game.destroy(first);
    g_events.clear();
    g_mode = {}; // The logic thread asks for the size of this mode only when it changes
    GLFWwindow* const second = game.CreateGameWindow();
    game.poll();
    game.Present(second);
    game.poll();
    Check(std::find(g_events.begin(), g_events.end(), "framebuffer 400x1000") != g_events.end(), "the new window gets the last size too");
}

void WaitingGameWakesUp() {
    GlfwGame game;
    (void)game.Start();
    std::vector<int> order;
    std::thread other([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        RunOnMainThread([&] {
            order.push_back(1);
            Check(IsMainThread(), "a task runs on the main thread");
            RunOnMainThread([&] { order.push_back(3); });
            DrainMainThreadTasks();
            throw std::runtime_error("task");
        });
        RunOnMainThread([&] { order.push_back(2); });
    });
    const auto start = std::chrono::steady_clock::now();
    game.waitTimeout(20.0);
    other.join();
    game.poll();
    Check(std::chrono::steady_clock::now() - start < std::chrono::seconds(10), "the wait ends early");
    game.poll();
    Check(order == std::vector<int>{ 1, 2, 3 }, "tasks keep their order, and a failed one stops nothing");
    game.fake->calls.clear();
    RunOnMainThread([] {});
    game.waitTimeout(2.0);
    Check(game.fake->calls == std::vector<std::string>{ "woken" }, "a task from before the wait ends it as well");
}

// --- SDL3 ---

void SdlHelperOpenGl() {
    for (const bool helperFirst : { true, false }) {
        SdlGame game;
        SDL_Window* window = helperFirst ? nullptr : game.create("", 1000, 500, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
        SDL_Window* const helper = game.create("", 1, 1, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
        if (helperFirst) { window = game.create("", 1000, 500, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN); }
        game.ReadEvents();
        window->visible = true;
        game.ReadEvents();
        Check(g_gameWindowHooksReady, "the visible window counts, whichever is the candidate");
        g_events.clear();
        game.Present(helper);
        CheckEvents({}, "nothing is drawn in the helper");
        game.Present(window);
        CheckEvents({ "start", "draw", "finish" }, "but in the game's window");
        Check(GetTrackedWindow().libraryWindow == window && g_lastSdlCursorWindow == window, "which is the tracked one now");
        game.destroy(window);
        game.destroy(helper);
    }
}

void SdlHelperVulkan() {
    for (const bool helperFirst : { true, false }) {
        SdlGame game;
        SDL_Window* window = helperFirst ? nullptr : game.create("", 1000, 500, SDL_WINDOW_VULKAN);
        SDL_Window* const helper = game.create("", 1, 1, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
        if (helperFirst) { window = game.create("", 1000, 500, SDL_WINDOW_VULKAN); }
        game.ReadEvents();
        g_events.clear();
        Check(FindVulkanWindow() == window->native, "the helper with OpenGL is not Vulkan's window, also when it is newer");
        game.Present(helper);
        game.Present(window);
        CheckEvents({}, "no OpenGL frame in either window");
        platform::SetGameWindow(window->native);
        Check(GetTrackedWindow().libraryWindow == window && GetTrackedWindow().noApi, "the renderer's window wins");
        platform::SetGameWindow(helper->native);
        Check(platform::GetGameWindow() == window->native, "and stays");
        game.destroy(window);
        game.destroy(helper);
    }
}

void SdlRealResize() {
    SdlGame game;
    static SdlGame* s_game = nullptr;
    static SDL_Window* s_window = nullptr;
    s_game = &game;
    SDL_Window* const window = s_window = game.Start();
    g_mode = { "Thin", 400, 1000 };
    platform::RequestGameResize(window->native, 400, 1000, "test");
    game.ReadEvents();
    game.ReadEvents();
    CheckEvents({ "window 200x500", "framebuffer 400x1000" }, "the game gets the mode size");

    std::this_thread::sleep_for(std::chrono::milliseconds(60)); // Longer than RequestGameResize drops a repeated request
    game.fake->duringPump = [] {
        s_game->fake->duringPump = nullptr;
        s_game->resizeByPlayer(s_window, 800, 400);
    };
    game.ReadEvents();
    CheckEvents({ "window 800x400", "framebuffer 1600x800" }, "SDL's own events pass");
    Check(GetToldSize().windowWidth == 200, "the mode size is on its way already");
    game.ReadEvents();
    CheckEvents({ "window 200x500", "framebuffer 400x1000" }, "the mode size follows, although it is the same as before");
    game.ReadEvents();
    CheckEvents({}, "once");

    game.sendWindowEvent(window, SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED, 0, 0);
    game.ReadEvents();
    game.ReadEvents();
    CheckEvents({ "window 200x500", "framebuffer 400x1000" }, "a change of the display sends it again");

    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    window->minimized = true;
    game.sendWindowEvent(window, SDL_EVENT_WINDOW_MINIMIZED, 0, 0);
    game.ReadEvents();
    int width = -1;
    int height = -1;
    Check(platform::GetClientSize(window->native, width, height) && width == 0 && height == 0, "no size while minimised");
    platform::RequestGameResize(window->native, 600, 600, "test");
    game.ReadEvents();
    game.ReadEvents();
    CheckEvents({}, "no resize while minimised");
    window->minimized = false;
    game.sendWindowEvent(window, SDL_EVENT_WINDOW_RESTORED, 0, 0);
    game.ReadEvents();
    game.ReadEvents();
    CheckEvents({ "window 200x500", "framebuffer 400x1000" }, "the mode size after the return from the Dock");
}

void SdlFullscreenExit() {
    SdlGame game;
    SDL_Window* const window = game.Start();
    g_mode = { "Thin", 800, 1000 };
    platform::RequestGameResize(window->native, 800, 1000, "test");
    game.ReadEvents();
    game.ReadEvents();
    g_events.clear();
    game.setFullscreenMode(window, nullptr);
    game.ReadEvents();
    game.ReadEvents();
    CheckEvents({ "window 400x500", "framebuffer 800x1000" }, "the mode size again, since the game asks SDL for the real one");

    // The green button: the game does not call SDL_SetWindowFullscreenMode
    window->fullscreen = true;
    game.resizeByPlayer(window, 1512, 982);
    game.ReadEvents();
    game.ReadEvents();
    window->fullscreen = false;
    game.fake->calls.clear();
    game.setSize(window, 400, 500);
    Check(game.fake->calls == std::vector<std::string>{ "size 1000x500" }, "the window gets its real size back");
}

void SdlWaitHidesTheWakeEvent() {
    SdlGame game;
    (void)game.Start();
    std::atomic<bool> ran{ false };
    std::thread other([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        RunOnMainThread([&] { ran = true; });
    });
    SDL_Event event;
    const auto start = std::chrono::steady_clock::now();
    const bool found = game.waitTimeout(&event, 400);
    const auto elapsed = std::chrono::steady_clock::now() - start;
    other.join();
    Check(ran, "the task ran during the wait");
    Check(!found, "the game sees no event");
    Check(elapsed >= std::chrono::milliseconds(390), "and waits as long as it asked for");
    SDL_Event late{};
    late.type = SDL_EVENT_USER;
    game.fake->queue.push_back(late);
    game.ReadEvents();
    CheckEvents({}, "a wake event that comes too late stays hidden as well");
}

void SdlWarpsWaitForTheSettings() {
    SdlGame game;
    SDL_Window* const window = game.Start();
    SDL_Window* const other = game.create("", 100, 100, SDL_WINDOW_HIDDEN);
    game.warp(window, 10.0f, 10.0f);
    g_sdlApi.warpMouseInWindow(window, 10.0f, 10.0f);
    Check(game.fake->calls == std::vector<std::string>{ "warp", "warp" }, "warps of the game and of shared code reach SDL");
    game.fake->calls.clear();
    g_keepsWarps = true;
    game.warp(window, 10.0f, 10.0f);
    g_sdlApi.warpMouseInWindow(window, 10.0f, 10.0f);
    Check(game.fake->calls.empty(), "but not while the settings hold the mouse");
    game.warp(other, 10.0f, 10.0f);
    Check(game.fake->calls == std::vector<std::string>{ "warp" }, "windows of mods keep SDL's function");
}

struct Case {
    const char* name;
    void (*run)();
};
constexpr Case kCases[] = {
    { "callbacks_before_the_first_pump", CallbacksBeforeTheFirstPump },
    { "mode_resize_reaches_the_callbacks", ModeResizeReachesTheCallbacks },
    { "real_resize_keeps_the_mode_size", RealResizeKeepsTheModeSize },
    { "request_before_ready_is_kept", RequestBeforeReadyIsKept },
    { "fullscreen_exit_restores_the_real_size", FullscreenExitRestoresTheRealSize },
    { "swap_draws_once", SwapDrawsOnce },
    { "hidden_glfw_helper", HiddenGlfwHelper },
    { "new_window_gets_the_last_size", NewWindowGetsTheLastSize },
    { "waiting_game_wakes_up", WaitingGameWakesUp },
    { "sdl_helper_opengl", SdlHelperOpenGl },
    { "sdl_helper_vulkan", SdlHelperVulkan },
    { "sdl_real_resize", SdlRealResize },
    { "sdl_fullscreen_exit", SdlFullscreenExit },
    { "sdl_wait_hides_the_wake_event", SdlWaitHidesTheWakeEvent },
    { "sdl_warps_wait_for_the_settings", SdlWarpsWaitForTheSettings },
    { "borderless_window", BorderlessWindow },
    { "lwjgl2_window", Lwjgl2Window },
};

} // namespace

int main(int argc, char** argv) {
    const std::string option = argc > 1 ? argv[1] : "";
    if (option == "--list") {
        for (const Case& test : kCases) { std::cout << test.name << '\n'; }
        return 0;
    }
    const auto found = std::find_if(std::begin(kCases), std::end(kCases), [&](const Case& test) { return argc > 2 && test.name == std::string(argv[2]); });
    if (option != "--run" || found == std::end(kCases)) {
        std::cerr << "Use --list or --run <case>.\n";
        return 2;
    }
    if (!HasWindowServer()) {
        std::cout << "SKIPPED: no window server\n";
        return kSkipped;
    }
    found->run();
    if (g_failures == 0) { return 0; }
    for (const std::string& line : g_log) { std::cerr << "    log: " << line << '\n'; }
    return 1;
}
