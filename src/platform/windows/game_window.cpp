#include "platform/windows/game_window.h"

#include "common/resize_perf.h"
#include "common/utils.h"
#include "gui/gui.h"
#include "platform/windows/input_window_proc.h"
#include "platform/windows/keyboard.h"
#include "platform/windows/window_attach.h"
#include "runtime/logic_thread.h"

#include <algorithm>
#include <mutex>
#include <string>
#include <unordered_map>

std::atomic<HWND> g_minecraftHwnd{ NULL };

bool IsWindowInForegroundTree(HWND hwnd) {
    if (hwnd == NULL || !IsWindow(hwnd)) { return false; }

    HWND foreground = GetForegroundWindow();
    if (foreground == NULL || !IsWindow(foreground)) { return false; }

    HWND hwndRootOwner = GetAncestor(hwnd, GA_ROOTOWNER);
    if (hwndRootOwner == NULL) { hwndRootOwner = hwnd; }

    HWND foregroundRootOwner = GetAncestor(foreground, GA_ROOTOWNER);
    if (foregroundRootOwner == NULL) { foregroundRootOwner = foreground; }

    return hwndRootOwner == foregroundRootOwner;
}

bool GetMonitorRectForWindow(HWND hwnd, RECT& outRect) {
    if (!hwnd) { return false; }

    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    if (!mon) {
        RECT wr{};
        if (GetWindowRect(hwnd, &wr)) {
            mon = MonitorFromRect(&wr, MONITOR_DEFAULTTONEAREST);
        }
    }
    if (!mon) { return false; }

    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfo(mon, &mi)) { return false; }

    outRect = mi.rcMonitor;
    return true;
}

bool GetWindowClientRectInScreen(HWND hwnd, RECT& outRect) {
    if (!hwnd) { return false; }

    RECT clientRect{};
    if (!GetClientRect(hwnd, &clientRect)) { return false; }

    POINT topLeft{ clientRect.left, clientRect.top };
    POINT bottomRight{ clientRect.right, clientRect.bottom };
    if (!ClientToScreen(hwnd, &topLeft) || !ClientToScreen(hwnd, &bottomRight)) { return false; }

    outRect.left = topLeft.x;
    outRect.top = topLeft.y;
    outRect.right = bottomRight.x;
    outRect.bottom = bottomRight.y;

    return (outRect.right > outRect.left) && (outRect.bottom > outRect.top);
}

UINT GetToolscreenBorderlessToggleMessageId() {
    static const UINT s_msg = RegisterWindowMessageA("Toolscreen_BorderlessToggle");
    return s_msg;
}

static bool GetCenteredWindowedRestoreRect(HWND hwnd, RECT& outRect) {
    RECT monitorRect{};
    if (!GetMonitorRectForWindow(hwnd, monitorRect)) {
        if (!GetWindowRect(hwnd, &monitorRect)) { return false; }
    }

    const int monitorW = monitorRect.right - monitorRect.left;
    const int monitorH = monitorRect.bottom - monitorRect.top;
    if (monitorW <= 0 || monitorH <= 0) { return false; }

    const int windowedW = (std::max)(1, monitorW / 2);
    const int windowedH = (std::max)(1, monitorH / 2);

    outRect.left = monitorRect.left + (monitorW - windowedW) / 2;
    outRect.top = monitorRect.top + (monitorH - windowedH) / 2;
    outRect.right = outRect.left + windowedW;
    outRect.bottom = outRect.top + windowedH;
    return true;
}

static bool ApplyCenteredWindowedRestore(HWND hwnd, UINT extraFlags, const char* source, RECT* appliedRect = nullptr) {
    if (!hwnd || !IsWindow(hwnd)) { return false; }

    if (IsIconic(hwnd) || IsZoomed(hwnd)) {
        ShowWindow(hwnd, SW_RESTORE);
    }

    RECT targetRect{};
    if (!GetCenteredWindowedRestoreRect(hwnd, targetRect)) { return false; }

    const int targetW = targetRect.right - targetRect.left;
    const int targetH = targetRect.bottom - targetRect.top;
    if (!SetWindowPos(hwnd, HWND_NOTOPMOST, targetRect.left, targetRect.top, targetW, targetH, SWP_NOOWNERZORDER | extraFlags)) {
        std::string src = source ? source : "unknown";
        Log("[WINDOW] SetWindowPos failed while centering windowed restore (" + src + "). Error=" + std::to_string(GetLastError()));
        return false;
    }

    if (appliedRect) { *appliedRect = targetRect; }
    return true;
}

bool CenterWindowedRestoreOnCurrentMonitor(HWND hwnd, const char* source) {
    RECT targetRect{};
    if (!ApplyCenteredWindowedRestore(hwnd, 0, source, &targetRect)) { return false; }

    const int targetW = targetRect.right - targetRect.left;
    const int targetH = targetRect.bottom - targetRect.top;
    std::string src = source ? source : "unknown";
    Log("[WINDOW] Centered windowed restore (" + src + ") -> " + std::to_string(targetW) + "x" + std::to_string(targetH) +
        " at " + std::to_string(targetRect.left) + "," + std::to_string(targetRect.top));
    return true;
}

bool RequestWindowClientResize(HWND hwnd, int width, int height, const char* source) {
    if (!hwnd || !IsWindow(hwnd) || width <= 0 || height <= 0) { return false; }
    if (!IsResolutionChangeSupported(g_gameVersion)) { return false; }
    // GLFW would take this WM_SIZE for the restore of its minimised fullscreen window and switch the desktop resolution.
    // The WM_SIZE of the real restore gets the size of the current mode anyway.
    if (IsIconic(hwnd) && (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST)) { return false; }

    static std::mutex s_resizeRequestMutex;
    static HWND s_lastHwnd = nullptr;
    static int s_lastWidth = 0;
    static int s_lastHeight = 0;
    static ULONGLONG s_lastPostedMs = 0;

    const ULONGLONG nowMs = GetTickCount64();

    std::lock_guard<std::mutex> lock(s_resizeRequestMutex);

    RememberRequestedWindowClientResize(width, height);

    if (s_lastHwnd == hwnd && s_lastWidth == width && s_lastHeight == height && (nowMs - s_lastPostedMs) <= 50) { return true; }

    if (!PostMessage(hwnd, WM_SIZE, SIZE_RESTORED, MAKELPARAM(width, height))) {
        DWORD err = GetLastError();
        std::string src = source ? source : "unknown";
        Log("[WINDOW] Failed to post WM_SIZE resize request (" + src + "): " + std::to_string(width) + "x" + std::to_string(height) +
            ", error=" + std::to_string(err));
        return false;
    }

    // The window procedure validates the GLFW generation and owner thread
    // before replaying.  Post unconditionally so native Vulkan works when a
    // launcher does not expose a version flag; ordinary WGL windows simply
    // reject the message without invoking GLFW.
    if (!PostMessage(hwnd, WM_TOOLSCREEN_INVOKE_GLFW_RESIZE_CALLBACKS, static_cast<WPARAM>(width), static_cast<LPARAM>(height))) {
        DWORD err = GetLastError();
        std::string src = source ? source : "unknown";
        Log("[WINDOW] Failed to post GLFW resize callback request (" + src + "): " + std::to_string(width) + "x" +
            std::to_string(height) + ", error=" + std::to_string(err));
        return false;
    }

    s_lastHwnd = hwnd;
    s_lastWidth = width;
    s_lastHeight = height;
    s_lastPostedMs = nowMs;

    InvalidateTrackedGameTextureId(false, false);
    return true;
}

void ToggleBorderlessWindowedFullscreen(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) { return; }

    const DWORD windowThreadId = GetWindowThreadProcessId(hwnd, nullptr);
    const DWORD currentThreadId = GetCurrentThreadId();
    if (windowThreadId != 0 && windowThreadId != currentThreadId) {
        const UINT msg = GetToolscreenBorderlessToggleMessageId();
        if (!PostMessage(hwnd, msg, 0, 0)) {
            Log("[WINDOW] Failed to post borderless toggle request to window thread. Error=" + std::to_string(GetLastError()));
        }
        return;
    }

    struct BorderlessWindowState {
        bool active = false;
        bool saved = false;
        DWORD savedStyle = 0;
        DWORD savedExStyle = 0;
    };

    static std::mutex s_borderlessMutex;
    static std::unordered_map<HWND, BorderlessWindowState> s_borderlessStateByHwnd;

    std::lock_guard<std::mutex> lock(s_borderlessMutex);
    BorderlessWindowState& state = s_borderlessStateByHwnd[hwnd];

    // WS_MINIMIZE would minimise the window again when the style is written back.
    DWORD beforeStyle = static_cast<DWORD>(GetWindowLongPtr(hwnd, GWL_STYLE)) & ~WS_MINIMIZE;
    DWORD beforeExStyle = static_cast<DWORD>(GetWindowLongPtr(hwnd, GWL_EXSTYLE));

    // The game's own fullscreen switch gave the window its border back.
    if ((beforeStyle & WS_CAPTION) == WS_CAPTION || (beforeStyle & WS_THICKFRAME)) { state = {}; }

    ResizePerf::Trigger(state.active ? "borderless_off" : "borderless_on");

    RECT targetRect{};
    if (!GetMonitorRectForWindow(hwnd, targetRect)) {
        if (!GetWindowRect(hwnd, &targetRect)) { return; }
    }

    const int targetW = (targetRect.right - targetRect.left);
    const int targetH = (targetRect.bottom - targetRect.top);

    RECT beforeRect{};
    if (!GetWindowRect(hwnd, &beforeRect)) { return; }

    const int beforeW = beforeRect.right - beforeRect.left;
    const int beforeH = beforeRect.bottom - beforeRect.top;

    auto setWindowLongChecked = [&](int index, DWORD value) {
        SetLastError(0);
        LONG_PTR prev = SetWindowLongPtr(hwnd, index, static_cast<LONG_PTR>(value));
        if (prev == 0 && GetLastError() != 0) {
            Log("[WINDOW] SetWindowLongPtr failed (index=" + std::to_string(index) + ", error=" + std::to_string(GetLastError()) + ")");
            return false;
        }
        return true;
    };

    auto rollbackWindowState = [&]() {
        SetWindowLongPtr(hwnd, GWL_STYLE, static_cast<LONG_PTR>(beforeStyle));
        SetWindowLongPtr(hwnd, GWL_EXSTYLE, static_cast<LONG_PTR>(beforeExStyle));
        if (beforeW > 0 && beforeH > 0) {
            SetWindowPos(hwnd, HWND_NOTOPMOST, beforeRect.left, beforeRect.top, beforeW, beforeH, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        } else {
            SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOOWNERZORDER | SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE);
        }
    };

    if (!state.active) {
        state.savedStyle = beforeStyle;
        state.savedExStyle = beforeExStyle;
        state.saved = true;

        if (IsIconic(hwnd) || IsZoomed(hwnd)) {
            ShowWindow(hwnd, SW_RESTORE);
        }

        bool ok = true;

        DWORD style = beforeStyle;
        style &= ~(WS_POPUP | WS_CAPTION | WS_BORDER | WS_DLGFRAME | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU);
        style |= WS_OVERLAPPED;
        if (style != beforeStyle) {
            ok = setWindowLongChecked(GWL_STYLE, style);
        }

        DWORD exStyle = beforeExStyle;
        exStyle &= ~(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_DLGMODALFRAME | WS_EX_STATICEDGE);
        exStyle |= WS_EX_APPWINDOW;
        if (ok && exStyle != beforeExStyle) {
            ok = setWindowLongChecked(GWL_EXSTYLE, exStyle);
        }

        if (ok) {
            ok = SetWindowPos(hwnd, HWND_NOTOPMOST, targetRect.left, targetRect.top, targetW, targetH, SWP_NOOWNERZORDER | SWP_FRAMECHANGED) !=
                 FALSE;
            if (!ok) { Log("[WINDOW] SetWindowPos failed while enabling borderless. Error=" + std::to_string(GetLastError())); }
        }

        if (!ok) {
            rollbackWindowState();
            return;
        }

        InvalidateTrackedGameTextureId(false, false);
        state.active = true;
        RequestScreenMetricsRecalculation();
        RequestCurrentModeClientResizeSync(hwnd, "window:borderless_on");
        Log("[WINDOW] Toggled borderless ON (" + std::to_string(targetW) + "x" + std::to_string(targetH) + ")");
    } else {
        if (IsIconic(hwnd) || IsZoomed(hwnd)) {
            ShowWindow(hwnd, SW_RESTORE);
        }

        bool ok = true;

        DWORD targetStyle = state.saved ? state.savedStyle : beforeStyle;
        targetStyle &= ~(WS_POPUP);
        targetStyle |= WS_OVERLAPPEDWINDOW;
        if (targetStyle != beforeStyle) {
            ok = setWindowLongChecked(GWL_STYLE, targetStyle);
        }

        DWORD targetExStyle = state.saved ? state.savedExStyle : beforeExStyle;
        targetExStyle &= ~(WS_EX_TOPMOST | WS_EX_TOOLWINDOW);
        targetExStyle |= WS_EX_APPWINDOW;
        if (ok && targetExStyle != beforeExStyle) {
            ok = setWindowLongChecked(GWL_EXSTYLE, targetExStyle);
        }

        RECT centeredRect{};
        if (ok) {
            ok = ApplyCenteredWindowedRestore(hwnd, SWP_FRAMECHANGED, "window:borderless_off", &centeredRect);
        }

        if (!ok) {
            rollbackWindowState();
            return;
        }

        InvalidateTrackedGameTextureId(false, false);
        state.active = false;
        RequestScreenMetricsRecalculation();
        RequestCurrentModeClientResizeSync(hwnd, "window:borderless_off");
        const int centeredW = centeredRect.right - centeredRect.left;
        const int centeredH = centeredRect.bottom - centeredRect.top;
        Log("[WINDOW] Toggled borderless OFF -> windowed centered (" + std::to_string(centeredW) + "x" + std::to_string(centeredH) + ")");
    }
}

namespace platform {

namespace {

ScreenRect ToScreenRect(const RECT& rect) {
    return { static_cast<int>(rect.left), static_cast<int>(rect.top), static_cast<int>(rect.right), static_cast<int>(rect.bottom) };
}

} // namespace

WindowHandle GetGameWindow() { return g_minecraftHwnd.load(std::memory_order_acquire); }

void SetGameWindow(WindowHandle window) { g_minecraftHwnd.store(static_cast<HWND>(window)); }

bool IsWindowUsable(WindowHandle window) { return window && IsWindow(static_cast<HWND>(window)); }

bool IsWindowOfThisProcess(WindowHandle window) {
    const HWND hwnd = static_cast<HWND>(window);
    DWORD pid = 0;
    return hwnd && IsWindow(hwnd) &&
           GetWindowThreadProcessId(hwnd, &pid) != 0 &&
           pid == GetCurrentProcessId();
}

bool IsWindowThread(WindowHandle window) {
    return GetWindowThreadProcessId(static_cast<HWND>(window), nullptr) == GetCurrentThreadId();
}

bool HasWindowFrame(WindowHandle window) { return (GetWindowLongPtrW(static_cast<HWND>(window), GWL_STYLE) & WS_CAPTION) != 0; }

bool IsWindowFocused(WindowHandle window) {
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
    if (AreHeldKeysSetForTest()) { return true; }
#endif
    return IsWindowInForegroundTree(static_cast<HWND>(window));
}

bool GetClientSize(WindowHandle window, int& width, int& height) {
    RECT clientRect{};
    if (!GetClientRect(static_cast<HWND>(window), &clientRect)) { return false; }
    width = clientRect.right - clientRect.left;
    height = clientRect.bottom - clientRect.top;
    return true;
}

bool GetClientRectOnScreen(WindowHandle window, ScreenRect& rect) {
    RECT clientRect{};
    if (!GetWindowClientRectInScreen(static_cast<HWND>(window), clientRect)) { return false; }
    rect = ToScreenRect(clientRect);
    return true;
}

bool GetDisplayRect(WindowHandle window, ScreenRect& rect) {
    RECT monitorRect{};
    if (!GetMonitorRectForWindow(static_cast<HWND>(window), monitorRect)) { return false; }
    rect = ToScreenRect(monitorRect);
    return true;
}

void GetMainDisplaySize(int& width, int& height) {
    width = GetSystemMetrics(SM_CXSCREEN);
    height = GetSystemMetrics(SM_CYSCREEN);
}

bool RequestGameResize(WindowHandle window, int width, int height, const char* source) {
    return RequestWindowClientResize(static_cast<HWND>(window), width, height, source);
}

void ToggleBorderless(WindowHandle window) { ToggleBorderlessWindowedFullscreen(static_cast<HWND>(window)); }

bool QueueBorderlessToggle(WindowHandle window) {
    if (g_originalWndProc == NULL) {
        // Wait until SubclassedWndProc is active so the custom toggle message is handled on the window thread.
        return false;
    }

    const UINT toggleMsg = GetToolscreenBorderlessToggleMessageId();
    if (!PostMessage(static_cast<HWND>(window), toggleMsg, 0, 0)) {
        Log("[LogicThread] Failed to queue auto-borderless message. Error=" + std::to_string(GetLastError()));
        return false;
    }
    return true;
}

} // namespace platform
