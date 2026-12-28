#include "platform/macos/cocoa.h"

#include "platform/macos/tracked_window.h"

#include "common/utils.h"
#include "platform/game_window.h"
#include "platform/macos/guard.h"
#include "platform/macos/input_callbacks.h"
#include "platform/macos/main_thread.h"
#include "platform/macos/sdl_types.h"
#include "platform/macos/symbol_hooks.h"
#include "platform/macos/window_internal.h"
#include "platform/sdl_window.h"
#include "runtime/app_state.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <mutex>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace platform::macos {
namespace {

std::remove_pointer_t<glfw::GetFramebufferSizeFn>* s_glfwGetFramebufferSize;
std::remove_pointer_t<glfw::GetWindowSizeFn>* s_glfwGetWindowSize;
std::remove_pointer_t<glfw::GetWindowAttribFn>* s_glfwGetWindowAttrib;
std::remove_pointer_t<glfw::GetInputModeFn>* s_glfwGetInputMode;

const SymbolHook kGlfwHooks[] = {
    ImportSymbol("glfwGetFramebufferSize", s_glfwGetFramebufferSize),
    ImportSymbol("glfwGetWindowSize", s_glfwGetWindowSize),
    ImportSymbol("glfwGetWindowAttrib", s_glfwGetWindowAttrib),
    ImportSymbol("glfwGetInputMode", s_glfwGetInputMode),
};
const SymbolHookGroup kGlfwHookGroup(HookLibrary::Glfw, kGlfwHooks);

std::remove_pointer_t<sdl3::GetWindowSizeInPixelsFn>* s_sdlGetWindowSizeInPixels;
std::remove_pointer_t<sdl3::GetWindowSizeFn>* s_sdlGetWindowSize;
std::remove_pointer_t<sdl3::GetWindowFlagsFn>* s_sdlGetWindowFlags;
std::remove_pointer_t<sdl3::GetWindowRelativeMouseModeFn>* s_sdlGetWindowRelativeMouseMode;

const SymbolHook kSdlHooks[] = {
    ImportSymbol("SDL_GetWindowSizeInPixels", s_sdlGetWindowSizeInPixels),
    ImportSymbol("SDL_GetWindowSize", s_sdlGetWindowSize),
    ImportSymbol("SDL_GetWindowFlags", s_sdlGetWindowFlags),
    ImportSymbol("SDL_GetWindowRelativeMouseMode", s_sdlGetWindowRelativeMouseMode),
};
const SymbolHookGroup kSdlHookGroup(HookLibrary::Sdl3, kSdlHooks);

struct ListedWindow {
    TrackedWindow window; // Its generation stays 0. GetTrackedWindow fills it in.
    std::uint64_t serial = 0;
    WindowMetrics metrics;
    ToldSize told;
    WindowedSize windowed;
    GlfwGameCallbacks callbacks; // Main thread only, like nativeWindow
    __weak NSWindow* nativeWindow = nil;
};

// The main thread alone adds and removes windows, so it reads the list without the lock. Newest last.
constinit std::mutex g_mutex;
constinit std::vector<std::unique_ptr<ListedWindow>> g_windows;
constinit ListedWindow* g_chosen = nullptr;
constinit std::uint64_t g_generation = 0;
constinit std::uint64_t g_lastSerial = 0;
constinit std::atomic<platform::WindowHandle> g_gameWindow{ nullptr };

ListedWindow* CurrentWindow() { return g_chosen ? g_chosen : g_windows.empty() ? nullptr : g_windows.back().get(); }

template <typename Matches> ListedWindow* FindEntry(Matches&& matches) {
    const auto found = std::find_if(g_windows.begin(), g_windows.end(), [&](const auto& entry) { return matches(*entry); });
    return found != g_windows.end() ? found->get() : nullptr;
}

ListedWindow* FindByLibraryWindow(const void* libraryWindow) {
    return libraryWindow ? FindEntry([&](const ListedWindow& entry) { return entry.window.libraryWindow == libraryWindow; }) : nullptr;
}

ListedWindow* FindByHandle(platform::WindowHandle window) {
    return window ? FindEntry([&](const ListedWindow& entry) { return entry.window.window == window; }) : nullptr;
}

TrackedWindow DescribeCurrentWindow() {
    const ListedWindow* const current = CurrentWindow();
    TrackedWindow result = current ? current->window : TrackedWindow{};
    result.generation = g_generation;
    return result;
}

const char* NameOf(WindowLibrary library) {
    switch (library) {
    case WindowLibrary::Glfw: return "GLFW";
    case WindowLibrary::Sdl3: return "SDL3";
    case WindowLibrary::Lwjgl2: return "LWJGL 2";
    case WindowLibrary::None: break;
    }
    return "no library";
}

// Main thread. What the settings and the cursor code know about the last window does not hold for this one.
void AnnounceTrackedWindow(const TrackedWindow& window) {
    bool grabbed = false;
    if (window.library == WindowLibrary::Glfw && s_glfwGetInputMode) {
        grabbed = s_glfwGetInputMode(static_cast<GLFWwindow*>(window.libraryWindow), GLFW_CURSOR) == GLFW_CURSOR_DISABLED;
    } else if (window.library == WindowLibrary::Sdl3 && s_sdlGetWindowRelativeMouseMode) {
        grabbed = s_sdlGetWindowRelativeMouseMode(static_cast<SDL_Window*>(window.libraryWindow));
    }
    g_lastSdlCursorWindow.store(window.library == WindowLibrary::Sdl3 ? window.libraryWindow : nullptr, std::memory_order_release);
    g_deferredGuiSdlRelativeMouseMode.store(kDeferredGuiSdlRelativeMouseModeNone, std::memory_order_release);
    g_nativeCursorGrabbed.store(grabbed, std::memory_order_release);
    OnTrackedWindowChanged(window);
}

// Runs change, which edits the list or the choice, and tells the others when another window is the tracked one now.
template <typename Change> void ChangeWindows(Change&& change) {
    TrackedWindow tracked;
    {
        const std::lock_guard<std::mutex> lock(g_mutex);
        const ListedWindow* const before = CurrentWindow();
        const std::uint64_t serialBefore = before ? before->serial : 0;
        change();
        const ListedWindow* const now = CurrentWindow();
        if ((now ? now->serial : 0) == serialBefore) { return; }
        ++g_generation;
        tracked = DescribeCurrentWindow();
    }
    LogCategory("init", tracked.library == WindowLibrary::None
                            ? std::string("[WINDOW] The game has no window left.")
                            : std::string("[WINDOW] Following a window of ") + NameOf(tracked.library) + (tracked.noApi ? " without OpenGL" : "") +
                                  (tracked.chosen ? "; the game draws in it." : "; not drawn in yet."));
    if (IsMainThread()) {
        AnnounceTrackedWindow(tracked);
    } else {
        RunOnMainThread([tracked] {
            if (GetTrackedWindow().generation == tracked.generation) { AnnounceTrackedWindow(tracked); }
        });
    }
}

void ChooseWindow(const void* libraryWindow) {
    ChangeWindows([&] {
        g_chosen = FindByLibraryWindow(libraryWindow);
        if (g_chosen) { g_chosen->window.chosen = true; }
    });
}

// --- Reading a window ---

// From points with the origin at the bottom left of the main display
ScreenRect ToPixelsFromTopLeft(NSRect rect, double density) {
    const double mainHeight = CGDisplayBounds(CGMainDisplayID()).size.height;
    ScreenRect result;
    result.left = static_cast<int>(std::lround(rect.origin.x * density));
    result.top = static_cast<int>(std::lround((mainHeight - rect.origin.y - rect.size.height) * density));
    result.right = result.left + static_cast<int>(std::lround(rect.size.width * density));
    result.bottom = result.top + static_cast<int>(std::lround(rect.size.height * density));
    return result;
}

bool HasFocusedDialog(NSWindow* window) {
    NSWindow* const key = NSApp.keyWindow;
    if (!key || key == window) { return false; }
    return key == window.attachedSheet || key == NSApp.modalWindow || key.parentWindow == window;
}

NSView* GetContentView(const TrackedWindow& window, NSWindow* native) {
    // In LWJGL 2's fullscreen the view sits inside a content view of AppKit's own.
    NSView* const view = window.library == WindowLibrary::Lwjgl2 ? GetLwjgl2View() : nil;
    return view && view.window == native ? view : native.contentView;
}

// What AppKit knows
void ReadNativeWindow(const TrackedWindow& window, NSWindow* native, NSRect& content, WindowMetrics& metrics) {
    NSView* const view = GetContentView(window, native);
    // The frame and not the bounds, which LWJGL 2 scales in fullscreen.
    content = view ? view.frame : NSZeroRect;
    const bool usesRetina = window.library != WindowLibrary::Lwjgl2 || view.wantsBestResolutionOpenGLSurface;
    const NSSize backing = view && usesRetina ? [native convertRectToBacking:content].size : content.size;
    metrics.pointsWidth = content.size.width;
    metrics.pointsHeight = content.size.height;
    metrics.framebufferWidth = static_cast<int>(backing.width);
    metrics.framebufferHeight = static_cast<int>(backing.height);
    metrics.focused = native.keyWindow || HasFocusedDialog(native);
    metrics.visible = native.visible;
    metrics.minimized = native.miniaturized;
    metrics.hasFrame = (native.styleMask & NSWindowStyleMaskTitled) != 0;
    if (view) { content = [native convertRectToScreen:[view.superview convertRect:content toView:nil]]; }
}

// The library's own answers win: the game can turn the Retina framebuffer off, and the game sees these numbers.
void ReadLibraryWindow(const TrackedWindow& window, WindowMetrics& metrics) {
    int width = 0;
    int height = 0;
    switch (window.library) {
    case WindowLibrary::Glfw: {
        const auto glfwWindow = static_cast<GLFWwindow*>(window.libraryWindow);
        if (s_glfwGetFramebufferSize) { s_glfwGetFramebufferSize(glfwWindow, &metrics.framebufferWidth, &metrics.framebufferHeight); }
        if (s_glfwGetWindowSize) {
            s_glfwGetWindowSize(glfwWindow, &width, &height);
            metrics.pointsWidth = width;
            metrics.pointsHeight = height;
        }
        break;
    }
    case WindowLibrary::Sdl3: {
        const auto sdlWindow = static_cast<SDL_Window*>(window.libraryWindow);
        if (s_sdlGetWindowSizeInPixels && s_sdlGetWindowSizeInPixels(sdlWindow, &width, &height)) {
            metrics.framebufferWidth = width;
            metrics.framebufferHeight = height;
        }
        if (s_sdlGetWindowSize && s_sdlGetWindowSize(sdlWindow, &width, &height)) {
            metrics.pointsWidth = width;
            metrics.pointsHeight = height;
        }
        if (s_sdlGetWindowFlags) {
            const SDL_WindowFlags flags = s_sdlGetWindowFlags(sdlWindow);
            metrics.visible = (flags & SDL_WINDOW_HIDDEN) == 0;
            metrics.minimized = (flags & SDL_WINDOW_MINIMIZED) != 0;
        }
        break;
    }
    case WindowLibrary::Lwjgl2:
        (void)GetLwjgl2FixedSize(metrics.framebufferWidth, metrics.framebufferHeight);
        break;
    case WindowLibrary::None: break;
    }
}

WindowMetrics ReadMetrics(const TrackedWindow& window, NSWindow* native, const WindowMetrics& last) {
    WindowMetrics metrics = last;
    NSRect content = NSZeroRect;
    ReadNativeWindow(window, native, content, metrics);
    ReadLibraryWindow(window, metrics);
    const double density = metrics.PixelsPerPoint();
    metrics.clientOnScreen = ToPixelsFromTopLeft(content, density);
    // The game draws this many pixels, whatever the rounding above says.
    metrics.clientOnScreen.right = metrics.clientOnScreen.left + metrics.framebufferWidth;
    metrics.clientOnScreen.bottom = metrics.clientOnScreen.top + metrics.framebufferHeight;
    // A minimised window has no screen and keeps its last one.
    if (NSScreen* const screen = native.screen) { metrics.display = ToPixelsFromTopLeft(screen.frame, density); }
    return metrics;
}

} // namespace

// --- Any thread ---

TrackedWindow GetTrackedWindow() {
    const std::lock_guard<std::mutex> lock(g_mutex);
    return DescribeCurrentWindow();
}

bool IsListedWindow(platform::WindowHandle window) {
    const std::lock_guard<std::mutex> lock(g_mutex);
    const ListedWindow* const entry = FindByHandle(window);
    // The main thread goes on to use the NSWindow. LWJGL 2's fullscreen window can be gone before it leaves the list.
    return entry && (!IsMainThread() || entry->nativeWindow);
}

platform::WindowHandle FindVulkanWindow() {
    const std::lock_guard<std::mutex> lock(g_mutex);
    if (g_chosen) { return g_chosen->window.noApi ? g_chosen->window.window : nullptr; }
    const auto found = std::find_if(g_windows.rbegin(), g_windows.rend(), [](const auto& entry) { return entry->window.noApi; });
    return found != g_windows.rend() ? (*found)->window.window : nullptr;
}

bool IsAnyWindowVisible() {
    const std::lock_guard<std::mutex> lock(g_mutex);
    return FindEntry([](const ListedWindow& entry) { return entry.metrics.visible; }) != nullptr;
}

bool UsesVulkanWindow() {
    const std::lock_guard<std::mutex> lock(g_mutex);
    if (g_chosen) { return g_chosen->window.noApi; }
    return FindEntry([](const ListedWindow& entry) { return entry.window.noApi && entry.metrics.visible; }) != nullptr;
}

WindowMetrics GetWindowMetrics() {
    const std::lock_guard<std::mutex> lock(g_mutex);
    const ListedWindow* const current = CurrentWindow();
    return current ? current->metrics : WindowMetrics{};
}

bool GetWindowMetrics(platform::WindowHandle window, WindowMetrics& metrics) {
    const std::lock_guard<std::mutex> lock(g_mutex);
    const ListedWindow* const entry = FindByHandle(window);
    if (!entry) { return false; }
    metrics = entry->metrics;
    return true;
}

ToldSize GetToldSize() {
    const std::lock_guard<std::mutex> lock(g_mutex);
    const ListedWindow* const current = CurrentWindow();
    return current ? current->told : ToldSize{};
}

bool FindListedWindow(const void* libraryWindow, TrackedWindow& window) {
    const std::lock_guard<std::mutex> lock(g_mutex);
    const ListedWindow* const entry = FindByLibraryWindow(libraryWindow);
    if (entry) { window = entry->window; }
    return entry != nullptr;
}

bool FindListedSdlWindow(std::uint32_t sdlWindowId, TrackedWindow& window) {
    const std::lock_guard<std::mutex> lock(g_mutex);
    const ListedWindow* const entry = FindEntry([&](const ListedWindow& candidate) {
        return candidate.window.library == WindowLibrary::Sdl3 && candidate.window.sdlWindowId == sdlWindowId;
    });
    if (entry) { window = entry->window; }
    return entry != nullptr;
}

// --- Main thread ---

void OnWindowCreated(const TrackedWindow& created) {
    if (!created.libraryWindow || !created.window) {
        Log(std::string("[WINDOW] ERROR: A window of ") + NameOf(created.library) + " has no NSWindow. Toolscreen cannot draw in it.");
        return;
    }
    auto entry = std::make_unique<ListedWindow>();
    entry->window = created;
    entry->window.generation = 0;
    entry->window.chosen = false;
    entry->nativeWindow = ToNSWindow(created.window);
    entry->metrics = ReadMetrics(entry->window, entry->nativeWindow, {});
    // The game asks for these sizes itself, without a callback.
    entry->told = { entry->metrics.framebufferWidth, entry->metrics.framebufferHeight, static_cast<int>(std::lround(entry->metrics.pointsWidth)),
                    static_cast<int>(std::lround(entry->metrics.pointsHeight)) };

    // One that is gone without a sign can have left its address to the new one.
    OnWindowDestroyed(created.libraryWindow);
    ChangeWindows([&] {
        entry->serial = ++g_lastSerial;
        g_windows.push_back(std::move(entry));
    });
    TrackedWindow listed = GetTrackedWindow();
    if (listed.libraryWindow != created.libraryWindow) { (void)FindListedWindow(created.libraryWindow, listed); }
    InstallInputCallbacks(listed);
    if (created.library == WindowLibrary::Lwjgl2) { DrainThroughMainQueue(); }
}

void OnWindowDestroyed(void* libraryWindow) {
    std::unique_ptr<ListedWindow> removed; // Lives until the others know
    if (!FindByLibraryWindow(libraryWindow)) { return; }
    ChangeWindows([&] {
        const auto found = std::find_if(g_windows.begin(), g_windows.end(),
                                        [&](const auto& entry) { return entry->window.libraryWindow == libraryWindow; });
        removed = std::move(*found);
        g_windows.erase(found);
        if (g_chosen == removed.get()) { g_chosen = nullptr; }
        platform::WindowHandle window = removed->window.window;
        g_gameWindow.compare_exchange_strong(window, nullptr);
    });
    ForgetBorderless(removed->window.window);
}

void ForgetWindowsOf(WindowLibrary library) {
    while (const ListedWindow* const entry = FindEntry([&](const ListedWindow& candidate) { return candidate.window.library == library; })) {
        OnWindowDestroyed(entry->window.libraryWindow);
    }
}

bool ChooseGameWindow(void* libraryWindow) {
    const bool isMainThread = IsMainThread();
    bool visible = false;
    {
        const std::lock_guard<std::mutex> lock(g_mutex);
        const ListedWindow* const entry = FindByLibraryWindow(libraryWindow);
        if (!entry || entry->window.noApi) { return false; }
        if (entry->window.library != WindowLibrary::Lwjgl2 && !isMainThread) { return false; }
        if (g_chosen) { return g_chosen == entry; }
        visible = entry->metrics.visible;
    }
    if (!visible && isMainThread) {
        // The game can show its window and draw before the next pump.
        RefreshWindowMetrics();
        const std::lock_guard<std::mutex> lock(g_mutex);
        const ListedWindow* const entry = FindByLibraryWindow(libraryWindow);
        visible = entry && entry->metrics.visible;
    }
    if (!visible) { return false; }
    ChooseWindow(libraryWindow);
    return true;
}

void RefreshWindowMetrics() {
    std::vector<void*> gone;
    for (const std::unique_ptr<ListedWindow>& entry : g_windows) {
        NSWindow* const native = entry->nativeWindow;
        if (!native) {
            gone.push_back(entry->window.libraryWindow);
            continue;
        }
        const WindowMetrics metrics = ReadMetrics(entry->window, native, entry->metrics);
        const std::lock_guard<std::mutex> lock(g_mutex);
        entry->metrics = metrics;
    }
    for (void* const libraryWindow : gone) { OnWindowDestroyed(libraryWindow); }

    const TrackedWindow tracked = GetTrackedWindow();
    if (tracked.library == WindowLibrary::None) { return; }
    RememberWindowedSize(tracked.libraryWindow);
    FollowTrackedWindow(tracked, GetWindowMetrics());
}

void PublishWindowFocus(void* libraryWindow, bool focused) {
    TrackedWindow tracked;
    {
        const std::lock_guard<std::mutex> lock(g_mutex);
        ListedWindow* const entry = FindByLibraryWindow(libraryWindow);
        if (!entry) { return; }
        entry->metrics.focused = focused;
        if (entry == CurrentWindow()) { tracked = entry->window; }
    }
    if (focused && tracked.library != WindowLibrary::None) { ResyncAfterFocus(tracked, GetWindowMetrics()); }
}

void SetToldFramebufferSize(const void* libraryWindow, int width, int height) {
    const std::lock_guard<std::mutex> lock(g_mutex);
    if (ListedWindow* const entry = FindByLibraryWindow(libraryWindow)) {
        entry->told.framebufferWidth = width;
        entry->told.framebufferHeight = height;
    }
}

void SetToldWindowSize(const void* libraryWindow, int width, int height) {
    const std::lock_guard<std::mutex> lock(g_mutex);
    if (ListedWindow* const entry = FindByLibraryWindow(libraryWindow)) {
        entry->told.windowWidth = width;
        entry->told.windowHeight = height;
    }
}

void RememberWindowedSize(const void* libraryWindow) {
    ListedWindow* const entry = FindByLibraryWindow(libraryWindow);
    if (!entry || entry->metrics.minimized || (entry->nativeWindow.styleMask & NSWindowStyleMaskFullScreen) != 0) { return; }
    if (IsGlfwWindowFullscreen(entry->window) || IsSdlWindowFullscreen(entry->window)) { return; }
    entry->windowed = { static_cast<int>(std::lround(entry->metrics.pointsWidth)), static_cast<int>(std::lround(entry->metrics.pointsHeight)),
                        entry->told.windowWidth, entry->told.windowHeight };
}

WindowedSize GetWindowedSize(const void* libraryWindow) {
    const ListedWindow* const entry = FindByLibraryWindow(libraryWindow);
    return entry ? entry->windowed : WindowedSize{};
}

GlfwGameCallbacks* FindGlfwGameCallbacks(GLFWwindow* window) {
    ListedWindow* const entry = FindByLibraryWindow(window);
    return entry && entry->window.library == WindowLibrary::Glfw ? &entry->callbacks : nullptr;
}

} // namespace platform::macos

namespace platform {

WindowHandle GetGameWindow() { return macos::g_gameWindow.load(std::memory_order_acquire); }

void SetGameWindow(WindowHandle window) {
    using namespace macos;
    if (!window) {
        g_gameWindow.store(nullptr, std::memory_order_release);
        return;
    }
    const void* choice = nullptr;
    {
        const std::lock_guard<std::mutex> lock(g_mutex);
        const ListedWindow* const entry = FindByHandle(window);
        if (!entry || (g_chosen && g_chosen != entry)) { return; }
        if (!g_chosen) { choice = entry->window.libraryWindow; }
        g_gameWindow.store(window, std::memory_order_release);
    }
    if (choice) { ChooseWindow(choice); }
}

} // namespace platform

namespace platform::sdl {

bool GetTrackedWindow(TrackedWindow& tracked) {
    const macos::TrackedWindow window = macos::GetTrackedWindow();
    if (window.library != macos::WindowLibrary::Sdl3) { return false; }
    tracked = { window.libraryWindow, window.window, window.generation, window.noApi };
    return true;
}

} // namespace platform::sdl
