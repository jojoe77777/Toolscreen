// src/platform/macos/window_polling.mm with a window of this program, which needs no permission
#import <AppKit/AppKit.h>

#include "platform/macos/window_polling.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

using namespace platform::macos;

void Log(const std::string& message) { std::puts(message.c_str()); }

namespace {

constexpr int kSkipped = 77;
int g_failures = 0;

void Check(bool condition, const char* what) {
    std::printf("%s: %s\n", condition ? "ok" : "FAILED", what);
    g_failures += condition ? 0 : 1;
}

struct Shot {
    std::mutex mutex;
    int count = 0;
    int width = 0;
    int height = 0;
    std::vector<unsigned char> pixels; // Straight RGBA
};

bool WaitFor(double seconds, bool (^condition)(void)) {
    NSDate* const end = [NSDate dateWithTimeIntervalSinceNow:seconds];
    while (!condition()) {
        if (end.timeIntervalSinceNow < 0) return false;
        [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
    }
    return true;
}

bool HasColor(Shot& picture, double x, double y, int red, int green, int blue, int alpha) {
    const std::lock_guard lock(picture.mutex);
    if (picture.pixels.empty()) return false;
    const int column = static_cast<int>(picture.width * x);
    const int row = static_cast<int>(picture.height * y);
    const unsigned char* const pixel = picture.pixels.data() + (static_cast<std::size_t>(row) * static_cast<std::size_t>(picture.width) + static_cast<std::size_t>(column)) * 4;
    const auto near = [](int a, int b) { return std::abs(a - b) <= 3; };
    const bool same = near(pixel[0], red) && near(pixel[1], green) && near(pixel[2], blue) && near(pixel[3], alpha);
    return same;
}

} // namespace

int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "--list") == 0) {
        std::puts("own_window");
        return 0;
    }
    if (@available(macOS 14.4, *)) return kSkipped; // Not used there
    @autoreleasepool {
        [NSApplication sharedApplication];
        if (NSScreen.screens.count == 0) return kSkipped;
        NSApp.activationPolicy = NSApplicationActivationPolicyAccessory;
        NSWindow* const window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 200, 100)
                                                             styleMask:NSWindowStyleMaskBorderless
                                                               backing:NSBackingStoreBuffered
                                                                 defer:NO];
        window.releasedWhenClosed = NO;
        window.level = CGWindowLevelForKey(kCGDesktopWindowLevelKey) - 1; // Behind the desktop picture, as browser overlays are
        window.opaque = NO;
        window.backgroundColor = NSColor.clearColor;
        window.colorSpace = NSColorSpace.sRGBColorSpace;
        NSView* const half = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 100, 100)];
        half.wantsLayer = YES;
        half.layer.backgroundColor = [NSColor colorWithSRGBRed:0.8 green:0.2 blue:0.4 alpha:1.0].CGColor;
        [window.contentView addSubview:half];
        [window orderFrontRegardless];

        static Shot s_picture;
        const dispatch_queue_t queue = dispatch_queue_create("polling test", DISPATCH_QUEUE_SERIAL);
        ToolscreenWindowPolling* const source =
            [[ToolscreenWindowPolling alloc] initWithWindow:static_cast<CGWindowID>(window.windowNumber)
                                                   settings:WindowStreamSettings{ .fps = 30 }
                                                    handler:[](const WindowStreamFrame& frame) {
                                                        const std::lock_guard lock(s_picture.mutex);
                                                        s_picture.pixels.resize(static_cast<std::size_t>(frame.width) * static_cast<std::size_t>(frame.height) * 4);
                                                        for (int y = 0; y < frame.height; ++y) {
                                                            for (int x = 0; x < frame.width; ++x) {
                                                                const unsigned char* const from = frame.pixels + static_cast<std::size_t>(y) * frame.bytesPerRow + x * 4;
                                                                unsigned char* const to = s_picture.pixels.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(frame.width) + static_cast<std::size_t>(x)) * 4;
                                                                to[0] = from[2];
                                                                to[1] = from[1];
                                                                to[2] = from[0];
                                                                to[3] = from[3];
                                                            }
                                                        }
                                                        s_picture.width = frame.width;
                                                        s_picture.height = frame.height;
                                                        ++s_picture.count;
                                                    }
                                                      queue:queue];
        dispatch_async(queue, ^{ [source start]; });
        const int scale = static_cast<int>(window.backingScaleFactor);
        Check(WaitFor(10, ^bool { return HasColor(s_picture, 0.25, 0.5, 204, 51, 102, 255); }), "the picture of the window arrives");
        Check(HasColor(s_picture, 0.75, 0.5, 0, 0, 0, 0), "with its transparency");
        Check(s_picture.width == 200 * scale && s_picture.height == 100 * scale, "in the pixels of the screen");
        Check([source currentState] == WindowStreamState::Running && [source currentWindowSize] == (static_cast<std::uint64_t>(200 * scale) << 32 | static_cast<std::uint64_t>(100 * scale)), "and the size is known");

        dispatch_async(queue, ^{ [source applySettings:WindowStreamSettings{ .fps = 60, .width = 50, .height = 40 }]; });
        Check(WaitFor(5, ^bool { const std::lock_guard lock(s_picture.mutex); return s_picture.width == 50 && s_picture.height == 40; }), "another size on request");
        half.layer.backgroundColor = [NSColor colorWithSRGBRed:0.2 green:0.6 blue:0.4 alpha:1.0].CGColor;
        Check(WaitFor(5, ^bool { return HasColor(s_picture, 0.25, 0.5, 51, 153, 102, 255); }), "changes arrive");

        [window close];
        Check(WaitFor(10, ^bool { return [source currentState] == WindowStreamState::Failed; }), "a closed window ends the capture");
        const int count = s_picture.count;
        WaitFor(0.3, ^bool { return false; });
        Check(s_picture.count == count, "for good");
    }
    return g_failures == 0 ? 0 : 1;
}
