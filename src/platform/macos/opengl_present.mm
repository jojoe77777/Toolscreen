#include "platform/macos/cocoa.h"

#include "common/utils.h"
#include "gui/gui.h"
#include "platform/macos/distant_viewport.h"
#include "platform/macos/guard.h"
#include "platform/macos/main_thread.h"
#include "platform/macos/method_replacement.h"
#include "platform/macos/present_scope.h"
#include "platform/macos/sdl_types.h"
#include "platform/macos/symbol_hooks.h"
#include "platform/macos/tracked_window.h"
#include "platform/macos/window_internal.h"
#include "platform/timing.h"
#include "render/opengl_frame.h"
#include "runtime/app_state.h"

#import <OpenGL/OpenGL.h>
#include <dispatch/dispatch.h>
#include <objc/message.h>
#include <objc/runtime.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <type_traits>

namespace platform::macos {
namespace {

// Inside a PresentScope. present calls the real function and runs once, whatever happens before it.
template <typename Present> void DrawAndPresent(const PresentScope& scope, void* libraryWindow, Present&& present) {
    OpenGlFrame frame;
    bool drawn = false;
    if (scope.IsOutermost() && AreWindowHooksReady() && !g_isShuttingDown.load()) {
        @autoreleasepool {
            RunNoThrowObjC("the frame before the present", [&] {
                TrackedWindow window;
                if (!ChooseGameWindow(libraryWindow) || !FindListedWindow(libraryWindow, window)) { return; }
                StartOpenGlFrame(frame);
                if (!PrepareOpenGlRenderer()) { return; }
                FixDistantGameViewport();
                drawn = DrawOpenGlFrame(frame, window.window);
                if (drawn) { MarkOpenGlPresent(frame); }
            });
        }
    }
    ForgetGameViewport();
    present();
    if (drawn) { RunNoThrow("the frame after the present", [&] { FinishOpenGlFrame(frame); }); }
}

// --- GLFW and SDL3 ---

std::remove_pointer_t<glfw::SwapBuffersFn>* s_glfwSwapBuffers;
std::remove_pointer_t<glfw::GetCurrentContextFn>* s_glfwGetCurrentContext;
std::remove_pointer_t<sdl3::GlSwapWindowFn>* s_sdlSwapWindow;
std::remove_pointer_t<sdl3::GlGetCurrentWindowFn>* s_sdlGetCurrentWindow;

void GlfwSwapBuffersWrapper(GLFWwindow* window) {
    const PresentScope scope;
    // Drawing goes to the current context, which can belong to another window than the one that is presented.
    const bool isCurrent = !s_glfwGetCurrentContext || s_glfwGetCurrentContext() == window;
    DrawAndPresent(scope, isCurrent ? window : nullptr, [&] { s_glfwSwapBuffers(window); });
}

bool SdlSwapWindowWrapper(SDL_Window* window) {
    const PresentScope scope;
    const bool isCurrent = !s_sdlGetCurrentWindow || s_sdlGetCurrentWindow() == window;
    bool result = false;
    DrawAndPresent(scope, isCurrent ? window : nullptr, [&] { result = s_sdlSwapWindow(window); });
    return result;
}

const SymbolHook kGlfwHooks[] = {
    WrapSymbol("glfwSwapBuffers", GlfwSwapBuffersWrapper, s_glfwSwapBuffers),
    ImportSymbol("glfwGetCurrentContext", s_glfwGetCurrentContext),
};
const SymbolHookGroup kGlfwHookGroup(HookLibrary::Glfw, kGlfwHooks);

const SymbolHook kSdlHooks[] = {
    WrapSymbol("SDL_GL_SwapWindow", SdlSwapWindowWrapper, s_sdlSwapWindow),
    ImportSymbol("SDL_GL_GetCurrentWindow", s_sdlGetCurrentWindow),
};
const SymbolHookGroup kSdlHookGroup(HookLibrary::Sdl3, kSdlHooks);

// --- LWJGL 2 ---
// It draws on a thread of its own and never calls a function that Toolscreen wraps, so its window is found through its first
// frame. Its classes: LWJGL 2.9, src/native/macosx/org_lwjgl_opengl_Display.m.

constexpr const char* kViewClassName = "MacOSXOpenGLView";

using FlushBufferMethod = void(id self, SEL command);
using WindowResizedMethod = void(id self, SEL command, NSNotification* notification);
using FrameMethod = NSRect(id self, SEL command);
FlushBufferMethod* s_flushBuffer;
WindowResizedMethod* s_windowResized;
FrameMethod* s_frame;

struct FixedSize {
    int width = 0; // 0: follows the window
    int height = 0;
};

// Main thread
__weak NSView* g_view = nil;
FixedSize g_fixedSize;
NSMutableArray* g_observers = nil;
const NSRect* g_frameForGame = nullptr;

// Any thread. Compared and never followed.
std::atomic<void*> g_knownView{ nullptr };
std::atomic<void*> g_knownWindow{ nullptr };
std::atomic<bool> g_mainThreadBusy{ false };
std::atomic<std::uint64_t> g_lastRefreshMs{ 0 };

NSRect FrameWrapper(id self, SEL command) {
    if (IsMainThread() && g_frameForGame && self == g_view) { return *g_frameForGame; }
    return s_frame(self, command);
}

// LWJGL 2 reads its new size from the frame of its view, here and nowhere else. Then the game gets the size of the mode.
void WindowResizedWrapper(id self, SEL command, NSNotification* notification) {
    NSRect frame = NSZeroRect;
    bool replaced = false;
    @autoreleasepool {
        RunNoThrowObjC("the resize of LWJGL 2's window", [&] {
            NSView* const view = g_view;
            if (self != view || view.inFullScreenMode) { return; }
            RefreshWindowMetrics();
            TrackedWindow window;
            WindowMetrics metrics;
            if (!FindListedWindow(g_knownWindow.load(), window) || !GetWindowMetrics(window.window, metrics)) { return; }
            int width = metrics.framebufferWidth;
            int height = metrics.framebufferHeight;
            if (width <= 0 || height <= 0) { return; }
            replaced = GetGameSizeForRealSize(window, width, height) && (width != metrics.framebufferWidth || height != metrics.framebufferHeight);
            const double pixelsPerPoint = metrics.PixelsPerPoint();
            frame = s_frame(self, @selector(frame));
            if (replaced) {
                frame.size = NSMakeSize(std::max(1L, std::lround(width / pixelsPerPoint)), std::max(1L, std::lround(height / pixelsPerPoint)));
            }
            SetToldFramebufferSize(window.libraryWindow, width, height);
            SetToldWindowSize(window.libraryWindow, static_cast<int>(frame.size.width), static_cast<int>(frame.size.height));
        });
    }
    if (replaced) { g_frameForGame = &frame; }
    s_windowResized(self, command, notification);
    g_frameForGame = nullptr;
}

void StopObserving() {
    for (id observer in g_observers) { [NSNotificationCenter.defaultCenter removeObserver:observer]; }
    g_observers = nil;
}

void ObserveWindow(NSWindow* window) {
    StopObserving();
    g_observers = [NSMutableArray array];
    NSNotificationCenter* const center = NSNotificationCenter.defaultCenter;
    void* const handle = (__bridge void*)window;
    [g_observers addObject:[center addObserverForName:NSWindowWillCloseNotification
                                               object:window
                                                queue:nil
                                           usingBlock:^(NSNotification*) {
                                               g_knownView.store(nullptr);
                                               RunNoThrowObjC("the end of LWJGL 2's window", [&] { OnWindowDestroyed(handle); });
                                           }]];
    for (NSNotificationName name in @[
             NSWindowDidMoveNotification, NSWindowDidBecomeKeyNotification, NSWindowDidResignKeyNotification,
             NSWindowDidMiniaturizeNotification, NSWindowDidDeminiaturizeNotification, NSWindowDidChangeScreenNotification
         ]) {
        [g_observers addObject:[center addObserverForName:name
                                                   object:window
                                                    queue:nil
                                               usingBlock:^(NSNotification*) {
                                                   RunNoThrowObjC("a change of LWJGL 2's window", [] { RefreshWindowMetrics(); });
                                               }]];
    }
}

void ListView(NSView* view, FixedSize fixedSize) {
    NSWindow* const window = view.window;
    if (!window) { return; } // Still being created. The next frame asks again.
    ReplaceMethod<FrameMethod>(objc_getClass(kViewClassName), @selector(frame), FrameWrapper, s_frame);
    ReplaceMethod<WindowResizedMethod>(objc_getClass(kViewClassName), NSSelectorFromString(@"windowResized:"), WindowResizedWrapper, s_windowResized);

    // Going fullscreen and back, LWJGL 2 makes a new window. The old one can stay open without its view.
    void* const handle = (__bridge void*)window;
    if (void* const last = g_knownWindow.load()) { OnWindowDestroyed(last); }
    g_view = view;
    g_fixedSize = fixedSize;
    ObserveWindow(window);
    TrackedWindow created;
    created.library = WindowLibrary::Lwjgl2;
    created.libraryWindow = handle;
    created.window = handle;
    g_knownWindow.store(handle);
    OnWindowCreated(created);
    g_knownView.store((__bridge void*)view);
}

bool IsLwjgl2View(void* view) {
    static std::atomic<void*> s_class{ nullptr };
    void* wanted = s_class.load(std::memory_order_relaxed);
    if (!wanted) {
        wanted = (__bridge void*)objc_getClass(kViewClassName);
        if (!wanted) { return false; }
        s_class.store(wanted, std::memory_order_relaxed);
    }
    for (Class current = object_getClass((__bridge id)view); current; current = class_getSuperclass(current)) {
        if ((__bridge void*)current == wanted) { return true; }
    }
    return false;
}

FixedSize ReadFixedSize(NSOpenGLContext* context) {
    const CGLContextObj cglContext = context.CGLContextObj;
    GLint isFixed = 0;
    GLint size[2] = {};
    if (CGLIsEnabled(cglContext, kCGLCESurfaceBackingSize, &isFixed) != kCGLNoError || !isFixed) { return {}; }
    if (CGLGetParameter(cglContext, kCGLCPSurfaceBackingSize, size) != kCGLNoError) { return {}; }
    return { size[0], size[1] };
}

// Runs work on the main thread, unless earlier work has not finished there.
template <typename Work> void RunWhenMainThreadIsFree(Work work) {
    if (g_mainThreadBusy.exchange(true)) { return; }
    dispatch_async(dispatch_get_main_queue(), ^{
        RunNoThrowObjC("following LWJGL 2's window", work);
        g_mainThreadBusy.store(false);
    });
}

// Render thread. Null while the window is unknown, or when the context is not the one of LWJGL 2's window.
void* FindLwjgl2Window(NSOpenGLContext* context) {
    const WindowLibrary library = GetTrackedWindow().library;
    if (library == WindowLibrary::Glfw || library == WindowLibrary::Sdl3) { return nullptr; }
    // As a plain pointer, so that this thread takes no reference and never frees the view.
    void* const view = reinterpret_cast<void* (*)(id, SEL)>(objc_msgSend)(context, @selector(view));
    if (!view || !IsLwjgl2View(view)) { return nullptr; }

    if (view != g_knownView.load() || !IsListedWindow(g_knownWindow.load())) {
        NSView* const newView = (__bridge NSView*)view;
        const FixedSize fixedSize = ReadFixedSize(context);
        RunWhenMainThreadIsFree([newView, fixedSize] { ListView(newView, fixedSize); });
        return nullptr;
    }
    // There is no event pump to do it.
    const std::uint64_t nowMs = platform::GetTickMs();
    if (nowMs - g_lastRefreshMs.load() >= 50) {
        g_lastRefreshMs.store(nowMs);
        RunWhenMainThreadIsFree([] {
            RefreshWindowMetrics();
            CheckBorderless();
        });
    }
    if (!AreWindowHooksReady() && IsAnyWindowVisible()) { MakeWindowHooksReady(); }
    return g_knownWindow.load();
}

// glfwSwapBuffers and SDL_GL_SwapWindow come here too, inside a PresentScope of their own.
void FlushBufferWrapper(id self, SEL command) {
    const PresentScope scope;
    void* window = nullptr;
    // Only the active copy of Toolscreen reads a config. A second one has replaced this method as well and has to stay out.
    const bool isActive = g_configLoaded.load() || g_configLoadFailed.load();
    if (scope.IsOutermost() && isActive && !g_isShuttingDown.load()) {
        @autoreleasepool {
            RunNoThrowObjC("finding LWJGL 2's window", [&] { window = FindLwjgl2Window(self); });
        }
    }
    if (!window) { return s_flushBuffer(self, command); }
    DrawAndPresent(scope, window, [&] { s_flushBuffer(self, command); });
}

// Runs while the dylib loads. Nothing in LWJGL 2's start leads here later.
struct FlushBufferReplacement {
    FlushBufferReplacement() {
        if (const Class context = objc_getClass("NSOpenGLContext")) {
            ReplaceMethod<FlushBufferMethod>(context, @selector(flushBuffer), FlushBufferWrapper, s_flushBuffer);
        }
    }
};
const FlushBufferReplacement kFlushBufferReplacement;

} // namespace

NSView* GetLwjgl2View() { return g_view; }

bool GetLwjgl2FixedSize(int& width, int& height) {
    if (g_fixedSize.width <= 0 || g_fixedSize.height <= 0) { return false; }
    width = g_fixedSize.width;
    height = g_fixedSize.height;
    return true;
}

} // namespace platform::macos
