#include "platform/macos/cocoa.h"

#include "window_tests.h"

#include "platform/game_window.h"
#include "platform/macos/main_thread.h"
#include "platform/macos/symbol_hooks.h"
#include "platform/macos/tracked_window.h"
#include "render/opengl_frame.h"

#include <atomic>
#include <chrono>
#include <functional>
#include <thread>
#include <vector>

using namespace platform::macos;

extern std::atomic<bool> g_gameWindowHooksReady;

// As in LWJGL 2.9, src/native/macosx/org_lwjgl_opengl_Display.m
@interface MacOSXOpenGLView : NSView {
  @public
    NSRect _displayRect;
    BOOL _resized;
}
- (void)windowResized:(NSNotification*)notification;
@end

@implementation MacOSXOpenGLView
- (void)windowResized:(NSNotification*)notification {
    _displayRect = [self frame];
    _resized = YES;
}
@end

namespace window_tests {

static NSMutableArray<NSWindow*>* g_nativeWindows = nil;

bool HasWindowServer() {
    [NSApplication sharedApplication];
    return NSScreen.screens.count > 0;
}

void* MakeNativeWindow(int width, int height) {
    NSWindow* const window = [[NSWindow alloc] initWithContentRect:NSMakeRect(100, 100, width, height)
                                                         styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                                                   NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable
                                                           backing:NSBackingStoreBuffered
                                                             defer:NO];
    window.releasedWhenClosed = NO;
    if (!g_nativeWindows) { g_nativeWindows = [NSMutableArray array]; }
    [g_nativeWindows addObject:window];
    return (__bridge void*)window;
}

void ShowNativeWindow(void* window, bool show) {
    NSWindow* const native = (__bridge NSWindow*)window;
    if (show) {
        [native orderFrontRegardless];
    } else {
        [native orderOut:nil];
    }
}

static void RunMainLoopUntil(const std::function<bool()>& done, double seconds) {
    NSDate* const end = [NSDate dateWithTimeIntervalSinceNow:seconds];
    while (!done() && end.timeIntervalSinceNow > 0) {
        @autoreleasepool {
            [NSRunLoop.mainRunLoop runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
        }
    }
}

// Lists a plain NSWindow, as if a library without functions of its own had made it.
static NSWindow* ListPlainWindow() {
    void* const handle = MakeNativeWindow(800, 600);
    TrackedWindow created;
    created.library = WindowLibrary::Glfw;
    created.libraryWindow = handle;
    created.window = handle;
    OnWindowCreated(created);
    return (__bridge NSWindow*)handle;
}

void BorderlessWindow() {
    g_gameWindowHooksReady = true;
    NSWindow* const window = ListPlainWindow();
    void* const handle = (__bridge void*)window;
    window.title = @"Minecraft";
    // As in a game that was fullscreen before: AppKit then links the content to its frame, which the next change deletes.
    const NSWindowStyleMask style = window.styleMask;
    window.styleMask = NSWindowStyleMaskBorderless;
    window.styleMask = style;
    Check((__bridge void*)window.contentView.nextResponder == (__bridge void*)window.contentView.superview, "events go to the frame");
    Check(platform::HasWindowFrame(handle), "the window starts with a title bar");
    const NSApplicationPresentationOptions presentation = NSApp.presentationOptions;

    platform::ToggleBorderless(handle);
    Check((window.styleMask & NSWindowStyleMaskTitled) != 0, "nothing changes in the middle of a frame");
    DrainMainThreadTasks();
    RefreshWindowMetrics();
    Check((window.styleMask & NSWindowStyleMaskTitled) == 0 && !platform::HasWindowFrame(handle), "borderless");
    Check(NSEqualRects(window.frame, window.screen.frame), "it covers the display");
    Check((window.styleMask & NSWindowStyleMaskMiniaturizable) != 0, "and can still be minimised");
    Check((__bridge void*)window.contentView.nextResponder == (__bridge void*)window.contentView.superview, "events go to the new frame");
    ScreenRect client;
    ScreenRect display;
    Check(platform::GetClientRectOnScreen(handle, client) && platform::GetDisplayRect(handle, display), "the rectangles are known");
    Check(client.left == display.left && client.top == display.top && client.right == display.right && client.bottom == display.bottom,
          "the client area is the display");

    platform::ToggleBorderless(handle);
    DrainMainThreadTasks();
    RefreshWindowMetrics();
    Check(platform::HasWindowFrame(handle), "the title bar is back");
    Check((__bridge void*)window.contentView.nextResponder == (__bridge void*)window.contentView.superview, "events go to the frame again");
    Check([window.title isEqualToString:@"Minecraft"], "with its title");
    Check(window.frame.size.width <= window.screen.frame.size.width / 2.0 + 1.0, "at half the size");
    Check(NSApp.presentationOptions == presentation, "with the menu bar and the Dock");

    NSResponder* const listener = [[NSResponder alloc] init]; // As SDL does
    window.contentView.nextResponder = listener;
    platform::ToggleBorderless(handle);
    DrainMainThreadTasks();
    Check(window.contentView.nextResponder == listener, "a responder of the game stays");
    window.contentView.nextResponder = window.contentView.superview;
    OnWindowDestroyed(handle);
    Check(NSApp.presentationOptions == presentation, "also when the window goes away");
}

void Lwjgl2Window() {
    NSOpenGLPixelFormatAttribute attributes[] = { NSOpenGLPFADoubleBuffer, NSOpenGLPFAColorSize, 24, 0 };
    NSOpenGLPixelFormat* const format = [[NSOpenGLPixelFormat alloc] initWithAttributes:attributes];
    NSOpenGLContext* const context = format ? [[NSOpenGLContext alloc] initWithFormat:format shareContext:nil] : nil;
    if (!context) {
        // Nothing to test without OpenGL. The other cases cover the rest.
        return;
    }
    NSWindow* const window = (__bridge NSWindow*)MakeNativeWindow(800, 600);
    MacOSXOpenGLView* const view = [[MacOSXOpenGLView alloc] initWithFrame:NSMakeRect(0, 0, 800, 600)];
    view.wantsBestResolutionOpenGLSurface = NO; // As LWJGL 2 does, so that a Retina screen changes nothing
    window.contentView = view;
    [NSNotificationCenter.defaultCenter addObserver:view
                                           selector:@selector(windowResized:)
                                               name:NSWindowDidResizeNotification
                                             object:window];
    [window orderFront:nil];
    context.view = view;

    std::atomic<bool> drawn{ false };
    std::atomic<bool> stop{ false };
    std::thread game([&] {
        while (!stop) {
            @autoreleasepool {
                [context makeCurrentContext];
                [context flushBuffer];
            }
            if (GetTrackedWindow().chosen) { drawn = true; }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        [NSOpenGLContext clearCurrentContext];
    });
    RunMainLoopUntil([&] { return drawn.load(); }, 10.0);
    const TrackedWindow tracked = GetTrackedWindow();
    Check(tracked.library == WindowLibrary::Lwjgl2 && tracked.window == (__bridge void*)window && tracked.chosen, "found through its frames");

    std::atomic<bool> ran{ false };
    RunOnMainThread([&] { ran = true; });
    Check(!ran, "a task does not run at once");
    RunMainLoopUntil([&] { return ran.load(); }, 5.0);
    Check(ran, "the main queue runs it");

    g_mode = { "Fullscreen", 300, 200 };
    [window setContentSize:NSMakeSize(640, 480)];
    Check(view->_resized && view->_displayRect.size.width == 300 && view->_displayRect.size.height == 200, "the game reads the mode size");
    Check(view.frame.size.width == 640, "the view keeps its own");
    Check(GetWindowMetrics().framebufferWidth == 640, "and Toolscreen sees it");

    [window close];
    Check(!IsListedWindow((__bridge void*)window), "a closed window is gone");
    stop = true;
    game.join();
}

} // namespace window_tests
