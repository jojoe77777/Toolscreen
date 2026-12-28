#include "platform/windows/input_window_proc.h"

#include "common/mode_dimensions.h"
#include "common/profiler.h"
#include "common/resize_perf.h"
#include "common/utils.h"
#include "features/window_overlay.h"
#include "gui/gui.h"
#include "gui/imgui_cache.h"
#include "gui/imgui_input_queue.h"
#include "input/gui_input_routing.h"
#include "input/hotkey_match.h"
#include "input/hotkeys.h"
#include "input/key_rules.h"
#include "input/mouse_mapping.h"
#include "input/rebinds.h"
#include "platform/cursor.h"
#include "platform/input_settings.h"
#include "platform/windows/game_window.h"
#include "platform/windows/glfw_hooks.h"
#include "platform/windows/imgui_input.h"
#include "platform/windows/input_internal.h"
#include "platform/windows/input_message.h"
#include "platform/windows/sdl_hooks.h"
#include "platform/windows/keyboard.h"
#include "platform/windows/window_attach.h"
#include "render/render.h"
#include "runtime/app_state.h"
#include "runtime/logic_thread.h"
#include "version.h"
#include "window/mode_resize.h"
#include "window/sdl_game_window.h"

#include "imgui_impl_win32.h"

#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>
#include <windowsx.h>

// Hands a message to the game. The profiler is paused meanwhile, so the game's own input handling is not
// reported as Toolscreen time.
LRESULT CallGameWindowProc(WNDPROC gameProc, HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    Profiler::ScopedPause pause(Profiler::GetInstance());
    return CallWindowProc(gameProc, hWnd, uMsg, wParam, lParam);
}

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
static std::atomic<bool> s_deferredFocusRegainWmSizePending{ false };
static constexpr UINT_PTR kToolscreenShiftHotkeyPollTimerId = 0x2A52;
static void ResetShiftHotkeyPollingState(HWND hWnd);
// Whether the held Left Ctrl is the one Windows adds to AltGr.
static bool s_isLeftControlFromAltGr = false;
std::unordered_set<DWORD> s_exactKeyboardKeysDown;

struct ExactKeyboardMessageState {
    UINT uMsg = 0;
    WPARAM wParam = 0;
    LPARAM lParam = 0;
    DWORD trackedVk = 0;
    bool isKeyDown = false;
    bool isKeyUp = false;
    bool exactKeyWasDown = false;
};

struct ShiftHotkeyPollState {
    bool timerArmed = false;
    bool exactShiftHotkeysEnabled = false;
    bool lastLeftDown = false;
    bool lastRightDown = false;
};
static thread_local std::vector<ExactKeyboardMessageState> s_exactKeyboardMessageStateStack;
static ShiftHotkeyPollState s_shiftHotkeyPollState;

UINT GetScanCodeWithExtendedFlagFromLParam(LPARAM lParam) {
    UINT scanCodeWithFlags = static_cast<UINT>((lParam >> 16) & 0xFF);
    if ((lParam & (1LL << 24)) != 0) {
        scanCodeWithFlags |= 0xE000;
    }
    return scanCodeWithFlags;
}

DWORD NormalizeModifierVkFromKeyMessage(DWORD rawVk, LPARAM lParam) {
    return NormalizeModifierVkFromKeyEvent(rawVk, GetScanCodeWithExtendedFlagFromLParam(lParam));
}

static bool IsTrackedModifierKeyDownNow(DWORD vk) {
    if (vk == 0) {
        return false;
    }

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
    if (const auto isDown = GetPhysicalModifierOverrideForTest(vk)) {
        return ((GetKeyState(static_cast<int>(vk)) & 0x8000) != 0) || *isDown;
    }
#endif

    return ((GetKeyState(static_cast<int>(vk)) & 0x8000) != 0) || ((GetAsyncKeyState(static_cast<int>(vk)) & 0x8000) != 0);
}

static bool IsTrackedExactKeyboardMessage(UINT uMsg) {
    return uMsg == WM_KEYDOWN || uMsg == WM_SYSKEYDOWN || uMsg == WM_KEYUP || uMsg == WM_SYSKEYUP;
}

static DWORD ResolveTrackedKeyboardVkFromMessage(UINT uMsg, WPARAM wParam, LPARAM lParam) {
    if (!IsTrackedExactKeyboardMessage(uMsg)) {
        return 0;
    }

    const bool isKeyDown = (uMsg == WM_KEYDOWN || uMsg == WM_SYSKEYDOWN);
    const bool isKeyUp = (uMsg == WM_KEYUP || uMsg == WM_SYSKEYUP);
    const DWORD rawVk = static_cast<DWORD>(wParam);
    DWORD trackedVk = NormalizeModifierVkFromKeyMessage(rawVk, lParam);
    if (trackedVk == 0) {
        trackedVk = rawVk;
    }

    if (!IsTrackedSpecificModifierVk(trackedVk)) {
        return trackedVk;
    }

    const DWORD oppositeVk = GetOppositeTrackedModifierVk(trackedVk);
    if (oppositeVk == 0) {
        return trackedVk;
    }

    if (isKeyUp) {
        if (const DWORD lowLevelResolvedVk = ResolveTrackedModifierKeyupFromLowLevelState(trackedVk); lowLevelResolvedVk != 0) {
            return lowLevelResolvedVk;
        }
    }

    const bool trackedWasDown = s_exactKeyboardKeysDown.contains(trackedVk);
    const bool oppositeWasDown = s_exactKeyboardKeysDown.contains(oppositeVk);
    const bool trackedIsDownNow = IsTrackedModifierKeyDownNow(trackedVk);
    const bool oppositeIsDownNow = IsTrackedModifierKeyDownNow(oppositeVk);

    if (isKeyDown) {
        if (trackedWasDown && !oppositeWasDown && trackedIsDownNow && oppositeIsDownNow) {
            return oppositeVk;
        }
        if (!trackedWasDown && oppositeWasDown && trackedIsDownNow && oppositeIsDownNow) {
            return trackedVk;
        }
    }

    if (isKeyUp) {
        if (trackedIsDownNow && !oppositeIsDownNow) {
            return oppositeVk;
        }
        if (!trackedIsDownNow && oppositeIsDownNow) {
            return trackedVk;
        }
        if (trackedWasDown != oppositeWasDown) {
            return trackedWasDown ? trackedVk : oppositeVk;
        }
    }

    return trackedVk;
}

class ScopedExactKeyboardMessageState {
  public:
    ScopedExactKeyboardMessageState(UINT uMsg, WPARAM wParam, LPARAM lParam) {
        if (!IsTrackedExactKeyboardMessage(uMsg)) {
            return;
        }

        if (!s_exactKeyboardMessageStateStack.empty()) {
            const ExactKeyboardMessageState& current = s_exactKeyboardMessageStateStack.back();
            if (current.uMsg == uMsg && current.wParam == wParam && current.lParam == lParam) {
                return;
            }
        }

        ExactKeyboardMessageState state;
        state.uMsg = uMsg;
        state.wParam = wParam;
        state.lParam = lParam;
        state.trackedVk = ResolveTrackedKeyboardVkFromMessage(uMsg, wParam, lParam);
        state.isKeyDown = (uMsg == WM_KEYDOWN || uMsg == WM_SYSKEYDOWN);
        state.isKeyUp = (uMsg == WM_KEYUP || uMsg == WM_SYSKEYUP);
        state.exactKeyWasDown = state.trackedVk != 0 && s_exactKeyboardKeysDown.contains(state.trackedVk);

        s_exactKeyboardMessageStateStack.push_back(state);
        owned_ = true;
    }

    ~ScopedExactKeyboardMessageState() {
        if (!owned_) {
            return;
        }
        if (s_exactKeyboardMessageStateStack.empty()) {
            return;
        }

        const ExactKeyboardMessageState state = s_exactKeyboardMessageStateStack.back();
        s_exactKeyboardMessageStateStack.pop_back();

        if (state.trackedVk == 0) {
            return;
        }

        if (state.isKeyDown) {
            s_exactKeyboardKeysDown.insert(state.trackedVk);
        } else if (state.isKeyUp) {
            s_exactKeyboardKeysDown.erase(state.trackedVk);
        }
    }

  private:
    bool owned_ = false;
};

static DWORD ResolveEffectiveKeyboardVkForMessage(UINT uMsg, WPARAM wParam, LPARAM lParam) {
    if (!IsTrackedExactKeyboardMessage(uMsg)) {
        return static_cast<DWORD>(wParam);
    }

    if (!s_exactKeyboardMessageStateStack.empty()) {
        const ExactKeyboardMessageState& current = s_exactKeyboardMessageStateStack.back();
        if (current.uMsg == uMsg && current.wParam == wParam && current.lParam == lParam) {
            return current.trackedVk != 0 ? current.trackedVk : static_cast<DWORD>(wParam);
        }
    }

    const DWORD trackedVk = ResolveTrackedKeyboardVkFromMessage(uMsg, wParam, lParam);
    return trackedVk != 0 ? trackedVk : static_cast<DWORD>(wParam);
}

// The key last pressed for each scan code (plus 0x100 if extended), or 0 if its characters come from elsewhere. WM_CHAR
// only carries the scan code. Window thread only.
static std::array<DWORD, 512> s_pressedVkByScanCode{};

static size_t GetScanCodeIndex(LPARAM lParam) { return static_cast<size_t>((lParam >> 16) & 0x1FF); }

static void RecordPressedVkForChars(UINT uMsg, WPARAM wParam, LPARAM lParam) {
    if (uMsg != WM_KEYDOWN && uMsg != WM_SYSKEYDOWN) return;
    const DWORD vk = static_cast<DWORD>(wParam);
    s_pressedVkByScanCode[GetScanCodeIndex(lParam)] = (vk == VK_PROCESSKEY || vk == VK_PACKET) ? 0 : vk;
}

static DWORD GetPressedVkForChar(LPARAM lParam) {
    return (lParam & 0x00FF0000) != 0 ? s_pressedVkByScanCode[GetScanCodeIndex(lParam)] : 0;
}

static void ResetExactKeyboardMessageState() {
    s_pressedVkByScanCode.fill(0);
    s_exactKeyboardKeysDown.clear();
    s_exactKeyboardMessageStateStack.clear();
    s_isLeftControlFromAltGr = false;
    ForgetPassedThroughKeys();
}

static bool IsTrackedExactAutoRepeatKeyDown(UINT uMsg, WPARAM wParam, LPARAM lParam) {
    if (uMsg != WM_KEYDOWN && uMsg != WM_SYSKEYDOWN) {
        return false;
    }
    if ((lParam & (static_cast<LPARAM>(1) << 30)) == 0) {
        return false;
    }

    if (!s_exactKeyboardMessageStateStack.empty()) {
        const ExactKeyboardMessageState& current = s_exactKeyboardMessageStateStack.back();
        if (current.uMsg == uMsg && current.wParam == wParam && current.lParam == lParam) {
            return current.exactKeyWasDown;
        }
    }

    const DWORD trackedVk = ResolveTrackedKeyboardVkFromMessage(uMsg, wParam, lParam);
    return trackedVk != 0 && s_exactKeyboardKeysDown.contains(trackedVk);
}

// Fills event and returns true for a message that is an input. message has to outlive the event.
// Call it while a ScopedExactKeyboardMessageState holds the message, since the side of a modifier can be found out only once.
static bool MakeInputEvent(const Win32Message& message, InputEvent& event) {
    const auto& [hWnd, uMsg, wParam, lParam] = message;
    event = {};
    event.window = hWnd;
    event.native = &message;

    switch (uMsg) {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYUP:
        event.type = (uMsg == WM_KEYDOWN || uMsg == WM_SYSKEYDOWN) ? InputEventType::KeyDown : InputEventType::KeyUp;
        event.key = ResolveEffectiveKeyboardVkForMessage(uMsg, wParam, lParam);
        event.rawKey = static_cast<DWORD>(wParam);
        event.scanCode = GetScanCodeWithExtendedFlagFromLParam(lParam);
        event.repeat = IsTrackedExactAutoRepeatKeyDown(uMsg, wParam, lParam);
        event.altContext = uMsg == WM_SYSKEYDOWN || uMsg == WM_SYSKEYUP;
        break;
    case WM_CHAR:
    case WM_SYSCHAR:
    case WM_DEADCHAR:
    case WM_SYSDEADCHAR:
        event.type = InputEventType::Text;
        event.text = static_cast<WCHAR>(wParam);
        event.scanCode = GetScanCodeWithExtendedFlagFromLParam(lParam);
        event.repeat = (lParam & (static_cast<LPARAM>(1) << 30)) != 0;
        event.altContext = uMsg == WM_SYSCHAR || uMsg == WM_SYSDEADCHAR;
        event.deadKey = uMsg == WM_DEADCHAR || uMsg == WM_SYSDEADCHAR;
        event.textSourceKey = GetPressedVkForChar(lParam);
        break;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_LBUTTONDBLCLK:
        event.key = VK_LBUTTON;
        break;
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_RBUTTONDBLCLK:
        event.key = VK_RBUTTON;
        break;
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
    case WM_MBUTTONDBLCLK:
        event.key = VK_MBUTTON;
        break;
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP:
    case WM_XBUTTONDBLCLK:
        event.key = GET_XBUTTON_WPARAM(wParam) == XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2;
        break;
    case WM_MOUSEMOVE:
        event.type = InputEventType::MouseMove;
        event.position = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        break;
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL: {
        event.type = InputEventType::Scroll;
        const short wheelDelta = GET_WHEEL_DELTA_WPARAM(wParam);
        if (uMsg == WM_MOUSEHWHEEL) {
            event.scrollX = static_cast<float>(wheelDelta) / WHEEL_DELTA;
        } else {
            event.scrollY = static_cast<float>(wheelDelta) / WHEEL_DELTA;
            event.key = wheelDelta == 0 ? 0 : (wheelDelta > 0) ? VK_TOOLSCREEN_SCROLL_UP : VK_TOOLSCREEN_SCROLL_DOWN;
        }
        // WM_MOUSEWHEEL and WM_MOUSEHWHEEL use SCREEN coordinates in lParam, not client coordinates
        POINT cursorPos{};
        GetCursorPos(&cursorPos);
        ScreenToClient(hWnd, &cursorPos);
        event.position = { cursorPos.x, cursorPos.y };
        break;
    }
    case WM_SETFOCUS:
        event.type = InputEventType::FocusGained;
        break;
    case WM_KILLFOCUS:
        event.type = InputEventType::FocusLost;
        break;
    default:
        return false;
    }

    // Injected key messages can carry the code of a mouse button.
    if (uMsg >= WM_MOUSEFIRST && uMsg <= WM_MOUSELAST && IsMouseButtonVk(event.key)) {
        const bool isUp = uMsg == WM_LBUTTONUP || uMsg == WM_RBUTTONUP || uMsg == WM_MBUTTONUP || uMsg == WM_XBUTTONUP;
        event.type = isUp ? InputEventType::MouseUp : InputEventType::MouseDown;
        event.doubleClick = uMsg == WM_LBUTTONDBLCLK || uMsg == WM_RBUTTONDBLCLK || uMsg == WM_MBUTTONDBLCLK || uMsg == WM_XBUTTONDBLCLK;
        event.position = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    }
    if (event.type != InputEventType::KeyDown && event.type != InputEventType::KeyUp) { event.rawKey = event.key; }

    event.fromToolscreen = GetMessageExtraInfo() == kToolscreenInjectedExtraInfo;
    event.modifiers.shift = platform::IsKeyDown(VK_SHIFT);
    event.modifiers.control = platform::IsKeyDown(VK_CONTROL);
    event.modifiers.alt = platform::IsKeyDown(VK_MENU);
    event.modifiers.super = platform::IsKeyDown(VK_LWIN) || platform::IsKeyDown(VK_RWIN);
    event.modifiers.capsLock = platform::IsCapsLockOn();
    event.timeMs = GetInputEventTime();
    return true;
}

static bool TryGetClientSize(HWND hWnd, int& outW, int& outH) {
    outW = 0;
    outH = 0;
    if (!hWnd) { return false; }

    RECT clientRect{};
    if (!GetClientRect(hWnd, &clientRect)) { return false; }

    const int clientW = clientRect.right - clientRect.left;
    const int clientH = clientRect.bottom - clientRect.top;
    if (clientW <= 0 || clientH <= 0) { return false; }

    outW = clientW;
    outH = clientH;
    return true;
}

static void ResendCurrentModeWmSize(HWND hWnd, const char* source) {
    if (!hWnd || !IsWindow(hWnd)) { return; }

    auto cfgSnap = GetConfigSnapshot();
    if (!cfgSnap) { return; }

    const std::string currentModeId = GetPublishedCurrentModeId();
    const ModeConfig* mode = GetModeFromSnapshotOrFallback(*cfgSnap, currentModeId);
    if (!mode || mode->width <= 0 || mode->height <= 0) { return; }

    if (EqualsIgnoreCase(mode->id, "Fullscreen") && mode->useRelativeSize) {
        // Real window-size changes will trigger a logic-thread recalculation that reposts
        // WM_SIZE with the freshly recomputed internal size. Avoid sending the stale
        // pre-recalc fullscreen-relative dimensions here.
        return;
    }

    RequestWindowClientResize(hWnd, mode->width, mode->height, source);
}

static bool IsFocusGainMessage(UINT uMsg) {
    return uMsg == WM_ACTIVATE || uMsg == WM_ACTIVATEAPP || uMsg == WM_SETFOCUS;
}

static void QueueDeferredFocusRegainWmSize(HWND hWnd) {
    if (!hWnd || !IsWindow(hWnd)) { return; }

    if (!PostMessage(hWnd, WM_TOOLSCREEN_APPLY_FOCUS_REGAIN_SIZE, 0, 0)) {
        s_deferredFocusRegainWmSizePending.store(false, std::memory_order_relaxed);
        Log("[WINDOW] Failed to post deferred focus-regain WM_SIZE. Error=" + std::to_string(GetLastError()));
    }
}

static void SyncWindowMetricsFromMessage(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    constexpr int kInactiveTransientClientMin = 32;
    constexpr int kFullscreenTolPx = 1;
    bool shouldInvalidateScreenMetrics = false;
    bool shouldRequestRecalc = false;
    bool shouldRequestRecalcIfClientChanged = false;
    bool shouldInvalidateImGui = false;
    bool shouldRecenterGui = false;
    bool shouldResetGameTexture = false;
    bool sizeMayHaveChanged = false;

    switch (uMsg) {
    case WM_MOVE:
    case WM_MOVING:
        shouldInvalidateScreenMetrics = true;
        shouldRequestRecalc = true;
        break;

    case WM_SIZE:
        shouldInvalidateScreenMetrics = true;
        shouldInvalidateImGui = true;
        // Toolscreen sizes modes by posting WM_SIZE with the mode size, which differs from the real client whenever the
        // mode does (EyeZoom, for example). A recalc for such a post re-requests the mode size and posts WM_SIZE again,
        // so a lagging game would loop through a config republish every frame. Only a real client size change needs one.
        shouldRequestRecalcIfClientChanged = true;
        sizeMayHaveChanged = (wParam != SIZE_MINIMIZED);
        break;

    case WM_SIZING:
        // During live-resize, client metrics are often transient.
        // Mark dirty only; WM_SIZE/WM_WINDOWPOSCHANGED will commit stable size.
        shouldInvalidateScreenMetrics = true;
        // No-op: resize tracking removed
        break;

    case WM_WINDOWPOSCHANGED: {
        if (lParam == 0) { break; }

        const WINDOWPOS* pos = reinterpret_cast<const WINDOWPOS*>(lParam);
        const bool sizeChanged = (pos->flags & SWP_NOSIZE) == 0;
        const bool moveChanged = (pos->flags & SWP_NOMOVE) == 0;
        if (!sizeChanged && !moveChanged) { break; }

        if (sizeChanged) {
            shouldInvalidateScreenMetrics = true;
            shouldInvalidateImGui = true;
            shouldRequestRecalc = true;
            shouldResetGameTexture = true;
            sizeMayHaveChanged = true;
        } else {
            shouldInvalidateScreenMetrics = true;
            shouldRequestRecalc = true;
        }
        break;
    }

    case WM_DPICHANGED:
    case WM_DISPLAYCHANGE:
        shouldInvalidateScreenMetrics = true;
        shouldInvalidateImGui = true;
        shouldRequestRecalc = true;
        sizeMayHaveChanged = true;
        break;

    default:
        return;
    }

    bool clientSizeChanged = false;
    if (sizeMayHaveChanged) {
        const int prevW = GetCachedWindowWidth();
        const int prevH = GetCachedWindowHeight();

        int clientW = 0;
        int clientH = 0;
        if (TryGetClientSize(hWnd, clientW, clientH)) {
            const bool windowActive = g_gameWindowActive.load(std::memory_order_relaxed);
            const bool isInactiveTinySize = !windowActive && (clientW < kInactiveTransientClientMin || clientH < kInactiveTransientClientMin);
            if (!isInactiveTinySize) {
                RECT monitorRect{};
                const bool haveMonitorRect = GetMonitorRectForWindow(hWnd, monitorRect);
                const int monitorW = haveMonitorRect ? (monitorRect.right - monitorRect.left) : 0;
                const int monitorH = haveMonitorRect ? (monitorRect.bottom - monitorRect.top) : 0;
                const bool previousSizeFilledMonitor = haveMonitorRect && prevW >= (monitorW - kFullscreenTolPx) && prevH >= (monitorH - kFullscreenTolPx);
                const bool currentSizeIsWindowed = haveMonitorRect && (clientW < (monitorW - kFullscreenTolPx) || clientH < (monitorH - kFullscreenTolPx));
                // Minecraft 26.x gives the window its previous size and position back by itself.
                if (g_config.restoreWindowedModeOnFullscreenExit && previousSizeFilledMonitor && currentSizeIsWindowed &&
                    !IsSdlGameSizingWindow()) {
                    if (CenterWindowedRestoreOnCurrentMonitor(hWnd, "input_hook:fullscreen_exit_restore")) { return; }
                }

                clientSizeChanged = (clientW != prevW) || (clientH != prevH);
                if (clientSizeChanged) { ResizePerf::Trigger("resize"); }
                UpdateCachedWindowMetricsFromSize(clientW, clientH);
            }
        }
    }

    if (shouldInvalidateScreenMetrics) { InvalidateCachedScreenMetrics(); }
    if (shouldRequestRecalc || (shouldRequestRecalcIfClientChanged && clientSizeChanged)) { RequestScreenMetricsRecalculation(); }
    if (shouldInvalidateImGui) { InvalidateImGuiCache(); }
    if (shouldResetGameTexture && clientSizeChanged) { InvalidateTrackedGameTextureId(false, false); }
    if (clientSizeChanged) { shouldRecenterGui = true; }

    if (clientSizeChanged) {
        // The previously observed game viewport belongs to the old client size.
        // OpenGL normally republishes it on the next frame; Vulkan publishes its
        // source extent independently. Until then, fall back to the recalculated
        // mode instead of translating input through stale windowed dimensions.
        InvalidateLatestGameViewportSize();
        ResendCurrentModeWmSize(hWnd, "input_hook:external_resize");
    }
    if (shouldRecenterGui) { g_guiNeedsRecenter = true; }
}

InputHandlerResult HandleMouseMoveViewportOffset(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM& lParam) {
    if (uMsg != WM_MOUSEMOVE) { return { false, 0 }; }
    PROFILE_SCOPE("HandleMouseMoveViewportOffset");
    // Legacy compatibility path intentionally disabled.
    // Mouse translation is handled centrally in HandleMouseCoordinateTranslationPhase.
    (void)hWnd;
    (void)uMsg;
    (void)wParam;
    (void)lParam;
    return { false, 0 };
}

InputHandlerResult HandleShutdownCheck(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    PROFILE_SCOPE("HandleShutdownCheck");

    if (g_isShuttingDown.load() && g_originalWndProc) { return { true, CallGameWindowProc(g_originalWndProc, hWnd, uMsg, wParam, lParam) }; }
    return { false, 0 };
}

InputHandlerResult HandleWindowValidation(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    PROFILE_SCOPE("HandleWindowValidation");

    if (g_subclassedHwnd.load() != hWnd) {
        Log("WARNING: SubclassedWndProc called for unexpected window " + std::to_string(reinterpret_cast<uintptr_t>(hWnd)) + " (expected " +
            std::to_string(reinterpret_cast<uintptr_t>(g_subclassedHwnd.load())) + ")");
        if (g_originalWndProc) { return { true, CallGameWindowProc(g_originalWndProc, hWnd, uMsg, wParam, lParam) }; }
        return { true, DefWindowProc(hWnd, uMsg, wParam, lParam) };
    }
    return { false, 0 };
}

UINT GetToolscreenIsInstalledMessageId() {
    static const UINT s_msg = RegisterWindowMessageA("Toolscreen_IsInstalled");
    return s_msg;
}

static UINT GetToolscreenGetVersionMessageId() {
    static const UINT s_msg = RegisterWindowMessageA("Toolscreen_GetVersion");
    return s_msg;
}

static LRESULT EncodeToolscreenVersionNumber() {
    // 0x00MMmmpp (major/minor/patch in 8-bit fields)
    return static_cast<LRESULT>(((TOOLSCREEN_VERSION_MAJOR & 0xFF) << 16) |
                                ((TOOLSCREEN_VERSION_MINOR & 0xFF) << 8) |
                                (TOOLSCREEN_VERSION_PATCH & 0xFF));
}

InputHandlerResult HandleToolscreenQueryMessages(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    const UINT isInstalledMsg = GetToolscreenIsInstalledMessageId();
    const UINT getVersionMsg = GetToolscreenGetVersionMessageId();
    const UINT borderlessToggleMsg = GetToolscreenBorderlessToggleMessageId();
    if (uMsg != isInstalledMsg && uMsg != getVersionMsg && uMsg != borderlessToggleMsg) { return { false, 0 }; }
    PROFILE_SCOPE("HandleToolscreenQueryMessages");
    (void)hWnd;
    (void)wParam;
    (void)lParam;

    if (uMsg == borderlessToggleMsg) {
        ToggleBorderlessWindowedFullscreen(hWnd);
        return { true, 1 };
    }

    if (uMsg == isInstalledMsg) {
        return { true, 1 };
    }

    if (uMsg == getVersionMsg) {
        return { true, EncodeToolscreenVersionNumber() };
    }

    return { false, 0 };
}

InputHandlerResult HandleNonFullscreenCheck(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    PROFILE_SCOPE("HandleNonFullscreenCheck");

    // Windowed mode is supported; do not bypass the hook pipeline.
    return { false, 0 };
}

void HandleCharLogging(UINT uMsg, WPARAM wParam, LPARAM lParam) {
    if (uMsg != WM_CHAR) { return; }

    auto cfgSnap = GetConfigSnapshot();
    if (cfgSnap && cfgSnap->debug.showHotkeyDebug) {
        Log("WM_CHAR: " + std::to_string(wParam) + " " + std::to_string(lParam));
    }
}

InputHandlerResult HandleAltF4(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    if (uMsg != WM_SYSKEYDOWN) { return { false, 0 }; }
    PROFILE_SCOPE("HandleAltF4");

    auto cfgSnap = GetConfigSnapshot();
    if (!cfgSnap || !cfgSnap->keyRebinds.enabled || !cfgSnap->keyRebinds.allowSystemAltF4) {
        return { false, 0 };
    }

    if (wParam == VK_F4 && IsAltCurrentlyDown()) { return { true, CallGameWindowProc(g_originalWndProc, hWnd, uMsg, wParam, lParam) }; }
    return { false, 0 };
}

InputHandlerResult HandleConfigLoadFailure(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    PROFILE_SCOPE("HandleConfigLoadFailure");

    if (!g_configLoadFailed.load()) { return { false, 0 }; }

    if (ImGui_ImplWin32_WndProcHandler(hWnd, uMsg, wParam, lParam)) { return { true, true }; }

    switch (uMsg) {
    case WM_MOUSEMOVE:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_LBUTTONDBLCLK:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_RBUTTONDBLCLK:
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
    case WM_MBUTTONDBLCLK:
    case WM_MOUSEWHEEL:
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP:
    case WM_XBUTTONDBLCLK:
    case WM_INPUT:
        return { true, 1 };
    default:
        break;
    }
    return { false, 0 };
}

InputHandlerResult HandleDestroy(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    if (uMsg != WM_DESTROY) { return { false, 0 }; }
    PROFILE_SCOPE("HandleDestroy");

    // A GLFW/Vulkan surface can be recreated during normal operation.  This
    // invalidates only this window binding; it is not process shutdown.
    const WNDPROC original = g_originalWndProc;
    ClearCapturedGlfwResizeCallbacks(hWnd);
    ClearCapturedSdlWindow(hWnd);
    ResetLocalKeyRepeatState(hWnd);
    ResetShiftHotkeyPollingState(hWnd);
    ReleaseActiveLowLevelRebindKeys(hWnd);

    HWND expected = hWnd;
    g_minecraftHwnd.compare_exchange_strong(expected, NULL, std::memory_order_acq_rel);
    expected = hWnd;
    g_subclassedHwnd.compare_exchange_strong(expected, NULL, std::memory_order_acq_rel);
    g_originalWndProc = NULL;
    UpdateLowLevelKeyboardHookInstalledState();
    return { true, original ? CallGameWindowProc(original, hWnd, uMsg, wParam, lParam)
                             : DefWindowProc(hWnd, uMsg, wParam, lParam) };
}

InputHandlerResult HandleActivate(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    bool becameInactive = false;
    bool becameActive = false;
    const char* focusSource = nullptr;

    switch (uMsg) {
    case WM_ACTIVATE:
        becameInactive = (LOWORD(wParam) == WA_INACTIVE);
        becameActive = !becameInactive;
        focusSource = becameActive ? "input_hook:focus_regain_activate" : "input_hook:focus_loss_activate";
        break;

    case WM_ACTIVATEAPP:
        becameActive = (wParam != FALSE);
        becameInactive = !becameActive;
        focusSource = becameActive ? "input_hook:focus_regain_activateapp" : "input_hook:focus_loss_activateapp";
        break;

    case WM_SETFOCUS:
        becameActive = true;
        focusSource = "input_hook:focus_regain_setfocus";
        break;

    case WM_KILLFOCUS:
        becameInactive = true;
        focusSource = "input_hook:focus_loss_killfocus";
        break;

    default:
        return { false, 0 };
    }

    PROFILE_SCOPE("HandleActivate");
    (void)lParam;

    // Focus tracking is live from here on; a deferred initial apply would only fight this message.
    g_pendingInitialInputStateApply.store(false, std::memory_order_release);

    const bool ownsForeground = becameActive && IsWindowInForegroundTree(hWnd);

    if (becameInactive) {
        ResetExactKeyboardMessageState();
        ResetLowLevelExactModifierState();
        ResetLocalKeyRepeatState(hWnd);
        ReleaseSuppressedLowLevelRebindKeys(hWnd);
        OnGameFocusChanged(hWnd, false);
        ForgetHiddenSdlMousePresses();

        if (auto cs = GetConfigSnapshot(); cs && cs->debug.showHotkeyDebug) {
            Log(std::string("[WINDOW] Window became inactive via ") + focusSource + ".");
        }
        extern std::atomic<bool> g_isGameFocused;
        g_isGameFocused.store(false);
        g_gameWindowActive.store(false);

        if (g_config.confineCursor) {
            platform::ReleaseCursorConfinement();
        }
        platform::RestorePointerSpeed();
        platform::RestoreKeyRepeat();
        UpdateLowLevelKeyboardHookInstalledState();
    } else {
        // Not OnGameFocusChanged: a hold hotkey let go in the background ends after the game got this message, in
        // WM_TOOLSCREEN_APPLY_FOCUS_REGAIN_SIZE.
        ImGuiInputQueue_EnqueueFocus(ownsForeground);

        if (auto cs = GetConfigSnapshot(); cs && cs->debug.showHotkeyDebug) {
            Log(std::string("[WINDOW] Window became active via ") + focusSource + ".");
        }
        extern std::atomic<bool> g_isGameFocused;
        g_isGameFocused.store(ownsForeground);
        g_gameWindowActive.store(ownsForeground);

        if (!ownsForeground) {
            UpdateLowLevelKeyboardHookInstalledState();
            return { false, 0 };
        }

        platform::ApplyPointerSpeed();
        platform::ApplyKeyRepeat();
        platform::ApplyCursorConfinement();
        UpdateLowLevelKeyboardHookInstalledState();

        int clientW = 0;
        int clientH = 0;
        if (TryGetClientSize(hWnd, clientW, clientH)) {
            UpdateCachedWindowMetricsFromSize(clientW, clientH);
        }

        RequestScreenMetricsRecalculation();
        InvalidateImGuiCache();
        g_guiNeedsRecenter = true;
        s_deferredFocusRegainWmSizePending.store(true, std::memory_order_relaxed);
    }
    return { false, 0 };
}

// Minecraft 26.x runs on SDL3, which ignores WM_SIZE. Translate both
// Toolscreen's posted mode-size WM_SIZE and the OS WM_SIZE that follows a real
// resize into SDL window events carrying the mode size. Non-SDL windows are
// rejected inside PushSdlGameWindowResize.
static void ForwardWmSizeToSdlWindow(HWND hWnd, WPARAM wParam, LPARAM lParam, const std::string& currentModeId) {
    if (!IsResolutionChangeSupported(g_gameVersion)) { return; }
    if (wParam == SIZE_MINIMIZED) {
        (void)ForgetLastSdlGameWindowResize(hWnd);
        return;
    }

    const int msgW = LOWORD(lParam);
    const int msgH = HIWORD(lParam);
    int liveClientW = 0;
    int liveClientH = 0;
    if (msgW <= 0 || msgH <= 0 || !TryGetClientSize(hWnd, liveClientW, liveClientH)) { return; }

    int targetW = msgW;
    int targetH = msgH;
    if (msgW == liveClientW && msgH == liveClientH) {
        // A real resize: SDL has just queued the physical size, so follow it
        // with the current mode's size (mirrors HandleWmSizeModeDimensions).
        if (!GetModeSizeForRealResize(currentModeId, liveClientW, liveClientH, targetW, targetH)) { return; }
        RememberRequestedWindowClientResize(targetW, targetH);
    }

    if (PushSdlGameWindowResize(hWnd, targetW, targetH, liveClientW, liveClientH)) {
        InvalidateTrackedGameTextureId(false, false);
    }
}

bool IsConfinedCursorAreaChange(HWND hWnd, UINT uMsg, LPARAM lParam) {
    // The user can still be dragging the window until WM_EXITSIZEMOVE.
    static bool s_inSizeMoveLoop = false;
    switch (uMsg) {
    case WM_ENTERSIZEMOVE:
        s_inSizeMoveLoop = true;
        return false;
    case WM_EXITSIZEMOVE:
        s_inSizeMoveLoop = false;
        break;
    case WM_WINDOWPOSCHANGED: {
        const WINDOWPOS* pos = reinterpret_cast<const WINDOWPOS*>(lParam);
        const bool unchanged = pos && (pos->flags & (SWP_NOSIZE | SWP_NOMOVE | SWP_FRAMECHANGED)) == (SWP_NOSIZE | SWP_NOMOVE);
        if (!pos || unchanged || s_inSizeMoveLoop) return false;
        break;
    }
    default:
        return false;
    }
    return !IsIconic(hWnd);
}

InputHandlerResult HandleWmSizeModeDimensions(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam, const std::string& currentModeId) {
    if (uMsg != WM_SIZE) { return { false, 0 }; }
    PROFILE_SCOPE("HandleWmSizeModeDimensions");

    if (wParam == SIZE_MINIMIZED) { return { false, 0 }; }

    const int msgW = LOWORD(lParam);
    const int msgH = HIWORD(lParam);
    if (msgW <= 0 || msgH <= 0) { return { false, 0 }; }

    auto cfgSnap = GetConfigSnapshot();
    const ModeConfig* mode = cfgSnap ? GetModeFromSnapshotOrFallback(*cfgSnap, currentModeId) : nullptr;
    if (!mode || mode->width <= 0 || mode->height <= 0) { return { false, 0 }; }

    int liveClientW = 0;
    int liveClientH = 0;
    const bool haveLiveClientSize = TryGetClientSize(hWnd, liveClientW, liveClientH);
    const bool messageMatchesLiveClient = haveLiveClientSize && liveClientW == msgW && liveClientH == msgH;

    int targetW = mode->width;
    int targetH = mode->height;

    if (EqualsIgnoreCase(mode->id, "Fullscreen")) {
        if (!messageMatchesLiveClient) {
            // Toolscreen-posted WM_SIZE already carries the computed internal render size.
            // Recomputing from the live client here would compound relative sizing.
            return { false, 0 };
        }

        // OS WM_SIZE reports the live client area after a real resize/maximize. Rewrite it
        // to the computed internal render size immediately so the game never races ahead
        // with the raw client dimensions.
        targetW = ResolveModeDisplayWidth(*mode, liveClientW, liveClientH);
        targetH = ResolveModeDisplayHeight(*mode, liveClientW, liveClientH);
    } else {
        // IMPORTANT: use already-recalculated mode dimensions as authoritative target.
        // Re-applying relative/expression math against WM_SIZE repeatedly causes compounding
        // shrink (e.g. 98.4% of 900 -> 885, then 98.4% of 885 -> 870).
        targetW = mode->width;
        targetH = mode->height;
    }

    if (targetW <= 0 || targetH <= 0 || (msgW == targetW && msgH == targetH)) { return { false, 0 }; }

    RememberRequestedWindowClientResize(targetW, targetH);
    const LPARAM adjustedSize = MAKELPARAM(targetW, targetH);
    InvalidateTrackedGameTextureId(false, false);
    LRESULT forwarded = CallGameWindowProc(g_originalWndProc, hWnd, uMsg, wParam, adjustedSize);

    return { true, forwarded };
}

InputHandlerResult HandleMouseCoordinateTranslationPhase(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM& lParam) {
    // Only translate messages whose lParam is already in CLIENT coordinates.
    // Wheel messages use SCREEN coordinates and must not be transformed here.
    switch (uMsg) {
    case WM_MOUSEMOVE:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_LBUTTONDBLCLK:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_RBUTTONDBLCLK:
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
    case WM_MBUTTONDBLCLK:
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP:
    case WM_XBUTTONDBLCLK:
        break;
    default:
        return { false, 0 };
    }

    if (!IsGameCursorFree() && !g_showGui.load(std::memory_order_acquire)) {
        return { false, 0 };
    }

    PROFILE_SCOPE("HandleMouseCoordinateTranslation");

    int mouseX = GET_X_LPARAM(lParam);
    int mouseY = GET_Y_LPARAM(lParam);
    int newX = 0;
    int newY = 0;
    int clientW = 0;
    int clientH = 0;
    if (!MapWindowClientPointToGame(hWnd, mouseX, mouseY, newX, newY, clientW, clientH)) { return { false, 0 }; }

    float sdlUnitsX = 0.0f;
    float sdlUnitsY = 0.0f;
    if (GetSdlWindowUnitsPerClientPixel(hWnd, clientW, clientH, sdlUnitsX, sdlUnitsY)) {
        // SDL3 clamps its cursor to the real window, so in a mode larger than the window (EyeZoom) the game would
        // get the point clamped to the window's edge. Give SDL the client point, and ToolscreenSdlEventFilter puts
        // the game point into the events SDL queues while it handles this message.
        SetSdlTranslatedMousePoint(static_cast<float>(newX) * sdlUnitsX, static_cast<float>(newY) * sdlUnitsY);
        lParam = MAKELPARAM(mouseX, mouseY);
        return { false, 0 };
    }

    lParam = MAKELPARAM(newX, newY);
    return { false, 0 };
}

LPARAM BuildKeyboardMessageLParam(UINT scanCodeWithFlags, bool isKeyDown, bool isSystemKey, UINT repeatCount, bool previousKeyState,
                                  bool transitionState) {
    const UINT scanLow = scanCodeWithFlags & 0xFF;
    const bool isExtended = (scanCodeWithFlags & 0xFF00) != 0;

    LPARAM out = static_cast<LPARAM>(repeatCount == 0 ? 1 : repeatCount);
    out |= (static_cast<LPARAM>(scanLow) << 16);
    if (isExtended) out |= (1LL << 24);
    if (isSystemKey) out |= (1LL << 29);
    if (previousKeyState) out |= (1LL << 30);
    if (transitionState) out |= (1LL << 31);

    if (!isKeyDown) out |= (1LL << 30) | (1LL << 31);

    return out;
}

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
void ResetExactKeyboardMessageStateForTest() {
    ResetExactKeyboardMessageState();
    ForgetHeldRebinds();
}

void ResetHotkeyRuntimeStateForTest() {
    ResetHotkeyStateForTest();
    s_shiftHotkeyPollState = {};
}

DWORD ResolveTrackedKeyboardVkFromMessageForTest(UINT uMsg, WPARAM wParam, LPARAM lParam) {
    return ResolveTrackedKeyboardVkFromMessage(uMsg, wParam, lParam);
}
#endif

InputHandlerResult HandleInjectedMenuMaskKey(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    switch (uMsg) {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYUP:
        break;
    default:
        return { false, 0 };
    }
    PROFILE_SCOPE("HandleInjectedMenuMaskKey");

    (void)hWnd;
    (void)lParam;

    if (GetMessageExtraInfo() != kToolscreenMenuMaskExtraInfo) { return { false, 0 }; }
    if (static_cast<WORD>(wParam) != kToolscreenMenuMaskVk) { return { false, 0 }; }
    return { true, 0 };
}

InputHandlerResult HandleCustomKeyNoRebind(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    if (uMsg != WM_TOOLSCREEN_KEYDOWN_NO_REBIND && uMsg != WM_TOOLSCREEN_KEYUP_NO_REBIND) { return { false, 0 }; }
    PROFILE_SCOPE("HandleCustomKeyNoRebind");

    const UINT forwardedMsg = (uMsg == WM_TOOLSCREEN_KEYDOWN_NO_REBIND) ? WM_KEYDOWN : WM_KEYUP;

    if (g_showGui.load()) {
        ImGuiInputQueue_EnqueueWin32Message(hWnd, forwardedMsg, wParam, lParam);
        return { true, 1 };
    }

    if (g_originalWndProc) { return { true, CallGameWindowProc(g_originalWndProc, hWnd, forwardedMsg, wParam, lParam) }; }
    return { true, DefWindowProc(hWnd, forwardedMsg, wParam, lParam) };
}

InputHandlerResult HandleCustomCharNoRebind(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    if (uMsg != WM_TOOLSCREEN_CHAR_NO_REBIND) { return { false, 0 }; }
    PROFILE_SCOPE("HandleCustomCharNoRebind");

    const UINT forwardedMsg = ((lParam & (static_cast<LPARAM>(1) << 29)) != 0) ? WM_SYSCHAR : WM_CHAR;

    if (g_showGui.load()) {
        ImGuiInputQueue_EnqueueWin32Message(hWnd, forwardedMsg, wParam, lParam);
        return { true, 1 };
    }

    if (g_originalWndProc) { return { true, CallGameWindowProc(g_originalWndProc, hWnd, forwardedMsg, wParam, lParam) }; }
    return { true, DefWindowProc(hWnd, forwardedMsg, wParam, lParam) };
}

static bool IsPressMessage(UINT uMsg) {
    switch (uMsg) {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
    case WM_XBUTTONDOWN:
        return true;
    default:
        return false;
    }
}

static InputHandlerResult RunHandlerForMessage(InputHandlerResult (*handler)(const InputEvent&), const Win32Message& message) {
    ScopedExactKeyboardMessageState scopedKeyboardMessageState(message.uMsg, message.wParam, message.lParam);
    InputEvent event;
    return MakeInputEvent(message, event) ? handler(event) : InputHandlerResult{ false, 0 };
}

InputHandlerResult HandleGuiToggle(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    return IsPressMessage(uMsg) ? RunHandlerForMessage(HandleGuiToggle, { hWnd, uMsg, wParam, lParam }) : InputHandlerResult{ false, 0 };
}

InputHandlerResult HandleKeyRebindsToggle(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    return IsPressMessage(uMsg) ? RunHandlerForMessage(HandleKeyRebindsToggle, { hWnd, uMsg, wParam, lParam }) : InputHandlerResult{ false, 0 };
}

InputHandlerResult HandleWindowOverlayMouse(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    if (uMsg < WM_MOUSEFIRST || uMsg > WM_MOUSELAST) { return { false, 0 }; }
    return RunHandlerForMessage(HandleWindowOverlayMouse, { hWnd, uMsg, wParam, lParam });
}

InputHandlerResult HandleKeyRebinding(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    return RunHandlerForMessage(HandleKeyRebinding, { hWnd, uMsg, wParam, lParam });
}

InputHandlerResult HandleCharRebinding(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    if (uMsg != WM_CHAR && uMsg != WM_SYSCHAR) { return { false, 0 }; }
    return RunHandlerForMessage(HandleCharRebinding, { hWnd, uMsg, wParam, lParam });
}

static bool KeyComboUsesExactShift(const std::vector<DWORD>& keys) {
    for (DWORD key : keys) {
        if (key == VK_LSHIFT || key == VK_RSHIFT) {
            return true;
        }
    }

    return false;
}

static bool ConfigUsesExactShiftHotkeys(const Config& cfg) {
    auto usesExactShift = [](const std::vector<DWORD>& keys) { return KeyComboUsesExactShift(keys); };

    if (usesExactShift(cfg.guiHotkey) || usesExactShift(cfg.borderlessHotkey) || usesExactShift(cfg.imageOverlaysHotkey) ||
        usesExactShift(cfg.windowOverlaysHotkey) || usesExactShift(cfg.ninjabrainOverlayHotkey) ||
        usesExactShift(cfg.keyRebinds.toggleHotkey)) {
        return true;
    }

    for (const auto& hotkey : cfg.hotkeys) {
        if (usesExactShift(hotkey.keys)) {
            return true;
        }

        for (const auto& alt : hotkey.altSecondaryModes) {
            if (usesExactShift(alt.keys)) {
                return true;
            }
        }
    }

    for (const auto& hotkey : cfg.sensitivityHotkeys) {
        if (usesExactShift(hotkey.keys)) {
            return true;
        }
    }

    return false;
}

static void ResetShiftHotkeyPollingState(HWND hWnd) {
    const HWND targetHwnd = hWnd ? hWnd : g_subclassedHwnd.load(std::memory_order_acquire);
    if (s_shiftHotkeyPollState.timerArmed && targetHwnd && IsWindow(targetHwnd)) {
        (void)KillTimer(targetHwnd, kToolscreenShiftHotkeyPollTimerId);
    }

    s_shiftHotkeyPollState = {};
}

static void UpdateShiftHotkeyPollingState(HWND hWnd) {
    static uint64_t cachedConfigVersion = ~uint64_t{ 0 };
    static bool cachedShouldEnable = false;
    const uint64_t configVersion = g_configSnapshotVersion.load(std::memory_order_acquire);
    std::shared_ptr<const Config> cfgSnap;
    if (cachedConfigVersion != configVersion) {
        cfgSnap = GetConfigSnapshot();
        cachedShouldEnable = cfgSnap && ConfigUsesExactShiftHotkeys(*cfgSnap);
        cachedConfigVersion = configVersion;
    }
    const bool shouldEnable = cachedShouldEnable;
    if (!shouldEnable) {
        if (s_shiftHotkeyPollState.timerArmed || s_shiftHotkeyPollState.exactShiftHotkeysEnabled) {
            ResetShiftHotkeyPollingState(hWnd);
        }
        return;
    }

    if (s_shiftHotkeyPollState.timerArmed && s_shiftHotkeyPollState.exactShiftHotkeysEnabled) {
        return;
    }

    if (!hWnd || !IsWindow(hWnd)) {
        ResetShiftHotkeyPollingState(hWnd);
        return;
    }

    const bool leftDown = IsPhysicalShiftKeyDown(VK_LSHIFT);
    const bool rightDown = IsPhysicalShiftKeyDown(VK_RSHIFT);
    const bool wasEnabled = s_shiftHotkeyPollState.exactShiftHotkeysEnabled;

    if (!s_shiftHotkeyPollState.timerArmed) {
        if (SetTimer(hWnd, kToolscreenShiftHotkeyPollTimerId, 10, NULL) == 0) {
            if (!cfgSnap) cfgSnap = GetConfigSnapshot();
            if (cfgSnap && cfgSnap->debug.showHotkeyDebug) {
                Log("[Hotkey] WARNING: Failed to arm sided-shift polling timer");
            }
            s_shiftHotkeyPollState = {};
            return;
        }
        s_shiftHotkeyPollState.timerArmed = true;
    }

    s_shiftHotkeyPollState.exactShiftHotkeysEnabled = true;
    if (!wasEnabled) {
        s_shiftHotkeyPollState.lastLeftDown = leftDown;
        s_shiftHotkeyPollState.lastRightDown = rightDown;
    }
}

static void SyncShiftHotkeyPollingStateFromMessage(UINT uMsg, WPARAM wParam, LPARAM lParam) {
    if (!s_shiftHotkeyPollState.exactShiftHotkeysEnabled || !IsTrackedExactKeyboardMessage(uMsg)) {
        return;
    }

    const DWORD vkCode = ResolveEffectiveKeyboardVkForMessage(uMsg, wParam, lParam);
    if (vkCode != VK_LSHIFT && vkCode != VK_RSHIFT) {
        return;
    }

    s_shiftHotkeyPollState.lastLeftDown = IsPhysicalShiftKeyDown(VK_LSHIFT);
    s_shiftHotkeyPollState.lastRightDown = IsPhysicalShiftKeyDown(VK_RSHIFT);
}

static InputHandlerResult DispatchSyntheticShiftHotkeyEvent(HWND hWnd, DWORD vkCode, bool isKeyDown, bool previousWasDown) {
    const UINT uMsg = isKeyDown ? WM_KEYDOWN : WM_KEYUP;
    const LPARAM lParam =
        BuildKeyboardMessageLParam(platform::KeyToScanCode(vkCode), isKeyDown, false, 1, previousWasDown, !isKeyDown);

    ScopedExactKeyboardMessageState scopedKeyboardMessageState(uMsg, static_cast<WPARAM>(vkCode), lParam);

    const Win32Message message{ hWnd, uMsg, static_cast<WPARAM>(vkCode), lParam };
    InputEvent event;
    MakeInputEvent(message, event);

    InputHandlerResult result = RunInputToggles(event);
    if (result.consumed) return result;

    result = HandleGuiToggle(event);
    if (result.consumed) return result;

    return RunHotkeyInput(event);
}

static InputHandlerResult HandleShiftHotkeyPolling(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    if (uMsg != WM_TIMER || static_cast<UINT_PTR>(wParam) != kToolscreenShiftHotkeyPollTimerId) {
        return { false, 0 };
    }

    if (!s_shiftHotkeyPollState.exactShiftHotkeysEnabled) {
        ResetShiftHotkeyPollingState(hWnd);
        return { true, 0 };
    }

    const bool leftDownNow = IsPhysicalShiftKeyDown(VK_LSHIFT);
    const bool rightDownNow = IsPhysicalShiftKeyDown(VK_RSHIFT);

    if (!DoesSubclassedWindowOwnForegroundInput() || !g_gameWindowActive.load(std::memory_order_acquire)) {
        s_shiftHotkeyPollState.lastLeftDown = leftDownNow;
        s_shiftHotkeyPollState.lastRightDown = rightDownNow;
        return { true, 0 };
    }

    const bool leftChanged = leftDownNow != s_shiftHotkeyPollState.lastLeftDown;
    const bool rightChanged = rightDownNow != s_shiftHotkeyPollState.lastRightDown;

    if (!leftChanged && !rightChanged) {
        return { true, 0 };
    }

    auto cfgSnap = GetConfigSnapshot();
    const bool logHotkeyDebug = cfgSnap && cfgSnap->debug.showHotkeyDebug;
    auto processTransition = [&](DWORD vkCode, bool wasDown, bool isDownNow, const char* label, InputHandlerResult& lastResult,
                                 bool& anyConsumed) {
        if (logHotkeyDebug) {
            Log(std::string("[Hotkey] shift poll dispatch ") + label + (isDownNow ? " down" : " up"));
        }
        lastResult = DispatchSyntheticShiftHotkeyEvent(hWnd, vkCode, isDownNow, wasDown);
        anyConsumed = anyConsumed || lastResult.consumed;
    };

    InputHandlerResult lastResult{ false, 0 };
    bool anyConsumed = false;

    if (s_shiftHotkeyPollState.lastLeftDown && !leftDownNow) {
        processTransition(VK_LSHIFT, true, false, "LShift", lastResult, anyConsumed);
    }
    if (s_shiftHotkeyPollState.lastRightDown && !rightDownNow) {
        processTransition(VK_RSHIFT, true, false, "RShift", lastResult, anyConsumed);
    }
    if (!s_shiftHotkeyPollState.lastLeftDown && leftDownNow) {
        processTransition(VK_LSHIFT, false, true, "LShift", lastResult, anyConsumed);
    }
    if (!s_shiftHotkeyPollState.lastRightDown && rightDownNow) {
        processTransition(VK_RSHIFT, false, true, "RShift", lastResult, anyConsumed);
    }

    s_shiftHotkeyPollState.lastLeftDown = leftDownNow;
    s_shiftHotkeyPollState.lastRightDown = rightDownNow;
    return { true, anyConsumed ? lastResult.result : 0 };
}

LRESULT CALLBACK SubclassedWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    PROFILE_SCOPE("SubclassedWndProc");

    const bool isLocalRepeatTagged = HasLocalKeyRepeatTag(uMsg, lParam);
    if (isLocalRepeatTagged) {
        lParam = StripLocalKeyRepeatTag(lParam);
    }

    const HWND expectedHwnd = g_subclassedHwnd.load();
    if (expectedHwnd != NULL && hWnd != expectedHwnd) {
        return DefWindowProc(hWnd, uMsg, wParam, lParam);
    }

    if ((uMsg == WM_KEYDOWN || uMsg == WM_SYSKEYDOWN) && wParam == VK_F11 && (lParam & (static_cast<LPARAM>(1) << 30)) == 0) {
        ResizePerf::Trigger("f11");
    } else if (uMsg == WM_ENTERSIZEMOVE || uMsg == WM_ENTERMENULOOP) {
        ResizePerf::EnterModalLoop();
    } else if (uMsg == WM_EXITSIZEMOVE || uMsg == WM_EXITMENULOOP) {
        ResizePerf::ExitModalLoop();
    }
    ResizePerf::ScopedWindowMessage resizePerfMessage(uMsg);

    if (uMsg == WM_TOOLSCREEN_VULKAN_FAST_PATH_KEY) {
        DispatchQueuedVulkanFastPathKeyCopy(hWnd);
        return 0;
    }
    if (!isLocalRepeatTagged) { RecordPressedVkForChars(uMsg, wParam, lParam); }
    if (!isLocalRepeatTagged && ConsumeNativeVulkanFastPathDuplicate(uMsg, wParam, lParam)) {
        return 0;
    }

    const bool isKeyboardRepeatMessage =
        (uMsg == WM_KEYDOWN || uMsg == WM_SYSKEYDOWN || uMsg == WM_CHAR || uMsg == WM_SYSCHAR) &&
        (lParam & (static_cast<LPARAM>(1) << 30)) != 0;
    const bool guiOpen = g_showGui.load(std::memory_order_acquire);
    if (!isKeyboardRepeatMessage && guiOpen && g_forceVisibleCursorWhileGuiOpen.load(std::memory_order_acquire) &&
        g_gameVersion >= GameVersion(1, 13, 0)) {
        EnsureSystemCursorVisible();
        SetCursor(ResolveForcedVisibleGuiCursor(CurrentGameStateForCursor()));
    }
    if (!guiOpen && g_forceVisibleCursorWhileGuiOpen.load(std::memory_order_acquire)) {
        EnsureSystemCursorHidden();
        g_forceVisibleCursorWhileGuiOpen.store(false, std::memory_order_release);
    }

    UpdateLowLevelKeyboardHookInstalledState();
    UpdateShiftHotkeyPollingState(hWnd);

    // Ordinary held gameplay keys do not need to traverse Toolscreen again after
    // their edge event. Rebind sources and every hotkey-capable key are present in
    // the versioned routing table, so this bypass retains all Toolscreen behavior
    // while forwarding unrelated Windows repeats directly to the game. Generic
    // modifier aliases are populated alongside sided variants, so raw wParam is
    // sufficient here and avoids exact-key tracking work for bypassed repeats.
    if ((uMsg == WM_KEYDOWN || uMsg == WM_SYSKEYDOWN) && (lParam & (static_cast<LPARAM>(1) << 30)) != 0 &&
        !isLocalRepeatTagged) {
        InputEvent repeat;
        repeat.type = InputEventType::KeyDown;
        repeat.rawKey = static_cast<DWORD>(wParam);
        repeat.repeat = true;
        if (CanSkipInput(repeat)) {
            return CallGameWindowProc(g_originalWndProc, hWnd, uMsg, wParam, lParam);
        }
    }

    if ((uMsg == WM_CHAR || uMsg == WM_SYSCHAR) && (lParam & (static_cast<LPARAM>(1) << 30)) != 0 &&
        !g_showGui.load(std::memory_order_acquire) && !IsWindowOverlayFocused() &&
        !g_configLoadFailed.load(std::memory_order_acquire)) {
        const InputHandlerResult repeatCharResult = HandleCharRebinding(hWnd, uMsg, wParam, lParam);
        if (repeatCharResult.consumed) return repeatCharResult.result;
        return CallGameWindowProc(g_originalWndProc, hWnd, uMsg, wParam, lParam);
    }

    ScopedExactKeyboardMessageState scopedKeyboardMessageState(uMsg, wParam, lParam);
    SyncShiftHotkeyPollingStateFromMessage(uMsg, wParam, lParam);

    InputHandlerResult result;

    result = HandleShiftHotkeyPolling(hWnd, uMsg, wParam, lParam);
    if (result.consumed) return result.result;

    result = HandleLocalKeyRepeat(hWnd, uMsg, wParam, lParam, isLocalRepeatTagged);
    if (result.consumed) return result.result;

    if (!isLocalRepeatTagged) {
        RegisterBindingInputEvent(uMsg, wParam, lParam);
    }

    // Before the sync below, which can return early after it centres the window.
    if (IsConfinedCursorAreaChange(hWnd, uMsg, lParam)) { (void)platform::ApplyCursorConfinement(); }

    // Keep all window metrics/cache updates in one place to avoid split-brain resize state.
    SyncWindowMetricsFromMessage(hWnd, uMsg, wParam, lParam);

    result = HandleShutdownCheck(hWnd, uMsg, wParam, lParam);
    if (result.consumed) return result.result;

    result = HandleWindowValidation(hWnd, uMsg, wParam, lParam);
    if (result.consumed) return result.result;

    result = HandleToolscreenQueryMessages(hWnd, uMsg, wParam, lParam);
    if (result.consumed) return result.result;

    if (uMsg == WM_TOOLSCREEN_APPLY_FOCUS_REGAIN_SIZE) {
        s_deferredFocusRegainWmSizePending.store(false, std::memory_order_relaxed);
        if (const auto cfg = GetConfigSnapshot()) { ReleaseHoldHotkeyLetGoInBackground(*cfg); }
        ResendCurrentModeWmSize(hWnd, "input_hook:focus_regain_deferred");
        return 0;
    }

    // Minecraft 26.x goes back to the window's own size on a display change, without a resize. This runs once SDL has
    // queued that event, so the mode size sent here follows it.
    if (uMsg == WM_DISPLAYCHANGE) { (void)PostMessage(hWnd, WM_TOOLSCREEN_SDL_DISPLAY_CHANGED, 0, 0); }
    if (uMsg == WM_TOOLSCREEN_SDL_DISPLAY_CHANGED) {
        int clientW = 0;
        int clientH = 0;
        if (ForgetLastSdlGameWindowResize(hWnd) && !IsIconic(hWnd) && TryGetClientSize(hWnd, clientW, clientH)) {
            ForwardWmSizeToSdlWindow(hWnd, SIZE_RESTORED, MAKELPARAM(clientW, clientH), GetPublishedCurrentModeId());
        }
        return 0;
    }

    if (uMsg == WM_TOOLSCREEN_INVOKE_GLFW_RESIZE_CALLBACKS) {
        InvokeCapturedGlfwResizeCallbacks(hWnd, static_cast<int>(wParam), static_cast<int>(lParam));
        return 0;
    }

    result = HandleInjectedMenuMaskKey(hWnd, uMsg, wParam, lParam);
    if (result.consumed) return result.result;

    Win32Message message{ hWnd, uMsg, wParam, lParam };
    InputEvent event;
    const bool isInput = MakeInputEvent(message, event);
    PressInfo press;
    if (isInput) {
        press = BeginInputEvent(event);
        if (IsPress(event) && event.key == VK_LCONTROL) {
            if (event.repeat) {
                if (s_isLeftControlFromAltGr) {
                    if (g_showGui.load(std::memory_order_acquire) || IsWindowOverlayFocused()) return 0;
                    return CallGameWindowProc(g_originalWndProc, hWnd, uMsg, wParam, lParam);
                }
            } else {
                s_isLeftControlFromAltGr = false;
                if (ConsumeAltGrControlPress(event.timeMs) && !g_showGui.load(std::memory_order_acquire) && !IsWindowOverlayFocused()) {
                    // Nobody pressed this Ctrl, so it is no hotkey or rebind source. Its repeats and key-up follow it.
                    MarkKeyPassedThrough(VK_LCONTROL);
                    s_isLeftControlFromAltGr = true;
                    return CallGameWindowProc(g_originalWndProc, hWnd, uMsg, wParam, lParam);
                }
            }
        }

        result = RunInputToggles(event);
        if (result.consumed) return result.result;
    } else {
        ClearHotkeyPriority();
    }

    //HandleCharLogging(uMsg, wParam, lParam);

    result = HandleAltF4(hWnd, uMsg, wParam, lParam);
    if (result.consumed) return result.result;

    result = HandleConfigLoadFailure(hWnd, uMsg, wParam, lParam);
    if (result.consumed) return result.result;

    if (uMsg == WM_SETCURSOR) {
        const std::string localGameState = GetPublishedGameState();
        result = HandleSetCursor(hWnd, uMsg, wParam, lParam, localGameState);
        if (result.consumed) return result.result;
    }

    result = HandleDestroy(hWnd, uMsg, wParam, lParam);
    if (result.consumed) return result.result;

    if (g_isShuttingDown.load()) { return CallGameWindowProc(g_originalWndProc, hWnd, uMsg, wParam, lParam); }

    if (isInput) {
        result = RunGuiAndOverlayInput(event, press);
        if (result.consumed) return result.result;
    } else if (uMsg == WM_INPUT) {
        PROFILE_SCOPE("HandleGuiInputBlocking");
        if (g_showGui.load()) return 1;
    }

    result = HandleActivate(hWnd, uMsg, wParam, lParam);
    if (result.consumed) return result.result;

    if (uMsg == WM_SIZE) {
        const std::string currentModeId = GetPublishedCurrentModeId();
        ForwardWmSizeToSdlWindow(hWnd, wParam, lParam, currentModeId);
        result = HandleWmSizeModeDimensions(hWnd, uMsg, wParam, lParam, currentModeId);
        if (result.consumed) return result.result;
    }

    message.wParam = wParam = ApplyGameMouseKeyFlags(uMsg, wParam);

    if (isInput) {
        result = RunHotkeyInput(event);
        if (result.consumed) return result.result;
    }
    if (press.repeatOfBlockedPress) return 0;

    // The translated SDL point belongs to this message only, however the message leaves.
    struct SdlTranslatedMousePointScope {
        ~SdlTranslatedMousePointScope() { ClearSdlTranslatedMousePoint(); }
    } sdlTranslatedMousePointScope;
    result = HandleMouseCoordinateTranslationPhase(hWnd, uMsg, wParam, lParam);
    if (result.consumed) return result.result;
    if (lParam != message.lParam) {
        message.lParam = lParam;
        event.position = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    }

    result = HandleCustomKeyNoRebind(hWnd, uMsg, wParam, lParam);
    if (result.consumed) return result.result;

    result = HandleCustomCharNoRebind(hWnd, uMsg, wParam, lParam);
    if (result.consumed) return result.result;

    if (isInput) {
        result = RunRebindInput(event);
        if (result.consumed) return result.result;
    }

    const LRESULT forwarded = CallGameWindowProc(g_originalWndProc, hWnd, uMsg, wParam, lParam);
    if (IsFocusGainMessage(uMsg) && s_deferredFocusRegainWmSizePending.exchange(false, std::memory_order_relaxed)) {
        QueueDeferredFocusRegainWmSize(hWnd);
    }
    return forwarded;
}
