#include "platform/macos/cocoa.h"

#include "platform/window_capture.h"

#include "gui/gui.h"
#include "platform/macos/guard.h"
#include "platform/macos/main_thread.h"
#include "platform/macos/tracked_window.h"
#include "platform/macos/window_stream.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <dlfcn.h>
#include <libproc.h>
#include <mutex>
#include <optional>
#include <string_view>
#include <unistd.h>
#include <unordered_map>
#include <utility>

namespace {

using namespace platform::macos;
using Clock = std::chrono::steady_clock;

dispatch_queue_t GetServiceQueue() {
    static const dispatch_queue_t queue =
        dispatch_queue_create("toolscreen.window-list", DISPATCH_QUEUE_SERIAL_WITH_AUTORELEASE_POOL);
    return queue;
}

// --- Permissions ---

// The answer comes from another process, so it is read on a queue and kept.
class CachedAccess {
  public:
    explicit CachedAccess(bool (*query)()) : m_query(query) {}

    // On the main thread, unknown counts as granted, so that no warning flashes up before the first answer. Other threads
    // wait for that answer: a capture without the permission would open macOS's question over the game.
    bool IsGranted() {
        if (!m_known.load(std::memory_order_acquire) && !IsMainThread()) Read();
        const std::int64_t now = Clock::now().time_since_epoch() / std::chrono::milliseconds(1);
        std::int64_t next = m_nextQueryMs.load(std::memory_order_relaxed);
        if (now >= next && m_nextQueryMs.compare_exchange_strong(next, now + 2000)) {
            dispatch_async(GetServiceQueue(), ^{ Read(); });
        }
        return m_granted.load(std::memory_order_acquire);
    }

  private:
    void Read() {
        m_granted.store(m_query(), std::memory_order_release);
        m_known.store(true, std::memory_order_release);
    }

    bool (*const m_query)();
    std::atomic<bool> m_granted{ true };
    std::atomic<bool> m_known{ false };
    std::atomic<std::int64_t> m_nextQueryMs{ 0 };
};

CachedAccess g_captureAccess{ CGPreflightScreenCaptureAccess };
CachedAccess g_postEventAccess{ CGPreflightPostEventAccess };

// macOS shows its question only once. After that the player has to use the system settings.
void RequestAccess(bool (*preflight)(), bool (*request)(), std::atomic<bool>& asked, const char* what, NSString* settingsPage) {
    if (preflight()) return;
    const bool askedBefore = asked.exchange(true);
    Log(std::string("[WindowOverlay] Asking macOS for the ") + what + " permission");
    if (request() || !askedBefore) return;
    RunOnMainThread([settingsPage] {
        NSURL* url = [NSURL URLWithString:[@"x-apple.systempreferences:com.apple.preference.security?" stringByAppendingString:settingsPage]];
        [NSWorkspace.sharedWorkspace openURL:url];
    });
}

void RequestPostEventAccess() {
    dispatch_async(GetServiceQueue(), ^{
        static std::atomic<bool> asked{ false };
        RequestAccess(CGPreflightPostEventAccess, CGRequestPostEventAccess, asked, "Accessibility", @"Privacy_Accessibility");
    });
}

bool IsInteractionConfigured() {
    const auto config = GetConfigSnapshot();
    return config && std::any_of(config->windowOverlays.begin(), config->windowOverlays.end(),
                                 [](const WindowOverlayConfig& overlay) { return overlay.enableInteraction; });
}

// --- Windows ---

struct ListedWindow {
    CGWindowID id = 0;
    pid_t pid = 0;
    CGRect bounds = CGRectZero; // Points from the top left corner of the main display
    bool usable = false;        // An ordinary window that can be seen
    bool onScreen = false;      // False on another Space too
    std::string title;
    std::string bundleId;
    std::string executable;
};
using WindowList = std::vector<ListedWindow>;

std::string ToString(NSString* text) {
    const char* utf8 = text.UTF8String;
    return utf8 ? utf8 : "";
}

std::string ReadExecutableName(pid_t pid, NSString* ownerName) {
    char path[PROC_PIDPATHINFO_MAXSIZE] = {};
    if (proc_pidpath(pid, path, sizeof(path)) <= 0) return ToString(ownerName);
    const std::string_view text = path;
    return std::string(text.substr(text.find_last_of('/') + 1));
}

std::shared_ptr<const WindowList> ReadWindowList(const WindowList* previous) {
    auto result = std::make_shared<WindowList>();
    @autoreleasepool {
        const std::int64_t dockLevel = CGWindowLevelForKey(kCGDockWindowLevelKey);
        NSArray* windows = CFBridgingRelease(
            CGWindowListCopyWindowInfo(kCGWindowListOptionAll | kCGWindowListExcludeDesktopElements, kCGNullWindowID));
        struct Program {
            std::string bundleId, executable;
        };
        std::unordered_map<pid_t, Program> programs;
        if (previous) {
            // A process id is not used again while one of its windows stays.
            std::unordered_map<CGWindowID, const ListedWindow*> known;
            for (const ListedWindow& window : *previous) known.emplace(window.id, &window);
            for (NSDictionary* info in windows) {
                const auto old = known.find([info[(__bridge id)kCGWindowNumber] unsignedIntValue]);
                const pid_t pid = [info[(__bridge id)kCGWindowOwnerPID] intValue];
                if (old != known.end() && old->second->pid == pid && old->second->usable) {
                    programs.emplace(pid, Program{ old->second->bundleId, old->second->executable });
                }
            }
        }

        result->reserve(windows.count);
        for (NSDictionary* info in windows) {
            ListedWindow window;
            window.id = [info[(__bridge id)kCGWindowNumber] unsignedIntValue];
            window.pid = [info[(__bridge id)kCGWindowOwnerPID] intValue];
            window.onScreen = [info[(__bridge id)kCGWindowIsOnscreen] boolValue];
            NSDictionary* bounds = info[(__bridge id)kCGWindowBounds];
            if (!bounds || !CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)bounds, &window.bounds)) continue;
            // Windows that stay on top, such as Ninjabrain Bot, are above level 0. The Dock and the menu bar come after them.
            const int level = [info[(__bridge id)kCGWindowLayer] intValue];
            window.usable = level >= 0 && level < dockLevel && [info[(__bridge id)kCGWindowAlpha] doubleValue] > 0.0 &&
                            window.bounds.size.width > 1.0 && window.bounds.size.height > 1.0;
            if (window.usable) {
                window.title = ToString(info[(__bridge id)kCGWindowName]);
                auto program = programs.find(window.pid);
                if (program == programs.end()) {
                    NSRunningApplication* application = [NSRunningApplication runningApplicationWithProcessIdentifier:window.pid];
                    program = programs
                                  .emplace(window.pid, Program{ ToString(application.bundleIdentifier),
                                                                ReadExecutableName(window.pid, info[(__bridge id)kCGWindowOwnerName]) })
                                  .first;
                }
                window.bundleId = program->second.bundleId;
                window.executable = program->second.executable;
            }
            result->push_back(std::move(window));
        }
    }
    // The system lists windows of other Spaces and minimised ones in no useful order.
    std::stable_partition(result->begin(), result->end(), [](const ListedWindow& window) { return window.onScreen; });
    return result;
}

std::mutex g_windowListMutex; // Not held while the system is asked
std::shared_ptr<const WindowList> g_windowList = std::make_shared<const WindowList>();
Clock::time_point g_windowListTime;
std::mutex g_windowListReadMutex;

std::shared_ptr<const WindowList> GetPublishedWindowList(bool& fresh) {
    const std::lock_guard lock(g_windowListMutex);
    fresh = Clock::now() - g_windowListTime < std::chrono::milliseconds(200);
    return g_windowList;
}

std::shared_ptr<const WindowList> RefreshWindowList() {
    const std::lock_guard readLock(g_windowListReadMutex);
    bool fresh = false;
    const auto previous = GetPublishedWindowList(fresh);
    if (fresh) return previous;
    auto list = ReadWindowList(previous.get());
    const std::lock_guard lock(g_windowListMutex);
    g_windowList = list;
    g_windowListTime = Clock::now();
    return list;
}

// Does not wait for the window server: returns the last list, and when that is older than 200 ms, a new one is on its way.
std::shared_ptr<const WindowList> GetLastWindowList() {
    bool fresh = false;
    auto list = GetPublishedWindowList(fresh);
    // Before the game has a window, AppKit is not running yet and must not be started from here.
    if (fresh || !IsAnyWindowVisible()) return list;
    static std::atomic<bool> queued{ false };
    if (!queued.exchange(true)) {
        dispatch_async(GetServiceQueue(), ^{
            RunNoThrowObjC("window list", [] { RefreshWindowList(); });
            queued.store(false);
        });
    }
    return list;
}

// At most 200 ms old, except on the main thread, which does not wait.
std::shared_ptr<const WindowList> GetWindowList() {
    if (IsMainThread() || !IsAnyWindowVisible()) return GetLastWindowList();
    return RefreshWindowList();
}

std::optional<ListedWindow> FindWindow(platform::ForeignWindowId id, const std::shared_ptr<const WindowList>& list = GetWindowList()) {
    if (id == platform::kNoForeignWindow) return std::nullopt;
    const auto window = std::find_if(list->begin(), list->end(), [id](const ListedWindow& entry) { return entry.id == id; });
    return window != list->end() ? std::optional(*window) : std::nullopt;
}

bool IsSystemHelper(const ListedWindow& window) {
    static constexpr std::string_view kHelpers[] = {
        "com.apple.dock",           "com.apple.controlcenter", "com.apple.notificationcenterui",
        "com.apple.systemuiserver", "com.apple.WindowManager", "com.apple.Spotlight",
        "com.apple.loginwindow",    "com.apple.wallpaper.agent",
    };
    return std::find(std::begin(kHelpers), std::end(kHelpers), window.bundleId) != std::end(kHelpers) ||
           window.executable == "WindowServer" || window.executable == "Window Server";
}

// --- Capture ---

// The pixels of the last picture of each captured window. Input needs them to get back to points.
std::mutex g_captureSizeMutex;
std::unordered_map<CGWindowID, std::pair<int, int>> g_captureSizes;

struct CapturedFrame {
    std::mutex mutex;
    std::vector<unsigned char> pixels;
    int width = 0;
    int height = 0;
    bool fresh = false;
};

class StreamWindowCapturer final : public platform::WindowCapturer {
  public:
    ~StreamWindowCapturer() override { ForgetWindow(); }

    platform::WindowCaptureResult Capture(platform::ForeignWindowId id, const platform::WindowCaptureOptions& options,
                                          platform::WindowCaptureImage& image) override {
        using enum platform::WindowCaptureResult;
        const std::optional<ListedWindow> window = FindWindow(id);
        if (!window || !window->usable) return NotShown;
        if (!platform::HasWindowCapturePermission()) {
            m_stream.reset();
            return PermissionDenied;
        }

        if (window->id != m_window) {
            ForgetWindow();
            m_window = window->id;
        }
        const auto now = Clock::now();
        const WindowStreamSettings settings{ .fps = std::max(1, options.fps) };
        if (!m_stream) {
            if (m_ended && now < m_retryTime && CGSizeEqualToSize(m_endedSize, window->bounds.size)) return FillResult(*m_ended, image);
            Start(settings, now);
            return HasPicture() ? Unchanged : Pending;
        }
        if (settings != m_settings) {
            m_settings = settings;
            m_stream->SetSettings(settings);
        }

        const WindowStreamState state = m_stream->GetState();
        switch (state) {
        case WindowStreamState::TooLarge:
            m_stream->GetWindowSize(m_width, m_height);
            return End(TooLarge, std::chrono::hours(1), *window, now, image);
        case WindowStreamState::Denied:
            // A capture that the player ended must not come back by itself.
            return End(PermissionDenied, std::chrono::hours(1), *window, now, image);
        case WindowStreamState::Failed:
            m_failures = std::min(m_failures + 1, 5);
            return End(Failed, std::chrono::seconds(1 << m_failures), *window, now, image);
        case WindowStreamState::Starting:
        case WindowStreamState::Running:
        case WindowStreamState::Hidden:
            break;
        }

        if (TakeFrame()) {
            m_ended.reset();
            m_failures = 0;
            return Deliver(now, image);
        }
        if (state == WindowStreamState::Hidden) return NotShown;
        if (!HasPicture()) return !window->onScreen && now - m_startTime > std::chrono::seconds(3) ? NotShown : Pending;
        // The colour keys can change while the window stays the same, so the same picture goes out again now and then.
        if (now - m_deliveredTime >= std::chrono::milliseconds(500)) return Deliver(now, image);
        return Unchanged;
    }

    // Showing the overlays again is a new try, also after the player ended the capture in the menu bar.
    void Suspend() override {
        m_stream.reset();
        m_ended.reset();
        m_failures = 0;
    }

  private:
    bool HasPicture() const { return !m_pixels.empty(); }

    void Start(const WindowStreamSettings& settings, Clock::time_point now) {
        m_settings = settings;
        m_startTime = now;
        m_frame = std::make_shared<CapturedFrame>();
        m_stream = std::make_unique<WindowStream>(m_window, false, settings, [target = m_frame](const WindowStreamFrame& frame) {
            const std::lock_guard lock(target->mutex);
            target->pixels.resize(static_cast<std::size_t>(frame.width) * static_cast<std::size_t>(frame.height) * 4);
            CopyStraightAlpha(frame, PixelOrder::Bgra, PixelOrder::Bgra, false, target->pixels.data());
            target->width = frame.width;
            target->height = frame.height;
            target->fresh = true;
        });
    }

    platform::WindowCaptureResult End(platform::WindowCaptureResult result, Clock::duration pause, const ListedWindow& window,
                                      Clock::time_point now, platform::WindowCaptureImage& image) {
        m_stream.reset();
        m_ended = result;
        m_retryTime = now + pause;
        m_endedSize = window.bounds.size;
        return FillResult(result, image);
    }

    platform::WindowCaptureResult FillResult(platform::WindowCaptureResult result, platform::WindowCaptureImage& image) const {
        if (result == platform::WindowCaptureResult::TooLarge) {
            image.width = m_width;
            image.height = m_height;
        }
        return result;
    }

    bool TakeFrame() {
        const std::lock_guard lock(m_frame->mutex);
        if (!m_frame->fresh) return false;
        m_frame->fresh = false;
        m_pixels.swap(m_frame->pixels);
        m_width = m_frame->width;
        m_height = m_frame->height;
        return true;
    }

    platform::WindowCaptureResult Deliver(Clock::time_point now, platform::WindowCaptureImage& image) {
        m_deliveredTime = now;
        RememberCaptureSize(); // Another overlay of the same window can have removed it
        image.bgra = m_pixels.data();
        image.width = m_width;
        image.height = m_height;
        image.drawn = true;
        image.minimized = false;
        image.hasAlpha = true;
        return platform::WindowCaptureResult::Captured;
    }

    void RememberCaptureSize() const {
        const std::lock_guard lock(g_captureSizeMutex);
        g_captureSizes[m_window] = { m_width, m_height };
    }

    void ForgetWindow() {
        m_stream.reset();
        m_ended.reset();
        m_failures = 0;
        m_pixels.clear();
        if (m_window == 0) return;
        const std::lock_guard lock(g_captureSizeMutex);
        g_captureSizes.erase(m_window);
        m_window = 0;
    }

    CGWindowID m_window = 0;
    WindowStreamSettings m_settings;
    std::unique_ptr<WindowStream> m_stream;
    std::shared_ptr<CapturedFrame> m_frame;
    std::vector<unsigned char> m_pixels;
    int m_width = 0;
    int m_height = 0;
    Clock::time_point m_startTime;
    Clock::time_point m_deliveredTime;
    // Why the last stream ended. It starts again after a pause or when the window has another size.
    std::optional<platform::WindowCaptureResult> m_ended;
    Clock::time_point m_retryTime;
    int m_failures = 0;
    CGSize m_endedSize = CGSizeZero;
};

// --- Input. Main thread only ---

bool CanForwardInput() {
    if (!IsMainThread()) return false;
    if (g_postEventAccess.IsGranted()) return true;
    static bool logged = false;
    if (!std::exchange(logged, true)) {
        Log("[WindowOverlay] macOS blocks input for other programs. Allow the launcher under Privacy & Security > Accessibility.");
    }
    return false;
}

struct EventReleaser {
    void operator()(CGEventRef event) const { CFRelease(event); }
};
using EventPtr = std::unique_ptr<std::remove_pointer_t<CGEventRef>, EventReleaser>;

CGEventSourceRef GetEventSource() {
    static const CGEventSourceRef source = CGEventSourceCreate(kCGEventSourceStatePrivate);
    return source;
}

void SetModifiers(CGEventRef event, const InputModifiers& modifiers) {
    constexpr std::uint64_t kModifierMask = kCGEventFlagMaskAlphaShift | kCGEventFlagMaskShift | kCGEventFlagMaskControl |
                                            kCGEventFlagMaskAlternate | kCGEventFlagMaskCommand;
    std::uint64_t flags = static_cast<std::uint64_t>(CGEventGetFlags(event)) & ~kModifierMask;
    if (modifiers.capsLock) flags |= kCGEventFlagMaskAlphaShift;
    if (modifiers.shift) flags |= kCGEventFlagMaskShift;
    if (modifiers.control) flags |= kCGEventFlagMaskControl;
    if (modifiers.alt) flags |= kCGEventFlagMaskAlternate;
    if (modifiers.super) flags |= kCGEventFlagMaskCommand;
    CGEventSetFlags(event, static_cast<CGEventFlags>(flags));
}

// The position in the window in points, from its top left corner
CGPoint ToWindowPoint(const ListedWindow& window, int contentX, int contentY) {
    std::pair<int, int> size{ 0, 0 };
    {
        const std::lock_guard lock(g_captureSizeMutex);
        const auto found = g_captureSizes.find(window.id);
        if (found != g_captureSizes.end()) size = found->second;
    }
    const double scaleX = size.first > 0 ? window.bounds.size.width / size.first : 1.0;
    const double scaleY = size.second > 0 ? window.bounds.size.height / size.second : 1.0;
    return CGPointMake((contentX + 0.5) * scaleX, (contentY + 0.5) * scaleY);
}

void AimAtWindow(CGEventRef event, const ListedWindow& window, CGPoint point) {
    // The window server fills these in for real events. Without them the program looks for the window under the real cursor.
    constexpr auto kEventWindowNumber = static_cast<CGEventField>(51); // Not in the headers. -[NSEvent windowNumber]
    using SetWindowLocationFn = void (*)(CGEventRef, CGPoint);
    static const auto setWindowLocation = reinterpret_cast<SetWindowLocationFn>(dlsym(RTLD_DEFAULT, "CGEventSetWindowLocation"));

    CGEventSetLocation(event, CGPointMake(window.bounds.origin.x + point.x, window.bounds.origin.y + point.y));
    if (setWindowLocation) setWindowLocation(event, point);
    CGEventSetIntegerValueField(event, kEventWindowNumber, window.id);
    CGEventSetIntegerValueField(event, kCGMouseEventWindowUnderMousePointer, window.id);
    CGEventSetIntegerValueField(event, kCGMouseEventWindowUnderMousePointerThatCanHandleThisEvent, window.id);
}

std::optional<int> GetButtonNumber(KeyCode key) {
    switch (key) {
    case Key::MouseLeft:
        return 0;
    case Key::MouseRight:
        return 1;
    case Key::MouseMiddle:
        return 2;
    case Key::MouseX1:
        return 3;
    case Key::MouseX2:
        return 4;
    default:
        return std::nullopt;
    }
}

struct ForwardedMouse {
    CGWindowID window = 0;
    unsigned heldButtons = 0;
    int lastButton = -1;
    CGPoint lastPoint = CGPointZero;
    Clock::time_point lastPress;
    std::int64_t clickCount = 0;
};

ForwardedMouse& GetForwardedMouse(CGWindowID window) {
    static ForwardedMouse mouse;
    if (mouse.window != window) mouse = { .window = window };
    return mouse;
}

std::int64_t CountClick(ForwardedMouse& mouse, int button, CGPoint point) {
    const auto now = Clock::now();
    const bool again = button == mouse.lastButton && now - mouse.lastPress <= std::chrono::duration<double>(NSEvent.doubleClickInterval) &&
                       std::hypot(point.x - mouse.lastPoint.x, point.y - mouse.lastPoint.y) <= 5.0;
    mouse.clickCount = again ? mouse.clickCount + 1 : 1;
    mouse.lastButton = button;
    mouse.lastPoint = point;
    mouse.lastPress = now;
    return mouse.clickCount;
}

// Tells a program that it became active or inactive. For the rest of the system, nothing changes.
void PostActivation(pid_t pid, CGWindowID window, bool active) {
    NSEvent* event = [NSEvent otherEventWithType:NSEventTypeAppKitDefined
                                        location:NSZeroPoint
                                   modifierFlags:0
                                       timestamp:NSProcessInfo.processInfo.systemUptime
                                    windowNumber:static_cast<NSInteger>(window)
                                         context:nil
                                         subtype:active ? NSEventSubtypeApplicationActivated : NSEventSubtypeApplicationDeactivated
                                           data1:0
                                           data2:0];
    if (event.CGEvent) CGEventPostToPid(pid, event.CGEvent);
}

// A click outside of its content gives a window the keyboard and presses nothing.
void PostClickOutside(const ListedWindow& window) {
    for (const CGEventType type : { kCGEventLeftMouseDown, kCGEventLeftMouseUp }) {
        const EventPtr posted(CGEventCreateMouseEvent(GetEventSource(), type, CGPointZero, kCGMouseButtonLeft));
        if (!posted) return;
        AimAtWindow(posted.get(), window, CGPointMake(-1.0, -1.0));
        CGEventPostToPid(window.pid, posted.get());
    }
}

std::uint64_t g_focusChanges = 0; // Main thread only

// The event that AppKit is handing to the game right now, if it fits.
NSEvent* GetCurrentKeyEvent(const InputEvent& event) {
    if (event.fromToolscreen) return nil;
    NSEvent* current = NSApp.currentEvent;
    switch (current.type) {
    case NSEventTypeKeyDown:
        return event.type == InputEventType::KeyDown && event.repeat == static_cast<bool>(current.isARepeat) ? current : nil;
    case NSEventTypeKeyUp:
        return event.type == InputEventType::KeyUp ? current : nil;
    case NSEventTypeFlagsChanged:
        return current;
    default:
        return nil;
    }
}

} // namespace

namespace platform {

void VisitForeignWindows(const ForeignWindowVisitor& visit) {
    const auto list = GetWindowList();
    for (const ListedWindow& window : *list) {
        if (window.usable && window.pid != getpid() && !visit(window.id, window.title, window.bundleId)) return;
    }
}

std::vector<ForeignWindowInfo> ListSelectableWindows() {
    std::vector<ForeignWindowInfo> result;
    const auto list = GetWindowList();
    for (const ListedWindow& window : *list) {
        if (!window.usable || window.pid == getpid() || window.title.empty() || IsSystemHelper(window)) continue;
        result.push_back({ .id = window.id, .title = window.title, .className = window.bundleId, .executableName = window.executable });
    }
    return result;
}

std::string GetForeignWindowExecutable(ForeignWindowId id) {
    const auto window = FindWindow(id);
    return window ? window->executable : std::string();
}

// Callers hold the overlay cache lock, which the renderer waits for.
bool IsForeignWindowAlive(ForeignWindowId id) { return FindWindow(id, GetLastWindowList()).has_value(); }

bool IsForeignWindowShown(ForeignWindowId id) {
    const auto window = FindWindow(id);
    return window && window->usable;
}

bool IsForeignWindowOfThisProcess(ForeignWindowId id) {
    const auto window = FindWindow(id);
    return window && window->pid == getpid();
}

std::string ToLegacyText(const std::string& utf8) { return utf8; }

std::unique_ptr<WindowCapturer> CreateWindowCapturer() { return std::make_unique<StreamWindowCapturer>(); }

bool HasWindowCapturePermission() { return g_captureAccess.IsGranted(); }

void RequestWindowCapturePermission() {
    dispatch_async(GetServiceQueue(), ^{
        static std::atomic<bool> asked{ false };
        RequestAccess(CGPreflightScreenCaptureAccess, CGRequestScreenCaptureAccess, asked, "Screen Recording", @"Privacy_ScreenCapture");
        if (CGPreflightScreenCaptureAccess() && IsInteractionConfigured()) RequestPostEventAccess();
    });
}

bool HasWindowInputPermission() { return g_postEventAccess.IsGranted(); }

void RequestWindowInputPermission() { RequestPostEventAccess(); }

// The picture starts at the corner of the window, and forwarded positions count from there too.
void GetForeignWindowContentOffset(ForeignWindowId, int& x, int& y) {
    x = 0;
    y = 0;
}

// Most windows ignore clicks while their program is inactive. Making it active would take the keyboard from the game, so it only gets
// told that it is. It stays behind the game.
void NotifyForeignWindowFocus(ForeignWindowId id, bool focused) {
    if (!IsMainThread()) {
        RunOnMainThread([id, focused] { NotifyForeignWindowFocus(id, focused); });
        return;
    }
    const std::uint64_t change = ++g_focusChanges;
    if (!CanForwardInput()) return;
    const auto window = FindWindow(id);
    if (!window || window->pid == getpid()) return;
    if (focused) {
        PostActivation(window->pid, window->id, true);
        PostClickOutside(*window);
        return;
    }
    // The player can have switched to that program, and then it has to stay active. The system needs a moment to know that.
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSApp.active ? 0 : 300 * static_cast<std::int64_t>(NSEC_PER_MSEC)), dispatch_get_main_queue(), ^{
        if (change != g_focusChanges || NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier == window->pid) return;
        PostActivation(window->pid, window->id, false);
    });
}

bool ForwardMouseToWindow(ForeignWindowId id, const InputEvent& event, int contentX, int contentY) {
    if (event.type == InputEventType::Scroll) {
        const ScreenPoint position{ contentX, contentY };
        return ForwardScrollToWindow(id, event, &position);
    }
    if (!CanForwardInput()) return false;
    const auto window = FindWindow(id);
    if (!window || window->pid == getpid()) return false;

    ForwardedMouse& mouse = GetForwardedMouse(window->id);
    const CGPoint point = ToWindowPoint(*window, contentX, contentY);
    CGEventType type = kCGEventMouseMoved;
    int button = 0;
    std::int64_t clickCount = 0;
    if (event.type == InputEventType::MouseMove) {
        if (mouse.heldButtons != 0) {
            while (!(mouse.heldButtons & 1u << button)) ++button;
            type = button == 0 ? kCGEventLeftMouseDragged : button == 1 ? kCGEventRightMouseDragged : kCGEventOtherMouseDragged;
            clickCount = mouse.clickCount;
        }
    } else if (event.type == InputEventType::MouseDown || event.type == InputEventType::MouseUp) {
        const auto number = GetButtonNumber(event.key);
        if (!number) return false;
        button = *number;
        const unsigned mask = 1u << button;
        if (event.type == InputEventType::MouseDown) {
            type = button == 0 ? kCGEventLeftMouseDown : button == 1 ? kCGEventRightMouseDown : kCGEventOtherMouseDown;
            mouse.heldButtons |= mask;
            clickCount = CountClick(mouse, button, point);
        } else {
            if (!(mouse.heldButtons & mask)) return false; // The program did not get the press
            type = button == 0 ? kCGEventLeftMouseUp : button == 1 ? kCGEventRightMouseUp : kCGEventOtherMouseUp;
            mouse.heldButtons &= ~mask;
            clickCount = mouse.clickCount;
        }
    } else {
        return false;
    }

    const EventPtr posted(CGEventCreateMouseEvent(GetEventSource(), type, CGPointZero, static_cast<CGMouseButton>(button)));
    if (!posted) return false;
    AimAtWindow(posted.get(), *window, point);
    SetModifiers(posted.get(), event.modifiers);
    if (clickCount > 0) CGEventSetIntegerValueField(posted.get(), kCGMouseEventClickState, clickCount);
    CGEventPostToPid(window->pid, posted.get());
    return true;
}

bool ForwardScrollToWindow(ForeignWindowId id, const InputEvent& event, const ScreenPoint* contentPosition) {
    if (!CanForwardInput()) return false;
    const auto window = FindWindow(id);
    if (!window || window->pid == getpid()) return false;

    // The original has the exact distance and the phases of a trackpad gesture.
    EventPtr posted;
    NSEvent* current = event.fromToolscreen ? nil : NSApp.currentEvent;
    if (current.type == NSEventTypeScrollWheel && current.CGEvent) posted.reset(CGEventCreateCopy(current.CGEvent));
    if (!posted) {
        constexpr float kPixelsPerNotch = 10.0f; // What macOS counts as one line
        const auto toPixels = [](float notches) {
            const long pixels = std::lround(notches * kPixelsPerNotch);
            return static_cast<std::int32_t>(pixels != 0 || notches == 0.0f ? pixels : notches > 0.0f ? 1 : -1);
        };
        // The system counts to the left.
        posted.reset(CGEventCreateScrollWheelEvent2(GetEventSource(), kCGScrollEventUnitPixel, 2, toPixels(event.scrollY),
                                                    toPixels(-event.scrollX), 0));
    }
    if (!posted) return false;
    AimAtWindow(posted.get(), *window,
                contentPosition ? ToWindowPoint(*window, contentPosition->x, contentPosition->y)
                                : CGPointMake(window->bounds.size.width / 2.0, window->bounds.size.height / 2.0));
    SetModifiers(posted.get(), event.modifiers);
    CGEventPostToPid(window->pid, posted.get());
    return true;
}

bool ForwardKeyToWindow(ForeignWindowId id, const InputEvent& event) {
    if (event.type == InputEventType::Text) return true; // The program makes the text out of the key itself
    if (event.type != InputEventType::KeyDown && event.type != InputEventType::KeyUp) return false;
    if (!CanForwardInput()) return false;
    const auto window = FindWindow(id);
    if (!window || window->pid == getpid()) return false;

    // Repeats that Toolscreen makes and releases at a loss of focus have no event of their own.
    static std::unordered_map<KeyCode, CGKeyCode> usedKeyCodes;
    if (NSEvent* current = GetCurrentKeyEvent(event)) usedKeyCodes[event.key] = current.keyCode;
    const auto keyCode = usedKeyCodes.find(event.key);
    if (keyCode == usedKeyCodes.end()) return false;

    const EventPtr posted(CGEventCreateKeyboardEvent(GetEventSource(), keyCode->second, event.type == InputEventType::KeyDown));
    if (!posted) return false;
    SetModifiers(posted.get(), event.modifiers);
    if (event.repeat) CGEventSetIntegerValueField(posted.get(), kCGKeyboardEventAutorepeat, 1);
    // macOS hands it to the window of that program which had the keyboard last.
    CGEventPostToPid(window->pid, posted.get());
    return true;
}

} // namespace platform
