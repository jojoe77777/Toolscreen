#include "platform/windows/window_attach.h"

#include "common/profiler.h"
#include "common/utils.h"
#include "gui/gui.h"
#include "platform/cursor.h"
#include "platform/input_settings.h"
#include "platform/windows/game_window.h"
#include "platform/windows/glfw_hooks.h"
#include "platform/windows/input_window_proc.h"
#include "render/render.h"
#include "runtime/app_state.h"
#include "version.h"

#include <array>
#include <cwctype>
#include <intrin.h>
#include <string>

extern "C" NTSYSAPI PVOID NTAPI RtlPcToFileHeader(PVOID PcValue, PVOID* BaseOfImage);

AtomicWndProc g_originalWndProc;
std::atomic<HWND> g_subclassedHwnd{ NULL };
std::atomic<bool> g_hwndChanged{ false };
// Set when the window was subclassed while in the background, cleared by the first focus message the
// subclassed procedure sees or by ApplyPendingInputState.
std::atomic<bool> g_pendingInitialInputStateApply{ false };

bool SubclassGameWindow(HWND hwnd) {
    if (!hwnd) return false;

    if (g_isShuttingDown.load()) return false;

    HWND currentSubclassed = g_subclassedHwnd.load();
    if (currentSubclassed == hwnd && g_originalWndProc != NULL) {
        const WNDPROC currentProc = reinterpret_cast<WNDPROC>(
            GetWindowLongPtr(hwnd, GWLP_WNDPROC));
        // Another mod can put its own procedure in front that still calls Toolscreen's. Installing again would make the
        // two call each other forever, so ask whether messages still get here.
        static WNDPROC s_chainedProc = NULL;
        if (currentProc == SubclassedWndProc || (currentProc != NULL && currentProc == s_chainedProc)) {
            return true;
        }
        s_chainedProc = NULL;
        DWORD_PTR answer = 0;
        if (currentProc != NULL &&
            SendMessageTimeoutW(hwnd, GetToolscreenIsInstalledMessageId(), 0, 0, SMTO_ABORTIFHUNG, 50, &answer) == 0) {
            return true; // No answer from a busy window. The next check asks again.
        }
        if (answer == 1) {
            s_chainedProc = currentProc;
            Log("Another window procedure was installed in front of Toolscreen's and still calls it; leaving it in place.");
            return true;
        }
        Log(
            "Minecraft replaced the Toolscreen window procedure after initial subclassing; installing it again.");
        g_originalWndProc = NULL;
        g_subclassedHwnd.store(NULL);
        currentSubclassed = NULL;
    }

    if (currentSubclassed != NULL && currentSubclassed != hwnd) {
        Log("Window handle changed from " + std::to_string(reinterpret_cast<uintptr_t>(currentSubclassed)) + " to " +
            std::to_string(reinterpret_cast<uintptr_t>(hwnd)) + " (likely fullscreen toggle)");
        g_originalWndProc = NULL;

        g_minecraftHwnd.store(hwnd);
        InvalidateTrackedGameTextureId(false);
        g_hwndChanged.store(true);
    }

    WNDPROC oldProc = (WNDPROC)SetWindowLongPtr(hwnd, GWLP_WNDPROC, (LONG_PTR)SubclassedWndProc);
    if (oldProc) {
        // A recreated fullscreen HWND cannot reuse source dimensions observed
        // for its predecessor. The active renderer will publish fresh geometry.
        InvalidateLatestGameViewportSize();
        g_originalWndProc = oldProc;
        g_subclassedHwnd.store(hwnd);
        if (IsWindowInForegroundTree(hwnd)) {
            g_pendingInitialInputStateApply.store(false, std::memory_order_release);
            g_gameWindowActive.store(true, std::memory_order_release);
            platform::ApplyPointerSpeed();
            platform::ApplyKeyRepeat();
            platform::ApplyCursorConfinement();
        } else {
            // The activation message may already have gone to the previous window procedure.
            g_pendingInitialInputStateApply.store(true, std::memory_order_release);
        }
        Log("Successfully subclassed window: " + std::to_string(reinterpret_cast<uintptr_t>(hwnd)));
        return true;
    } else {
        Log("ERROR: Failed to subclass window: " + std::to_string(reinterpret_cast<uintptr_t>(hwnd)));
        return false;
    }
}

GETCLIENTRECTPROC oGetClientRect = NULL;
std::atomic<HWND> g_lastLegacyLwjglResizeSyncHwnd{ NULL };
std::atomic<int> g_lastLegacyLwjglResizeSyncWidth{ 0 };
std::atomic<int> g_lastLegacyLwjglResizeSyncHeight{ 0 };
static __forceinline bool IsLegacyLwjglCaller(void* caller_address) {
    if (!caller_address) {
        return false;
    }

    struct CallerCacheEntry {
        void* caller = nullptr;
        bool isLegacyLwjgl = false;
    };

    constexpr size_t kCallerCacheSize = 32;
    constexpr size_t kCallerCacheMask = kCallerCacheSize - 1;
    thread_local std::array<CallerCacheEntry, kCallerCacheSize> callerCache{};

    const size_t cacheIndex = (reinterpret_cast<uintptr_t>(caller_address) >> 4) & kCallerCacheMask;
    CallerCacheEntry& entry = callerCache[cacheIndex];
    if (entry.caller == caller_address) {
        return entry.isLegacyLwjgl;
    }

    PVOID baseOfImage = nullptr;
    bool isLegacyLwjgl = false;
    if (RtlPcToFileHeader(caller_address, &baseOfImage) != NULL && baseOfImage != nullptr) {
        WCHAR modulePath[MAX_PATH] = {};
        DWORD len = GetModuleFileNameW(static_cast<HMODULE>(baseOfImage), modulePath, static_cast<DWORD>(std::size(modulePath)));
        if (len > 0) {
            std::wstring modulePathLower(modulePath, len);
            for (wchar_t& ch : modulePathLower) {
                ch = static_cast<wchar_t>(towlower(ch));
            }
            isLegacyLwjgl = modulePathLower.find(L"lwjgl") != std::wstring::npos;
        }
    }

    entry.caller = caller_address;
    entry.isLegacyLwjgl = isLegacyLwjgl;
    return isLegacyLwjgl;
}

static bool ShouldUseLegacyRequestedClientRect(HWND hwnd, int actualWidth, int actualHeight, int& outWidth, int& outHeight) {
    outWidth = 0;
    outHeight = 0;

    if (!hwnd || !IsWindow(hwnd)) {
        return false;
    }

    const HWND trackedHwnd = g_minecraftHwnd.load(std::memory_order_acquire);
    const HWND subclassedHwnd = g_subclassedHwnd.load(std::memory_order_acquire);
    if (hwnd != trackedHwnd && hwnd != subclassedHwnd) {
        return false;
    }

    int requestedWidth = 0;
    int requestedHeight = 0;
    int previousRequestedWidth = 0;
    int previousRequestedHeight = 0;
    if (!GetRecentRequestedWindowClientResizes(requestedWidth, requestedHeight, previousRequestedWidth, previousRequestedHeight)) {
        return false;
    }

    if (requestedWidth <= 0 || requestedHeight <= 0) {
        return false;
    }

    if (actualWidth <= 0 || actualHeight <= 0) {
        return false;
    }

    if (requestedWidth == actualWidth && requestedHeight == actualHeight) {
        return false;
    }

    outWidth = requestedWidth;
    outHeight = requestedHeight;
    return true;
}

static BOOL GetClientRectHook_Impl(GETCLIENTRECTPROC next, HWND hWnd, LPRECT lpRect) {
    if (!next) {
        return FALSE;
    }

    const BOOL result = next(hWnd, lpRect);
    if (!result || lpRect == nullptr) {
        return result;
    }

    if (!g_gameVersion.valid || g_gameVersion >= GameVersion(1, 13, 0)) {
        return result;
    }

    void* caller_address = _ReturnAddress();
    if (!IsLegacyLwjglCaller(caller_address)) {
        return result;
    }

    const int actualWidth = lpRect->right - lpRect->left;
    const int actualHeight = lpRect->bottom - lpRect->top;
    int requestedWidth = 0;
    int requestedHeight = 0;
    if (!ShouldUseLegacyRequestedClientRect(hWnd, actualWidth, actualHeight, requestedWidth, requestedHeight)) {
        return result;
    }

    lpRect->left = 0;
    lpRect->top = 0;
    lpRect->right = requestedWidth;
    lpRect->bottom = requestedHeight;
    return TRUE;
}

BOOL WINAPI hkGetClientRect(HWND hWnd, LPRECT lpRect) { return GetClientRectHook_Impl(oGetClientRect, hWnd, lpRect); }

void SyncLegacyLwjglRequestedResizeOnSwapThread(HWND hwnd) {
    if (!g_gameVersion.valid || g_gameVersion >= GameVersion(1, 13, 0)) {
        return;
    }

    if (!hwnd || !IsWindow(hwnd)) {
        return;
    }

    int requestedWidth = 0;
    int requestedHeight = 0;
    int previousRequestedWidth = 0;
    int previousRequestedHeight = 0;
    if (!GetRecentRequestedWindowClientResizes(requestedWidth, requestedHeight, previousRequestedWidth, previousRequestedHeight)) {
        return;
    }

    if (requestedWidth <= 0 || requestedHeight <= 0) {
        return;
    }

    const HWND lastSyncedHwnd = g_lastLegacyLwjglResizeSyncHwnd.load(std::memory_order_acquire);
    const int lastSyncedWidth = g_lastLegacyLwjglResizeSyncWidth.load(std::memory_order_acquire);
    const int lastSyncedHeight = g_lastLegacyLwjglResizeSyncHeight.load(std::memory_order_acquire);
    if (lastSyncedHwnd == hwnd && lastSyncedWidth == requestedWidth && lastSyncedHeight == requestedHeight) {
        return;
    }

    if (!PostMessageW(hwnd, WM_SIZE, SIZE_RESTORED, MAKELPARAM(requestedWidth, requestedHeight))) {
        Log("[WINDOW] Failed to post legacy LWJGL WM_SIZE resize request: " + std::to_string(requestedWidth) + "x" +
            std::to_string(requestedHeight) + ", error=" + std::to_string(GetLastError()));
        return;
    }

    g_lastLegacyLwjglResizeSyncHwnd.store(hwnd, std::memory_order_release);
    g_lastLegacyLwjglResizeSyncWidth.store(requestedWidth, std::memory_order_release);
    g_lastLegacyLwjglResizeSyncHeight.store(requestedHeight, std::memory_order_release);
}

static bool HasWindowClass(HWND hwnd, const wchar_t* expected) {
    wchar_t className[64]{};
    return GetClassNameW(hwnd, className, static_cast<int>(std::size(className))) && wcscmp(className, expected) == 0;
}

// LWJGL 2's Display, used before Minecraft 1.13. It has no GLFW or SDL window to track.
bool IsLegacyLwjglWindow(HWND hwnd) {
    DWORD pid = 0;
    return hwnd && GetWindowThreadProcessId(hwnd, &pid) != 0 && pid == GetCurrentProcessId() && HasWindowClass(hwnd, L"LWJGL");
}

// Top-level window classes that belong to the game itself: GLFW (LWJGL 3),
// SDL3, and LWJGL 2's Display.
static bool IsGameWindowClass(HWND hwnd) {
    return HasWindowClass(hwnd, L"GLFW30") || HasWindowClass(hwnd, L"SDL_app") || HasWindowClass(hwnd, L"LWJGL");
}

HWND FindGameWindow() {
    struct Search {
        HWND visible = NULL;
        HWND hidden = NULL;
    } search;
    EnumWindows(
        [](HWND hwnd, LPARAM param) -> BOOL {
            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            if (pid != GetCurrentProcessId() || !IsGameWindowClass(hwnd)) return TRUE;
            auto* result = reinterpret_cast<Search*>(param);
            if (IsWindowVisible(hwnd)) {
                result->visible = hwnd;
                return FALSE;
            }
            if (!result->hidden) result->hidden = hwnd;
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&search));
    return search.visible ? search.visible : search.hidden;
}

namespace platform {

void BeginGameFrame(WindowHandle window) {
    const HWND hwnd = static_cast<HWND>(window);
    if (const auto getCurrent = glfwGetCurrentContextProc.load(std::memory_order_acquire);
        getCurrent && getCurrent()) {
        ReplayPendingGlfwResizeCallbacksOnWindowThread(hwnd);
    }
    HWND previousHwnd = g_minecraftHwnd.load();
    if (hwnd != previousHwnd) {
        g_minecraftHwnd.store(hwnd);
        ApplyCursorConfinement();
    }
}

bool AttachToGameWindow(WindowHandle window) { return SubclassGameWindow(static_cast<HWND>(window)); }

void CheckGameWindowAttachment(WindowHandle window) {
    const HWND hwnd = static_cast<HWND>(window);
    bool shouldCheckSubclass = (g_gameVersion < GameVersion(1, 13, 0)) || (g_originalWndProc == NULL);

    if (shouldCheckSubclass && hwnd != NULL) {
        PROFILE_SCOPE_CAT("Window Subclassing", "SwapBuffers");
        SubclassGameWindow(hwnd);
    }
}

// Called once per presented frame by the active renderer. Applies the global input state that
// SubclassGameWindow deferred, once the window reaches the foreground without a focus message.
void ApplyPendingInputState(WindowHandle window) {
    const HWND hwnd = static_cast<HWND>(window);
    if (!g_pendingInitialInputStateApply.load(std::memory_order_acquire)) return;
    if (hwnd == NULL || hwnd != g_subclassedHwnd.load(std::memory_order_acquire) || !IsWindowInForegroundTree(hwnd)) return;
    if (!g_pendingInitialInputStateApply.exchange(false, std::memory_order_acq_rel)) return;

    g_isGameFocused.store(true, std::memory_order_release);
    g_gameWindowActive.store(true, std::memory_order_release);
    ApplyPointerSpeed();
    ApplyKeyRepeat();
    ApplyCursorConfinement();
    Log("Applied deferred input state: the game window reached the foreground without a focus message.");
}

} // namespace platform
