#include "platform/macos/cocoa.h"

#include "platform/macos/guard.h"
#include "platform/macos/window_polling.h"

#include <algorithm>
#include <atomic>
#include <utility>

using namespace platform::macos;

namespace {

constexpr int kMaxMissingPictures = 60; // A new window takes a moment until it has one

CGImageRef CopyPicture(CGWindowID window) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    return CGWindowListCreateImage(CGRectNull, kCGWindowListOptionIncludingWindow, window,
                                   kCGWindowImageBoundsIgnoreFraming | kCGWindowImageBestResolution);
#pragma clang diagnostic pop
}

} // namespace

@implementation ToolscreenWindowPolling {
    std::atomic<WindowStreamState> _state;
    std::atomic<std::uint64_t> _windowSize;
    CGWindowID _window;
    WindowStreamSettings _settings;
    WindowStream::FrameHandler _handler;
    dispatch_queue_t _queue;
    dispatch_source_t _timer;
    CGContextRef _canvas;
    int _missing;
    BOOL _stopped;
}

- (instancetype)initWithWindow:(CGWindowID)window
                      settings:(const WindowStreamSettings&)settings
                       handler:(WindowStream::FrameHandler)handler
                         queue:(dispatch_queue_t)queue {
    if ((self = [super init])) {
        _state.store(WindowStreamState::Starting);
        _window = window;
        _settings = settings;
        _handler = std::move(handler);
        _queue = queue;
    }
    return self;
}

- (void)dealloc {
    CGContextRelease(_canvas);
}

- (WindowStreamState)currentState { return _state.load(); }
- (std::uint64_t)currentWindowSize { return _windowSize.load(); }

- (void)start {
    if (_stopped) return;
    _timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, _queue);
    __weak ToolscreenWindowPolling* weakSelf = self;
    dispatch_source_set_event_handler(_timer, ^{
        @autoreleasepool {
            ToolscreenWindowPolling* const strongSelf = weakSelf;
            if (!RunNoThrowObjC("window picture", [&] { [strongSelf takePicture]; })) [strongSelf endWithState:WindowStreamState::Failed];
        }
    });
    [self setInterval];
    dispatch_resume(_timer);
}

- (void)setInterval {
    const std::uint64_t interval = NSEC_PER_SEC / static_cast<std::uint64_t>(std::clamp(_settings.fps, 1, 1000));
    dispatch_source_set_timer(_timer, dispatch_time(DISPATCH_TIME_NOW, 0), interval, interval / 10);
}

- (void)applySettings:(const WindowStreamSettings&)settings {
    if (_settings == settings) return;
    _settings = settings;
    if (!_stopped && _timer) [self setInterval];
}

- (void)endWithState:(WindowStreamState)state {
    if (_stopped) return;
    _state.store(state);
    [self stop];
}

- (void)stop {
    _stopped = YES;
    _handler = nullptr;
    if (_timer) dispatch_source_cancel(_timer);
    _timer = nil;
}

- (void)takePicture {
    if (_stopped) return;
    const CGImageRef image = CopyPicture(_window);
    const int windowWidth = image ? static_cast<int>(CGImageGetWidth(image)) : 0;
    const int windowHeight = image ? static_cast<int>(CGImageGetHeight(image)) : 0;
    // One pixel stands for a window without a picture.
    if (windowWidth <= 1 || windowHeight <= 1) {
        CGImageRelease(image);
        if (++_missing >= kMaxMissingPictures) [self endWithState:WindowStreamState::Failed];
        return;
    }
    _missing = 0;
    _windowSize.store(static_cast<std::uint64_t>(static_cast<std::uint32_t>(windowWidth)) << 32 | static_cast<std::uint32_t>(windowHeight));
    const bool fixed = _settings.width > 0 && _settings.height > 0;
    [self deliver:image width:fixed ? _settings.width : windowWidth height:fixed ? _settings.height : windowHeight];
    CGImageRelease(image);
}

- (void)deliver:(CGImageRef)image width:(int)width height:(int)height {
    if (IsCapturedFrameTooLarge(width, height)) {
        [self endWithState:WindowStreamState::TooLarge];
        return;
    }
    if (!_canvas || CGBitmapContextGetWidth(_canvas) != static_cast<std::size_t>(width) ||
        CGBitmapContextGetHeight(_canvas) != static_cast<std::size_t>(height)) {
        CGContextRelease(_canvas);
        const CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        _canvas = CGBitmapContextCreate(nullptr, static_cast<std::size_t>(width), static_cast<std::size_t>(height), 8, 0, space,
                                        static_cast<std::uint32_t>(kCGImageAlphaPremultipliedFirst) |
                                            static_cast<std::uint32_t>(kCGBitmapByteOrder32Little));
        CGColorSpaceRelease(space);
        if (!_canvas) {
            [self endWithState:WindowStreamState::Failed];
            return;
        }
        CGContextSetBlendMode(_canvas, kCGBlendModeCopy);
    }
    CGContextDrawImage(_canvas, CGRectMake(0, 0, width, height), image);

    WindowStreamFrame frame;
    frame.pixels = static_cast<const unsigned char*>(CGBitmapContextGetData(_canvas));
    frame.bytesPerRow = CGBitmapContextGetBytesPerRow(_canvas);
    frame.width = width;
    frame.height = height;
    _state.store(WindowStreamState::Running);
    if (frame.pixels && _handler) RunNoThrow("window picture handler", [&] { _handler(frame); });
}

@end
