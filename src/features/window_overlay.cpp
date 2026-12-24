#include "window_overlay.h"
#include "config/config_toml.h"
#include "gui/gui.h"
#include "common/profiler.h"
#include "render/render.h"
#include "common/utils.h"
#include <GL/wglew.h>
#include <algorithm>
#include <cmath>
#include <dwmapi.h>
#include <iostream>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <tuple>

#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "msimg32.lib")

#ifndef DWMWA_CLOAKED
#define DWMWA_CLOAKED 14
#endif

// Global variables for window overlay cache and thread management
std::map<std::string, std::shared_ptr<WindowOverlayCacheEntry>> g_windowOverlayCache;
std::mutex g_windowOverlayCacheMutex;

std::atomic<bool> g_stopWindowCaptureThread{ false };
std::thread& g_windowCaptureThread = *new std::thread; // never destroyed, see g_monitorThread

// Global window list cache for GUI (prevents UI blocking from expensive window enumeration)
std::atomic<std::vector<WindowInfo>*> g_windowListCache{ nullptr };
std::mutex g_windowListCacheMutex;
std::chrono::steady_clock::time_point g_lastWindowListUpdate;

// Deferred overlay reload queue (for GUI thread to request reloads without blocking)
struct DeferredOverlayReload {
    std::string overlayId;
    WindowOverlayConfig config;
};
std::vector<DeferredOverlayReload> g_deferredOverlayReloads;
std::mutex g_deferredOverlayReloadsMutex;

constexpr size_t kMaxWindowCaptureBytes = 100 * 1024 * 1024;
constexpr auto kWindowCapturePassInterval = std::chrono::milliseconds(16);
constexpr auto kMinWindowCapturePause = std::chrono::milliseconds(4);

WindowOverlayCacheEntry::~WindowOverlayCacheEntry() {
    if (hBitmap) {
        DeleteObject(hBitmap);
        hBitmap = NULL;
    }
    if (hdcMem) {
        DeleteDC(hdcMem);
        hdcMem = NULL;
    }
    if (pixelData) {
        delete[] pixelData;
        pixelData = nullptr;
    }
    // Note: OpenGL texture cleanup should be done on the OpenGL thread
}

std::string GetExecutableNameFromWindow(HWND hwnd);

static std::string GetWindowTitleUtf8(HWND hwnd) {
    wchar_t title[256] = {};
    return WideToUtf8(std::wstring(title, GetWindowTextW(hwnd, title, static_cast<int>(std::size(title)))));
}

static std::string GetWindowClassUtf8(HWND hwnd) {
    wchar_t className[256] = {};
    return WideToUtf8(std::wstring(className, GetClassNameW(hwnd, className, static_cast<int>(std::size(className)))));
}

// Older versions read window text in the ANSI code page and wrote those bytes to config.toml as if they were UTF-8.
// Returns what such a config holds for this text after it was saved and loaded.
static std::string GetLegacySavedWindowText(const std::string& text) {
    if (std::all_of(text.begin(), text.end(), [](unsigned char c) { return c < 0x80; })) { return text; }

    const std::wstring wide = Utf8ToWide(text);
    const int size = WideCharToMultiByte(CP_ACP, 0, wide.data(), static_cast<int>(wide.size()), NULL, 0, NULL, NULL);
    std::string ansi((std::max)(0, size), '\0');
    WideCharToMultiByte(CP_ACP, 0, wide.data(), static_cast<int>(wide.size()), ansi.data(), size, NULL, NULL);

    try {
        toml::table saved;
        saved.insert("text", ansi);
        std::ostringstream out;
        out << saved;
        const toml::table loaded = toml::parse(out.str());
        return loaded["text"].value_or(ansi);
    } catch (const std::exception&) { return ansi; }
}

bool MatchesSavedWindowText(const std::string& savedText, const std::string& currentText) {
    return !savedText.empty() && (savedText == currentText || savedText == GetLegacySavedWindowText(currentText));
}

HWND FindWindowByTitleAndClass(const std::string& title, const std::string& className, const std::string& executableName = "",
                               const std::string& matchPriority = "title") {
    struct EnumData {
        std::string targetTitle;
        std::string targetClass;
        std::string targetExecutable;
        std::string matchPriority;
        HWND exactMatch = nullptr;
        HWND legacyTitleMatch = nullptr;
        HWND classMatch = nullptr;
        HWND executableMatch = nullptr;
    };

    EnumData data{ title, className, executableName, matchPriority };

    EnumWindows(
        [](HWND hwnd, LPARAM lParam) -> BOOL {
            EnumData* data = reinterpret_cast<EnumData*>(lParam);

            HWND gameHwnd = g_minecraftHwnd.load(std::memory_order_relaxed);
            if (gameHwnd && hwnd == gameHwnd) { return TRUE; }
            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            if (pid != 0 && pid == GetCurrentProcessId()) { return TRUE; }

            // Skip invisible windows
            if (!IsWindowVisible(hwnd)) { return TRUE; }

            std::string title = GetWindowTitleUtf8(hwnd);
            std::string className = GetWindowClassUtf8(hwnd);

            bool titleMatch = !data->targetTitle.empty() && title == data->targetTitle;

            bool classMatch = MatchesSavedWindowText(data->targetClass, className);

            bool executableMatch = data->matchPriority == "title_executable" &&
                                   MatchesSavedWindowText(data->targetExecutable, GetExecutableNameFromWindow(hwnd));

            if (titleMatch) {
                data->exactMatch = hwnd;
                return FALSE;
            }

            if (data->legacyTitleMatch == NULL && MatchesSavedWindowText(data->targetTitle, title)) { data->legacyTitleMatch = hwnd; }

            if (classMatch && data->classMatch == NULL) { data->classMatch = hwnd; }

            if (executableMatch && data->executableMatch == NULL) { data->executableMatch = hwnd; }

            return TRUE;
        },
        reinterpret_cast<LPARAM>(&data));

    if (data.exactMatch) { return data.exactMatch; }

    if (data.legacyTitleMatch) { return data.legacyTitleMatch; }

    if (matchPriority == "title_class" && data.classMatch) { return data.classMatch; }

    if (matchPriority == "title_executable" && data.executableMatch) { return data.executableMatch; }

    return NULL;
}

std::atomic<bool> g_windowOverlaysInitialized{ false };

static void ForceWindowOverlayRedraw(HWND targetHwnd) {
    if (!targetHwnd || !IsWindow(targetHwnd)) { return; }

    InvalidateRect(targetHwnd, NULL, FALSE);
    RedrawWindow(targetHwnd, NULL, NULL, RDW_INVALIDATE | RDW_FRAME | RDW_ALLCHILDREN);

    constexpr UINT kForceUpdateMessageTimeoutMs = 16;
    SendMessageTimeoutW(targetHwnd, WM_PAINT, 0, 0, SMTO_ABORTIFHUNG | SMTO_NORMAL, kForceUpdateMessageTimeoutMs, nullptr);
    SendMessageTimeoutW(targetHwnd, WM_CAPTURECHANGED, 0, 0, SMTO_ABORTIFHUNG | SMTO_NORMAL, kForceUpdateMessageTimeoutMs, nullptr);
}

// NOTE: This is called from the window capture background thread
// to avoid blocking the render thread during expensive window searching
void InitializeWindowOverlays() {
    // Use config snapshot for thread-safe access (called from background thread)
    auto cfgSnap = GetConfigSnapshot();
    if (!cfgSnap) {
        Log("No config snapshot available for window overlay initialization, skipping");
        return;
    }

    if (cfgSnap->windowOverlays.empty()) {
        Log("No window overlays configured, skipping initialization");
        return;
    }

    for (const auto& config : cfgSnap->windowOverlays) {
        try {
            LoadWindowOverlay(config.name, config);
        } catch (const std::exception& e) { Log("Error loading window overlay '" + config.name + "': " + e.what()); } catch (...) {
            Log("Unknown error loading window overlay '" + config.name + "'");
        }
    }

    Log("Initialized " + std::to_string(cfgSnap->windowOverlays.size()) + " window overlays");
}

// Internal helper - updates entry without acquiring lock (caller must hold lock)
static void LoadWindowOverlay_Internal(const std::string& overlayId, const WindowOverlayConfig& config) {
    // Note: Caller must hold g_windowOverlayCacheMutex

    auto it = g_windowOverlayCache.find(overlayId);
    if (it != g_windowOverlayCache.end()) {
        auto& entry = it->second;

        bool windowChanged = (entry->windowTitle != config.windowTitle || entry->windowClass != config.windowClass ||
                              entry->executableName != config.executableName || entry->windowMatchPriority != config.windowMatchPriority);

        entry->windowTitle = config.windowTitle;
        entry->windowClass = config.windowClass;
        entry->executableName = config.executableName;
        entry->windowMatchPriority = config.windowMatchPriority;
        entry->fps.store(config.fps, std::memory_order_relaxed);
        entry->searchInterval.store(config.searchInterval, std::memory_order_relaxed);
        entry->needsUpdate.store(true, std::memory_order_relaxed);

        if (windowChanged) {
            entry->targetWindow.store(
                FindWindowByTitleAndClass(config.windowTitle, config.windowClass, config.executableName, config.windowMatchPriority),
                std::memory_order_relaxed);

            if (entry->targetWindow.load(std::memory_order_relaxed)) {
                Log("Updated target window for overlay '" + overlayId + "': " + config.windowTitle);
            } else {
                Log("Warning: Could not find target window for overlay '" + overlayId + "': " + config.windowTitle);
            }
        }

        return;
    }

    auto entry = std::make_shared<WindowOverlayCacheEntry>();
    entry->windowTitle = config.windowTitle;
    entry->windowClass = config.windowClass;
    entry->executableName = config.executableName;
    entry->windowMatchPriority = config.windowMatchPriority;
    entry->fps.store(config.fps, std::memory_order_relaxed);
    entry->searchInterval.store(config.searchInterval, std::memory_order_relaxed);
    entry->needsUpdate.store(true, std::memory_order_relaxed);

    entry->targetWindow.store(
        FindWindowByTitleAndClass(config.windowTitle, config.windowClass, config.executableName, config.windowMatchPriority),
        std::memory_order_relaxed);

    if (entry->targetWindow.load(std::memory_order_relaxed)) {
        Log("Found target window for overlay '" + overlayId + "': " + config.windowTitle);
    } else {
        Log("Warning: Could not find target window for overlay '" + overlayId + "': " + config.windowTitle);
    }

    g_windowOverlayCache[overlayId] = std::move(entry);
}

void LoadWindowOverlay(const std::string& overlayId, const WindowOverlayConfig& config) {
    std::lock_guard<std::mutex> lock(g_windowOverlayCacheMutex);
    LoadWindowOverlay_Internal(overlayId, config);
}

// Queue a deferred overlay reload (non-blocking, safe to call from GUI thread)
void QueueOverlayReload(const std::string& overlayId, const WindowOverlayConfig& config) {
    std::lock_guard<std::mutex> lock(g_deferredOverlayReloadsMutex);
    for (auto& pending : g_deferredOverlayReloads) {
        if (pending.overlayId == overlayId) {
            pending.config = config;
            return;
        }
    }
    g_deferredOverlayReloads.push_back({ overlayId, config });
}

// Makes the cache follow the config, so a profile switch takes effect without a restart. New entries have no target
// yet: UpdateAllWindowOverlays finds it without holding the cache lock.
void ReconcileWindowOverlays(const Config& config) {
    std::vector<GLuint> texturesToDelete;
    {
        std::lock_guard<std::mutex> lock(g_windowOverlayCacheMutex);

        for (auto it = g_windowOverlayCache.begin(); it != g_windowOverlayCache.end();) {
            const WindowOverlayConfig* overlay = FindWindowOverlayConfigIn(it->first, config);
            WindowOverlayCacheEntry* entry = it->second.get();
            if (overlay && entry && entry->windowTitle == overlay->windowTitle && entry->windowClass == overlay->windowClass &&
                entry->executableName == overlay->executableName && entry->windowMatchPriority == overlay->windowMatchPriority) {
                ++it;
                continue;
            }
            if (entry && entry->glTextureId != 0) {
                texturesToDelete.push_back(entry->glTextureId);
                entry->glTextureId = 0;
            }
            it = g_windowOverlayCache.erase(it);
        }

        for (const auto& overlay : config.windowOverlays) {
            auto& entry = g_windowOverlayCache[overlay.name];
            if (!entry) {
                entry = std::make_shared<WindowOverlayCacheEntry>();
                entry->windowTitle = overlay.windowTitle;
                entry->windowClass = overlay.windowClass;
                entry->executableName = overlay.executableName;
                entry->windowMatchPriority = overlay.windowMatchPriority;
            }
            entry->fps.store(overlay.fps, std::memory_order_relaxed);
            entry->searchInterval.store(overlay.searchInterval, std::memory_order_relaxed);
        }
    }

    // This runs on the capture thread, which has no GL context.
    if (!texturesToDelete.empty()) {
        std::lock_guard<std::mutex> lock(g_texturesToDeleteMutex);
        g_texturesToDelete.insert(g_texturesToDelete.end(), texturesToDelete.begin(), texturesToDelete.end());
        g_hasTexturesToDelete.store(true, std::memory_order_release);
    }
}

void UpdateAllWindowOverlays() {
    auto now = std::chrono::steady_clock::now();
    struct PendingWindowSearch {
        std::string overlayId;
        std::string windowTitle;
        std::string windowClass;
        std::string executableName;
        std::string windowMatchPriority;
    };
    std::vector<PendingWindowSearch> searchesToRun;

    {
        std::lock_guard<std::mutex> lock(g_windowOverlayCacheMutex);

        for (auto& [overlayId, entry] : g_windowOverlayCache) {
            HWND target = entry->targetWindow.load(std::memory_order_relaxed);
            if (target && !IsWindow(target)) {
                entry->targetWindow.store(NULL, std::memory_order_relaxed);
                target = NULL;
            }

            if (!target) {
                auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - entry->lastSearchTime);
                int interval = entry->searchInterval.load(std::memory_order_relaxed);

                if (elapsed.count() >= interval) {
                    searchesToRun.push_back(
                        { overlayId, entry->windowTitle, entry->windowClass, entry->executableName, entry->windowMatchPriority });
                    entry->lastSearchTime = now;
                }
            }
        }
    }

    for (const auto& search : searchesToRun) {
        HWND found = FindWindowByTitleAndClass(search.windowTitle, search.windowClass, search.executableName, search.windowMatchPriority);

        std::lock_guard<std::mutex> lock(g_windowOverlayCacheMutex);
        auto it = g_windowOverlayCache.find(search.overlayId);
        if (it == g_windowOverlayCache.end() || !it->second) { continue; }

        WindowOverlayCacheEntry& entry = *it->second;
        if (entry.windowTitle != search.windowTitle || entry.windowClass != search.windowClass ||
            entry.executableName != search.executableName || entry.windowMatchPriority != search.windowMatchPriority) {
            continue;
        }

        entry.targetWindow.store(found, std::memory_order_relaxed);

        if (found) {
            Log("Reacquired target window for overlay '" + search.overlayId + "'");
            entry.needsUpdate.store(true, std::memory_order_relaxed);
        }
    }
}

void UpdateWindowOverlayFPS(const std::string& overlayId, int newFPS) {
    // LOCK-FREE: fps is atomic, so we just need to get the entry pointer safely
    // We use a very brief lock just to get the pointer, then release immediately
    std::shared_ptr<WindowOverlayCacheEntry> entry;
    {
        std::lock_guard<std::mutex> lock(g_windowOverlayCacheMutex);
        auto it = g_windowOverlayCache.find(overlayId);
        if (it != g_windowOverlayCache.end()) { entry = it->second; }
    }
    // Lock released - now we can safely access atomic members

    if (entry) {
        // These are atomic operations, no lock needed
        entry->fps.store(newFPS, std::memory_order_relaxed);
        entry->needsUpdate.store(true, std::memory_order_relaxed);
        Log("Updated FPS for overlay '" + overlayId + "' to " + std::to_string(newFPS));
    } else {
        Log("FPS update requested for overlay '" + overlayId + "' but cache entry not found (overlay may not be loaded yet)");
    }
}

void UpdateWindowOverlaySearchInterval(const std::string& overlayId, int newSearchInterval) {
    // LOCK-FREE: searchInterval is atomic, so we just need to get the entry pointer safely
    // We use a very brief lock just to get the pointer, then release immediately
    std::shared_ptr<WindowOverlayCacheEntry> entry;
    {
        std::lock_guard<std::mutex> lock(g_windowOverlayCacheMutex);
        auto it = g_windowOverlayCache.find(overlayId);
        if (it != g_windowOverlayCache.end()) { entry = it->second; }
    }
    // Lock released - now we can safely access atomic members

    if (entry) {
        // This is an atomic operation, no lock needed
        entry->searchInterval.store(newSearchInterval, std::memory_order_relaxed);
        Log("Updated search interval for overlay '" + overlayId + "' to " + std::to_string(newSearchInterval) + "ms");
    } else {
        Log("Search interval update requested for overlay '" + overlayId + "' but cache entry not found (overlay may not be loaded yet)");
    }
}

// NOTE: This is called from the render thread via GUI. To avoid freezing,
// we only mark the entry for update and let the background thread do the expensive work.
void UpdateWindowOverlay(const std::string& overlayId) {
    std::lock_guard<std::mutex> lock(g_windowOverlayCacheMutex);

    auto it = g_windowOverlayCache.find(overlayId);
    if (it == g_windowOverlayCache.end()) { return; }

    WindowOverlayCacheEntry& entry = *it->second;

    {
        HWND target = entry.targetWindow.load(std::memory_order_relaxed);
        if (target && !IsWindow(target)) { entry.targetWindow.store(NULL, std::memory_order_relaxed); }
    }

    // Mark for update - the background thread will find the window
    // This avoids expensive window enumeration on the render thread
    entry.needsUpdate.store(true, std::memory_order_relaxed);
    entry.lastSearchTime = std::chrono::steady_clock::now() - std::chrono::seconds(100);
}

bool TryGetWindowOverlayStatus(const WindowOverlayConfig& config, WindowOverlayStatus& outStatus) {
    std::unique_lock<std::mutex> lock(g_windowOverlayCacheMutex, std::try_to_lock);
    if (!lock.owns_lock()) { return false; }

    outStatus = WindowOverlayStatus::Searching;
    const auto it = g_windowOverlayCache.find(config.name);
    if (it == g_windowOverlayCache.end() || !it->second) { return true; }

    const WindowOverlayCacheEntry& entry = *it->second;
    const HWND target = entry.targetWindow.load(std::memory_order_relaxed);
    // Other window names mean that the capture thread has not followed the config yet.
    if (target && IsWindow(target) && entry.windowTitle == config.windowTitle && entry.windowClass == config.windowClass &&
        entry.executableName == config.executableName) {
        outStatus = entry.captureStatus.load(std::memory_order_relaxed);
    }
    return true;
}

bool IsWindowCaptureTooLarge(int width, int height) {
    return static_cast<size_t>(width) * static_cast<size_t>(height) * 4 >= kMaxWindowCaptureBytes;
}

bool IsWindowResponding(HWND hwnd) {
    if (IsHungAppWindow(hwnd)) { return false; }
    constexpr UINT kResponseTimeoutMs = 500;
    SetLastError(ERROR_SUCCESS);
    return SendMessageTimeoutW(hwnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG | SMTO_NORMAL, kResponseTimeoutMs, nullptr) != 0 ||
           GetLastError() != ERROR_TIMEOUT;
}

static std::chrono::microseconds GetWindowCaptureInterval(const WindowOverlayCacheEntry& entry, const WindowOverlayConfig& config) {
    const int fps = std::max(1, entry.fps.load(std::memory_order_relaxed));
    if (config.fpsExact) { return std::chrono::microseconds(1000000 / fps); }
    return std::chrono::milliseconds(1000 / fps);
}

std::chrono::steady_clock::time_point GetScheduledWindowCaptureTime(std::chrono::steady_clock::time_point lastCapture,
                                                                    std::chrono::steady_clock::time_point now,
                                                                    std::chrono::microseconds interval) {
    const auto elapsed = now - lastCapture;
    return elapsed >= interval && elapsed < interval * 2 ? lastCapture + interval : now;
}

std::chrono::steady_clock::duration GetWindowCapturePause(std::chrono::steady_clock::time_point now,
                                                          std::chrono::steady_clock::time_point nextCapture) {
    return std::clamp<std::chrono::steady_clock::duration>(nextCapture - now, kMinWindowCapturePause, kWindowCapturePassInterval);
}

// Shows a dark blue square in place of a window that could not be captured.
static void PublishWindowCaptureErrorFrame(WindowOverlayCacheEntry& entry) {
    constexpr int kErrorSize = 64;
    if (!entry.writeBuffer->pixelData || entry.writeBuffer->width != kErrorSize || entry.writeBuffer->height != kErrorSize) {
        delete[] entry.writeBuffer->pixelData;
        entry.writeBuffer->pixelData = nullptr;
        entry.writeBuffer->pixelData = new unsigned char[kErrorSize * kErrorSize * 4];
        entry.writeBuffer->width = kErrorSize;
        entry.writeBuffer->height = kErrorSize;
    }

    unsigned char* pixels = entry.writeBuffer->pixelData;
    for (int i = 0; i < kErrorSize * kErrorSize; i++) {
        pixels[i * 4 + 0] = 0;
        pixels[i * 4 + 1] = 32;
        pixels[i * 4 + 2] = 96;
        pixels[i * 4 + 3] = 255;
    }

    std::lock_guard<std::mutex> lock(entry.swapMutex);
    entry.writeBuffer.swap(entry.readyBuffer);
    entry.hasNewFrame.store(true, std::memory_order_release);
}

bool CaptureWindowContent(WindowOverlayCacheEntry& entry, const WindowOverlayConfig& config) {
    std::lock_guard<std::mutex> lock(entry.captureMutex);

    HWND targetHwnd = entry.targetWindow.load(std::memory_order_relaxed);
    if (!targetHwnd || !IsWindow(targetHwnd)) { return false; }
    if (!IsWindowVisible(targetHwnd)) {
        entry.captureStatus.store(WindowOverlayStatus::NotShown, std::memory_order_relaxed);
        return false;
    }

    {
        HWND gameHwnd = g_minecraftHwnd.load(std::memory_order_relaxed);
        if (gameHwnd && targetHwnd == gameHwnd) {
            Log("[WindowOverlay] Refusing to capture the game window (self-capture). Clearing target.");
            entry.targetWindow.store(NULL, std::memory_order_relaxed);
            entry.needsUpdate.store(true, std::memory_order_relaxed);
            entry.lastSearchTime = std::chrono::steady_clock::now() - std::chrono::seconds(100);
            return false;
        }

        DWORD pid = 0;
        GetWindowThreadProcessId(targetHwnd, &pid);
        if (pid != 0 && pid == GetCurrentProcessId()) {
            Log("[WindowOverlay] Refusing to capture a same-process window (self-capture). Clearing target.");
            entry.targetWindow.store(NULL, std::memory_order_relaxed);
            entry.needsUpdate.store(true, std::memory_order_relaxed);
            entry.lastSearchTime = std::chrono::steady_clock::now() - std::chrono::seconds(100);
            return false;
        }
    }

    auto now = std::chrono::steady_clock::now();
    if (now < entry.notRespondingUntil) { return false; }

    const auto captureInterval = GetWindowCaptureInterval(entry, config);
    const bool updateRequested = entry.needsUpdate.load(std::memory_order_relaxed);
    if (now - entry.lastCaptureTime < captureInterval && !updateRequested) {
        return true;
    }

    entry.lastCaptureTime = config.fpsExact ? GetScheduledWindowCaptureTime(entry.lastCaptureTime, now, captureInterval) : now;
    entry.needsUpdate.store(false, std::memory_order_relaxed);

    targetHwnd = entry.targetWindow.load(std::memory_order_relaxed);
    if (!targetHwnd || !IsWindow(targetHwnd)) { return false; }

    struct StatusOnExit {
        std::atomic<WindowOverlayStatus>& target;
        WindowOverlayStatus value = WindowOverlayStatus::Failed;
        ~StatusOnExit() { target.store(value, std::memory_order_relaxed); }
    } status{ entry.captureStatus };

    BOOL isCloaked = FALSE;
    HRESULT hr = DwmGetWindowAttribute(targetHwnd, DWMWA_CLOAKED, &isCloaked, sizeof(isCloaked));
    bool windowIsCloaked = SUCCEEDED(hr) && isCloaked;
    bool windowIsIconic = IsIconic(targetHwnd);
    if (windowIsIconic) { status.value = WindowOverlayStatus::NotShown; }

    // We avoid it for cloaked/iconic windows since they may not render properly
    bool shouldAvoidPrintWindow = windowIsCloaked || windowIsIconic;

    if (config.captureMethod != "BitBlt" && !shouldAvoidPrintWindow) {
        const auto checkStart = std::chrono::steady_clock::now();
        const bool fullCheck = checkStart >= entry.nextResponseCheck;
        const bool responding = fullCheck ? IsWindowResponding(targetHwnd) : !IsHungAppWindow(targetHwnd);
        const auto checkEnd = std::chrono::steady_clock::now();
        if (!responding) {
            status.value = WindowOverlayStatus::NotResponding;
            entry.notRespondingUntil = checkEnd + std::chrono::seconds(1);
            return false;
        }
        // A program that handles messages once per frame answers late, so asking it before every capture would slow the captures down.
        if (fullCheck && checkEnd - checkStart > std::chrono::milliseconds(2)) {
            entry.nextResponseCheck = checkEnd + std::chrono::seconds(1);
        }
    }

    if (config.forceUpdate) { ForceWindowOverlayRedraw(targetHwnd); }

    RECT clientRect;
    if (!GetClientRect(targetHwnd, &clientRect)) { return false; }

    int windowWidth = clientRect.right - clientRect.left;
    int windowHeight = clientRect.bottom - clientRect.top;

    if (windowWidth <= 0 || windowHeight <= 0) { return false; }

    int captureWidth = windowWidth;
    int captureHeight = windowHeight;

    if (IsWindowCaptureTooLarge(captureWidth, captureHeight)) {
        status.value = WindowOverlayStatus::TooLarge;
        const bool newSize = entry.tooLargeWidth != captureWidth || entry.tooLargeHeight != captureHeight;
        if (newSize) {
            entry.tooLargeWidth = captureWidth;
            entry.tooLargeHeight = captureHeight;
            Log("[WindowOverlay] The window of '" + config.name + "' is too large to capture: " + std::to_string(captureWidth) + "x" +
                std::to_string(captureHeight));
        }
        if ((newSize || updateRequested) && config.captureMethod != "BitBlt") { PublishWindowCaptureErrorFrame(entry); }
        return false;
    }
    entry.tooLargeWidth = 0;
    entry.tooLargeHeight = 0;

    HDC hdcScreen = GetDC(NULL);
    HDC hdcMem = CreateCompatibleDC(hdcScreen);

    if (!hdcScreen || !hdcMem) {
        if (hdcScreen) ReleaseDC(NULL, hdcScreen);
        if (hdcMem) DeleteDC(hdcMem);
        return false;
    }

    HBITMAP hBitmap = CreateCompatibleBitmap(hdcScreen, captureWidth, captureHeight);
    if (!hBitmap) {
        ReleaseDC(NULL, hdcScreen);
        DeleteDC(hdcMem);
        return false;
    }

    HBITMAP hOldBitmap = (HBITMAP)SelectObject(hdcMem, hBitmap);

    // If BitBlt/PrintWindow fails, we don't want uninitialized memory showing other windows
    RECT clearRect = { 0, 0, captureWidth, captureHeight };
    HBRUSH hBlackBrush = (HBRUSH)GetStockObject(DKGRAY_BRUSH);
    FillRect(hdcMem, &clearRect, hBlackBrush);

    int oldROP = SetROP2(hdcMem, R2_COPYPEN);

    BOOL result = FALSE;
    HDC hdcWindow = NULL;
    bool usedPrintWindow = false;

    if (config.captureMethod == "BitBlt") {
        // Note: BitBlt requires GetDC which CAN cause flicker on some windows
        hdcWindow = GetDC(targetHwnd);
        if (hdcWindow) { result = BitBlt(hdcMem, 0, 0, captureWidth, captureHeight, hdcWindow, 0, 0, SRCCOPY); }
    } else {
        // Windows 10+ method (default): Uses PrintWindow with PW_RENDERFULLCONTENT
        if (!shouldAvoidPrintWindow) {
            result = PrintWindow(targetHwnd, hdcMem, PW_RENDERFULLCONTENT | (config.captureWindowFrame ? 0 : PW_CLIENTONLY));
            usedPrintWindow = true;
        }
        if (!result) {
            hdcWindow = GetDC(targetHwnd);
            if (hdcWindow) { result = BitBlt(hdcMem, 0, 0, captureWidth, captureHeight, hdcWindow, 0, 0, SRCCOPY); }
        }
    }

    SetROP2(hdcMem, oldROP);

    bool success = false;

    // A buffer is also missing if there was not enough memory for it last time.
    if (!entry.pixelData || entry.width != captureWidth || entry.height != captureHeight) {
        if (entry.pixelData) {
            delete[] entry.pixelData;
            entry.pixelData = nullptr;
        }
        entry.width = captureWidth;
        entry.height = captureHeight;
        size_t bufferSize = static_cast<size_t>(captureWidth) * static_cast<size_t>(captureHeight) * 4;
        entry.pixelData = new (std::nothrow) unsigned char[bufferSize];
        if (!entry.pixelData) {
            Log("[WindowOverlay] Not enough memory for a buffer of " + std::to_string(bufferSize) + " bytes");
            SelectObject(hdcMem, hOldBitmap);
            DeleteObject(hBitmap);
            DeleteDC(hdcMem);
            if (hdcWindow) { ReleaseDC(targetHwnd, hdcWindow); }
            ReleaseDC(NULL, hdcScreen);
            return false;
        }
    }

    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = captureWidth;
    bmi.bmiHeader.biHeight = -captureHeight;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    int scanlines = GetDIBits(hdcScreen, hBitmap, 0, captureHeight, entry.pixelData, &bmi, DIB_RGB_COLORS);

    if (scanlines == captureHeight) {
        const int totalPixels = captureWidth * captureHeight;

        if (result && config.enableColorKey && !config.colorKeys.empty()) {
            for (int i = 0; i < totalPixels; i++) {
                unsigned char* pixel = &entry.pixelData[i * 4];
                std::swap(pixel[0], pixel[2]);

                float r = pixel[0] / 255.0f;
                float g = pixel[1] / 255.0f;
                float b = pixel[2] / 255.0f;

                bool matchesAnyKey = false;
                for (const auto& key : config.colorKeys) {
                    float dr = r - key.color.r;
                    float dg = g - key.color.g;
                    float db = b - key.color.b;
                    float distanceSq = dr * dr + dg * dg + db * db;
                    float sensitivitySq = key.sensitivity * key.sensitivity;

                    if (distanceSq <= sensitivitySq) {
                        matchesAnyKey = true;
                        break;
                    }
                }

                pixel[3] = matchesAnyKey ? 0 : 255;
            }
        } else {
            for (int i = 0; i < totalPixels; i++) {
                unsigned char* pixel = &entry.pixelData[i * 4];
                std::swap(pixel[0], pixel[2]);
                pixel[3] = 255;
            }
        }

        success = true;
    }

    if (success) {
        // Copy to write buffer for thread-safe transfer to render thread (OpenGL path)
        if (!entry.writeBuffer->pixelData || entry.writeBuffer->width != entry.width || entry.writeBuffer->height != entry.height) {
            if (entry.writeBuffer->pixelData) {
                delete[] entry.writeBuffer->pixelData;
                entry.writeBuffer->pixelData = nullptr;
            }
            entry.writeBuffer->width = entry.width;
            entry.writeBuffer->height = entry.height;
            size_t bufferSize = static_cast<size_t>(entry.width) * static_cast<size_t>(entry.height) * 4;
            entry.writeBuffer->pixelData = new (std::nothrow) unsigned char[bufferSize];
        }

        if (entry.writeBuffer->pixelData && entry.pixelData) {
            size_t copySize = static_cast<size_t>(entry.width) * static_cast<size_t>(entry.height) * 4;
            memcpy(entry.writeBuffer->pixelData, entry.pixelData, copySize);

            // Swap write and ready buffers under lock, then signal new frame available
            {
                std::lock_guard<std::mutex> lock(entry.swapMutex);
                entry.writeBuffer.swap(entry.readyBuffer);
                // Signal that a new frame is available for the render thread
                entry.hasNewFrame.store(true, std::memory_order_release);
            }
        }
    }

    SelectObject(hdcMem, hOldBitmap);
    DeleteObject(hBitmap);
    DeleteDC(hdcMem);
    if (hdcWindow) { ReleaseDC(targetHwnd, hdcWindow); }
    ReleaseDC(NULL, hdcScreen);

    if (success && result && !windowIsIconic) { status.value = WindowOverlayStatus::Capturing; }

    // If Windows 10+ method failed and capture failed, show error texture
    if (!success && config.captureMethod != "BitBlt") { PublishWindowCaptureErrorFrame(entry); }

    return success;
}

const WindowOverlayConfig* FindWindowOverlayConfig(const std::string& overlayId) {
    // Note: Caller should hold g_configMutex
    const auto& overlays = g_config.windowOverlays;
    const size_t size = overlays.size();
    for (size_t i = 0; i < size; ++i) {
        if (overlays[i].name == overlayId) { return &overlays[i]; }
    }
    return nullptr;
}

const WindowOverlayConfig* FindWindowOverlayConfigIn(const std::string& overlayId, const Config& config) {
    const auto& overlays = config.windowOverlays;
    const size_t size = overlays.size();
    for (size_t i = 0; i < size; ++i) {
        if (overlays[i].name == overlayId) { return &overlays[i]; }
    }
    return nullptr;
}

void RemoveWindowOverlayFromCache(const std::string& overlayId) {
    std::lock_guard<std::mutex> cacheLock(g_windowOverlayCacheMutex);
    auto it = g_windowOverlayCache.find(overlayId);
    if (it != g_windowOverlayCache.end()) {
        if (it->second->glTextureId != 0) {
            glDeleteTextures(1, &it->second->glTextureId);
            it->second->glTextureId = 0;
        }
        g_windowOverlayCache.erase(it);
    }
}

bool StageWindowOverlayTestFrame(const WindowOverlayConfig& config, const std::vector<unsigned char>& rgbaPixels, int width, int height) {
    if (width <= 0 || height <= 0) {
        return false;
    }

    const size_t expectedByteCount = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
    if (rgbaPixels.size() != expectedByteCount) {
        return false;
    }

    std::lock_guard<std::mutex> cacheLock(g_windowOverlayCacheMutex);
    auto& entrySlot = g_windowOverlayCache[config.name];
    if (!entrySlot) {
        entrySlot = std::make_shared<WindowOverlayCacheEntry>();
    }

    WindowOverlayCacheEntry& entry = *entrySlot;
    entry.windowTitle = config.windowTitle;
    entry.windowClass = config.windowClass;
    entry.executableName = config.executableName;
    entry.windowMatchPriority = config.windowMatchPriority;

    std::lock_guard<std::mutex> swapLock(entry.swapMutex);
    entry.readyBuffer = std::make_unique<WindowOverlayRenderData>();
    entry.readyBuffer->pixelData = new unsigned char[expectedByteCount];
    std::copy(rgbaPixels.begin(), rgbaPixels.end(), entry.readyBuffer->pixelData);
    entry.readyBuffer->width = width;
    entry.readyBuffer->height = height;
    entry.lastUploadedRenderData = nullptr;
    entry.hasNewFrame.store(true, std::memory_order_release);
    return true;
}

bool AcquireWindowOverlayPixelFrame(
    const WindowOverlayConfig& config, WindowOverlayPixelFrame& outFrame) {
    outFrame = {};
    std::lock_guard<std::mutex> cacheLock(g_windowOverlayCacheMutex);
    auto it = g_windowOverlayCache.find(config.name);
    if (it == g_windowOverlayCache.end() || !it->second) return false;
    WindowOverlayCacheEntry& entry = *it->second;
    if (entry.hasNewFrame.load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> swapLock(entry.swapMutex);
        if (entry.hasNewFrame.load(std::memory_order_relaxed)) {
            entry.readyBuffer.swap(entry.backBuffer);
            entry.hasNewFrame.store(false, std::memory_order_release);
        }
    }
    WindowOverlayRenderData* renderData = entry.backBuffer.get();
    if (!renderData || !renderData->pixelData || renderData->width <= 0 ||
        renderData->height <= 0) {
        return false;
    }
    if (renderData != entry.lastPublishedRenderData || !entry.publishedPixels) {
        const size_t byteCount =
            static_cast<size_t>(renderData->width) *
            static_cast<size_t>(renderData->height) * 4;
        auto pixels = std::make_shared<std::vector<unsigned char>>(
            renderData->pixelData, renderData->pixelData + byteCount);
        entry.publishedPixels = std::move(pixels);
        entry.lastPublishedRenderData = renderData;
        ++entry.publishedGeneration;
    }
    outFrame.pixels = entry.publishedPixels;
    outFrame.width = renderData->width;
    outFrame.height = renderData->height;
    entry.glTextureWidth = renderData->width;
    entry.glTextureHeight = renderData->height;
    outFrame.generation = entry.publishedGeneration;
    return static_cast<bool>(outFrame.pixels);
}

void CleanupWindowOverlayCacheEntry(const std::string& overlayId) {
    // Don't actually erase the entry - this would cause crashes when capture thread is using it

    // First, get the config (without holding cache lock) - use snapshot for thread safety
    const WindowOverlayConfig* config = nullptr;
    WindowOverlayConfig configCopy;
    {
        auto cleanupSnap = GetConfigSnapshot();
        const WindowOverlayConfig* foundConfig = cleanupSnap ? FindWindowOverlayConfigIn(overlayId, *cleanupSnap) : nullptr;
        if (foundConfig) {
            configCopy = *foundConfig;
            config = &configCopy;
        }
    }

    // Now acquire cache lock and update
    std::lock_guard<std::mutex> cacheLock(g_windowOverlayCacheMutex);

    if (config) {
        LoadWindowOverlay_Internal(overlayId, *config);
    } else {
        auto it = g_windowOverlayCache.find(overlayId);
        if (it != g_windowOverlayCache.end()) {
            if (it->second->glTextureId != 0) {
                glDeleteTextures(1, &it->second->glTextureId);
                it->second->glTextureId = 0;
            }
            g_windowOverlayCache.erase(it);
        }
    }
}

void CleanupWindowOverlayCache() {
    std::lock_guard<std::mutex> lock(g_windowOverlayCacheMutex);

    HGLRC currentContext = wglGetCurrentContext();
    if (currentContext) {
        for (auto& [id, entry] : g_windowOverlayCache) {
            if (entry && entry->glTextureId != 0) {
                try {
                    glDeleteTextures(1, &entry->glTextureId);
                    entry->glTextureId = 0;
                } catch (...) { Log("Exception cleaning up window overlay texture: " + id); }
            }
        }
    } else {
        Log("CleanupWindowOverlayCache: No valid GL context, skipping texture cleanup to avoid crashes");
    }

    g_windowOverlayCache.clear();
}

std::atomic<bool> g_windowOverlayInteractionActive{ false };
std::string g_focusedWindowOverlayName;
std::mutex g_focusedWindowOverlayMutex;

RECT GetWindowOverlayScreenRect(const WindowOverlayConfig& config, const ModeConfig& mode, const ModeViewportInfo& viewport, int croppedW,
                                int croppedH, int screenWidth, int screenHeight) {
    int displayW = (std::max)(1, static_cast<int>(croppedW * (config.separateScale ? config.scaleX : config.scale)));
    int displayH = (std::max)(1, static_cast<int>(croppedH * (config.separateScale ? config.scaleY : config.scale)));
    if (mode.relativeStretching && IsViewportRelativeAnchor(config.relativeTo) && viewport.valid && viewport.width > 0 &&
        viewport.height > 0) {
        displayW = (std::max)(1, static_cast<int>(displayW * (static_cast<float>(viewport.stretchWidth) / viewport.width)));
        displayH = (std::max)(1, static_cast<int>(displayH * (static_cast<float>(viewport.stretchHeight) / viewport.height)));
    }

    int x = 0, y = 0;
    GetOverlayScreenPosition(config.relativeTo, config.x, config.y, displayW, displayH, viewport, screenWidth, screenHeight, x, y);
    return { x, y, x + displayW, y + displayH };
}

void GetCroppedWindowOverlaySize(const WindowOverlayConfig& config, int& croppedW, int& croppedH) {
    croppedW = 100;
    croppedH = 100;

    auto it = g_windowOverlayCache.find(config.name);
    if (it == g_windowOverlayCache.end() || !it->second) { return; }
    const int texWidth = it->second->glTextureWidth;
    const int texHeight = it->second->glTextureHeight;
    if (texWidth <= 0 || texHeight <= 0) { return; }

    auto cc = ResolveCrop(config.crop_top, config.crop_bottom, config.crop_left, config.crop_right,
                          config.cropToWidth, config.cropToHeight, texWidth, texHeight);
    croppedW = (std::max)(1, texWidth - cc.left - cc.right);
    croppedH = (std::max)(1, texHeight - cc.top - cc.bottom);
}

std::string GetWindowOverlayAtPoint(int x, int y, int screenWidth, int screenHeight) {
    if (!g_windowOverlaysVisible.load(std::memory_order_acquire)) { return ""; }

    std::string currentModeId;
    {
        extern std::mutex g_modeIdMutex;
        extern std::string g_currentModeId;
        std::lock_guard<std::mutex> lock(g_modeIdMutex);
        currentModeId = g_currentModeId;
    }

    // Get the list of active window overlays for the current mode (use snapshot for thread safety)
    std::vector<std::pair<std::string, WindowOverlayConfig>> activeOverlays;
    auto overlaySnap = GetConfigSnapshot();
    const ModeConfig* mode = overlaySnap ? GetModeFromSnapshotOrFallback(*overlaySnap, currentModeId) : nullptr;
    if (!mode) return "";
    for (auto it = mode->sources.rbegin(); it != mode->sources.rend(); ++it) {
        if (it->type != ModeSourceType::WindowOverlay) { continue; }
        const std::string& overlayId = it->id;
        const WindowOverlayConfig* config = FindWindowOverlayConfigIn(overlayId, *overlaySnap);
        if (config && config->enableInteraction) { activeOverlays.emplace_back(overlayId, *config); }
    }

    ModeViewportInfo viewport = GetCurrentModeViewport();

    std::lock_guard<std::mutex> lock(g_windowOverlayCacheMutex);
    for (const auto& [overlayId, config] : activeOverlays) {
        int croppedW, croppedH;
        GetCroppedWindowOverlaySize(config, croppedW, croppedH);
        const RECT rect = GetWindowOverlayScreenRect(config, *mode, viewport, croppedW, croppedH, screenWidth, screenHeight);
        if (PtInRect(&rect, { x, y })) { return overlayId; }
    }

    return "";
}

HWND GetWindowOverlayHWND(const std::string& overlayName) {
    std::lock_guard<std::mutex> lock(g_windowOverlayCacheMutex);
    auto it = g_windowOverlayCache.find(overlayName);
    if (it != g_windowOverlayCache.end() && it->second) { return it->second->targetWindow.load(std::memory_order_relaxed); }
    return NULL;
}

bool TranslateToWindowOverlayCoords(const std::string& overlayName, int screenX, int screenY, int screenWidth, int screenHeight, int& outX,
                                    int& outY) {
    int texWidth = 0, texHeight = 0;
    HWND targetHwnd = NULL;

    // Get config and texture dimensions (use snapshot for thread safety)
    auto translateSnap = GetConfigSnapshot();
    const WindowOverlayConfig* configPtr = translateSnap ? FindWindowOverlayConfigIn(overlayName, *translateSnap) : nullptr;
    const ModeConfig* mode = translateSnap ? GetModeFromSnapshotOrFallback(*translateSnap, GetPublishedCurrentModeId()) : nullptr;
    if (!configPtr || !mode) return false;
    const WindowOverlayConfig& config = *configPtr;

    {
        std::lock_guard<std::mutex> lock(g_windowOverlayCacheMutex);
        auto it = g_windowOverlayCache.find(overlayName);
        if (it == g_windowOverlayCache.end() || !it->second) return false;
        texWidth = it->second->glTextureWidth;
        texHeight = it->second->glTextureHeight;
        targetHwnd = it->second->targetWindow.load(std::memory_order_relaxed);
    }

    if (texWidth <= 0 || texHeight <= 0) return false;

    auto cc = ResolveCrop(config.crop_top, config.crop_bottom, config.crop_left, config.crop_right,
                          config.cropToWidth, config.cropToHeight, texWidth, texHeight);
    int croppedWidth = (std::max)(1, texWidth - cc.left - cc.right);
    int croppedHeight = (std::max)(1, texHeight - cc.top - cc.bottom);

    const RECT rect = GetWindowOverlayScreenRect(config, *mode, GetCurrentModeViewport(), croppedWidth, croppedHeight, screenWidth, screenHeight);
    float relX = static_cast<float>(screenX - rect.left) / (rect.right - rect.left);
    float relY = static_cast<float>(screenY - rect.top) / (rect.bottom - rect.top);

    relX = std::max(0.0f, std::min(1.0f, relX));
    relY = std::max(0.0f, std::min(1.0f, relY));

    outX = cc.left + static_cast<int>(relX * croppedWidth);
    outY = cc.top + static_cast<int>(relY * croppedHeight);

    if (config.captureWindowFrame && config.captureMethod != "BitBlt") {
        // The capture starts at the window corner, but the target expects client coordinates.
        RECT windowRect;
        POINT clientOrigin = { 0, 0 };
        if (GetWindowRect(targetHwnd, &windowRect) && ClientToScreen(targetHwnd, &clientOrigin)) {
            outX -= clientOrigin.x - windowRect.left;
            outY -= clientOrigin.y - windowRect.top;
        }
    }

    return true;
}

void FocusWindowOverlay(const std::string& overlayName) {
    HWND targetHwnd = GetWindowOverlayHWND(overlayName);

    std::lock_guard<std::mutex> lock(g_focusedWindowOverlayMutex);
    g_focusedWindowOverlayName = overlayName;
    g_windowOverlayInteractionActive.store(true);
    Log("[WindowOverlay] Focused overlay for interaction: " + overlayName);

    if (targetHwnd && IsWindow(targetHwnd)) {
        PostMessage(targetHwnd, WM_SETFOCUS, 0, 0);
        PostMessage(targetHwnd, WM_ACTIVATE, WA_ACTIVE, 0);
    }
}

void UnfocusWindowOverlay() {
    std::string overlayToUnfocus;
    {
        std::lock_guard<std::mutex> lock(g_focusedWindowOverlayMutex);
        if (!g_focusedWindowOverlayName.empty()) {
            Log("[WindowOverlay] Unfocused overlay: " + g_focusedWindowOverlayName);
            overlayToUnfocus = g_focusedWindowOverlayName;
        }
        g_focusedWindowOverlayName = "";
        g_windowOverlayInteractionActive.store(false);
    }

    // Get HWND outside the lock to avoid deadlock (GetWindowOverlayHWND acquires g_windowOverlayCacheMutex)
    if (!overlayToUnfocus.empty()) {
        HWND targetHwnd = GetWindowOverlayHWND(overlayToUnfocus);
        if (targetHwnd && IsWindow(targetHwnd)) {
            PostMessage(targetHwnd, WM_KILLFOCUS, 0, 0);
            PostMessage(targetHwnd, WM_ACTIVATE, WA_INACTIVE, 0);
        }
    }
}

bool IsWindowOverlayFocused() { return g_windowOverlayInteractionActive.load(); }

std::string GetFocusedWindowOverlayName() {
    std::lock_guard<std::mutex> lock(g_focusedWindowOverlayMutex);
    return g_focusedWindowOverlayName;
}

bool ForwardMouseToWindowOverlay(UINT uMsg, int screenX, int screenY, WPARAM wParam, int screenWidth, int screenHeight) {
    if (!g_windowOverlayInteractionActive.load()) return false;

    std::string overlayName;
    {
        std::lock_guard<std::mutex> lock(g_focusedWindowOverlayMutex);
        overlayName = g_focusedWindowOverlayName;
    }

    if (overlayName.empty()) return false;

    HWND targetHwnd = GetWindowOverlayHWND(overlayName);
    if (!targetHwnd || !IsWindow(targetHwnd)) {
        UnfocusWindowOverlay();
        return false;
    }

    // Handle WM_MOUSEWHEEL and WM_MOUSEHWHEEL specially
    if (uMsg == WM_MOUSEWHEEL || uMsg == WM_MOUSEHWHEEL) {
        int windowX, windowY;
        if (!TranslateToWindowOverlayCoords(overlayName, screenX, screenY, screenWidth, screenHeight, windowX, windowY)) {
            RECT clientRect;
            if (GetClientRect(targetHwnd, &clientRect)) {
                windowX = (clientRect.right - clientRect.left) / 2;
                windowY = (clientRect.bottom - clientRect.top) / 2;
            } else {
                windowX = 0;
                windowY = 0;
            }
        }

        POINT targetScreenPos = { windowX, windowY };
        ClientToScreen(targetHwnd, &targetScreenPos);

        LPARAM wheelLParam = MAKELPARAM(targetScreenPos.x, targetScreenPos.y);

        // Unlike SendMessage, this does not wait for the target, which may be busy.
        SendNotifyMessage(targetHwnd, uMsg, wParam, wheelLParam);
        return true;
    }

    int windowX, windowY;
    if (!TranslateToWindowOverlayCoords(overlayName, screenX, screenY, screenWidth, screenHeight, windowX, windowY)) { return false; }

    LPARAM lParam = MAKELPARAM(windowX, windowY);

    PostMessage(targetHwnd, uMsg, wParam, lParam);

    return true;
}

bool ForwardKeyboardToWindowOverlay(UINT uMsg, WPARAM wParam, LPARAM lParam) {
    if (!g_windowOverlayInteractionActive.load()) return false;

    std::string overlayName;
    {
        std::lock_guard<std::mutex> lock(g_focusedWindowOverlayMutex);
        overlayName = g_focusedWindowOverlayName;
    }

    if (overlayName.empty()) return false;

    if (uMsg == WM_KEYDOWN && wParam == VK_ESCAPE) {
        UnfocusWindowOverlay();
        return true;
    }

    HWND targetHwnd = GetWindowOverlayHWND(overlayName);
    if (!targetHwnd || !IsWindow(targetHwnd)) {
        UnfocusWindowOverlay();
        return false;
    }

    // The target's own message loop turns this into WM_CHAR.
    PostMessage(targetHwnd, uMsg, wParam, lParam);

    return true;
}

std::string GetExecutableNameFromWindow(HWND hwnd) {
    DWORD processId = 0;
    GetWindowThreadProcessId(hwnd, &processId);

    if (processId == 0) { return ""; }

    HANDLE hProcess = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
    if (!hProcess) { return ""; }

    std::wstring exePath(MAX_PATH, L'\0');
    DWORD size = MAX_PATH;
    bool success = QueryFullProcessImageNameW(hProcess, 0, exePath.data(), &size);
    if (!success && GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
        size = 32768; // The longest path Windows allows
        exePath.resize(size);
        success = QueryFullProcessImageNameW(hProcess, 0, exePath.data(), &size);
    }
    CloseHandle(hProcess);

    if (!success) { return ""; }
    exePath.resize(size);
    return WideToUtf8(exePath.substr(exePath.find_last_of(L"\\/") + 1));
}

BOOL CALLBACK EnumWindowsCallback(HWND hwnd, LPARAM lParam) {
    std::vector<WindowInfo>* windows = reinterpret_cast<std::vector<WindowInfo>*>(lParam);

    // Prevent selecting our own game window / helper windows as capture targets.
    // Since Toolscreen is injected, windows owned by this process are the game (and any of our helpers).
    HWND gameHwnd = g_minecraftHwnd.load(std::memory_order_relaxed);
    if (gameHwnd && hwnd == gameHwnd) { return TRUE; }
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != 0 && pid == GetCurrentProcessId()) { return TRUE; }

    // Skip invisible windows
    if (!IsWindowVisible(hwnd)) { return TRUE; }

    // Skip windows without titles (unless they have interesting classes)
    std::string title = GetWindowTitleUtf8(hwnd);
    std::string className = GetWindowClassUtf8(hwnd);
    std::string executableName = GetExecutableNameFromWindow(hwnd);

    static const std::vector<std::string> excludedExecutables = { "TextInputHost.exe", "RazerAppEngine.exe" };

    for (const auto& excluded : excludedExecutables) {
        if (executableName == excluded) { return TRUE; }
    }

    if (title.empty() && className.find("Chrome") == std::string::npos && className.find("Firefox") == std::string::npos &&
        className.find("Notepad") == std::string::npos) {
        return TRUE;
    }

    // Skip desktop and shell windows
    if (className == "Shell_TrayWnd" || className == "Progman" || className == "WorkerW" || className == "DV2ControlHost") { return TRUE; }

    WindowInfo info;
    info.title = title;
    info.className = className;
    info.executableName = executableName;
    info.hwnd = hwnd;

    windows->push_back(info);

    return TRUE;
}

// Get list of currently open windows
std::vector<WindowInfo> GetCurrentlyOpenWindows() {
    std::vector<WindowInfo> windows;
    EnumWindows(EnumWindowsCallback, reinterpret_cast<LPARAM>(&windows));

    std::sort(windows.begin(), windows.end(),
              [](const WindowInfo& a, const WindowInfo& b) { return a.GetDisplayName() < b.GetDisplayName(); });

    return windows;
}

bool IsWindowInfoValid(const WindowInfo& windowInfo) { return IsWindow(windowInfo.hwnd) && IsWindowVisible(windowInfo.hwnd); }

// Background capture thread function
void WindowCaptureThreadFunc() {
    _set_se_translator(SEHTranslator);

    try {
        Log("Window capture thread started");

        // Initialize window overlays on the background thread (avoids blocking render thread)
        // This is safe here because the window capture thread runs independently
        if (!g_windowOverlaysInitialized.load()) {
            Log("Initializing window overlays from capture thread");
            InitializeWindowOverlays();
            g_windowOverlaysInitialized.store(true);
        }

        auto lastWindowUpdateCheck = std::chrono::steady_clock::now();
        // Each overlay's own search interval decides how often its window is looked up.
        const auto windowUpdateInterval = std::chrono::milliseconds(250);
        const auto windowUpdateIntervalHidden = std::chrono::seconds(5);

        auto lastWindowListUpdate = std::chrono::steady_clock::now();
        const auto windowListUpdateIntervalGuiOpen = std::chrono::milliseconds(500);
        const auto windowListUpdateIntervalGuiClosed = std::chrono::seconds(5);

        std::chrono::steady_clock::time_point nextFixedPass;

        uint64_t lastConfigVersion = UINT64_MAX;
        std::vector<std::pair<std::string, WindowOverlayConfig>> overlaysToCapture;
        while (!g_stopWindowCaptureThread) {
            overlaysToCapture.clear();
            try {
                auto now = std::chrono::steady_clock::now();

                // Periodically update window handles in case windows were closed/reopened
                const bool overlaysVisible = g_windowOverlaysVisible.load(std::memory_order_acquire);
                if (now - lastWindowUpdateCheck >= (overlaysVisible ? windowUpdateInterval : windowUpdateIntervalHidden)) {
                    UpdateAllWindowOverlays();
                    lastWindowUpdateCheck = now;
                }

                // Periodically refresh the window list cache for the GUI (non-blocking window enumeration)
                const bool guiOpen = g_showGui.load(std::memory_order_relaxed);
                const auto listInterval = guiOpen ? windowListUpdateIntervalGuiOpen : windowListUpdateIntervalGuiClosed;
                if (now - lastWindowListUpdate >= listInterval) {
                    auto newWindowList = std::make_unique<std::vector<WindowInfo>>();
                    *newWindowList = GetCurrentlyOpenWindows();

                    {
                        std::lock_guard<std::mutex> lock(g_windowListCacheMutex);
                        auto oldList = g_windowListCache.exchange(newWindowList.release());
                        if (oldList) {
                            delete oldList;
                        }
                        g_lastWindowListUpdate = now;
                    }
                    lastWindowListUpdate = now;
                }

                // (We still keep the thread alive for quick re-enable.)
                if (!g_windowOverlaysVisible.load(std::memory_order_acquire)) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    continue;
                }

                // Process deferred overlay reloads (from GUI thread)
                {
                    std::vector<DeferredOverlayReload> reloadsToProcess;
                    {
                        std::lock_guard<std::mutex> lock(g_deferredOverlayReloadsMutex);
                        reloadsToProcess = std::move(g_deferredOverlayReloads);
                        g_deferredOverlayReloads.clear();
                    }

                    // Process reloads without holding the deferred queue lock
                    for (const auto& reload : reloadsToProcess) {
                        try {
                            LoadWindowOverlay(reload.overlayId, reload.config);
                            Log("Processed deferred reload for overlay: " + reload.overlayId);
                        } catch (const std::exception& e) {
                            Log("Error processing deferred reload for overlay '" + reload.overlayId + "': " + e.what());
                        }
                    }
                }

                const uint64_t configVersion = g_configSnapshotVersion.load(std::memory_order_acquire);
                if (configVersion != lastConfigVersion) {
                    lastConfigVersion = configVersion;
                    if (auto configSnap = GetConfigSnapshot()) {
                        ReconcileWindowOverlays(*configSnap);
                        UpdateAllWindowOverlays();
                    }
                }

                {
                    // Use snapshot for thread-safe config access + cache lock for cache access
                    auto captureSnap = GetConfigSnapshot();
                    std::lock_guard<std::mutex> cacheLock(g_windowOverlayCacheMutex);

                    const size_t cacheSize = g_windowOverlayCache.size();
                    overlaysToCapture.reserve(cacheSize);

                    for (const auto& [overlayId, entry] : g_windowOverlayCache) {
                        const WindowOverlayConfig* config = captureSnap ? FindWindowOverlayConfigIn(overlayId, *captureSnap) : nullptr;
                        if (config) { overlaysToCapture.emplace_back(overlayId, *config); }
                    }
                }

                if (overlaysToCapture.empty()) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    continue;
                }
                // Locks released - now we can capture without blocking config/cache changes

                // Overlays without fpsExact are checked 16 ms after the previous check ended, as in older versions.
                const bool fixedPass = std::chrono::steady_clock::now() + std::chrono::milliseconds(1) >= nextFixedPass;
                auto nextExactCapture = std::chrono::steady_clock::time_point::max();

                for (auto& [overlayId, config] : overlaysToCapture) {
                    if (g_stopWindowCaptureThread) { break; }
                    if (!config.fpsExact && !fixedPass) { continue; }

                    try {
                        // Get entry pointer with minimal lock duration
                        std::shared_ptr<WindowOverlayCacheEntry> entry;
                        {
                            std::lock_guard<std::mutex> cacheLock(g_windowOverlayCacheMutex);
                            auto it = g_windowOverlayCache.find(overlayId);
                            if (it != g_windowOverlayCache.end()) { entry = it->second; }
                        }
                        // Lock released - now we can capture without blocking GUI thread

                        if (entry) {
                            // Capture without holding the cache mutex
                            // The entry's own captureMutex protects against concurrent modifications
                            // The shared_ptr copy keeps the entry alive even if it is erased from the cache meanwhile
                            const bool capturing = CaptureWindowContent(*entry, config);
                            if (capturing && config.fpsExact) {
                                nextExactCapture =
                                    (std::min)(nextExactCapture, entry->lastCaptureTime + GetWindowCaptureInterval(*entry, config));
                            }
                        }
                    } catch (const std::exception& e) {
                        Log("Error capturing window content for overlay '" + overlayId + "': " + e.what());
                    } catch (...) { Log("Unknown error capturing window content for overlay '" + overlayId + "'"); }
                }

                const auto passEnd = std::chrono::steady_clock::now();
                if (fixedPass) { nextFixedPass = passEnd + kWindowCapturePassInterval; }
                std::this_thread::sleep_for(GetWindowCapturePause(passEnd, (std::min)(nextFixedPass, nextExactCapture)));
            } catch (const std::exception& e) { Log("Error in window capture thread: " + std::string(e.what())); } catch (...) {
                Log("Unknown error in window capture thread");
            }
        }
    } catch (const SE_Exception& e) {
        LogException("WindowCaptureThreadFunc (SEH)", e.getCode(), e.getInfo());
    } catch (const std::exception& e) { LogException("WindowCaptureThreadFunc", e); } catch (...) {
        Log("EXCEPTION in WindowCaptureThreadFunc: Unknown exception");
    }

    Log("Window capture thread stopped");
}

// Start background capture thread
void StartWindowCaptureThread() {
    if (!g_windowCaptureThread.joinable()) {
        g_stopWindowCaptureThread = false;
        g_windowCaptureThread = std::thread(WindowCaptureThreadFunc);
        Log("Started window capture background thread");
    }
}

// Stop background capture thread
void StopWindowCaptureThread() {
    if (g_windowCaptureThread.joinable()) {
        Log("Stopping window capture thread...");
        g_stopWindowCaptureThread = true;

        // Wait for thread to finish with timeout protection
        // Note: std::thread::join() will block until thread exits
        try {
            g_windowCaptureThread.join();
            Log("Window capture thread stopped cleanly");
        } catch (const std::system_error& e) { Log("Exception while joining window capture thread: " + std::string(e.what())); }
    }
}

// Get cached window list for GUI (non-blocking)
std::vector<WindowInfo> GetCachedWindowList() {
    std::lock_guard<std::mutex> lock(g_windowListCacheMutex);
    if (auto* cachedList = g_windowListCache.load()) {
        return *cachedList;
    }
    return std::vector<WindowInfo>();
}


