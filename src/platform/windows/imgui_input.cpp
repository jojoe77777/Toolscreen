#include "platform/windows/imgui_input.h"

#include "gui/gui.h"
#include "gui/gui_internal.h"
#include "gui/imgui_input_queue.h"
#include "input/key_rules.h"
#include "platform/windows/input_delivery.h"
#include "platform/windows/input_message.h"
#include "platform/windows/keyboard.h"

#include "imgui.h"

#include <windowsx.h>

// Forward declaration (defined in imgui_impl_win32.cpp, not exposed in the header)
ImGuiKey ImGui_ImplWin32_KeyEventToImGuiKey(WPARAM wParam, LPARAM lParam);

// Mouse capture bookkeeping on producer thread.
static int s_mouseButtonsDownMask = 0;

static inline bool IsVkDown(int vk) { return (::GetKeyState(vk) & 0x8000) != 0; }

static inline InputModifiers GetMods() {
    InputModifiers m;
    m.control = IsVkDown(VK_CONTROL);
    m.shift = IsVkDown(VK_SHIFT);
    m.alt = IsVkDown(VK_MENU);
    m.super = IsVkDown(VK_LWIN) || IsVkDown(VK_RWIN);
    return m;
}

static inline int MouseButtonFromMsg(UINT msg, WPARAM wParam) {
    switch (msg) {
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_LBUTTONDBLCLK:
        return 0;
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_RBUTTONDBLCLK:
        return 1;
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
    case WM_MBUTTONDBLCLK:
        return 2;
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP:
    case WM_XBUTTONDBLCLK: {
        WORD xbtn = GET_XBUTTON_WPARAM(wParam);
        return (xbtn == XBUTTON1) ? 3 : 4;
    }
    default:
        return -1;
    }
}

static inline void UpdateMouseCapture(HWND hWnd, int button, bool down) {
    const int bit = 1 << button;
    if (down) {
        s_mouseButtonsDownMask |= bit;
        ::SetCapture(hWnd);
    } else {
        s_mouseButtonsDownMask &= ~bit;
        if (s_mouseButtonsDownMask == 0 && ::GetCapture() == hWnd) {
            ::ReleaseCapture();
        }
    }
}

static inline void TryEnqueueMousePosFromScreenLParam(HWND hWnd, LPARAM lParam) {
    POINT pt{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    if (!::ScreenToClient(hWnd, &pt)) return;

    ImGuiInputQueue_EnqueueMousePos(GetMods(), static_cast<float>(pt.x), static_cast<float>(pt.y));
}

void ImGuiInputQueue_EnqueueWin32Message(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    const InputModifiers mods = GetMods();

    switch (msg) {
    case WM_MOUSEMOVE:
        ImGuiInputQueue_EnqueueMousePos(mods, static_cast<float>(GET_X_LPARAM(lParam)), static_cast<float>(GET_Y_LPARAM(lParam)));
        return;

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
    case WM_XBUTTONDBLCLK: {
        const int btn = MouseButtonFromMsg(msg, wParam);
        if (btn < 0) return;

        const bool down = (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK || msg == WM_RBUTTONDOWN || msg == WM_RBUTTONDBLCLK ||
                           msg == WM_MBUTTONDOWN || msg == WM_MBUTTONDBLCLK || msg == WM_XBUTTONDOWN || msg == WM_XBUTTONDBLCLK);

        ImGuiInputQueue_EnqueueMousePos(mods, static_cast<float>(GET_X_LPARAM(lParam)), static_cast<float>(GET_Y_LPARAM(lParam)));

        // Maintain capture on the window thread (required to keep receiving move events while dragging outside).
        UpdateMouseCapture(hWnd, btn, down);

        ImGuiInputQueue_EnqueueMouseButton(mods, btn, down);
        return;
    }

    case WM_MOUSEWHEEL: {
        TryEnqueueMousePosFromScreenLParam(hWnd, lParam);

        const float wheelY = (float)GET_WHEEL_DELTA_WPARAM(wParam) / (float)WHEEL_DELTA;
        ImGuiInputQueue_EnqueueMouseWheel(mods, 0.0f, wheelY);
        return;
    }

    case WM_MOUSEHWHEEL: {
        // WM_MOUSEHWHEEL uses screen coords in lParam.
        TryEnqueueMousePosFromScreenLParam(hWnd, lParam);

        // Match imgui_impl_win32.cpp convention: flip horizontal wheel.
        const float wheelX = -(float)GET_WHEEL_DELTA_WPARAM(wParam) / (float)WHEEL_DELTA;
        ImGuiInputQueue_EnqueueMouseWheel(mods, wheelX, 0.0f);
        return;
    }

    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYUP: {
        const bool down = (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN);

        // Fix generic VK_* to left/right variants like imgui_impl_win32 does.
        WPARAM vk = wParam;
        if (vk == VK_SHIFT) {
            vk = ::MapVirtualKeyW((UINT)((lParam >> 16) & 0xff), MAPVK_VSC_TO_VK_EX);
        } else if (vk == VK_CONTROL) {
            vk = (HIWORD(lParam) & KF_EXTENDED) ? VK_RCONTROL : VK_LCONTROL;
        } else if (vk == VK_MENU) {
            vk = (HIWORD(lParam) & KF_EXTENDED) ? VK_RMENU : VK_LMENU;
        }

        const ImGuiKey key = ImGui_ImplWin32_KeyEventToImGuiKey(vk, lParam);
        if (key == ImGuiKey_None)
            return;

        ImGuiInputQueue_EnqueueKey(mods, key, down, (int)vk, (int)((lParam >> 16) & 0xff));
        return;
    }

    case WM_CHAR:
        ImGuiInputQueue_EnqueueText((ImWchar16)wParam);
        return;

    case WM_SETFOCUS:
    case WM_KILLFOCUS:
        ImGuiInputQueue_EnqueueFocus(msg == WM_SETFOCUS);
        return;

    default:
        break;
    }
}

void RegisterBindingInputEvent(UINT uMsg, WPARAM wParam, LPARAM lParam) {
    if (!IsHotkeyBindingActive_UiState() && !IsHotkeyBindingActive() && !IsRebindBindingActive()) {
        return;
    }

    const ULONG_PTR extraInfo = GetMessageExtraInfo();
    if ((uMsg == WM_KEYDOWN || uMsg == WM_SYSKEYDOWN) &&
        (extraInfo == kToolscreenInjectedExtraInfo || extraInfo == kToolscreenMenuMaskExtraInfo)) {
        return;
    }

    DWORD vk = 0;
    bool isMouseButton = false;

    auto resolveVkFromKeyboardMessage = [](WPARAM keyWParam, LPARAM keyLParam) -> DWORD {
        UINT scanCodeWithFlags = static_cast<UINT>((keyLParam >> 16) & 0xFF);
        if ((keyLParam & (1LL << 24)) != 0) { scanCodeWithFlags |= 0xE000; }

        // Hotkeys and rebinds compare against the message VK. The scan code cannot tell a numpad digit from
        // End or Insert, so use it only for a key an IME has claimed, and to split left/right modifiers below.
        DWORD resolvedVk = static_cast<DWORD>(keyWParam);
        if (resolvedVk == VK_PROCESSKEY && (scanCodeWithFlags & 0xFF) != 0) {
            const UINT mappedVk = MapVirtualKey(scanCodeWithFlags, MAPVK_VSC_TO_VK_EX);
            if (mappedVk != 0) { resolvedVk = static_cast<DWORD>(mappedVk); }
        }

        const bool isExtended = (keyLParam & (1LL << 24)) != 0;
        const UINT scanOnly = static_cast<UINT>((keyLParam >> 16) & 0xFF);
        if (resolvedVk == VK_SHIFT) {
            DWORD lr = static_cast<DWORD>(::MapVirtualKeyW(scanOnly, MAPVK_VSC_TO_VK_EX));
            if (lr != 0) { resolvedVk = lr; }
        } else if (resolvedVk == VK_CONTROL) {
            resolvedVk = isExtended ? VK_RCONTROL : VK_LCONTROL;
        } else if (resolvedVk == VK_MENU) {
            resolvedVk = isExtended ? VK_RMENU : VK_LMENU;
        }

        if ((keyLParam & (1LL << 24)) != 0) {
            switch (scanCodeWithFlags & 0xFF) {
            case 0x4B:
                resolvedVk = VK_LEFT;
                break;
            case 0x4D:
                resolvedVk = VK_RIGHT;
                break;
            case 0x48:
                resolvedVk = VK_UP;
                break;
            case 0x50:
                resolvedVk = VK_DOWN;
                break;
            case 0x47:
                resolvedVk = VK_HOME;
                break;
            case 0x4F:
                resolvedVk = VK_END;
                break;
            case 0x49:
                resolvedVk = VK_PRIOR;
                break;
            case 0x51:
                resolvedVk = VK_NEXT;
                break;
            case 0x52:
                resolvedVk = VK_INSERT;
                break;
            case 0x53:
                resolvedVk = VK_DELETE;
                break;
            default:
                break;
            }
        }

        return resolvedVk;
    };

    switch (uMsg) {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if ((lParam & (1LL << 30)) != 0) return;
        vk = resolveVkFromKeyboardMessage(wParam, lParam);
        if (IsMenuActivationModifierVk(vk)) {
            SendMenuMaskKeyTap();
        }
        break;
    case WM_LBUTTONDOWN:
        return;
    case WM_RBUTTONDOWN:
        vk = VK_RBUTTON;
        isMouseButton = true;
        break;
    case WM_MBUTTONDOWN:
        vk = VK_MBUTTON;
        isMouseButton = true;
        break;
    case WM_XBUTTONDOWN: {
        WORD xButton = GET_XBUTTON_WPARAM(wParam);
        vk = (xButton == XBUTTON1) ? VK_XBUTTON1 : VK_XBUTTON2;
        isMouseButton = true;
        break;
    }
    case WM_MOUSEWHEEL: {
        if (!IsRebindBindingActive()) return;
        const short wheelDelta = GET_WHEEL_DELTA_WPARAM(wParam);
        if (wheelDelta == 0) return;
        vk = (wheelDelta > 0) ? VK_TOOLSCREEN_SCROLL_UP : VK_TOOLSCREEN_SCROLL_DOWN;
        isMouseButton = true;
        break;
    }
    default:
        return;
    }

    ScanCode scanCode = static_cast<ScanCode>((lParam >> 16) & 0xFF);
    if ((lParam & (1LL << 24)) != 0) { scanCode |= 0xE000; }
    RecordBindingInput(vk, scanCode, isMouseButton, lParam);
}

namespace platform::imgui {

void QueueInput(const InputEvent& event) {
    const Win32Message& message = GetWin32Message(event);
    ImGuiInputQueue_EnqueueWin32Message(message.hWnd, message.uMsg, message.wParam, message.lParam);
}

void ReleaseMouseCapture(WindowHandle window) {
    const HWND hWnd = static_cast<HWND>(window);
    s_mouseButtonsDownMask = 0;
    if (hWnd && ::GetCapture() == hWnd) {
        ::ReleaseCapture();
    }
}

} // namespace platform::imgui
