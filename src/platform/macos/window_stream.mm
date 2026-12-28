#include "platform/macos/cocoa.h"

#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>

#include "platform/macos/guard.h"
#include "platform/macos/window_stream.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>

namespace {

using namespace platform::macos;

constexpr int kMaxWindowLookups = 15; // A new window takes a moment to show up in the list
constexpr std::int64_t kWindowLookupPauseNs = 200 * NSEC_PER_MSEC;

dispatch_queue_t GetStreamQueue() {
    static const dispatch_queue_t queue = dispatch_queue_create_with_target(
        "toolscreen.window-capture", DISPATCH_QUEUE_SERIAL_WITH_AUTORELEASE_POOL, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0));
    return queue;
}

// For systems before macOS 14, which do not tell the density of a filter. Later frames bring the exact value.
double GetPixelsPerPoint(CGRect frame) {
    CGDirectDisplayID display = CGMainDisplayID();
    std::uint32_t count = 0;
    CGDirectDisplayID found = 0;
    if (CGGetDisplaysWithRect(frame, 1, &found, &count) == kCGErrorSuccess && count > 0) display = found;
    const CGDisplayModeRef mode = CGDisplayCopyDisplayMode(display);
    if (!mode) return 1.0;
    const double points = static_cast<double>(CGDisplayModeGetWidth(mode));
    const double scale = points > 0 ? static_cast<double>(CGDisplayModeGetPixelWidth(mode)) / points : 1.0;
    CGDisplayModeRelease(mode);
    return scale;
}

int ToPixels(double value) { return std::max(1, static_cast<int>(std::lround(value))); }

void LogCaptureError(const char* what, NSError* error) {
    Log(std::string("[MACOS] ") + what + ": " + (error.domain.UTF8String ? error.domain.UTF8String : "unknown") + " " +
        std::to_string(static_cast<long>(error.code)));
}

} // namespace

// The class itself has no name on systems without ScreenCaptureKit. Every method except the last two runs on the stream queue.
@protocol ToolscreenWindowSource <NSObject>
- (void)start;
- (void)stop;
- (void)applySettings:(const WindowStreamSettings&)settings;
- (void)endWithState:(WindowStreamState)state;
- (WindowStreamState)currentState;
- (std::uint64_t)currentWindowSize; // Width in the upper half
@end

API_AVAILABLE(macos(12.3))
@interface ToolscreenWindowStream : NSObject <ToolscreenWindowSource, SCStreamOutput, SCStreamDelegate> {
  @private
    std::atomic<WindowStreamState> _state;
    std::atomic<std::uint64_t> _windowSize; // width in the upper half
    CGWindowID _window;
    BOOL _ownWindow;
    WindowStreamSettings _settings;
    WindowStream::FrameHandler _handler;
    SCStream* _stream;
    BOOL _stopped;
    int _lookups;
    int _configuredWidth;
    int _configuredHeight;
    int _refusedWidth; // The system did not take this size
    int _refusedHeight;
}
@end

@implementation ToolscreenWindowStream

- (instancetype)initWithWindow:(CGWindowID)window
                     ownWindow:(BOOL)ownWindow
                      settings:(const WindowStreamSettings&)settings
                       handler:(WindowStream::FrameHandler)handler {
    if ((self = [super init])) {
        _state.store(WindowStreamState::Starting);
        _window = window;
        _ownWindow = ownWindow;
        _settings = settings;
        _handler = std::move(handler);
    }
    return self;
}

- (void)start { [self findWindow]; }
- (WindowStreamState)currentState { return _state.load(); }
- (std::uint64_t)currentWindowSize { return _windowSize.load(); }

- (void)findWindow {
    if (_stopped) return;
    ++_lookups;
    void (^found)(SCShareableContent*, NSError*) = ^(SCShareableContent* content, NSError* error) {
        dispatch_async(GetStreamQueue(), ^{
            if (!RunNoThrowObjC("window capture start", [&] { [self startWithContent:content error:error]; })) {
                [self endWithState:WindowStreamState::Failed];
            }
        });
    };
    if (@available(macOS 14.4, *)) {
        if (_ownWindow) {
            [SCShareableContent getCurrentProcessShareableContentWithCompletionHandler:found];
            return;
        }
    }
    [SCShareableContent getShareableContentExcludingDesktopWindows:NO onScreenWindowsOnly:NO completionHandler:found];
}

- (void)startWithContent:(SCShareableContent*)content error:(NSError*)error {
    if (_stopped) return;
    if (!content) {
        [self endWithError:error what:"Could not list the windows"];
        return;
    }

    SCWindow* target = nil;
    for (SCWindow* window in content.windows) {
        if (window.windowID == _window) {
            target = window;
            break;
        }
    }
    if (!target) {
        if (_lookups >= kMaxWindowLookups) {
            Log("[MACOS] A window to capture is not in the list of the system");
            [self endWithState:WindowStreamState::Failed];
            return;
        }
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, kWindowLookupPauseNs), GetStreamQueue(), ^{ [self findWindow]; });
        return;
    }

    SCContentFilter* filter = [[SCContentFilter alloc] initWithDesktopIndependentWindow:target];
    CGSize points = target.frame.size;
    double scale = 0.0;
    if (@available(macOS 14.0, *)) {
        scale = filter.pointPixelScale;
        if (!CGRectIsEmpty(filter.contentRect)) points = filter.contentRect.size;
    }
    if (scale <= 0.0) scale = GetPixelsPerPoint(target.frame);
    if (![self acceptWindowWidth:ToPixels(points.width * scale) height:ToPixels(points.height * scale)]) return;

    SCStream* stream = [[SCStream alloc] initWithFilter:filter configuration:[self makeConfiguration] delegate:self];
    NSError* outputError = nil;
    if (![stream addStreamOutput:self type:SCStreamOutputTypeScreen sampleHandlerQueue:GetStreamQueue() error:&outputError]) {
        [self endWithError:outputError what:"Could not read a window capture"];
        return;
    }
    _stream = stream;
    [stream startCaptureWithCompletionHandler:^(NSError* startError) {
        dispatch_async(GetStreamQueue(), ^{
            if (self->_stream != stream) {
                // The stop came before the start was done, and then the system can refuse it.
                if (!startError) [stream stopCaptureWithCompletionHandler:^(NSError*) { (void)self; }];
                return;
            }
            if (startError) {
                self->_stream = nil;
                [self endWithError:startError what:"Could not start a window capture"];
            } else if (self->_state.load() == WindowStreamState::Starting) {
                self->_state.store(WindowStreamState::Running);
            }
        });
    }];
}

// Notes the window's size and chooses the size of the picture. False when the capture had to end.
- (BOOL)acceptWindowWidth:(int)width height:(int)height {
    _windowSize.store(static_cast<std::uint64_t>(static_cast<std::uint32_t>(width)) << 32 | static_cast<std::uint32_t>(height));
    const bool fixed = _settings.width > 0 && _settings.height > 0;
    _configuredWidth = fixed ? _settings.width : width;
    _configuredHeight = fixed ? _settings.height : height;
    if (!IsCapturedFrameTooLarge(_configuredWidth, _configuredHeight)) return YES;
    [self endWithState:WindowStreamState::TooLarge];
    return NO;
}

- (SCStreamConfiguration*)makeConfiguration {
    SCStreamConfiguration* configuration = [[SCStreamConfiguration alloc] init];
    configuration.width = static_cast<std::size_t>(_configuredWidth);
    configuration.height = static_cast<std::size_t>(_configuredHeight);
    configuration.pixelFormat = kCVPixelFormatType_32BGRA;
    configuration.colorSpaceName = kCGColorSpaceSRGB;
    configuration.backgroundColor = CGColorGetConstantColor(kCGColorClear);
    configuration.showsCursor = NO;
    configuration.queueDepth = 3;
    // A little less than the interval, or a small delay of one frame would skip the next one
    configuration.minimumFrameInterval = CMTimeMake(9, 10 * std::clamp(_settings.fps, 1, 1000));
    configuration.scalesToFit = _settings.width > 0;
    if (@available(macOS 14.0, *)) {
        configuration.preservesAspectRatio = _settings.width <= 0;
        configuration.ignoreShadowsSingleWindow = YES;
        configuration.ignoreGlobalClipSingleWindow = YES;
        configuration.captureResolution = SCCaptureResolutionBest;
    }
    return configuration;
}

- (void)updateConfiguration {
    const int width = _configuredWidth;
    const int height = _configuredHeight;
    [_stream updateConfiguration:[self makeConfiguration]
               completionHandler:^(NSError* error) {
                   if (!error) return;
                   dispatch_async(GetStreamQueue(), ^{
                       self->_refusedWidth = width;
                       self->_refusedHeight = height;
                       LogCaptureError("Could not change a window capture", error);
                   });
               }];
}

- (void)applySettings:(const WindowStreamSettings&)settings {
    if (_settings == settings) return;
    const bool wasFixed = _settings.width > 0;
    _settings = settings;
    if (_stopped || !_stream) return;
    const std::uint64_t size = _windowSize.load();
    if ((wasFixed || settings.width > 0) &&
        ![self acceptWindowWidth:static_cast<int>(size >> 32) height:static_cast<int>(size & 0xFFFFFFFFu)]) {
        return;
    }
    [self updateConfiguration];
}

- (void)endWithError:(NSError*)error what:(const char*)what {
    if (_stopped) return;
    LogCaptureError(what, error);
    const bool denied = [error.domain isEqualToString:SCStreamErrorDomain] &&
                        (error.code == SCStreamErrorUserDeclined || error.code == SCStreamErrorMissingEntitlements ||
                         error.code == SCStreamErrorUserStopped);
    [self endWithState:denied ? WindowStreamState::Denied : WindowStreamState::Failed];
}

- (void)endWithState:(WindowStreamState)state {
    if (_stopped) return;
    _state.store(state);
    [self stop];
}

- (void)stop {
    _stopped = YES;
    _handler = nullptr;
    SCStream* stream = std::exchange(_stream, nil);
    if (!stream) return;
    // The block keeps the delegate, which the stream does not.
    [stream stopCaptureWithCompletionHandler:^(NSError*) { (void)self; }];
}

- (void)stream:(SCStream*)stream didStopWithError:(NSError*)error {
    dispatch_async(GetStreamQueue(), ^{
        if (self->_stream != stream) return;
        self->_stream = nil;
        [self endWithError:error what:"A window capture ended"];
    });
}

- (void)stream:(SCStream*)stream didOutputSampleBuffer:(CMSampleBufferRef)sample ofType:(SCStreamOutputType)type {
    if (_stopped || stream != _stream || type != SCStreamOutputTypeScreen || !CMSampleBufferIsValid(sample)) return;
    @autoreleasepool {
        RunNoThrowObjC("window capture", [&] { [self takeSample:sample]; });
    }
}

- (void)takeSample:(CMSampleBufferRef)sample {
    NSArray* attachments = (__bridge NSArray*)CMSampleBufferGetSampleAttachmentsArray(sample, false);
    NSDictionary* info = attachments.firstObject;
    NSNumber* status = info[SCStreamFrameInfoStatus];
    if (!status) return;
    switch (static_cast<SCFrameStatus>(status.integerValue)) {
    case SCFrameStatusComplete:
        break;
    case SCFrameStatusSuspended:
        _state.store(WindowStreamState::Hidden);
        return;
    case SCFrameStatusIdle:
    case SCFrameStatusStarted:
        _state.store(WindowStreamState::Running);
        return;
    default:
        return;
    }
    _state.store(WindowStreamState::Running);

    const CVImageBufferRef buffer = CMSampleBufferGetImageBuffer(sample);
    if (!buffer || CVPixelBufferGetPixelFormatType(buffer) != kCVPixelFormatType_32BGRA) return;
    const int bufferWidth = static_cast<int>(CVPixelBufferGetWidth(buffer));
    const int bufferHeight = static_cast<int>(CVPixelBufferGetHeight(buffer));

    CGRect picture = CGRectMake(0, 0, bufferWidth, bufferHeight);
    if (_settings.width <= 0) {
        CGRect content = CGRectZero;
        NSDictionary* contentInfo = info[SCStreamFrameInfoContentRect];
        const double contentScale = [info[SCStreamFrameInfoContentScale] doubleValue];
        const double density = [info[SCStreamFrameInfoScaleFactor] doubleValue];
        if (contentInfo && contentScale > 0.0 && density > 0.0 &&
            CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)contentInfo, &content) && !CGRectIsEmpty(content)) {
            const int width = ToPixels(content.size.width / contentScale * density);
            const int height = ToPixels(content.size.height / contentScale * density);
            // Rounding differs by a pixel between the system and this code.
            const bool changed = std::abs(width - _configuredWidth) > 1 || std::abs(height - _configuredHeight) > 1;
            if (changed && (width != _refusedWidth || height != _refusedHeight)) {
                if ([self acceptWindowWidth:width height:height]) [self updateConfiguration];
                return; // The next frame has the new size
            }
            const CGRect pixels = CGRectMake(std::round(content.origin.x * density), std::round(content.origin.y * density),
                                             ToPixels(content.size.width * density), ToPixels(content.size.height * density));
            const CGRect visible = CGRectIntersection(pixels, picture);
            if (!CGRectIsEmpty(visible)) picture = visible;
        }
    }
    const bool refused = _configuredWidth == _refusedWidth && _configuredHeight == _refusedHeight;
    if (!refused && (bufferWidth != _configuredWidth || bufferHeight != _configuredHeight)) return; // From before a change

    if (CVPixelBufferLockBaseAddress(buffer, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) return;
    WindowStreamFrame frame;
    frame.bytesPerRow = CVPixelBufferGetBytesPerRow(buffer);
    frame.width = static_cast<int>(picture.size.width);
    frame.height = static_cast<int>(picture.size.height);
    const auto* base = static_cast<const unsigned char*>(CVPixelBufferGetBaseAddress(buffer));
    if (base && _handler) {
        frame.pixels = base + static_cast<std::size_t>(picture.origin.y) * frame.bytesPerRow + static_cast<std::size_t>(picture.origin.x) * 4;
        RunNoThrow("window capture frame", [&] { _handler(frame); });
    }
    CVPixelBufferUnlockBaseAddress(buffer, kCVPixelBufferLock_ReadOnly);
}

@end

namespace platform::macos {

void CopyStraightAlpha(const WindowStreamFrame& frame, PixelOrder sourceOrder, PixelOrder order, bool opaque, unsigned char* out) {
    const int red = sourceOrder == order ? 0 : 2;
    const int blue = 2 - red;
    for (int y = 0; y < frame.height; ++y) {
        const unsigned char* source = frame.pixels + static_cast<std::size_t>(y) * frame.bytesPerRow;
        for (int x = 0; x < frame.width; ++x, source += 4, out += 4) {
            const unsigned alpha = source[3];
            if (opaque || alpha == 255) {
                out[0] = source[red];
                out[1] = source[1];
                out[2] = source[blue];
                out[3] = 255;
            } else if (alpha == 0) {
                std::memset(out, 0, 4);
            } else {
                const auto straight = [alpha](unsigned value) {
                    return static_cast<unsigned char>(std::min(255u, (value * 255u + alpha / 2u) / alpha));
                };
                out[0] = straight(source[red]);
                out[1] = straight(source[1]);
                out[2] = straight(source[blue]);
                out[3] = static_cast<unsigned char>(alpha);
            }
        }
    }
}

bool IsWindowCaptureAvailable() {
    if (@available(macOS 12.3, *)) return true;
    return false;
}

bool CanCaptureOwnWindows() {
    if (@available(macOS 14.4, *)) return true;
    return false;
}

struct WindowStream::Impl {
    id<ToolscreenWindowSource> source = nil; // Stays nil without ScreenCaptureKit
};

WindowStream::WindowStream(CGWindowID window, bool ownWindow, const WindowStreamSettings& settings, FrameHandler handler)
    : m_impl(std::make_unique<Impl>()) {
    id<ToolscreenWindowSource> source = nil;
    if (@available(macOS 12.3, *)) {
        source = [[ToolscreenWindowStream alloc] initWithWindow:window ownWindow:ownWindow settings:settings handler:std::move(handler)];
    }
    m_impl->source = source;
    dispatch_async(GetStreamQueue(), ^{
        if (!RunNoThrowObjC("window capture list", [&] { [source start]; })) [source endWithState:WindowStreamState::Failed];
    });
}

WindowStream::~WindowStream() {
    const id<ToolscreenWindowSource> source = m_impl->source;
    dispatch_async(GetStreamQueue(), ^{ RunNoThrowObjC("window capture stop", [&] { [source stop]; }); });
}

void WindowStream::SetSettings(const WindowStreamSettings& settings) {
    const id<ToolscreenWindowSource> source = m_impl->source;
    const WindowStreamSettings copy = settings; // A block would keep the reference
    dispatch_async(GetStreamQueue(), ^{ RunNoThrowObjC("window capture settings", [&] { [source applySettings:copy]; }); });
}

WindowStreamState WindowStream::GetState() const {
    return m_impl->source ? [m_impl->source currentState] : WindowStreamState::Failed;
}

void WindowStream::GetWindowSize(int& width, int& height) const {
    const std::uint64_t size = [m_impl->source currentWindowSize];
    width = static_cast<int>(size >> 32);
    height = static_cast<int>(size & 0xFFFFFFFFu);
}

} // namespace platform::macos
