#include "platform/windows/window_capture.h"

#include "common/utils.h"
#include "features/window_overlay.h"
#include "platform/windows/game_window.h"
#include "platform/windows/input_message.h"

#include <dwmapi.h>

#include <algorithm>
#include <chrono>
#include <memory>
#include <new>
#include <string>
#include <vector>

#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "msimg32.lib")

#ifndef DWMWA_CLOAKED
#define DWMWA_CLOAKED 14
#endif

static HWND ToHwnd(platform::ForeignWindowId id) { return reinterpret_cast<HWND>(id); }
static platform::ForeignWindowId ToForeignWindowId(HWND hwnd) { return reinterpret_cast<platform::ForeignWindowId>(hwnd); }

static std::string GetWindowTitleUtf8(HWND hwnd) {
    wchar_t title[256] = {};
    return WideToUtf8(std::wstring(title, GetWindowTextW(hwnd, title, static_cast<int>(std::size(title)))));
}

static std::string GetWindowClassUtf8(HWND hwnd) {
    wchar_t className[256] = {};
    return WideToUtf8(std::wstring(className, GetClassNameW(hwnd, className, static_cast<int>(std::size(className)))));
}

static std::string GetExecutableNameFromWindow(HWND hwnd) {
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

static void ForceWindowOverlayRedraw(HWND targetHwnd) {
    if (!targetHwnd || !IsWindow(targetHwnd)) { return; }

    InvalidateRect(targetHwnd, NULL, FALSE);
    RedrawWindow(targetHwnd, NULL, NULL, RDW_INVALIDATE | RDW_FRAME | RDW_ALLCHILDREN);

    constexpr UINT kForceUpdateMessageTimeoutMs = 16;
    SendMessageTimeoutW(targetHwnd, WM_PAINT, 0, 0, SMTO_ABORTIFHUNG | SMTO_NORMAL, kForceUpdateMessageTimeoutMs, nullptr);
    SendMessageTimeoutW(targetHwnd, WM_CAPTURECHANGED, 0, 0, SMTO_ABORTIFHUNG | SMTO_NORMAL, kForceUpdateMessageTimeoutMs, nullptr);
}

bool IsWindowResponding(HWND hwnd) {
    if (IsHungAppWindow(hwnd)) { return false; }
    constexpr UINT kResponseTimeoutMs = 500;
    SetLastError(ERROR_SUCCESS);
    return SendMessageTimeoutW(hwnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG | SMTO_NORMAL, kResponseTimeoutMs, nullptr) != 0 ||
           GetLastError() != ERROR_TIMEOUT;
}

static BOOL CALLBACK EnumWindowsCallback(HWND hwnd, LPARAM lParam) {
    std::vector<platform::ForeignWindowInfo>* windows = reinterpret_cast<std::vector<platform::ForeignWindowInfo>*>(lParam);

    // Prevent selecting our own game window / helper windows as capture targets.
    // Since Toolscreen is injected, windows owned by this process are the game (and any of our helpers).
    if (platform::IsForeignWindowOfThisProcess(ToForeignWindowId(hwnd))) { return TRUE; }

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

    platform::ForeignWindowInfo info;
    info.title = title;
    info.className = className;
    info.executableName = executableName;
    info.id = ToForeignWindowId(hwnd);

    windows->push_back(info);

    return TRUE;
}

namespace platform {

namespace {

class GdiWindowCapturer final : public WindowCapturer {
  public:
    GdiWindowCapturer() = default;
    GdiWindowCapturer(int initialWidth, int initialHeight) : width(initialWidth), height(initialHeight) {}
    ~GdiWindowCapturer() override { delete[] pixelData; }
    WindowCaptureResult Capture(ForeignWindowId id, const WindowCaptureOptions& options, WindowCaptureImage& image) override;
    void Suspend() override {}

  private:
    unsigned char* pixelData = nullptr;
    int width = 0;
    int height = 0;
    std::chrono::steady_clock::time_point nextResponseCheck; // Later than now if the target answers, but slowly
};

WindowCaptureResult GdiWindowCapturer::Capture(ForeignWindowId id, const WindowCaptureOptions& options, WindowCaptureImage& image) {
    const HWND targetHwnd = ToHwnd(id);

    BOOL isCloaked = FALSE;
    HRESULT hr = DwmGetWindowAttribute(targetHwnd, DWMWA_CLOAKED, &isCloaked, sizeof(isCloaked));
    bool windowIsCloaked = SUCCEEDED(hr) && isCloaked;
    bool windowIsIconic = IsIconic(targetHwnd);
    image.minimized = windowIsIconic;

    // We avoid it for cloaked/iconic windows since they may not render properly
    bool shouldAvoidPrintWindow = windowIsCloaked || windowIsIconic;

    if (options.method != "BitBlt" && !shouldAvoidPrintWindow) {
        const auto checkStart = std::chrono::steady_clock::now();
        const bool fullCheck = checkStart >= nextResponseCheck;
        const bool responding = fullCheck ? IsWindowResponding(targetHwnd) : !IsHungAppWindow(targetHwnd);
        const auto checkEnd = std::chrono::steady_clock::now();
        if (!responding) {
            return WindowCaptureResult::NotResponding;
        }
        // A program that handles messages once per frame answers late, so asking it before every capture would slow the captures down.
        if (fullCheck && checkEnd - checkStart > std::chrono::milliseconds(2)) {
            nextResponseCheck = checkEnd + std::chrono::seconds(1);
        }
    }

    if (options.forceUpdate) { ForceWindowOverlayRedraw(targetHwnd); }

    RECT clientRect;
    if (!GetClientRect(targetHwnd, &clientRect)) { return WindowCaptureResult::NothingToCapture; }

    int windowWidth = clientRect.right - clientRect.left;
    int windowHeight = clientRect.bottom - clientRect.top;

    if (windowWidth <= 0 || windowHeight <= 0) { return WindowCaptureResult::NothingToCapture; }

    int captureWidth = windowWidth;
    int captureHeight = windowHeight;

    image.width = captureWidth;
    image.height = captureHeight;
    if (IsWindowCaptureTooLarge(captureWidth, captureHeight)) { return WindowCaptureResult::TooLarge; }

    HDC hdcScreen = GetDC(NULL);
    HDC hdcMem = CreateCompatibleDC(hdcScreen);

    if (!hdcScreen || !hdcMem) {
        if (hdcScreen) ReleaseDC(NULL, hdcScreen);
        if (hdcMem) DeleteDC(hdcMem);
        return WindowCaptureResult::NothingToCapture;
    }

    HBITMAP hBitmap = CreateCompatibleBitmap(hdcScreen, captureWidth, captureHeight);
    if (!hBitmap) {
        ReleaseDC(NULL, hdcScreen);
        DeleteDC(hdcMem);
        return WindowCaptureResult::NothingToCapture;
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

    if (options.method == "BitBlt") {
        // Note: BitBlt requires GetDC which CAN cause flicker on some windows
        hdcWindow = GetDC(targetHwnd);
        if (hdcWindow) { result = BitBlt(hdcMem, 0, 0, captureWidth, captureHeight, hdcWindow, 0, 0, SRCCOPY); }
    } else {
        // Windows 10+ method (default): Uses PrintWindow with PW_RENDERFULLCONTENT
        if (!shouldAvoidPrintWindow) {
            result = PrintWindow(targetHwnd, hdcMem, PW_RENDERFULLCONTENT | (options.includeFrame ? 0 : PW_CLIENTONLY));
            usedPrintWindow = true;
        }
        if (!result) {
            hdcWindow = GetDC(targetHwnd);
            if (hdcWindow) { result = BitBlt(hdcMem, 0, 0, captureWidth, captureHeight, hdcWindow, 0, 0, SRCCOPY); }
        }
    }

    SetROP2(hdcMem, oldROP);

    // A buffer is also missing if there was not enough memory for it last time.
    if (!pixelData || width != captureWidth || height != captureHeight) {
        if (pixelData) {
            delete[] pixelData;
            pixelData = nullptr;
        }
        width = captureWidth;
        height = captureHeight;
        size_t bufferSize = static_cast<size_t>(captureWidth) * static_cast<size_t>(captureHeight) * 4;
        pixelData = new (std::nothrow) unsigned char[bufferSize];
        if (!pixelData) {
            Log("[WindowOverlay] Not enough memory for a buffer of " + std::to_string(bufferSize) + " bytes");
            SelectObject(hdcMem, hOldBitmap);
            DeleteObject(hBitmap);
            DeleteDC(hdcMem);
            if (hdcWindow) { ReleaseDC(targetHwnd, hdcWindow); }
            ReleaseDC(NULL, hdcScreen);
            return WindowCaptureResult::NothingToCapture;
        }
    }

    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = captureWidth;
    bmi.bmiHeader.biHeight = -captureHeight;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    int scanlines = GetDIBits(hdcScreen, hBitmap, 0, captureHeight, pixelData, &bmi, DIB_RGB_COLORS);

    SelectObject(hdcMem, hOldBitmap);
    DeleteObject(hBitmap);
    DeleteDC(hdcMem);
    if (hdcWindow) { ReleaseDC(targetHwnd, hdcWindow); }
    ReleaseDC(NULL, hdcScreen);

    if (scanlines != captureHeight) { return WindowCaptureResult::Failed; }

    image.bgra = pixelData;
    image.drawn = result;
    return WindowCaptureResult::Captured;
}

} // namespace

std::unique_ptr<WindowCapturer> CreateWindowCapturer() { return std::make_unique<GdiWindowCapturer>(); }

}

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
std::unique_ptr<platform::WindowCapturer> CreateWindowCapturerWithoutBufferForTest(int width, int height) {
    return std::make_unique<platform::GdiWindowCapturer>(width, height);
}
#endif

namespace platform {

void VisitForeignWindows(const ForeignWindowVisitor& visit) {
    EnumWindows(
        [](HWND hwnd, LPARAM lParam) -> BOOL {
            if (IsForeignWindowOfThisProcess(ToForeignWindowId(hwnd))) { return TRUE; }

            // Skip invisible windows
            if (!IsWindowVisible(hwnd)) { return TRUE; }

            std::string title = GetWindowTitleUtf8(hwnd);
            std::string className = GetWindowClassUtf8(hwnd);

            return (*reinterpret_cast<const ForeignWindowVisitor*>(lParam))(ToForeignWindowId(hwnd), title, className);
        },
        reinterpret_cast<LPARAM>(&visit));
}

std::vector<ForeignWindowInfo> ListSelectableWindows() {
    std::vector<ForeignWindowInfo> windows;
    EnumWindows(EnumWindowsCallback, reinterpret_cast<LPARAM>(&windows));
    return windows;
}

std::string GetForeignWindowExecutable(ForeignWindowId id) { return GetExecutableNameFromWindow(ToHwnd(id)); }

bool IsForeignWindowAlive(ForeignWindowId id) { return IsWindow(ToHwnd(id)); }

bool IsForeignWindowShown(ForeignWindowId id) { return IsWindowVisible(ToHwnd(id)); }

bool IsForeignWindowOfThisProcess(ForeignWindowId id) {
    HWND gameHwnd = g_minecraftHwnd.load(std::memory_order_relaxed);
    if (gameHwnd && ToHwnd(id) == gameHwnd) { return true; }
    DWORD pid = 0;
    GetWindowThreadProcessId(ToHwnd(id), &pid);
    return pid != 0 && pid == GetCurrentProcessId();
}

std::string ToLegacyText(const std::string& utf8) {
    const std::wstring wide = Utf8ToWide(utf8);
    const int size = WideCharToMultiByte(CP_ACP, 0, wide.data(), static_cast<int>(wide.size()), NULL, 0, NULL, NULL);
    std::string ansi((std::max)(0, size), '\0');
    WideCharToMultiByte(CP_ACP, 0, wide.data(), static_cast<int>(wide.size()), ansi.data(), size, NULL, NULL);
    return ansi;
}

bool HasWindowCapturePermission() { return true; }

void RequestWindowCapturePermission() {}

bool HasWindowInputPermission() { return true; }

void RequestWindowInputPermission() {}

void GetForeignWindowContentOffset(ForeignWindowId id, int& x, int& y) {
    x = 0;
    y = 0;
    RECT windowRect;
    POINT clientOrigin = { 0, 0 };
    if (GetWindowRect(ToHwnd(id), &windowRect) && ClientToScreen(ToHwnd(id), &clientOrigin)) {
        x = clientOrigin.x - windowRect.left;
        y = clientOrigin.y - windowRect.top;
    }
}

void NotifyForeignWindowFocus(ForeignWindowId id, bool focused) {
    const HWND targetHwnd = ToHwnd(id);
    if (focused) {
        PostMessage(targetHwnd, WM_SETFOCUS, 0, 0);
        PostMessage(targetHwnd, WM_ACTIVATE, WA_ACTIVE, 0);
    } else {
        PostMessage(targetHwnd, WM_KILLFOCUS, 0, 0);
        PostMessage(targetHwnd, WM_ACTIVATE, WA_INACTIVE, 0);
    }
}

bool ForwardMouseToWindow(ForeignWindowId id, const InputEvent& event, int contentX, int contentY) {
    const Win32Message& message = GetWin32Message(event);
    LPARAM lParam = MAKELPARAM(contentX, contentY);

    PostMessage(ToHwnd(id), message.uMsg, message.wParam, lParam);

    return true;
}

bool ForwardScrollToWindow(ForeignWindowId id, const InputEvent& event, const ScreenPoint* contentPosition) {
    const HWND targetHwnd = ToHwnd(id);
    int windowX, windowY;
    if (contentPosition) {
        windowX = contentPosition->x;
        windowY = contentPosition->y;
    } else {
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
    const Win32Message& message = GetWin32Message(event);
    SendNotifyMessage(targetHwnd, message.uMsg, message.wParam, wheelLParam);
    return true;
}

bool ForwardKeyToWindow(ForeignWindowId id, const InputEvent& event) {
    // The target's own message loop turns this into WM_CHAR.
    const Win32Message& message = GetWin32Message(event);
    PostMessage(ToHwnd(id), message.uMsg, message.wParam, message.lParam);

    return true;
}

} // namespace platform
