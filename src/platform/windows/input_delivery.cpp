#include "platform/windows/input_delivery.h"

#include "input/key_rules.h"
#include "input/rebinds.h"
#include "platform/game_input.h"
#include "platform/keyboard.h"
#include "platform/windows/input_internal.h"
#include "platform/windows/input_message.h"
#include "platform/windows/window_attach.h"

#include <vector>
#include <windowsx.h>

static bool SendSynthKeyByVirtualKey(WORD virtualKey, bool keyDown, ULONG_PTR extraInfo) {
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = virtualKey;
    in.ki.wScan = 0;
    in.ki.dwFlags = keyDown ? 0 : KEYEVENTF_KEYUP;
    in.ki.time = 0;
    in.ki.dwExtraInfo = extraInfo;
    return ::SendInput(1, &in, sizeof(INPUT)) == 1;
}

bool SendMenuMaskKeyTap() {
    const bool downSent = SendSynthKeyByVirtualKey(kToolscreenMenuMaskVk, true, kToolscreenMenuMaskExtraInfo);
    const bool upSent = SendSynthKeyByVirtualKey(kToolscreenMenuMaskVk, false, kToolscreenMenuMaskExtraInfo);
    return downSent && upSent;
}

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
struct SyntheticRebindKeyEventForTest {
    UINT scanCodeWithFlags = 0;
    bool keyDown = false;
};

static std::vector<SyntheticRebindKeyEventForTest> s_syntheticRebindKeyEventsForTests;
#endif

static LRESULT SendUnicodeScalarAsCharMessage(HWND hWnd, UINT charMsg, uint32_t cp, LPARAM lParam) {
    if (!IsValidUnicodeScalar(cp)) return 0;

    if (cp <= 0xFFFFu) {
        return CallGameWindowProc(g_originalWndProc, hWnd, charMsg, (WPARAM)(WCHAR)cp, lParam);
    }

    uint32_t v = cp - 0x10000u;
    WCHAR high = (WCHAR)(0xD800u + (v >> 10));
    WCHAR low = (WCHAR)(0xDC00u + (v & 0x3FFu));
    (void)CallGameWindowProc(g_originalWndProc, hWnd, charMsg, (WPARAM)high, lParam);
    return CallGameWindowProc(g_originalWndProc, hWnd, charMsg, (WPARAM)low, lParam);
}

static bool SendSynthKeyByScanCode(UINT scanCodeWithFlags, bool keyDown) {
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = 0;
    in.ki.wScan = (WORD)(scanCodeWithFlags & 0xFF);
    DWORD flags = KEYEVENTF_SCANCODE;
    if ((scanCodeWithFlags & 0xFF00) != 0) flags |= KEYEVENTF_EXTENDEDKEY;
    if (!keyDown) flags |= KEYEVENTF_KEYUP;
    in.ki.dwFlags = flags;
    in.ki.time = 0;
    in.ki.dwExtraInfo = kToolscreenInjectedExtraInfo;
    return ::SendInput(1, &in, sizeof(INPUT)) == 1;
}

bool platform::game_input::SendModifier(ScanCode scanCodeWithFlags, bool keyDown) {
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
    s_syntheticRebindKeyEventsForTests.push_back(SyntheticRebindKeyEventForTest{ scanCodeWithFlags, keyDown });
#endif

    return SendSynthKeyByScanCode(scanCodeWithFlags, keyDown);
}

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
void ResetSyntheticRebindKeyEventsForTest() { s_syntheticRebindKeyEventsForTests.clear(); }

size_t GetSyntheticRebindKeyEventCountForTest() { return s_syntheticRebindKeyEventsForTests.size(); }

bool GetSyntheticRebindKeyEventForTest(size_t index, UINT& outScanCodeWithFlags, bool& outKeyDown) {
    if (index >= s_syntheticRebindKeyEventsForTests.size()) {
        return false;
    }

    const SyntheticRebindKeyEventForTest& event = s_syntheticRebindKeyEventsForTests[index];
    outScanCodeWithFlags = event.scanCodeWithFlags;
    outKeyDown = event.keyDown;
    return true;
}
#endif

// The MK_* button flags the game should see. SDL3 takes the state of every mouse button from the flags of each button
// message, so buttons held by a rebind must stay set and physical buttons the game must not see must stay clear.
// ownButtonVk is the button the message itself presses or releases (0 for none); its flag is already right.
static WORD ResolveGameMouseKeyFlags(WORD flags, DWORD ownButtonVk) {
    static constexpr struct {
        DWORD vk;
        WORD flag;
    } kButtons[] = { { VK_LBUTTON, MK_LBUTTON },
                     { VK_RBUTTON, MK_RBUTTON },
                     { VK_MBUTTON, MK_MBUTTON },
                     { VK_XBUTTON1, MK_XBUTTON1 },
                     { VK_XBUTTON2, MK_XBUTTON2 } };

    for (const auto& button : kButtons) {
        if (button.vk == ownButtonVk || (flags & button.flag) == 0) continue;
        if (IsMouseButtonKeptFromGame(button.vk)) { flags &= ~button.flag; }
    }
    for (const auto& button : kButtons) {
        // SDL never recorded a queued press, so a flag for it would press the button a second time.
        if (button.vk != ownButtonVk && IsMouseButtonHeldByRebind(button.vk)) { flags |= button.flag; }
    }
    return flags;
}

WPARAM ApplyGameMouseKeyFlags(UINT uMsg, WPARAM wParam) {
    DWORD ownButtonVk = 0;
    switch (uMsg) {
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
        ownButtonVk = VK_LBUTTON;
        break;
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
        ownButtonVk = VK_RBUTTON;
        break;
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
        ownButtonVk = VK_MBUTTON;
        break;
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP:
        ownButtonVk = GET_XBUTTON_WPARAM(wParam) == XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2;
        break;
    default:
        return wParam;
    }
    return MAKEWPARAM(ResolveGameMouseKeyFlags(LOWORD(wParam), ownButtonVk), HIWORD(wParam));
}

static WORD BuildMouseKeyState(DWORD buttonVk, bool buttonDown) {
    WORD mk = 0;
    if ((GetKeyState(VK_CONTROL) & 0x8000) != 0) mk |= MK_CONTROL;
    if ((GetKeyState(VK_SHIFT) & 0x8000) != 0) mk |= MK_SHIFT;

    auto setBtn = [&](int vk, WORD mask, bool isThisButton) {
        bool down = (GetKeyState(vk) & 0x8000) != 0;
        if (isThisButton) down = buttonDown;
        if (down) mk |= mask;
    };

    setBtn(VK_LBUTTON, MK_LBUTTON, buttonVk == VK_LBUTTON);
    setBtn(VK_RBUTTON, MK_RBUTTON, buttonVk == VK_RBUTTON);
    setBtn(VK_MBUTTON, MK_MBUTTON, buttonVk == VK_MBUTTON);
    setBtn(VK_XBUTTON1, MK_XBUTTON1, buttonVk == VK_XBUTTON1);
    setBtn(VK_XBUTTON2, MK_XBUTTON2, buttonVk == VK_XBUTTON2);
    return ResolveGameMouseKeyFlags(mk, buttonVk);
}

static LPARAM ResolveMouseButtonLParam(HWND hWnd, const InputEvent* source) {
    if (source && (source->type == InputEventType::MouseDown || source->type == InputEventType::MouseUp)) {
        return GetWin32Message(*source).lParam;
    }

    POINT pt{};
    if (GetCursorPos(&pt) && ScreenToClient(hWnd, &pt)) {
        return MAKELPARAM(pt.x, pt.y);
    }

    RECT clientRect{};
    if (GetClientRect(hWnd, &clientRect)) {
        return MAKELPARAM((clientRect.right - clientRect.left) / 2, (clientRect.bottom - clientRect.top) / 2);
    }

    return source ? GetWin32Message(*source).lParam : 0;
}

static LPARAM ResolveMouseWheelLParam(HWND hWnd, const InputEvent* source) {
    if (source && source->type == InputEventType::Scroll) {
        return GetWin32Message(*source).lParam;
    }

    POINT pt{};
    if (GetCursorPos(&pt)) {
        return MAKELPARAM(pt.x, pt.y);
    }

    RECT clientRect{};
    if (GetClientRect(hWnd, &clientRect)) {
        POINT center{ (clientRect.right - clientRect.left) / 2, (clientRect.bottom - clientRect.top) / 2 };
        if (ClientToScreen(hWnd, &center)) {
            return MAKELPARAM(center.x, center.y);
        }
    }

    return source ? GetWin32Message(*source).lParam : 0;
}

// The lParam of a key message that takes the place of source. Repeats stay repeats.
static LPARAM BuildOutputKeyLParam(const platform::game_input::KeyOutput& output, bool isKeyDown, const InputEvent* source) {
    UINT repeatCount = 1;
    bool previousState = !isKeyDown;
    bool transitionState = !isKeyDown;
    if (source && (source->type == InputEventType::KeyDown || source->type == InputEventType::KeyUp)) {
        const LPARAM lParam = GetWin32Message(*source).lParam;
        repeatCount = static_cast<UINT>(lParam & 0xFFFF);
        if (repeatCount == 0) repeatCount = 1;

        previousState = ((lParam & (1LL << 30)) != 0);
        transitionState = ((lParam & (1LL << 31)) != 0);
    }
    return BuildKeyboardMessageLParam(output.scanCode, isKeyDown, output.altContext, repeatCount, previousState, transitionState);
}

namespace platform {

void SuppressMenuActivation() { (void)SendMenuMaskKeyTap(); }

namespace game_input {

bool IsInputOnOtherThread() { return false; }

std::intptr_t Forward(const InputEvent& event) {
    const Win32Message& message = GetWin32Message(event);
    return CallGameWindowProc(g_originalWndProc, message.hWnd, message.uMsg, message.wParam, message.lParam);
}

std::intptr_t ForwardButtonRelease(const InputEvent& event) {
    const Win32Message& message = GetWin32Message(event);
    return CallGameWindowProc(g_originalWndProc, message.hWnd, message.uMsg, ApplyGameMouseKeyFlags(message.uMsg, message.wParam), message.lParam);
}

// The game itself finds the scan code of a key message that carries none.
std::intptr_t SendKey(WindowHandle window, const KeyOutput& output, bool down, const InputEvent* source) {
    const UINT msg = down ? (output.altContext ? WM_SYSKEYDOWN : WM_KEYDOWN) : (output.altContext ? WM_SYSKEYUP : WM_KEYUP);
    return CallGameWindowProc(g_originalWndProc, static_cast<HWND>(window), msg, output.key, BuildOutputKeyLParam(output, down, source));
}

std::intptr_t SendMouseButton(WindowHandle window, KeyCode button, bool down, std::uint32_t route, const InputEvent* source) {
    const HWND hWnd = static_cast<HWND>(window);
    // The game can have grabbed the cursor since the press.
    const std::uint32_t sdlWindowId = route != 0 || source ? route : GetRelativeMouseSdlWindowId();
    if (sdlWindowId != 0) {
        PushSdlMouseButton(sdlWindowId, button, down);
        return 0;
    }

    const LPARAM mouseLParam = ResolveMouseButtonLParam(hWnd, source);
    UINT newMsg = 0;
    WORD mkState = BuildMouseKeyState(button, down);
    WPARAM newWParam = mkState;

    if (button == VK_LBUTTON) {
        newMsg = down ? WM_LBUTTONDOWN : WM_LBUTTONUP;
    } else if (button == VK_RBUTTON) {
        newMsg = down ? WM_RBUTTONDOWN : WM_RBUTTONUP;
    } else if (button == VK_MBUTTON) {
        newMsg = down ? WM_MBUTTONDOWN : WM_MBUTTONUP;
    } else if (button == VK_XBUTTON1) {
        newMsg = down ? WM_XBUTTONDOWN : WM_XBUTTONUP;
        newWParam = MAKEWPARAM(mkState, XBUTTON1);
    } else if (button == VK_XBUTTON2) {
        newMsg = down ? WM_XBUTTONDOWN : WM_XBUTTONUP;
        newWParam = MAKEWPARAM(mkState, XBUTTON2);
    }

    return newMsg != 0 ? CallGameWindowProc(g_originalWndProc, hWnd, newMsg, newWParam, mouseLParam) : 0;
}

std::intptr_t SendScroll(WindowHandle window, int notches, std::uint32_t route, const InputEvent* source) {
    const HWND hWnd = static_cast<HWND>(window);
    if (route != 0) {
        PushSdlMouseWheel(route, notches * WHEEL_DELTA);
        return 0;
    }

    const WORD mkState = BuildMouseKeyState(0, false);
    const WPARAM newWParam = MAKEWPARAM(mkState, static_cast<WORD>(notches * WHEEL_DELTA));
    return CallGameWindowProc(g_originalWndProc, hWnd, WM_MOUSEWHEEL, newWParam, ResolveMouseWheelLParam(hWnd, source));
}

std::intptr_t SendText(WindowHandle window, char32_t codePoint, const KeyOutput& typedBy, const InputEvent* source) {
    const HWND hWnd = static_cast<HWND>(window);
    if (source && source->type == InputEventType::Text) {
        const Win32Message& message = GetWin32Message(*source);
        if (codePoint <= 0xFFFFu) {
            return CallGameWindowProc(g_originalWndProc, hWnd, message.uMsg, static_cast<WPARAM>(codePoint), message.lParam);
        }
        return SendUnicodeScalarAsCharMessage(hWnd, message.uMsg, codePoint, message.lParam);
    }

    const LPARAM charLParam = BuildOutputKeyLParam(typedBy, true, source);
    if (codePoint <= 0xFFFFu) {
        return SendMessage(hWnd, WM_TOOLSCREEN_CHAR_NO_REBIND, static_cast<WPARAM>(codePoint), charLParam);
    }
    return SendUnicodeScalarAsCharMessage(hWnd, typedBy.altContext ? WM_SYSCHAR : WM_CHAR, codePoint, charLParam);
}

} // namespace game_input

} // namespace platform
