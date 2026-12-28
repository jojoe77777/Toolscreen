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
#include <cstdint>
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
        image.bgra = m_pixels.data();
        image.width = m_width;
        image.height = m_height;
        image.drawn = true;
        image.minimized = false;
        image.hasAlpha = true;
        return platform::WindowCaptureResult::Captured;
    }

    void ForgetWindow() {
        m_stream.reset();
        m_ended.reset();
        m_failures = 0;
        m_pixels.clear();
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
    });
}

// Overlays only show a window here, see GetUiFeatures.
void GetForeignWindowContentOffset(ForeignWindowId, int& x, int& y) {
    x = 0;
    y = 0;
}
void NotifyForeignWindowFocus(ForeignWindowId, bool) {}
bool ForwardMouseToWindow(ForeignWindowId, const InputEvent&, int, int) { return false; }
bool ForwardScrollToWindow(ForeignWindowId, const InputEvent&, const ScreenPoint*) { return false; }
bool ForwardKeyToWindow(ForeignWindowId, const InputEvent&) { return false; }

} // namespace platform
