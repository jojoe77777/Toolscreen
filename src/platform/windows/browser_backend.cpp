#include "platform/browser_backend.h"

#include "common/utils.h"
#include "features/browser_overlay.h"
#include "gui/gui.h"
#include "platform/windows/dll_main.h"
#include "third_party/stb_image.h"

#include <WebView2.h>
#include <WebView2EnvironmentOptions.h>
#include <wrl.h>
#include <array>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <objidl.h>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <windows.h>

using Microsoft::WRL::ComPtr;

namespace {

constexpr wchar_t kBrowserOverlayHostClassName[] = L"ToolscreenBrowserOverlayHostWindow";
constexpr int kBrowserOverlayOffscreenPos = -32000;
constexpr size_t kBrowserOverlayEnvironmentCount = 4;
constexpr int kBrowserOverlayMaxRecreateAttempts = 5;
constexpr auto kBrowserOverlayRecreateDelay = std::chrono::seconds(5);

struct BrowserOverlayEnvironmentState {
    ComPtr<ICoreWebView2Environment> environment;
    std::atomic<bool> requested{ false };
    std::atomic<bool> ready{ false };
    std::atomic<bool> failed{ false };
    std::atomic<HRESULT> failure{ S_OK };
};

struct BrowserEntry {
    BrowserOverlaySettings settings;

    HWND hostWindow = nullptr;
    ComPtr<ICoreWebView2Environment> environment; // The one the controller was created from
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> webview;
    EventRegistrationToken contentLoadingToken{};
    EventRegistrationToken navigationCompletedToken{};
    EventRegistrationToken processFailedToken{};
    bool hasSeenContentLoading = false;
    bool captureInFlight = false;
    bool controllerCreationPending = false;
    bool controllerCreationFailed = false;
    bool pendingReload = false;
    bool needsRecreate = false; // The browser process is gone, so the controller cannot be used again
    int recreateAttempts = 0;
    std::chrono::steady_clock::time_point lastRecreateTime{};
    uint64_t latestQueuedDecodeSequence = 0;
    std::chrono::steady_clock::time_point lastCaptureTime{};
    std::chrono::steady_clock::time_point lastReloadTime{};
    std::vector<unsigned char> capturedPixels;
};

struct BrowserOverlayEncodedFrame {
    std::string overlayId;
    uint64_t sequence = 0;
    std::vector<stbi_uc> encodedBytes;
};

// These hold WebView2 objects, which cannot be released once the process exits. Never destroyed, see g_monitorThread.
auto& g_browsers = *new std::map<std::string, std::shared_ptr<BrowserEntry>>;
auto& g_browserOverlayEnvironments = *new std::array<BrowserOverlayEnvironmentState, kBrowserOverlayEnvironmentCount>;
std::mutex g_browsersMutex; // Can be held while shared code takes its own lock, never the other way round

std::atomic<bool> g_stopBrowserOverlayThread{ false };
std::thread& g_browserOverlayThread = *new std::thread;
std::thread& g_browserOverlayDecodeThread = *new std::thread;

std::map<std::string, BrowserOverlayEncodedFrame> g_browserOverlayPendingDecodeFrames;
std::mutex g_browserOverlayDecodeMutex;
std::condition_variable g_browserOverlayDecodeCv;

std::atomic<bool> g_browserOverlayHostClassRegistered{ false };

void LogBrowserOverlayMessage(const std::string& message);

void SetBrowserOverlayStatus(BrowserEntry& entry, BrowserOverlayStatus status, int code = 0) {
    browser_overlay_frames::SetStatus(entry.settings.name, { status, code });
}

void SetBrowserOverlayLoadStatus(BrowserEntry& entry, BrowserOverlayStatusInfo info) {
    browser_overlay_frames::SetLoadStatus(entry.settings.name, info);
}

BrowserOverlayStatusInfo GetBrowserOverlayLoadFailure(COREWEBVIEW2_WEB_ERROR_STATUS error, int httpStatus) {
    if (httpStatus >= 400) { return { BrowserOverlayStatus::HttpError, httpStatus }; }

    const int code = static_cast<int>(error);
    switch (error) {
    case COREWEBVIEW2_WEB_ERROR_STATUS_HOST_NAME_NOT_RESOLVED:
        return { BrowserOverlayStatus::AddressNotFound, code };
    case COREWEBVIEW2_WEB_ERROR_STATUS_SERVER_UNREACHABLE:
    case COREWEBVIEW2_WEB_ERROR_STATUS_CANNOT_CONNECT:
    case COREWEBVIEW2_WEB_ERROR_STATUS_DISCONNECTED:
        return { BrowserOverlayStatus::CannotConnect, code };
    case COREWEBVIEW2_WEB_ERROR_STATUS_TIMEOUT:
        return { BrowserOverlayStatus::TimedOut, code };
    case COREWEBVIEW2_WEB_ERROR_STATUS_CERTIFICATE_COMMON_NAME_IS_INCORRECT:
    case COREWEBVIEW2_WEB_ERROR_STATUS_CERTIFICATE_EXPIRED:
    case COREWEBVIEW2_WEB_ERROR_STATUS_CERTIFICATE_REVOKED:
    case COREWEBVIEW2_WEB_ERROR_STATUS_CERTIFICATE_IS_INVALID:
        return { BrowserOverlayStatus::BadCertificate, code };
    default:
        return { BrowserOverlayStatus::LoadFailed, code };
    }
}

LRESULT CALLBACK BrowserOverlayHostWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

bool EnsureBrowserOverlayHostClass() {
    if (g_browserOverlayHostClassRegistered.load(std::memory_order_acquire)) {
        return true;
    }

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = BrowserOverlayHostWndProc;
    wc.hInstance = g_hModule ? g_hModule : GetModuleHandleW(nullptr);
    wc.lpszClassName = kBrowserOverlayHostClassName;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);

    if (!RegisterClassExW(&wc)) {
        const DWORD lastError = GetLastError();
        if (lastError != ERROR_CLASS_ALREADY_EXISTS) {
            LogBrowserOverlayMessage("[BrowserOverlay] Failed to register host window class: " + std::to_string(lastError));
            return false;
        }
    }

    g_browserOverlayHostClassRegistered.store(true, std::memory_order_release);
    return true;
}

std::wstring GetBrowserOverlayUserDataFolder() {
    std::filesystem::path basePath;
    if (!g_toolscreenPath.empty()) {
        basePath = std::filesystem::path(g_toolscreenPath);
    } else {
        basePath = std::filesystem::temp_directory_path() / L"Toolscreen";
    }

    const std::filesystem::path userDataPath = basePath / L"browser-overlay-webview2";
    std::error_code ec;
    std::filesystem::create_directories(userDataPath, ec);
    return userDataPath.wstring();
}

size_t GetBrowserOverlayEnvironmentIndex(bool allowSystemMediaKeys, bool hardwareAcceleration) {
    size_t index = allowSystemMediaKeys ? 1u : 0u;
    if (hardwareAcceleration) {
        index += 2u;
    }
    return index;
}

std::wstring GetBrowserOverlayEnvironmentModeName(bool allowSystemMediaKeys, bool hardwareAcceleration) {
    return std::wstring(allowSystemMediaKeys ? L"media-keys-enabled" : L"media-keys-disabled") +
           (hardwareAcceleration ? L"_gpu-enabled" : L"_gpu-disabled");
}

std::string GetBrowserOverlayEnvironmentModeLabel(bool allowSystemMediaKeys, bool hardwareAcceleration) {
    return std::string(allowSystemMediaKeys ? "system media keys enabled" : "system media keys disabled") + ", " +
           (hardwareAcceleration ? "hardware acceleration enabled" : "hardware acceleration disabled");
}

void LogBrowserOverlayMessage(const std::string& message) {
    LogCategory("browser_overlay", message);
}

std::wstring GetBrowserOverlayUserDataFolder(bool allowSystemMediaKeys, bool hardwareAcceleration) {
    const std::filesystem::path userDataPath =
        std::filesystem::path(GetBrowserOverlayUserDataFolder()) / GetBrowserOverlayEnvironmentModeName(allowSystemMediaKeys, hardwareAcceleration);
    std::error_code ec;
    std::filesystem::create_directories(userDataPath, ec);
    return userDataPath.wstring();
}

ComPtr<ICoreWebView2EnvironmentOptions> CreateBrowserOverlayEnvironmentOptions(bool allowSystemMediaKeys, bool hardwareAcceleration) {
    std::wstring additionalArgs;
    if (!allowSystemMediaKeys) {
        additionalArgs += L"--disable-features=HardwareMediaKeyHandling";
    }
    if (!hardwareAcceleration) {
        if (!additionalArgs.empty()) {
            additionalArgs += L" ";
        }
        additionalArgs += L"--disable-gpu";
    }
    if (additionalArgs.empty()) {
        return nullptr;
    }

    auto options = Microsoft::WRL::Make<CoreWebView2EnvironmentOptions>();
    if (!options) {
        return nullptr;
    }

    options->put_AdditionalBrowserArguments(additionalArgs.c_str());
    return options;
}

void PumpBrowserOverlayMessages() {
    MSG msg = {};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

std::string FormatHexResult(HRESULT value) {
    std::ostringstream stream;
    stream << "0x" << std::hex << static_cast<unsigned long>(value);
    return stream.str();
}

void AppendJavaScriptHexEscape(std::wstring& output, wchar_t value) {
    static constexpr wchar_t kHexDigits[] = L"0123456789ABCDEF";
    output += L"\\u";
    output.push_back(kHexDigits[(value >> 12) & 0xF]);
    output.push_back(kHexDigits[(value >> 8) & 0xF]);
    output.push_back(kHexDigits[(value >> 4) & 0xF]);
    output.push_back(kHexDigits[value & 0xF]);
}

std::wstring EscapeForJavaScriptStringLiteral(const std::wstring& input) {
    std::wstring escaped;
    escaped.reserve(input.size() + 16);
    escaped.push_back(L'\'');

    for (wchar_t ch : input) {
        switch (ch) {
        case L'\\':
            escaped += L"\\\\";
            break;
        case L'\'':
            escaped += L"\\'";
            break;
        case L'\r':
            escaped += L"\\r";
            break;
        case L'\n':
            escaped += L"\\n";
            break;
        case L'\t':
            escaped += L"\\t";
            break;
        default:
            if (ch < 0x20 || ch == 0x2028 || ch == 0x2029) {
                AppendJavaScriptHexEscape(escaped, ch);
            } else {
                escaped.push_back(ch);
            }
            break;
        }
    }

    escaped.push_back(L'\'');
    return escaped;
}

void ApplyBrowserOverlayInjectedStyles(BrowserEntry& entry) {
    if (!entry.webview) {
        return;
    }

    const std::wstring cssLiteral = EscapeForJavaScriptStringLiteral(Utf8ToWide(browser_overlay_frames::BuildInjectedCss(entry.settings)));
    const std::wstring script =
        LR"JS((() => {
    try {
        const styleId = '__toolscreen_browser_overlay_style';
        const cssText = )JS" +
        cssLiteral +
        LR"JS(;
        let style = document.getElementById(styleId);
        if (!cssText) {
            if (style) {
                style.remove();
            }
            return;
        }

        const root = document.head || document.documentElement || document.body;
        if (!root) {
            return;
        }

        if (!style) {
            style = document.createElement('style');
            style.id = styleId;
            root.appendChild(style);
        }

        style.textContent = cssText;
    } catch (e) {
    }
})();)JS";

    entry.webview->ExecuteScript(
        script.c_str(),
        Microsoft::WRL::Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
            [](HRESULT, PCWSTR) -> HRESULT { return S_OK; })
            .Get());
}

bool EnsureBrowserOverlayEnvironment(bool allowSystemMediaKeys, bool hardwareAcceleration) {
    BrowserOverlayEnvironmentState& environmentState =
        g_browserOverlayEnvironments[GetBrowserOverlayEnvironmentIndex(allowSystemMediaKeys, hardwareAcceleration)];

    if (environmentState.ready.load(std::memory_order_acquire)) {
        return true;
    }
    if (environmentState.failed.load(std::memory_order_acquire)) {
        return false;
    }
    if (environmentState.requested.exchange(true, std::memory_order_acq_rel)) {
        return environmentState.ready.load(std::memory_order_acquire);
    }

    HANDLE completionEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!completionEvent) {
        LogBrowserOverlayMessage("[BrowserOverlay] Failed to create WebView2 environment wait event.");
        environmentState.failure.store(E_FAIL, std::memory_order_relaxed);
        environmentState.failed.store(true, std::memory_order_release);
        return false;
    }

    HRESULT createResult = E_FAIL;
    ComPtr<ICoreWebView2Environment> createdEnvironment;
    const std::wstring userDataFolder = GetBrowserOverlayUserDataFolder(allowSystemMediaKeys, hardwareAcceleration);
    ComPtr<ICoreWebView2EnvironmentOptions> environmentOptions =
        CreateBrowserOverlayEnvironmentOptions(allowSystemMediaKeys, hardwareAcceleration);
    if ((!allowSystemMediaKeys || !hardwareAcceleration) && !environmentOptions) {
        LogBrowserOverlayMessage("[BrowserOverlay] Failed to create WebView2 environment options for " +
                                 GetBrowserOverlayEnvironmentModeLabel(allowSystemMediaKeys, hardwareAcceleration));
        CloseHandle(completionEvent);
        environmentState.failure.store(E_OUTOFMEMORY, std::memory_order_relaxed);
        environmentState.failed.store(true, std::memory_order_release);
        return false;
    }

    const HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
        nullptr,
        userDataFolder.c_str(),
        environmentOptions.Get(),
        Microsoft::WRL::Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
            [&createResult, &createdEnvironment, completionEvent](HRESULT result, ICoreWebView2Environment* environment) -> HRESULT {
                createResult = result;
                createdEnvironment = environment;
                SetEvent(completionEvent);
                return S_OK;
            })
            .Get());

    if (FAILED(hr)) {
        LogBrowserOverlayMessage("[BrowserOverlay] CreateCoreWebView2EnvironmentWithOptions failed: " + FormatHexResult(hr));
        CloseHandle(completionEvent);
        environmentState.failure.store(hr, std::memory_order_relaxed);
        environmentState.failed.store(true, std::memory_order_release);
        return false;
    }

    while (!g_stopBrowserOverlayThread.load(std::memory_order_acquire)) {
        PumpBrowserOverlayMessages();
        const DWORD waitResult = WaitForSingleObject(completionEvent, 10);
        if (waitResult == WAIT_OBJECT_0) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    CloseHandle(completionEvent);

    if (g_stopBrowserOverlayThread.load(std::memory_order_acquire)) {
        return false;
    }

    if (FAILED(createResult) || !createdEnvironment) {
        LogBrowserOverlayMessage("[BrowserOverlay] WebView2 environment creation failed: " + FormatHexResult(createResult));
        environmentState.failure.store(FAILED(createResult) ? createResult : E_FAIL, std::memory_order_relaxed);
        environmentState.failed.store(true, std::memory_order_release);
        return false;
    }

    environmentState.environment = createdEnvironment;
    environmentState.ready.store(true, std::memory_order_release);
    LogBrowserOverlayMessage("[BrowserOverlay] WebView2 environment initialized (" +
                             GetBrowserOverlayEnvironmentModeLabel(allowSystemMediaKeys, hardwareAcceleration) + ")");
    return true;
}

ICoreWebView2Environment* GetBrowserOverlayEnvironment(bool allowSystemMediaKeys, bool hardwareAcceleration) {
    if (!EnsureBrowserOverlayEnvironment(allowSystemMediaKeys, hardwareAcceleration)) {
        return nullptr;
    }

    return g_browserOverlayEnvironments[GetBrowserOverlayEnvironmentIndex(allowSystemMediaKeys, hardwareAcceleration)].environment.Get();
}

void EnqueueBrowserOverlayDecode(BrowserOverlayEncodedFrame&& frame) {
    {
        std::lock_guard<std::mutex> lock(g_browserOverlayDecodeMutex);
        auto& slot = g_browserOverlayPendingDecodeFrames[frame.overlayId];
        slot = std::move(frame);
    }
    g_browserOverlayDecodeCv.notify_one();
}

bool CaptureBrowserOverlayHostWindow(BrowserEntry& entry) {
    if (!entry.hostWindow || !IsWindow(entry.hostWindow) || !IsWindowVisible(entry.hostWindow)) {
        return false;
    }

    RECT clientRect{};
    if (!GetClientRect(entry.hostWindow, &clientRect)) {
        return false;
    }

    const int captureWidth = clientRect.right - clientRect.left;
    const int captureHeight = clientRect.bottom - clientRect.top;
    if (captureWidth <= 0 || captureHeight <= 0) {
        return false;
    }

    const size_t bufferSize = static_cast<size_t>(captureWidth) * static_cast<size_t>(captureHeight) * 4;
    if (bufferSize >= kBrowserOverlayMaxFrameBytes) {
        return false;
    }
    entry.capturedPixels.resize(bufferSize);

    HDC hdcScreen = GetDC(nullptr);
    HDC hdcMem = hdcScreen ? CreateCompatibleDC(hdcScreen) : nullptr;
    HDC hdcWindow = GetDC(entry.hostWindow);
    if (!hdcScreen || !hdcMem || !hdcWindow) {
        if (hdcWindow) {
            ReleaseDC(entry.hostWindow, hdcWindow);
        }
        if (hdcMem) {
            DeleteDC(hdcMem);
        }
        if (hdcScreen) {
            ReleaseDC(nullptr, hdcScreen);
        }
        return false;
    }

    HBITMAP hBitmap = CreateCompatibleBitmap(hdcScreen, captureWidth, captureHeight);
    if (!hBitmap) {
        ReleaseDC(entry.hostWindow, hdcWindow);
        DeleteDC(hdcMem);
        ReleaseDC(nullptr, hdcScreen);
        return false;
    }

    HBITMAP oldBitmap = static_cast<HBITMAP>(SelectObject(hdcMem, hBitmap));

    RECT clearRect = { 0, 0, captureWidth, captureHeight };
    FillRect(hdcMem, &clearRect, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));

    BOOL captureOk = PrintWindow(entry.hostWindow, hdcMem, PW_RENDERFULLCONTENT);
    if (!captureOk) {
        captureOk = BitBlt(hdcMem, 0, 0, captureWidth, captureHeight, hdcWindow, 0, 0, SRCCOPY | CAPTUREBLT);
    }

    bool success = false;
    if (captureOk) {
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = captureWidth;
        bmi.bmiHeader.biHeight = -captureHeight;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        const int scanlines = GetDIBits(hdcScreen, hBitmap, 0, captureHeight, entry.capturedPixels.data(), &bmi, DIB_RGB_COLORS);
        if (scanlines == captureHeight) {
            const size_t totalPixels = static_cast<size_t>(captureWidth) * static_cast<size_t>(captureHeight);
            for (size_t pixelIndex = 0; pixelIndex < totalPixels; ++pixelIndex) {
                unsigned char* pixel = &entry.capturedPixels[pixelIndex * 4];
                std::swap(pixel[0], pixel[2]);
                pixel[3] = 255;
            }

            browser_overlay_frames::SubmitFrame(entry.settings.name, entry.capturedPixels.data(), captureWidth, captureHeight, false);
            success = true;
        }
    }

    SelectObject(hdcMem, oldBitmap);
    DeleteObject(hBitmap);
    ReleaseDC(entry.hostWindow, hdcWindow);
    DeleteDC(hdcMem);
    ReleaseDC(nullptr, hdcScreen);
    return success;
}

void NavigateBrowserOverlay(BrowserEntry& entry) {
    if (!entry.webview) {
        return;
    }

    entry.pendingReload = false;
    entry.lastReloadTime = std::chrono::steady_clock::now();
    HRESULT hr = entry.webview->Navigate(Utf8ToWide(entry.settings.url).c_str());
    if (hr == E_INVALIDARG) {
        const std::string retryUrl = GetBrowserOverlayRetryUrl(entry.settings.url);
        if (!retryUrl.empty()) {
            hr = entry.webview->Navigate(Utf8ToWide(retryUrl).c_str());
        }
    }
    if (FAILED(hr)) {
        // The address itself is left out because it can hold tokens.
        LogBrowserOverlayMessage("[BrowserOverlay] Could not open the address of '" + entry.settings.name + "': " + FormatHexResult(hr));
        SetBrowserOverlayStatus(entry, hr == E_INVALIDARG ? BrowserOverlayStatus::InvalidAddress : BrowserOverlayStatus::LoadFailed, hr);
        return;
    }
    entry.hasSeenContentLoading = false;
    SetBrowserOverlayStatus(entry, BrowserOverlayStatus::Loading);
}

void UpdateBrowserOverlayBounds(BrowserEntry& entry) {
    const int width = (std::max)(1, entry.settings.width);
    const int height = (std::max)(1, entry.settings.height);

    if (entry.hostWindow) {
        SetWindowPos(entry.hostWindow, HWND_BOTTOM, kBrowserOverlayOffscreenPos, kBrowserOverlayOffscreenPos, width, height,
                     SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_NOZORDER | SWP_SHOWWINDOW);
        ShowWindow(entry.hostWindow, SW_SHOWNOACTIVATE);
    }

    if (entry.controller) {
        RECT bounds = { 0, 0, width, height };
        entry.controller->put_Bounds(bounds);
        entry.controller->put_IsVisible(TRUE);
    }
}

void ApplyBrowserOverlayControllerSettings(BrowserEntry& entry) {
    if (entry.controller) {
        ComPtr<ICoreWebView2Controller2> controller2;
        if (SUCCEEDED(entry.controller.As(&controller2)) && controller2) {
            COREWEBVIEW2_COLOR backgroundColor = entry.settings.transparentBackground ? COREWEBVIEW2_COLOR{ 0, 0, 0, 0 }
                                                                          : COREWEBVIEW2_COLOR{ 255, 255, 255, 255 };
            controller2->put_DefaultBackgroundColor(backgroundColor);
        }
    }

    if (entry.webview) {
        ComPtr<ICoreWebView2_8> webview8;
        if (SUCCEEDED(entry.webview.As(&webview8)) && webview8) {
            webview8->put_IsMuted(entry.settings.muteAudio ? TRUE : FALSE);
        }
    }
}

HWND CreateBrowserOverlayHostWindow(const std::wstring& title, int width, int height) {
    if (!EnsureBrowserOverlayHostClass()) {
        return nullptr;
    }

    HWND hwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kBrowserOverlayHostClassName,
        title.c_str(),
        WS_POPUP | WS_VISIBLE,
        kBrowserOverlayOffscreenPos,
        kBrowserOverlayOffscreenPos,
        (std::max)(1, width),
        (std::max)(1, height),
        nullptr,
        nullptr,
        g_hModule ? g_hModule : GetModuleHandleW(nullptr),
        nullptr);

    if (hwnd) {
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        UpdateWindow(hwnd);
    }

    return hwnd;
}

void DestroyBrowserOverlayEntry(BrowserEntry& entry) {
    if (entry.controller) {
        entry.controller->Close();
        entry.controller.Reset();
    }
    entry.webview.Reset();
    entry.environment.Reset();
    if (entry.hostWindow) {
        DestroyWindow(entry.hostWindow);
        entry.hostWindow = nullptr;
    }
}

void ResetBrowserOverlayController(BrowserEntry& entry) {
    DestroyBrowserOverlayEntry(entry);
    entry.controllerCreationPending = false;
    entry.controllerCreationFailed = false;
    entry.captureInFlight = false;
    entry.hasSeenContentLoading = false;
    entry.pendingReload = false;
    entry.needsRecreate = false;
    SetBrowserOverlayStatus(entry, BrowserOverlayStatus::Starting);
    entry.lastCaptureTime = std::chrono::steady_clock::time_point{};
    entry.lastReloadTime = std::chrono::steady_clock::time_point{};
}

void RequestBrowserOverlayReload(BrowserEntry& entry) {
    if (!entry.webview) {
        return;
    }

    entry.pendingReload = false;
    entry.hasSeenContentLoading = false;
    // A page that keeps working stays "loaded" during a timed refresh.
    if (SUCCEEDED(entry.webview->Reload()) &&
        GetBrowserOverlayStatus(entry.settings.name).status != BrowserOverlayStatus::Loaded) {
        SetBrowserOverlayLoadStatus(entry, { BrowserOverlayStatus::Loading });
    }
    entry.lastReloadTime = std::chrono::steady_clock::now();
}

void ConfigureBrowserOverlayController(const std::string& overlayId, BrowserEntry& entry) {
    if (!entry.controller) {
        return;
    }

    UpdateBrowserOverlayBounds(entry);

    const HRESULT webviewResult = entry.controller->get_CoreWebView2(entry.webview.ReleaseAndGetAddressOf());
    if (!entry.webview) {
        SetBrowserOverlayStatus(entry, BrowserOverlayStatus::WebViewFailed, webviewResult);
        return;
    }

    ComPtr<ICoreWebView2Settings> settings;
    if (SUCCEEDED(entry.webview->get_Settings(&settings)) && settings) {
        settings->put_AreDevToolsEnabled(FALSE);
        settings->put_AreDefaultContextMenusEnabled(FALSE);

        ComPtr<ICoreWebView2Settings3> settings3;
        if (SUCCEEDED(settings.As(&settings3)) && settings3) {
            settings3->put_AreBrowserAcceleratorKeysEnabled(entry.settings.allowSystemMediaKeys ? TRUE : FALSE);
        }
    }

    ApplyBrowserOverlayControllerSettings(entry);

    entry.webview->add_ContentLoading(
        Microsoft::WRL::Callback<ICoreWebView2ContentLoadingEventHandler>(
            [overlayId](ICoreWebView2*, ICoreWebView2ContentLoadingEventArgs*) -> HRESULT {
                std::lock_guard<std::mutex> lock(g_browsersMutex);
                auto it = g_browsers.find(overlayId);
                if (it != g_browsers.end() && it->second) {
                    it->second->hasSeenContentLoading = true;
                    ApplyBrowserOverlayInjectedStyles(*it->second);
                }
                return S_OK;
            })
            .Get(),
        &entry.contentLoadingToken);

    entry.webview->add_NavigationCompleted(
        Microsoft::WRL::Callback<ICoreWebView2NavigationCompletedEventHandler>(
            [overlayId](ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs* args) -> HRESULT {
                BOOL success = FALSE;
                COREWEBVIEW2_WEB_ERROR_STATUS errorStatus = COREWEBVIEW2_WEB_ERROR_STATUS_UNKNOWN;
                int httpStatus = 0;
                if (args) {
                    args->get_IsSuccess(&success);
                    args->get_WebErrorStatus(&errorStatus);
                    ComPtr<ICoreWebView2NavigationCompletedEventArgs2> args2;
                    if (SUCCEEDED(args->QueryInterface(IID_PPV_ARGS(&args2))) && args2) {
                        args2->get_HttpStatusCode(&httpStatus);
                    }
                }

                std::lock_guard<std::mutex> lock(g_browsersMutex);
                auto it = g_browsers.find(overlayId);
                if (it == g_browsers.end() || !it->second) {
                    return S_OK;
                }

                it->second->lastReloadTime = std::chrono::steady_clock::now();
                if (!success) {
                    LogBrowserOverlayMessage("[BrowserOverlay] Navigation failed for '" + overlayId + "' with status " +
                                             std::to_string(static_cast<int>(errorStatus)));
                    // A canceled load has been replaced by another one, which reports its own result.
                    if (errorStatus != COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED) {
                        SetBrowserOverlayLoadStatus(*it->second, GetBrowserOverlayLoadFailure(errorStatus, httpStatus));
                    }
                } else {
                    SetBrowserOverlayLoadStatus(*it->second, { BrowserOverlayStatus::Loaded });
                    ApplyBrowserOverlayInjectedStyles(*it->second);
                }
                return S_OK;
            })
            .Get(),
        &entry.navigationCompletedToken);

    entry.webview->add_ProcessFailed(
        Microsoft::WRL::Callback<ICoreWebView2ProcessFailedEventHandler>(
            [overlayId](ICoreWebView2*, ICoreWebView2ProcessFailedEventArgs* args) -> HRESULT {
                COREWEBVIEW2_PROCESS_FAILED_KIND kind = COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED;
                if (args) {
                    args->get_ProcessFailedKind(&kind);
                }

                std::lock_guard<std::mutex> lock(g_browsersMutex);
                auto it = g_browsers.find(overlayId);
                if (it != g_browsers.end() && it->second) {
                    if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED) {
                        it->second->needsRecreate = true;
                        SetBrowserOverlayStatus(*it->second, BrowserOverlayStatus::Starting);
                    } else {
                        it->second->pendingReload = true;
                    }
                    it->second->captureInFlight = false;
                }

                LogBrowserOverlayMessage("[BrowserOverlay] Process failure for '" + overlayId + "', kind=" +
                                         std::to_string(static_cast<int>(kind)));
                return S_OK;
            })
            .Get(),
        &entry.processFailedToken);

    NavigateBrowserOverlay(entry);
}

void BeginBrowserOverlayControllerCreation(const std::string& overlayId, BrowserEntry& entry) {
    ICoreWebView2Environment* environment = GetBrowserOverlayEnvironment(entry.settings.allowSystemMediaKeys, entry.settings.hardwareAcceleration);
    const BrowserOverlayEnvironmentState& environmentState =
        g_browserOverlayEnvironments[GetBrowserOverlayEnvironmentIndex(entry.settings.allowSystemMediaKeys, entry.settings.hardwareAcceleration)];
    if (!environment && environmentState.failed.load(std::memory_order_acquire)) {
        SetBrowserOverlayStatus(entry, BrowserOverlayStatus::WebViewFailed, environmentState.failure.load(std::memory_order_relaxed));
    }
    if (!environment || entry.controller || entry.controllerCreationPending || entry.controllerCreationFailed) {
        return;
    }

    const bool allowSystemMediaKeys = entry.settings.allowSystemMediaKeys;
    const bool hardwareAcceleration = entry.settings.hardwareAcceleration;

    if (!entry.hostWindow) {
        entry.hostWindow = CreateBrowserOverlayHostWindow(Utf8ToWide("Toolscreen Browser Overlay - " + overlayId), entry.settings.width,
                                                          entry.settings.height);
        if (!entry.hostWindow) {
            entry.controllerCreationFailed = true;
            SetBrowserOverlayStatus(entry, BrowserOverlayStatus::WebViewFailed, E_FAIL);
            LogBrowserOverlayMessage("[BrowserOverlay] Failed to create host window for '" + overlayId + "'");
            return;
        }
    }

    entry.controllerCreationPending = true;
    SetBrowserOverlayStatus(entry, BrowserOverlayStatus::Starting);
    entry.needsRecreate = false;
    entry.environment = environment;

    const HRESULT createHr = environment->CreateCoreWebView2Controller(
        entry.hostWindow,
        Microsoft::WRL::Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
            [overlayId, allowSystemMediaKeys, hardwareAcceleration](HRESULT result, ICoreWebView2Controller* controller) -> HRESULT {
                std::lock_guard<std::mutex> lock(g_browsersMutex);
                auto it = g_browsers.find(overlayId);
                if (it == g_browsers.end() || !it->second) {
                    if (controller) {
                        controller->Close();
                    }
                    return S_OK;
                }

                BrowserEntry& entry = *it->second;
                entry.controllerCreationPending = false;
                if (FAILED(result) || !controller) {
                    entry.controllerCreationFailed = true;
                    SetBrowserOverlayStatus(entry, BrowserOverlayStatus::WebViewFailed, FAILED(result) ? result : E_FAIL);
                    entry.needsRecreate = entry.recreateAttempts > 0;
                    LogBrowserOverlayMessage("[BrowserOverlay] Failed to create controller for '" + overlayId + "': " +
                                             FormatHexResult(result));
                    return S_OK;
                }

                if (entry.settings.allowSystemMediaKeys != allowSystemMediaKeys || entry.settings.hardwareAcceleration != hardwareAcceleration) {
                    controller->Close();
                    entry.controllerCreationFailed = false;
                    BeginBrowserOverlayControllerCreation(overlayId, entry);
                    return S_OK;
                }

                entry.controller = controller;
                entry.controllerCreationFailed = false;
                ConfigureBrowserOverlayController(overlayId, entry);
                return S_OK;
            })
            .Get());
    if (FAILED(createHr)) {
        entry.controllerCreationPending = false;
        entry.controllerCreationFailed = true;
        SetBrowserOverlayStatus(entry, BrowserOverlayStatus::WebViewFailed, createHr);
        LogBrowserOverlayMessage("[BrowserOverlay] Could not start creating the controller for '" + overlayId + "': " +
                                 FormatHexResult(createHr));
    }
}

// Starts overlays again after their browser process crashed or was closed.
void RecreateExitedBrowserOverlays() {
    const auto now = std::chrono::steady_clock::now();
    std::vector<std::shared_ptr<BrowserEntry>> exitedEntries;
    {
        std::lock_guard<std::mutex> lock(g_browsersMutex);
        for (const auto& [_, entry] : g_browsers) {
            if (!entry || !entry->needsRecreate || now - entry->lastRecreateTime < kBrowserOverlayRecreateDelay) {
                continue;
            }
            if (now - entry->lastRecreateTime > std::chrono::minutes(1)) {
                entry->recreateAttempts = 0;
            }
            if (entry->recreateAttempts >= kBrowserOverlayMaxRecreateAttempts) {
                entry->needsRecreate = false;
                SetBrowserOverlayStatus(*entry, BrowserOverlayStatus::BrowserExited);
                LogBrowserOverlayMessage("[BrowserOverlay] Giving up on '" + entry->settings.name + "' because its browser keeps exiting");
                continue;
            }
            ++entry->recreateAttempts;
            entry->lastRecreateTime = now;
            exitedEntries.push_back(entry);
        }
    }

    for (const auto& entry : exitedEntries) {
        BrowserOverlayEnvironmentState& environmentState =
            g_browserOverlayEnvironments[GetBrowserOverlayEnvironmentIndex(entry->settings.allowSystemMediaKeys, entry->settings.hardwareAcceleration)];
        // Overlays share an environment. If they differ, another overlay has already replaced the dead one.
        if (environmentState.environment == entry->environment) {
            environmentState.environment.Reset();
            environmentState.ready.store(false, std::memory_order_release);
            environmentState.failed.store(false, std::memory_order_release);
            environmentState.requested.store(false, std::memory_order_release);
        }
        ResetBrowserOverlayController(*entry);
    }

    for (const auto& entry : exitedEntries) {
        LogBrowserOverlayMessage("[BrowserOverlay] Restarting '" + entry->settings.name + "', attempt " + std::to_string(entry->recreateAttempts));
        BeginBrowserOverlayControllerCreation(entry->settings.name, *entry);
        if (!entry->controller && !entry->controllerCreationPending) {
            entry->needsRecreate = true;
        }
    }
}

void SyncBrowserOverlayEntry(const BrowserOverlaySettings& settings, const browser_overlay_frames::Change& change) {
    std::shared_ptr<BrowserEntry> entryPtr;
    {
        std::lock_guard<std::mutex> lock(g_browsersMutex);
        auto& slot = g_browsers[settings.name];
        if (!slot) { slot = std::make_shared<BrowserEntry>(); }
        slot->settings = settings;
        entryPtr = slot;
    }

    UpdateBrowserOverlayBounds(*entryPtr);

    if ((change.mediaKeys || change.hardwareAcceleration) && !entryPtr->controllerCreationPending) {
        ResetBrowserOverlayController(*entryPtr);
    }

    if (!entryPtr->controller) {
        entryPtr->controllerCreationFailed = false;
        BeginBrowserOverlayControllerCreation(settings.name, *entryPtr);
        return;
    }

    if (change.transparency || change.css) {
        ApplyBrowserOverlayInjectedStyles(*entryPtr);
    }

    ApplyBrowserOverlayControllerSettings(*entryPtr);

    if (change.url) {
        NavigateBrowserOverlay(*entryPtr);
        return;
    }

    if (change.size && entryPtr->settings.reloadOnUpdate) {
        entryPtr->pendingReload = true;
    }
}

// Presses of the refresh button since the last pass
void TakeBrowserOverlayReloadRequests() {
    std::lock_guard<std::mutex> lock(g_browsersMutex);
    for (const auto& [overlayId, entry] : g_browsers) {
        if (entry && browser_overlay_frames::TakeReloadRequest(overlayId)) {
            entry->pendingReload = true;
            entry->lastCaptureTime = std::chrono::steady_clock::time_point{};
        }
    }
}

void RemoveBrowserOverlayEntry(const std::string& overlayId) {
    std::shared_ptr<BrowserEntry> removed;
    {
        std::lock_guard<std::mutex> lock(g_browsersMutex);
        auto it = g_browsers.find(overlayId);
        if (it == g_browsers.end()) { return; }
        removed = std::move(it->second);
        g_browsers.erase(it);
    }
    if (removed) { DestroyBrowserOverlayEntry(*removed); }
}

void TryCaptureBrowserOverlay(const std::string& overlayId) {
    ComPtr<IStream> stream;
    std::shared_ptr<BrowserEntry> entryPtr;
    bool shouldUseWindowCapture = false;
    bool forceWindowCaptureOnly = false;

    {
        std::lock_guard<std::mutex> lock(g_browsersMutex);
        auto it = g_browsers.find(overlayId);
        if (it == g_browsers.end() || !it->second) {
            return;
        }

        BrowserEntry& entry = *it->second;
        if (!entry.webview || !entry.hasSeenContentLoading || entry.captureInFlight) {
            return;
        }

        const auto now = std::chrono::steady_clock::now();
        const auto reloadElapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - entry.lastReloadTime).count();
        if (ShouldReloadBrowserOverlay(entry.pendingReload, entry.settings.reloadIntervalMs, reloadElapsed)) {
            RequestBrowserOverlayReload(entry);
        }

        const int captureIntervalMs = 1000 / (std::max)(1, entry.settings.fps);
        if (entry.lastCaptureTime.time_since_epoch().count() != 0) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - entry.lastCaptureTime).count();
            if (elapsed < captureIntervalMs) {
                return;
            }
        }

        HRESULT streamHr = CreateStreamOnHGlobal(nullptr, TRUE, stream.GetAddressOf());
        if (FAILED(streamHr) || !stream) {
            LogBrowserOverlayMessage("[BrowserOverlay] Failed to create in-memory stream for '" + overlayId + "'");
            return;
        }

        entry.captureInFlight = true;
        entry.lastCaptureTime = now;
        entryPtr = it->second;
        shouldUseWindowCapture = !entry.settings.transparentBackground && entry.hostWindow != nullptr;
        forceWindowCaptureOnly = !entry.settings.transparentBackground;
    }

    if (!entryPtr || !entryPtr->webview) {
        return;
    }

    if (shouldUseWindowCapture) {
        if (CaptureBrowserOverlayHostWindow(*entryPtr)) {
            std::lock_guard<std::mutex> lock(g_browsersMutex);
            auto it = g_browsers.find(overlayId);
            if (it != g_browsers.end() && it->second) {
                it->second->captureInFlight = false;
            }
            return;
        }

        if (forceWindowCaptureOnly) {
            std::lock_guard<std::mutex> lock(g_browsersMutex);
            auto it = g_browsers.find(overlayId);
            if (it != g_browsers.end() && it->second) {
                it->second->captureInFlight = false;
            }
            return;
        }
    }

    const HRESULT captureHr = entryPtr->webview->CapturePreview(
        COREWEBVIEW2_CAPTURE_PREVIEW_IMAGE_FORMAT_PNG,
        stream.Get(),
        Microsoft::WRL::Callback<ICoreWebView2CapturePreviewCompletedHandler>(
            [overlayId, stream](HRESULT result) -> HRESULT {
                if (FAILED(result)) {
                    std::lock_guard<std::mutex> lock(g_browsersMutex);
                    auto it = g_browsers.find(overlayId);
                    if (it != g_browsers.end() && it->second) {
                        it->second->captureInFlight = false;
                    }
                    LogBrowserOverlayMessage("[BrowserOverlay] CapturePreview failed for '" + overlayId + "': " + FormatHexResult(result));
                    return S_OK;
                }

                STATSTG stat = {};
                if (FAILED(stream->Stat(&stat, STATFLAG_NONAME))) {
                    std::lock_guard<std::mutex> lock(g_browsersMutex);
                    auto it = g_browsers.find(overlayId);
                    if (it != g_browsers.end() && it->second) {
                        it->second->captureInFlight = false;
                    }
                    return S_OK;
                }

                const size_t encodedSize = static_cast<size_t>(stat.cbSize.QuadPart);
                if (encodedSize == 0 || encodedSize > 256ull * 1024ull * 1024ull) {
                    std::lock_guard<std::mutex> lock(g_browsersMutex);
                    auto it = g_browsers.find(overlayId);
                    if (it != g_browsers.end() && it->second) {
                        it->second->captureInFlight = false;
                    }
                    return S_OK;
                }

                HGLOBAL hGlobal = nullptr;
                if (FAILED(GetHGlobalFromStream(stream.Get(), &hGlobal)) || !hGlobal) {
                    std::lock_guard<std::mutex> lock(g_browsersMutex);
                    auto it = g_browsers.find(overlayId);
                    if (it != g_browsers.end() && it->second) {
                        it->second->captureInFlight = false;
                    }
                    return S_OK;
                }

                const void* rawBytes = GlobalLock(hGlobal);
                if (!rawBytes) {
                    std::lock_guard<std::mutex> lock(g_browsersMutex);
                    auto it = g_browsers.find(overlayId);
                    if (it != g_browsers.end() && it->second) {
                        it->second->captureInFlight = false;
                    }
                    return S_OK;
                }

                BrowserOverlayEncodedFrame frame{};
                frame.overlayId = overlayId;
                frame.encodedBytes.resize(encodedSize);
                memcpy(frame.encodedBytes.data(), rawBytes, encodedSize);
                GlobalUnlock(hGlobal);

                {
                    std::lock_guard<std::mutex> lock(g_browsersMutex);
                    auto it = g_browsers.find(overlayId);
                    if (it != g_browsers.end() && it->second) {
                        it->second->captureInFlight = false;
                        frame.sequence = ++it->second->latestQueuedDecodeSequence;
                    }
                }

                if (frame.sequence == 0 || frame.encodedBytes.empty()) {
                    return S_OK;
                }

                EnqueueBrowserOverlayDecode(std::move(frame));
                return S_OK;
            })
            .Get());

    if (FAILED(captureHr)) {
        std::lock_guard<std::mutex> lock(g_browsersMutex);
        auto it = g_browsers.find(overlayId);
        if (it != g_browsers.end() && it->second) {
            it->second->captureInFlight = false;
        }
        LogBrowserOverlayMessage("[BrowserOverlay] CapturePreview start failed for '" + overlayId + "': " + FormatHexResult(captureHr));
    }
}

void BrowserOverlayDecodeThreadFunc() {
    // Image overlays use a global stb vertical flip; browser captures need the raw orientation.
    stbi_set_flip_vertically_on_load_thread(0);

    LogBrowserOverlayMessage("[BrowserOverlay] Decode thread started");

    std::string lastServedOverlayId;
    while (true) {
        BrowserOverlayEncodedFrame frame{};
        {
            std::unique_lock<std::mutex> lock(g_browserOverlayDecodeMutex);
            g_browserOverlayDecodeCv.wait(lock, [] {
                return g_stopBrowserOverlayThread.load(std::memory_order_acquire) || !g_browserOverlayPendingDecodeFrames.empty();
            });

            if (g_stopBrowserOverlayThread.load(std::memory_order_acquire) && g_browserOverlayPendingDecodeFrames.empty()) {
                break;
            }

            auto it = NextBrowserOverlayInTurn(g_browserOverlayPendingDecodeFrames, lastServedOverlayId);
            lastServedOverlayId = it->first;
            frame = std::move(it->second);
            g_browserOverlayPendingDecodeFrames.erase(it);
        }

        if (frame.encodedBytes.empty() || frame.sequence == 0) {
            continue;
        }

        int width = 0;
        int height = 0;
        int channels = 0;
        unsigned char* pixels = stbi_load_from_memory(frame.encodedBytes.data(), static_cast<int>(frame.encodedBytes.size()), &width,
                                                      &height, &channels, 4);

        if (!pixels || width <= 0 || height <= 0) {
            if (pixels) {
                stbi_image_free(pixels);
            }
            continue;
        }

        bool known = false;
        {
            std::lock_guard<std::mutex> lock(g_browsersMutex);
            auto it = g_browsers.find(frame.overlayId);
            // Frames arrive in order, so this one is newer than the last one shown even if the next is already queued.
            // A higher number belongs to a deleted overlay that had the same name.
            if (it != g_browsers.end() && it->second && frame.sequence <= it->second->latestQueuedDecodeSequence) {
                known = true;
            }
        }

        if (known) {
            browser_overlay_frames::SubmitFrame(frame.overlayId, pixels, width, height, true);
        }

        stbi_image_free(pixels);
    }

    LogBrowserOverlayMessage("[BrowserOverlay] Decode thread stopped");
}

void BrowserOverlayThreadFunc() {
    const HRESULT initHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(initHr)) {
        LogBrowserOverlayMessage("[BrowserOverlay] CoInitializeEx failed: " + FormatHexResult(initHr));
        browser_overlay_frames::SetBackendFailure(initHr);
        return;
    }

    // Image overlays use a global stb vertical flip; browser captures need the raw orientation.
    stbi_set_flip_vertically_on_load_thread(0);

    LogBrowserOverlayMessage("[BrowserOverlay] Thread started");

    uint64_t lastConfigVersion = UINT64_MAX;
    std::vector<std::string> overlayIds;
    while (!g_stopBrowserOverlayThread.load(std::memory_order_acquire)) {
        overlayIds.clear();
        PumpBrowserOverlayMessages();
        TakeBrowserOverlayReloadRequests();

        const uint64_t currentVersion = g_configSnapshotVersion.load(std::memory_order_acquire);
        if (currentVersion != lastConfigVersion) {
            lastConfigVersion = currentVersion;
            browser_overlay_frames::Reconcile(SyncBrowserOverlayEntry, RemoveBrowserOverlayEntry);
        }
        RecreateExitedBrowserOverlays();

        if (browser_overlay_frames::AreOverlaysVisible()) {
            {
                std::lock_guard<std::mutex> lock(g_browsersMutex);
                overlayIds.reserve(g_browsers.size());
                for (const auto& [overlayId, entry] : g_browsers) {
                    // Unknown: the overlay was deleted, and the next config sync removes its browser.
                    if (entry && GetBrowserOverlayStatus(overlayId).status != BrowserOverlayStatus::Unknown) {
                        overlayIds.push_back(overlayId);
                    }
                }
            }

            for (const auto& overlayId : overlayIds) {
                TryCaptureBrowserOverlay(overlayId);
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(8));
    }

    std::vector<std::shared_ptr<BrowserEntry>> removedEntries;
    {
        std::lock_guard<std::mutex> lock(g_browsersMutex);
        for (auto& [_, entry] : g_browsers) {
            removedEntries.push_back(std::move(entry));
        }
        g_browsers.clear();
    }

    for (auto& entry : removedEntries) {
        if (entry) {
            DestroyBrowserOverlayEntry(*entry);
        }
    }

    for (BrowserOverlayEnvironmentState& environmentState : g_browserOverlayEnvironments) {
        environmentState.environment.Reset();
        environmentState.ready.store(false, std::memory_order_release);
        environmentState.failed.store(false, std::memory_order_release);
        environmentState.requested.store(false, std::memory_order_release);
    }

    CoUninitialize();
    LogBrowserOverlayMessage("[BrowserOverlay] Thread stopped");
}

} // namespace

namespace platform {

void StartBrowserBackend() {
    if (!g_browserOverlayThread.joinable()) {
        g_stopBrowserOverlayThread.store(false, std::memory_order_release);
        g_browserOverlayThread = std::thread(BrowserOverlayThreadFunc);
    }
    if (!g_browserOverlayDecodeThread.joinable()) {
        g_browserOverlayDecodeThread = std::thread(BrowserOverlayDecodeThreadFunc);
    }
}

bool BrowsersNeedCapturePermission() { return false; }

void StopBrowserBackend() {
    if (g_browserOverlayThread.joinable()) {
        g_stopBrowserOverlayThread.store(true, std::memory_order_release);
        g_browserOverlayDecodeCv.notify_all();
        g_browserOverlayThread.join();
    }
    if (g_browserOverlayDecodeThread.joinable()) {
        g_browserOverlayDecodeCv.notify_all();
        g_browserOverlayDecodeThread.join();
    }

    {
        std::lock_guard<std::mutex> lock(g_browserOverlayDecodeMutex);
        g_browserOverlayPendingDecodeFrames.clear();
    }
}

} // namespace platform
