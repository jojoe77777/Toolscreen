#include "platform/macos/cocoa.h"

#import <WebKit/WebKit.h>

#include "platform/browser_backend.h"

#include "features/browser_overlay.h"
#include "gui/gui.h"
#include "platform/macos/guard.h"
#include "platform/macos/main_thread.h"
#include "platform/macos/tracked_window.h"
#include "platform/macos/window_stream.h"
#include "platform/window_capture.h"

#import <OpenGL/OpenGL.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

// One WKWebView per overlay, each in a hidden window behind the wallpaper. Everything that touches AppKit or WebKit runs in
// Tick on the main thread. Pictures come from ScreenCaptureKit where the system allows it, since only that shows video and
// WebGL, else from WebKit's own snapshots.

// Not in the public headers. Each one is checked with respondsToSelector before its use.
@interface WKWebView (ToolscreenPrivate)
- (void)_setDrawsBackground:(BOOL)draws;
- (void)_setPageMuted:(NSUInteger)mutedState;
- (void)_setWindowOcclusionDetectionEnabled:(BOOL)enabled;
- (void)_setOverrideDeviceScaleFactor:(CGFloat)scale;
@end
@interface WKPreferences (ToolscreenPrivate)
- (void)_setHiddenPageDOMTimerThrottlingEnabled:(BOOL)enabled;
- (void)_setPageVisibilityBasedProcessSuppressionEnabled:(BOOL)enabled;
@end
@interface WKSnapshotConfiguration (ToolscreenPrivate)
- (void)_setUsesTransparentBackground:(BOOL)transparent; // macOS 14.2
@end

// Never takes the keyboard from the game.
@interface ToolscreenBrowserWindow : NSWindow
@end
@implementation ToolscreenBrowserWindow
- (BOOL)canBecomeKeyWindow {
    return NO;
}
- (BOOL)canBecomeMainWindow {
    return NO;
}
- (NSRect)constrainFrameRect:(NSRect)frameRect toScreen:(NSScreen*)screen {
    return frameRect; // The page may be larger than the display
}
@end

namespace {
struct Overlay;
}

@interface ToolscreenBrowserDelegate : NSObject <WKNavigationDelegate, WKUIDelegate> {
  @public
    Overlay* _overlay; // Null once the overlay is gone
}
@end

namespace {

using namespace platform::macos;
using Clock = std::chrono::steady_clock;

constexpr NSUInteger kPageAudioMuted = 1; // _WKMediaAudioMuted
constexpr auto kBusyCheckPause = std::chrono::milliseconds(8);
constexpr auto kIdleCheckPause = std::chrono::milliseconds(100);
constexpr auto kSnapshotTimeout = std::chrono::seconds(2);
constexpr auto kFirstFrameTimeout = std::chrono::seconds(5);
constexpr auto kStreamRetryPause = std::chrono::minutes(1);
constexpr auto kLostStreamPause = std::chrono::seconds(5); // It worked before, for example until the display slept
constexpr auto kRestartPause = std::chrono::seconds(5);
constexpr int kMaxRestarts = 5;

// What the capture queues know about an overlay. They can finish a picture after the overlay is gone.
struct FrameTarget {
    std::mutex mutex;
    std::string name;
    bool alive = true;
    bool transparent = false;
    std::vector<unsigned char> pixels;
    std::atomic<std::uint64_t> stream{ 0 }; // The number of the stream in use. A replaced one can still send a picture
    std::atomic<std::uint64_t> deliveringStream{ 0 };

    // Main thread only
    std::uint64_t snapshotNumber = 0;
    bool snapshotRunning = false;

    bool HasStreamPictures() const {
        const std::uint64_t number = stream.load();
        return number != 0 && deliveringStream.load() == number;
    }
};

// stream is 0 for a snapshot. A late snapshot must not replace a picture of the stream, which can be the last one for long.
void SubmitPicture(FrameTarget& target, std::uint64_t stream, const WindowStreamFrame& frame, PixelOrder order, bool transparent) {
    const std::lock_guard lock(target.mutex);
    if (!target.alive || target.transparent != transparent) return;
    if (stream != 0 ? target.stream.load() != stream : target.HasStreamPictures()) return;
    if (stream != 0) target.deliveringStream.store(stream);
    target.pixels.resize(static_cast<std::size_t>(frame.width) * static_cast<std::size_t>(frame.height) * 4);
    CopyStraightAlpha(frame, order, PixelOrder::Rgba, !transparent, target.pixels.data());
    browser_overlay_frames::SubmitFrame(target.name, target.pixels.data(), frame.width, frame.height, transparent);
}

struct Overlay {
    BrowserOverlaySettings settings;
    ToolscreenBrowserWindow* window = nil;
    WKWebView* view = nil;
    ToolscreenBrowserDelegate* delegate = nil;
    std::shared_ptr<FrameTarget> target = std::make_shared<FrameTarget>();
    bool oneToOne = false; // One CSS pixel is one pixel of the page, whatever the display does

    bool sawContent = false; // The page has something to show
    bool loading = false;
    bool loaded = false;     // The last load worked
    bool neverLoaded = true; // There is no page that WebKit could reload
    int httpStatus = 0;
    bool reloadRequested = false;
    bool gaveUp = false; // No timed refresh: the address is wrong or the page crashes again and again
    Clock::time_point loadStart;
    Clock::time_point lastReload;
    Clock::time_point lastSnapshot;

    bool needsRestart = false; // WebKit's process for the page is gone
    int restarts = 0;
    Clock::time_point lastRestart;

    std::unique_ptr<WindowStream> stream;
    std::uint64_t streamCount = 0;
    Clock::time_point streamStart;
    Clock::time_point streamRetry;
    bool streamFailed = false; // The last stream brought nothing, so snapshots go on until the next one works
    bool streamDenied = false;
    bool snapshotNoteLogged = false;
};

// Main thread only
std::map<std::string, std::unique_ptr<Overlay>> g_overlays;
std::uint64_t g_seenConfigVersion = 0;
bool g_configSeen = false;
Clock::time_point g_lastWebKitCallback;
Clock::time_point g_hiddenSince;

// Between the check queue and the main thread
std::atomic<std::uint64_t> g_run{ 0 }; // Odd while the backend runs
std::atomic<bool> g_tickQueued{ false };
std::atomic<bool> g_hasOverlays{ false };
std::atomic<bool> g_configPending{ true };
std::atomic<std::uint64_t> g_tickConfigVersion{ 0 };
std::atomic<Clock::rep> g_nextTick{ 0 };
std::atomic<bool> g_permissionKnown{ false };

bool IsRunning() { return g_run.load(std::memory_order_acquire) % 2 != 0; }

void LogBrowser(const std::string& message) { Log("[BrowserOverlay] " + message); }

NSString* ToNSString(const std::string& text) {
    return [[NSString alloc] initWithBytes:text.data() length:text.size() encoding:NSUTF8StringEncoding] ?: @"";
}

dispatch_queue_t GetSnapshotQueue() {
    static const dispatch_queue_t queue = dispatch_queue_create("toolscreen.browser-snapshot", DISPATCH_QUEUE_SERIAL_WITH_AUTORELEASE_POOL);
    return queue;
}

// --- Page contents ---

NSString* BuildStyleScript(const BrowserOverlaySettings& settings) {
    // A JSON string is also a JavaScript string.
    NSData* json = [NSJSONSerialization dataWithJSONObject:@[ ToNSString(browser_overlay_frames::BuildInjectedCss(settings)) ]
                                                   options:0
                                                     error:nil];
    NSString* cssList = json ? [[NSString alloc] initWithData:json encoding:NSUTF8StringEncoding] : @"[\"\"]";
    return [NSString stringWithFormat:@"(() => {\n"
                                       "  const css = %@[0];\n"
                                       "  const id = '__toolscreen_browser_overlay_style';\n"
                                       "  let style = document.getElementById(id);\n"
                                       "  if (!css) { if (style) style.remove(); return; }\n"
                                       "  if (!style) {\n"
                                       "    const root = document.head || document.documentElement;\n"
                                       "    if (!root) return;\n"
                                       "    style = document.createElement('style');\n"
                                       "    style.id = id;\n"
                                       "    root.appendChild(style);\n"
                                       "  }\n"
                                       "  style.textContent = css;\n"
                                       "})();",
                                      cssList];
}

// Runs apart from the page's own scripts, so its content security policy does not block the style.
void ApplyStyles(Overlay& overlay) {
    NSString* script = BuildStyleScript(overlay.settings);
    WKUserContentController* controller = overlay.view.configuration.userContentController;
    [controller removeAllUserScripts];
    for (const WKUserScriptInjectionTime time : { WKUserScriptInjectionTimeAtDocumentStart, WKUserScriptInjectionTimeAtDocumentEnd }) {
        [controller addUserScript:[[WKUserScript alloc] initWithSource:script
                                                         injectionTime:time
                                                      forMainFrameOnly:YES
                                                        inContentWorld:WKContentWorld.defaultClientWorld]];
    }
    if (overlay.settings.muteAudio && ![overlay.view respondsToSelector:@selector(_setPageMuted:)]) {
        [controller addUserScript:[[WKUserScript alloc]
                                        initWithSource:@"document.addEventListener('play', e => { e.target.muted = true; }, true);"
                                         injectionTime:WKUserScriptInjectionTimeAtDocumentStart
                                      forMainFrameOnly:NO
                                        inContentWorld:WKContentWorld.defaultClientWorld]];
    }
    if (@available(macOS 12.0, *)) {
        // The delegate refuses the camera and the microphone.
    } else {
        [controller addUserScript:[[WKUserScript alloc]
                                        initWithSource:@"Object.defineProperty(navigator, 'mediaDevices', { value: undefined });"
                                         injectionTime:WKUserScriptInjectionTimeAtDocumentStart
                                      forMainFrameOnly:NO
                                        inContentWorld:WKContentWorld.pageWorld]];
    }
    if (overlay.sawContent) {
        [overlay.view evaluateJavaScript:script inFrame:nil inContentWorld:WKContentWorld.defaultClientWorld completionHandler:nil];
    }
}

void ApplyMute(Overlay& overlay) {
    if ([overlay.view respondsToSelector:@selector(_setPageMuted:)]) {
        [overlay.view _setPageMuted:overlay.settings.muteAudio ? kPageAudioMuted : 0];
    }
}

void ApplyBackground(Overlay& overlay) {
    const bool transparent = overlay.settings.transparentBackground;
    overlay.window.opaque = !transparent;
    overlay.window.backgroundColor = transparent ? NSColor.clearColor : NSColor.whiteColor;
    if ([overlay.view respondsToSelector:@selector(_setDrawsBackground:)]) [overlay.view _setDrawsBackground:!transparent];
    const std::lock_guard lock(overlay.target->mutex);
    overlay.target->transparent = transparent;
}

void ApplySize(Overlay& overlay) {
    const NSRect screen = NSScreen.screens.firstObject.frame;
    const CGFloat width = overlay.settings.width;
    const CGFloat height = overlay.settings.height;
    [overlay.window setFrame:NSMakeRect(NSMinX(screen), NSMaxY(screen) - height, width, height) display:NO];
    overlay.view.frame = NSMakeRect(0, 0, width, height);
}

// --- Loading ---

// Null for an address that a browser would not open.
NSURL* ParseUrl(const std::string& address) {
    NSString* text = [ToNSString(address) stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    if (text.length == 0) return nil;
    NSURL* url = [NSURL URLWithString:text];
    if (!url) {
        // macOS 13 refuses blanks, some signs and other letters than ASCII
        NSMutableCharacterSet* allowed = [NSMutableCharacterSet characterSetWithRange:NSMakeRange(0x21, 0x7E - 0x21 + 1)];
        [allowed removeCharactersInString:@"\"<>\\^`{|}"];
        NSString* escaped = [text stringByAddingPercentEncodingWithAllowedCharacters:allowed];
        url = escaped ? [NSURL URLWithString:escaped] : nil;
    }
    NSString* scheme = url.scheme.lowercaseString;
    if ([scheme isEqualToString:@"http"] || [scheme isEqualToString:@"https"]) return url.host.length > 0 ? url : nil;
    if ([scheme isEqualToString:@"file"] || [scheme isEqualToString:@"about"] || [scheme isEqualToString:@"data"]) return url;
    return nil;
}

void Navigate(Overlay& overlay) {
    const auto now = Clock::now();
    overlay.reloadRequested = false;
    overlay.gaveUp = false;
    overlay.lastReload = now;
    NSURL* url = ParseUrl(overlay.settings.url);
    if (!url) {
        const std::string retry = GetBrowserOverlayRetryUrl(overlay.settings.url);
        if (!retry.empty()) url = ParseUrl(retry);
    }
    if (!url) {
        overlay.gaveUp = true;
        // The address itself is left out because it can hold tokens.
        LogBrowser("Could not open the address of '" + overlay.settings.name + "'");
        browser_overlay_frames::SetStatus(overlay.settings.name, { BrowserOverlayStatus::InvalidAddress, 0 });
        return;
    }

    overlay.sawContent = false;
    overlay.loaded = false;
    overlay.neverLoaded = true;
    overlay.loading = true;
    overlay.loadStart = now;
    overlay.httpStatus = 0;
    browser_overlay_frames::SetStatus(overlay.settings.name, { BrowserOverlayStatus::Loading, 0 });
    if (url.isFileURL) {
        [overlay.view loadFileURL:url allowingReadAccessToURL:url.URLByDeletingLastPathComponent];
    } else {
        [overlay.view loadRequest:[NSURLRequest requestWithURL:url]];
    }
}

void Reload(Overlay& overlay) {
    if (overlay.neverLoaded) {
        Navigate(overlay);
        return;
    }
    overlay.reloadRequested = false;
    overlay.gaveUp = false;
    overlay.lastReload = overlay.loadStart = Clock::now();
    overlay.loading = true;
    // A page that keeps working stays "loaded" during a timed refresh.
    if (!overlay.loaded) browser_overlay_frames::SetLoadStatus(overlay.settings.name, { BrowserOverlayStatus::Loading, 0 });
    [overlay.view reload];
}

BrowserOverlayStatusInfo DescribeLoadError(NSError* error) {
    const int code = static_cast<int>(error.code);
    if (![error.domain isEqualToString:NSURLErrorDomain]) return { BrowserOverlayStatus::LoadFailed, code };
    switch (error.code) {
    case NSURLErrorCannotFindHost:
    case NSURLErrorDNSLookupFailed:
        return { BrowserOverlayStatus::AddressNotFound, code };
    case NSURLErrorCannotConnectToHost:
    case NSURLErrorNetworkConnectionLost:
    case NSURLErrorNotConnectedToInternet:
        return { BrowserOverlayStatus::CannotConnect, code };
    case NSURLErrorTimedOut:
        return { BrowserOverlayStatus::TimedOut, code };
    case NSURLErrorSecureConnectionFailed:
    case NSURLErrorServerCertificateHasBadDate:
    case NSURLErrorServerCertificateUntrusted:
    case NSURLErrorServerCertificateHasUnknownRoot:
    case NSURLErrorServerCertificateNotYetValid:
        return { BrowserOverlayStatus::BadCertificate, code };
    default:
        return { BrowserOverlayStatus::LoadFailed, code };
    }
}

void OnLoadFailed(Overlay& overlay, NSError* error, bool hadPage) {
    // Another load took over, or the page started a download.
    constexpr NSInteger kFrameLoadInterrupted = 102;
    if ([error.domain isEqualToString:NSURLErrorDomain] && error.code == NSURLErrorCancelled) return;
    if ([error.domain isEqualToString:@"WebKitErrorDomain"] && error.code == kFrameLoadInterrupted) return;

    LogBrowser("Navigation failed for '" + overlay.settings.name + "' with " +
               (error.domain.UTF8String ? error.domain.UTF8String : "unknown") + " " + std::to_string(static_cast<long>(error.code)));
    overlay.loading = false;
    overlay.loaded = false;
    overlay.neverLoaded = overlay.neverLoaded || !hadPage;
    overlay.lastReload = Clock::now();
    browser_overlay_frames::SetLoadStatus(overlay.settings.name, DescribeLoadError(error));
}

// --- Create and destroy ---

WKWebsiteDataStore* GetDataStore() {
    if (@available(macOS 14.0, *)) {
        // The default store of a program without a bundle is shared by everything that runs in java.
        return [WKWebsiteDataStore dataStoreForIdentifier:[[NSUUID alloc] initWithUUIDString:@"5B0D3E0C-6F0B-4E0A-9C53-9D1B1C8E7A42"]];
    }
    return WKWebsiteDataStore.defaultDataStore;
}

void CreateBrowser(Overlay& overlay) {
    const BrowserOverlaySettings& settings = overlay.settings;
    browser_overlay_frames::SetStatus(settings.name, { BrowserOverlayStatus::Starting, 0 });

    const NSRect frame = NSMakeRect(0, 0, settings.width, settings.height);
    ToolscreenBrowserWindow* window = [[ToolscreenBrowserWindow alloc] initWithContentRect:frame
                                                                                 styleMask:NSWindowStyleMaskBorderless
                                                                                   backing:NSBackingStoreBuffered
                                                                                     defer:NO];
    window.releasedWhenClosed = NO;
    window.title = ToNSString("Toolscreen Browser Overlay - " + settings.name);
    window.ignoresMouseEvents = YES;
    window.hasShadow = NO;
    window.excludedFromWindowsMenu = YES;
    window.animationBehavior = NSWindowAnimationBehaviorNone;
    window.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorStationary |
                                NSWindowCollectionBehaviorIgnoresCycle | NSWindowCollectionBehaviorFullScreenAuxiliary;
    window.level = CGWindowLevelForKey(kCGDesktopWindowLevelKey) - 1;
    window.colorSpace = NSColorSpace.sRGBColorSpace;

    WKWebViewConfiguration* configuration = [[WKWebViewConfiguration alloc] init];
    configuration.websiteDataStore = GetDataStore();
    configuration.mediaTypesRequiringUserActionForPlayback = WKAudiovisualMediaTypeNone;
    configuration.applicationNameForUserAgent = @"Version/17.0 Safari/605.1.15"; // Some widgets refuse a bare web view
    // The page is never "in front", which would make WebKit slow down its timers.
    WKPreferences* preferences = configuration.preferences;
    if (@available(macOS 14.0, *)) preferences.inactiveSchedulingPolicy = WKInactiveSchedulingPolicyNone;
    if ([preferences respondsToSelector:@selector(_setHiddenPageDOMTimerThrottlingEnabled:)]) {
        [preferences _setHiddenPageDOMTimerThrottlingEnabled:NO];
    }
    if ([preferences respondsToSelector:@selector(_setPageVisibilityBasedProcessSuppressionEnabled:)]) {
        [preferences _setPageVisibilityBasedProcessSuppressionEnabled:NO];
    }

    WKWebView* view = [[WKWebView alloc] initWithFrame:frame configuration:configuration];
    if (!window || !view) {
        LogBrowser("Could not create the browser of '" + settings.name + "'");
        browser_overlay_frames::SetStatus(settings.name, { BrowserOverlayStatus::WebViewFailed, 0 });
        return;
    }
    if ([view respondsToSelector:@selector(_setWindowOcclusionDetectionEnabled:)]) [view _setWindowOcclusionDetectionEnabled:NO];
    overlay.oneToOne = [view respondsToSelector:@selector(_setOverrideDeviceScaleFactor:)];
    if (overlay.oneToOne) [view _setOverrideDeviceScaleFactor:1.0];

    ToolscreenBrowserDelegate* delegate = [[ToolscreenBrowserDelegate alloc] init];
    delegate->_overlay = &overlay;
    view.navigationDelegate = delegate;
    view.UIDelegate = delegate;
    [window.contentView addSubview:view];

    overlay.window = window;
    overlay.view = view;
    overlay.delegate = delegate;
    ApplySize(overlay);
    ApplyBackground(overlay);
    ApplyMute(overlay);
    ApplyStyles(overlay);
    [window orderBack:nil];
    Navigate(overlay);
}

void DropStream(Overlay& overlay) {
    overlay.stream.reset();
    overlay.target->stream.store(0);
}

void DestroyBrowser(Overlay& overlay) {
    DropStream(overlay);
    {
        const std::lock_guard lock(overlay.target->mutex);
        overlay.target->alive = false;
    }
    if (overlay.delegate) overlay.delegate->_overlay = nullptr;
    RunNoThrowObjC("browser overlay close", [&] {
        overlay.view.navigationDelegate = nil;
        overlay.view.UIDelegate = nil;
        [overlay.view stopLoading];
        [overlay.view removeFromSuperview];
        [overlay.window orderOut:nil];
        [overlay.window close];
    });
    overlay.view = nil;
    overlay.window = nil;
    overlay.delegate = nil;
}

// --- Capture ---

WindowStreamSettings GetStreamSettings(const BrowserOverlaySettings& settings) {
    return { .fps = std::max(1, settings.fps), .width = settings.width, .height = settings.height };
}

// False: use snapshots.
bool UpdateStream(Overlay& overlay, Clock::time_point now) {
    if (overlay.streamDenied || now < overlay.streamRetry) return false;
    if (!overlay.stream) {
        if (!IsWindowCaptureAvailable()) return false;
        // Asking for windows without the permission would open macOS's question over the game.
        if (!CanCaptureOwnWindows()) {
            if (!g_permissionKnown.load() || !platform::HasWindowCapturePermission()) return false;
        }
        const NSInteger number = overlay.window.windowNumber;
        if (number <= 0) return false;
        const std::uint64_t streamNumber = ++overlay.streamCount;
        overlay.target->stream.store(streamNumber);
        overlay.streamStart = now;
        const bool transparent = overlay.settings.transparentBackground;
        overlay.stream = std::make_unique<WindowStream>(static_cast<CGWindowID>(number), true, GetStreamSettings(overlay.settings),
                                                        [target = overlay.target, streamNumber, transparent](const WindowStreamFrame& frame) {
                                                            SubmitPicture(*target, streamNumber, frame, PixelOrder::Bgra, transparent);
                                                        });
        return !overlay.streamFailed;
    }

    const WindowStreamState state = overlay.stream->GetState();
    if (state == WindowStreamState::Denied) {
        overlay.streamDenied = true;
        DropStream(overlay);
        return false;
    }
    const bool delivered = overlay.target->HasStreamPictures();
    const bool silent = !delivered && now - overlay.streamStart > kFirstFrameTimeout;
    if (silent || state == WindowStreamState::Failed || state == WindowStreamState::TooLarge) {
        DropStream(overlay);
        overlay.streamFailed = true;
        overlay.streamRetry = now + (delivered ? kLostStreamPause : std::chrono::seconds(kStreamRetryPause));
        return false;
    }
    if (delivered) overlay.streamFailed = false;
    return !overlay.streamFailed;
}

void SubmitSnapshot(const std::shared_ptr<FrameTarget>& target, CGImageRef image, int width, int height, bool transparent) {
    const CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    const CGContextRef context =
        CGBitmapContextCreate(nullptr, static_cast<std::size_t>(width), static_cast<std::size_t>(height), 8, 0, space,
                              static_cast<std::uint32_t>(kCGImageAlphaPremultipliedLast) | static_cast<std::uint32_t>(kCGBitmapByteOrder32Big));
    CGColorSpaceRelease(space);
    if (!context) return;
    CGContextDrawImage(context, CGRectMake(0, 0, width, height), image);
    WindowStreamFrame frame;
    frame.pixels = static_cast<const unsigned char*>(CGBitmapContextGetData(context));
    frame.bytesPerRow = CGBitmapContextGetBytesPerRow(context);
    frame.width = width;
    frame.height = height;
    if (frame.pixels) RunNoThrow("browser overlay snapshot", [&] { SubmitPicture(*target, 0, frame, PixelOrder::Rgba, transparent); });
    CGContextRelease(context);
}

void TakeSnapshot(Overlay& overlay, Clock::time_point now) {
    const std::shared_ptr<FrameTarget> target = overlay.target;
    if (target->snapshotRunning && now - overlay.lastSnapshot < kSnapshotTimeout) return;
    if (now - overlay.lastSnapshot < std::chrono::milliseconds(1000 / std::max(1, overlay.settings.fps))) return;
    if (!std::exchange(overlay.snapshotNoteLogged, true)) {
        LogBrowser("'" + overlay.settings.name + "' uses page snapshots. Video and WebGL stay empty in them. "
                   "They need macOS 14.4, or macOS 12.3 and the Screen Recording permission.");
    }

    const int width = overlay.settings.width;
    const int height = overlay.settings.height;
    const bool transparent = overlay.settings.transparentBackground;
    WKSnapshotConfiguration* configuration = [[WKSnapshotConfiguration alloc] init];
    configuration.rect = CGRectMake(0, 0, width, height);
    // WebKit multiplies this with the scale of the page.
    const CGFloat scale = overlay.oneToOne ? 1.0 : std::max<CGFloat>(1.0, overlay.window.backingScaleFactor);
    configuration.snapshotWidth = @(std::max<CGFloat>(1.0, width / scale));
    if (transparent && [configuration respondsToSelector:@selector(_setUsesTransparentBackground:)]) {
        [configuration _setUsesTransparentBackground:YES];
    }

    overlay.lastSnapshot = now;
    target->snapshotRunning = true;
    const std::uint64_t number = ++target->snapshotNumber;
    [overlay.view takeSnapshotWithConfiguration:configuration
                              completionHandler:^(NSImage* image, NSError*) {
                                  g_lastWebKitCallback = Clock::now();
                                  if (target->snapshotNumber == number) target->snapshotRunning = false;
                                  const CGImageRef picture = [image CGImageForProposedRect:nullptr context:nil hints:nil];
                                  if (!picture) return;
                                  CGImageRetain(picture);
                                  dispatch_async(GetSnapshotQueue(), ^{
                                      SubmitSnapshot(target, picture, width, height, transparent);
                                      CGImageRelease(picture);
                                  });
                              }];
}

// --- Every tick ---

void RestartAfterCrash(Overlay& overlay, Clock::time_point now) {
    if (!overlay.needsRestart || now - overlay.lastRestart < kRestartPause) return;
    if (now - overlay.lastRestart > std::chrono::minutes(1)) overlay.restarts = 0;
    overlay.needsRestart = false;
    if (overlay.restarts >= kMaxRestarts) {
        overlay.loading = false;
        overlay.gaveUp = true;
        browser_overlay_frames::SetStatus(overlay.settings.name, { BrowserOverlayStatus::BrowserExited, 0 });
        LogBrowser("Giving up on '" + overlay.settings.name + "' because its browser keeps exiting");
        return;
    }
    ++overlay.restarts;
    overlay.lastRestart = now;
    LogBrowser("Restarting '" + overlay.settings.name + "', attempt " + std::to_string(overlay.restarts));
    Navigate(overlay); // WebKit starts a new process for it
}

// Returns when the overlay needs the next tick.
Clock::time_point UpdateOverlay(Overlay& overlay, bool visible, Clock::time_point now) {
    const auto idle = now + kIdleCheckPause;
    if (!overlay.view) return idle;
    RestartAfterCrash(overlay, now);
    if (!visible) {
        if (now - g_hiddenSince > std::chrono::seconds(2)) DropStream(overlay);
        return idle;
    }

    if (browser_overlay_frames::TakeReloadRequest(overlay.settings.name)) {
        overlay.reloadRequested = true;
        overlay.lastSnapshot = {};
    }
    if (overlay.sawContent || !overlay.loading) {
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - overlay.lastReload).count();
        if (ShouldReloadBrowserOverlay(overlay.reloadRequested, overlay.gaveUp ? 0 : overlay.settings.reloadIntervalMs, elapsed)) {
            Reload(overlay);
        }
    }
    if (!overlay.sawContent || IsCapturedFrameTooLarge(overlay.settings.width, overlay.settings.height)) return idle;
    if (UpdateStream(overlay, now)) return idle;
    TakeSnapshot(overlay, now);
    return std::min(idle, overlay.lastSnapshot + std::chrono::milliseconds(1000 / std::max(1, overlay.settings.fps)));
}

void OnSettingsChanged(const BrowserOverlaySettings& settings, const browser_overlay_frames::Change& change) {
    std::unique_ptr<Overlay>& slot = g_overlays[settings.name];
    if (slot && change.isNew) {
        // Removed and added again under the same name between two ticks
        DestroyBrowser(*slot);
        slot.reset();
    }
    if (!slot || !slot->view) {
        slot = std::make_unique<Overlay>();
        slot->settings = settings;
        slot->target->name = settings.name;
        if (!RunNoThrowObjC("browser overlay start", [&] { CreateBrowser(*slot); })) {
            browser_overlay_frames::SetStatus(settings.name, { BrowserOverlayStatus::WebViewFailed, 0 });
            DestroyBrowser(*slot);
        }
        return;
    }

    Overlay& overlay = *slot;
    const bool muteChanged = overlay.settings.muteAudio != settings.muteAudio;
    overlay.settings = settings;
    if (change.size) ApplySize(overlay);
    if (change.transparency) {
        ApplyBackground(overlay);
        DropStream(overlay); // Its frames are marked with the old choice
    }
    if (overlay.stream) overlay.stream->SetSettings(GetStreamSettings(settings));
    if (muteChanged) ApplyMute(overlay);
    if (change.css || change.transparency || muteChanged) ApplyStyles(overlay);
    if (change.url) {
        overlay.restarts = 0;
        Navigate(overlay);
    } else if (change.size && settings.reloadOnUpdate) {
        overlay.reloadRequested = true;
    }
}

void FollowConfig() {
    const std::uint64_t version = g_configSnapshotVersion.load(std::memory_order_acquire);
    // Before the work, so that a failure in it does not queue ticks without end
    g_tickConfigVersion.store(version, std::memory_order_release);
    const bool pending = g_configPending.exchange(false, std::memory_order_acq_rel);
    if (std::exchange(g_configSeen, true) && !pending && version == g_seenConfigVersion) return;
    g_seenConfigVersion = version;
    browser_overlay_frames::Reconcile(
        [](const BrowserOverlaySettings& settings, const browser_overlay_frames::Change& change) {
            RunNoThrowObjC("browser overlay settings", [&] { OnSettingsChanged(settings, change); });
        },
        [](const std::string& name) {
            const auto overlay = g_overlays.find(name);
            if (overlay == g_overlays.end()) return;
            if (overlay->second) DestroyBrowser(*overlay->second);
            g_overlays.erase(overlay);
        });
    g_hasOverlays.store(!g_overlays.empty());
}

// A game that never waits for events can leave WebKit's messages lying in the run loop.
void ServeStarvedRunLoop(Clock::time_point now) {
    if (GetTrackedWindow().library == WindowLibrary::Lwjgl2) return; // AppKit's own loop runs there
    const auto late = now - std::chrono::milliseconds(100);
    if (g_lastWebKitCallback > late) return;
    const bool starved = std::any_of(g_overlays.begin(), g_overlays.end(), [&](const auto& entry) {
        const Overlay& overlay = *entry.second;
        return (overlay.loading && overlay.loadStart < late) || (overlay.target->snapshotRunning && overlay.lastSnapshot < late);
    });
    if (starved) CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0, true);
}

void DestroyAll() {
    for (auto& [name, overlay] : g_overlays) {
        if (overlay) DestroyBrowser(*overlay);
    }
    g_overlays.clear();
    g_configSeen = false;
    g_hasOverlays.store(false);
}

void Tick() {
    g_tickQueued.store(false, std::memory_order_release);
    @autoreleasepool {
        if (!IsRunning()) {
            DestroyAll();
            return;
        }
        // AppKit must not change the game's context. It is the render thread that runs here.
        const CGLContextObj context = CGLGetCurrentContext();
        NSOpenGLContext* appKitContext = NSOpenGLContext.currentContext;
        RunNoThrowObjC("browser overlays", [] {
            FollowConfig();
            const auto now = Clock::now();
            const bool visible = browser_overlay_frames::AreOverlaysVisible();
            if (visible) g_hiddenSince = now;
            auto next = now + kIdleCheckPause;
            for (auto& [name, overlay] : g_overlays) {
                RunNoThrowObjC("browser overlay", [&] { next = std::min(next, UpdateOverlay(*overlay, visible, now)); });
            }
            g_nextTick.store(next.time_since_epoch().count(), std::memory_order_relaxed);
            ServeStarvedRunLoop(now);
        });
        if (CGLGetCurrentContext() != context) {
            if (appKitContext) [appKitContext makeCurrentContext];
            else CGLSetCurrentContext(context);
        }
    }
}

void QueueTick() {
    if (!g_tickQueued.exchange(true, std::memory_order_acq_rel)) RunOnMainThread([] { Tick(); });
}

// Looks at atomics only, so that the main thread wakes up for real work alone.
void ScheduleCheck(std::uint64_t run) {
    const auto pause = g_hasOverlays.load(std::memory_order_relaxed) ? kBusyCheckPause : kIdleCheckPause;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, std::chrono::nanoseconds(pause).count()),
                   dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
                       if (g_run.load(std::memory_order_acquire) != run) return;
                       RunNoThrow("browser overlay check", [] {
                           if (!IsAnyWindowVisible()) return; // AppKit runs only once the game has a window
                           const bool configChanged =
                               g_configPending.load(std::memory_order_acquire) ||
                               g_configSnapshotVersion.load(std::memory_order_acquire) != g_tickConfigVersion.load(std::memory_order_acquire);
                           const bool due = g_hasOverlays.load(std::memory_order_relaxed) &&
                                            Clock::now().time_since_epoch().count() >= g_nextTick.load(std::memory_order_relaxed);
                           if (configChanged || due) QueueTick();
                       });
                       ScheduleCheck(run);
                   });
}

// A load ended without a page, for example with a download. What was shown before it stays.
void OnNothingToShow(Overlay& overlay, NSInteger code) {
    overlay.loading = false;
    overlay.loaded = false;
    overlay.lastReload = Clock::now();
    browser_overlay_frames::SetLoadStatus(overlay.settings.name, { BrowserOverlayStatus::LoadFailed, static_cast<int>(code) });
}

} // namespace

@implementation ToolscreenBrowserDelegate

// Without this method WebKit opens an address such as "steam:" in the program that it belongs to, on top of the game.
- (void)webView:(WKWebView*)view
    decidePolicyForNavigationAction:(WKNavigationAction*)navigationAction
                    decisionHandler:(void (^)(WKNavigationActionPolicy))decisionHandler {
    g_lastWebKitCallback = Clock::now();
    NSString* scheme = navigationAction.request.URL.scheme;
    bool allowed = !scheme || [WKWebView handlesURLScheme:scheme];
    if (@available(macOS 11.3, *)) allowed = allowed && !navigationAction.shouldPerformDownload;
    if (!allowed && _overlay && _overlay->loading && !_overlay->sawContent && navigationAction.targetFrame.isMainFrame) {
        RunNoThrow("browser overlay status", [&] { OnNothingToShow(*_overlay, NSURLErrorUnsupportedURL); });
    }
    decisionHandler(allowed ? WKNavigationActionPolicyAllow : WKNavigationActionPolicyCancel);
}

- (void)webView:(WKWebView*)view
    decidePolicyForNavigationResponse:(WKNavigationResponse*)navigationResponse
                      decisionHandler:(void (^)(WKNavigationResponsePolicy))decisionHandler {
    g_lastWebKitCallback = Clock::now();
    const bool showable = navigationResponse.canShowMIMEType;
    if (_overlay && navigationResponse.isForMainFrame) {
        NSURLResponse* response = navigationResponse.response;
        _overlay->httpStatus =
            [response isKindOfClass:NSHTTPURLResponse.class] ? static_cast<int>(static_cast<NSHTTPURLResponse*>(response).statusCode) : 0;
        if (!showable) RunNoThrow("browser overlay status", [&] { OnNothingToShow(*_overlay, NSURLErrorCannotDecodeContentData); });
    }
    decisionHandler(showable ? WKNavigationResponsePolicyAllow : WKNavigationResponsePolicyCancel);
}

- (void)webView:(WKWebView*)view didCommitNavigation:(WKNavigation*)navigation {
    g_lastWebKitCallback = Clock::now();
    if (!_overlay) return;
    _overlay->sawContent = true;
    _overlay->neverLoaded = false;
}

- (void)webView:(WKWebView*)view didFinishNavigation:(WKNavigation*)navigation {
    g_lastWebKitCallback = Clock::now();
    if (!_overlay) return;
    _overlay->loading = false;
    _overlay->lastReload = Clock::now();
    const int httpStatus = _overlay->httpStatus;
    _overlay->loaded = httpStatus < 400;
    RunNoThrow("browser overlay load", [&] {
        if (httpStatus >= 400) LogBrowser("Navigation failed for '" + _overlay->settings.name + "' with HTTP " + std::to_string(httpStatus));
        browser_overlay_frames::SetLoadStatus(_overlay->settings.name,
                                              httpStatus >= 400 ? BrowserOverlayStatusInfo{ BrowserOverlayStatus::HttpError, httpStatus }
                                                                : BrowserOverlayStatusInfo{ BrowserOverlayStatus::Loaded, 0 });
    });
}

- (void)webView:(WKWebView*)view didFailProvisionalNavigation:(WKNavigation*)navigation withError:(NSError*)error {
    g_lastWebKitCallback = Clock::now();
    if (_overlay) RunNoThrow("browser overlay load", [&] { OnLoadFailed(*_overlay, error, false); });
}

- (void)webView:(WKWebView*)view didFailNavigation:(WKNavigation*)navigation withError:(NSError*)error {
    g_lastWebKitCallback = Clock::now();
    if (_overlay) RunNoThrow("browser overlay load", [&] { OnLoadFailed(*_overlay, error, true); });
}

- (void)webViewWebContentProcessDidTerminate:(WKWebView*)view {
    g_lastWebKitCallback = Clock::now();
    if (!_overlay) return;
    _overlay->needsRestart = true;
    _overlay->sawContent = false;
    _overlay->loaded = false;
    _overlay->loading = true;
    _overlay->loadStart = Clock::now();
    _overlay->target->snapshotRunning = false;
    RunNoThrow("browser overlay crash", [&] {
        LogBrowser("The browser of '" + _overlay->settings.name + "' exited");
        browser_overlay_frames::SetStatus(_overlay->settings.name, { BrowserOverlayStatus::Starting, 0 });
    });
}

// Without an answer from here, macOS would ask the player on behalf of the launcher, or end the game if the launcher has no
// text for that question.
- (void)webView:(WKWebView*)view
    requestMediaCapturePermissionForOrigin:(WKSecurityOrigin*)origin
                          initiatedByFrame:(WKFrameInfo*)frame
                                      type:(WKMediaCaptureType)type
                           decisionHandler:(void (^)(WKPermissionDecision))decisionHandler API_AVAILABLE(macos(12.0)) {
    decisionHandler(WKPermissionDecisionDeny);
}

@end

namespace platform {

void StartBrowserBackend() {
    std::uint64_t run = g_run.load();
    if (run % 2 != 0 || !g_run.compare_exchange_strong(run, run + 1)) return;
    g_configPending.store(true);
    // Reads the answer in advance, for the check in UpdateStream
    if (!CanCaptureOwnWindows()) {
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
            HasWindowCapturePermission();
            g_permissionKnown.store(true);
        });
    }
    ScheduleCheck(run + 1);
}

// Waits only on the main thread. Another thread must not wait for it, since it can be waiting for that thread.
void StopBrowserBackend() {
    std::uint64_t run = g_run.load();
    if (run % 2 == 0 || !g_run.compare_exchange_strong(run, run + 1)) return;
    if (IsMainThread()) DestroyAll();
    else RunOnMainThread([] { if (!IsRunning()) DestroyAll(); });
}

bool BrowsersNeedCapturePermission() {
    return IsWindowCaptureAvailable() && !CanCaptureOwnWindows() && !HasWindowCapturePermission();
}

} // namespace platform
