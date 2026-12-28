#include "platform/windows/keyboard.h"

#include "common/utils.h"
#include "input/hotkey_match.h"
#include "platform/windows/input_low_level_hook.h"

#include <cstring>
#include <iterator>

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
static const std::set<KeyCode>* s_heldKeysForTest = nullptr;

void SetHeldKeysForTest(const std::set<KeyCode>* keys) { s_heldKeysForTest = keys; }
bool AreHeldKeysSetForTest() { return s_heldKeysForTest != nullptr; }
#endif

SHORT GetLogicalAsyncKeyState(DWORD vk) {
    if ((vk == VK_LBUTTON || vk == VK_RBUTTON) && GetSystemMetrics(SM_SWAPBUTTON) != 0) { vk = SwapLeftRightMouseButton(vk); }
    return GetAsyncKeyState(static_cast<int>(vk));
}

static std::string GetKeyNameUtf8(LONG keyLParam, bool upperCase) {
    wchar_t keyName[128] = {};
    const int length = GetKeyNameTextW(keyLParam, keyName, static_cast<int>(std::size(keyName)));
    if (length <= 0) return std::string();
    if (upperCase) { CharUpperBuffW(keyName, static_cast<DWORD>(length)); }
    return WideToUtf8(std::wstring(keyName, static_cast<size_t>(length)));
}

static bool TryTranslateVkToChar(DWORD vkCode, bool shiftDown, WCHAR& outChar) {
    struct TranslationCache {
        HKL layout = nullptr;
        bool known[2][256]{};
        WCHAR values[2][256]{};
    };
    static thread_local TranslationCache cache;

    HKL keyboardLayout = GetKeyboardLayout(0);
    if (cache.layout != keyboardLayout) {
        cache = {};
        cache.layout = keyboardLayout;
    }

    const size_t shiftIndex = shiftDown ? 1u : 0u;
    if (vkCode < 256 && cache.known[shiftIndex][vkCode]) {
        outChar = cache.values[shiftIndex][vkCode];
        return outChar != 0;
    }

    BYTE keyboardState[256] = {};
    if (shiftDown) keyboardState[VK_SHIFT] = 0x80;

    UINT scanCode = platform::KeyToScanCode(vkCode) & 0xFF;
    WCHAR utf16Buffer[8] = {};

    int translated = ToUnicodeEx(static_cast<UINT>(vkCode), scanCode, keyboardState, utf16Buffer, 8, 0, keyboardLayout);
    outChar = translated == 1 ? utf16Buffer[0] : 0;

    if (translated < 0) {
        BYTE emptyState[256] = {};
        WCHAR clearBuffer[8] = {};
        ToUnicodeEx(static_cast<UINT>(vkCode), scanCode, emptyState, clearBuffer, 8, 0, keyboardLayout);
    }

    if (vkCode < 256) {
        cache.values[shiftIndex][vkCode] = outChar;
        cache.known[shiftIndex][vkCode] = true;
    }
    return outChar != 0;
}

static bool TryTranslateVkToCharWithKeyboardState(DWORD vkCode, const BYTE keyboardState[256], WCHAR& outChar) {
    HKL keyboardLayout = GetKeyboardLayout(0);
    UINT scanCode = platform::KeyToScanCode(vkCode) & 0xFF;

    WCHAR utf16Buffer[8] = {};
    BYTE ksCopy[256] = {};
    memcpy(ksCopy, keyboardState, 256);

    int translated = ToUnicodeEx(static_cast<UINT>(vkCode), scanCode, ksCopy, utf16Buffer, 8, 0, keyboardLayout);
    if (translated == 1) {
        outChar = utf16Buffer[0];
        return outChar != 0;
    }

    if (translated < 0) {
        BYTE emptyState[256] = {};
        WCHAR clearBuffer[8] = {};
        ToUnicodeEx(static_cast<UINT>(vkCode), scanCode, emptyState, clearBuffer, 8, 0, keyboardLayout);
    }

    return false;
}

static bool TryTranslateVkToCharPreferShiftState(DWORD vkCode, bool preferShifted, WCHAR& outChar) {
    if (TryTranslateVkToChar(vkCode, preferShifted, outChar) && outChar != 0) {
        return true;
    }
    if (TryTranslateVkToChar(vkCode, !preferShifted, outChar) && outChar != 0) {
        return true;
    }
    return false;
}

namespace platform {

bool IsKeyDown(KeyCode key) { return (GetKeyState(static_cast<int>(key)) & 0x8000) != 0; }

bool IsKeyDownNow(KeyCode key) {
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
    if (s_heldKeysForTest) { return s_heldKeysForTest->contains(key); }
#endif
    return (GetLogicalAsyncKeyState(key) & 0x8000) != 0;
}

bool IsCapsLockOn() { return (GetKeyState(VK_CAPITAL) & 0x0001) != 0; }

bool IsWindowSwitcherHeld() { return (GetAsyncKeyState(VK_MENU) & 0x8000) != 0 && (GetAsyncKeyState(VK_TAB) & 0x8000) != 0; }

PhysicalKeyPoll PollPhysicalKey(KeyCode key) {
    const SHORT state = GetPhysicalAsyncKeyState(key);
    return { (state & 0x8000) != 0, (state & 0x0001) != 0 };
}

bool IsKeyHidden(KeyCode key) { return IsKeyCurrentlyLowLevelSuppressed(key); }

bool HiddenKeyOutputsModifier(KeyCode key) { return DoesHiddenKeyOutputModifier(key); }

bool IsHiddenKeyIgnoredByHotkeys(KeyCode key) { return ::IsHiddenKeyIgnoredByHotkeys(key); }

void MarkHiddenKeyOutputsModifier(KeyCode key) { ::MarkHiddenKeyOutputsModifier(key); }

bool IsKeyDownForEarlyEvent(KeyCode key) { return IsKeyDownForVulkanFastPathCopy(key); }

bool IsKeyHeldForEarlyEvent(KeyCode key) { return IsKeyHeldForVulkanFastPathCopy(key); }

bool IsModifierPhysicallyDown(KeyCode key) { return IsLowLevelHotkeyKeyDown(key); }

bool WasGuiHotkeyPressedAt(std::uint32_t eventTimeMs) { return WasGuiHotkeyPhysicallyPressedAt(eventTimeMs); }

ScanCode KeyToScanCode(KeyCode vkCode) {
    // MapVirtualKey gives Pause's E1 1D sequence, which reads as Right Ctrl here. Key messages carry 0x45 for Pause
    // and the extended 0x45 for Num Lock.
    if (vkCode == VK_PAUSE) { return 0x45; }

    auto isExtendedVk = [](DWORD vk) {
        switch (vk) {
        case VK_LEFT:
        case VK_RIGHT:
        case VK_UP:
        case VK_DOWN:
        case VK_INSERT:
        case VK_DELETE:
        case VK_HOME:
        case VK_END:
        case VK_PRIOR:
        case VK_NEXT:
        case VK_RCONTROL:
        case VK_RMENU:
        case VK_DIVIDE:
        case VK_NUMLOCK:
        case VK_SNAPSHOT:
            return true;
        default:
            return false;
        }
    };

    UINT scanCodeWithFlags = MapVirtualKey(static_cast<UINT>(vkCode), MAPVK_VK_TO_VSC_EX);
    if (scanCodeWithFlags == 0) {
        scanCodeWithFlags = MapVirtualKey(static_cast<UINT>(vkCode), MAPVK_VK_TO_VSC);
    }

    if ((scanCodeWithFlags & 0xFF00) == 0 && isExtendedVk(vkCode) && (scanCodeWithFlags & 0xFF) != 0) { scanCodeWithFlags |= 0xE000; }

    return scanCodeWithFlags;
}

KeyCode ScanCodeToKey(ScanCode scanCode) { return static_cast<DWORD>(MapVirtualKeyW(scanCode, MAPVK_VSC_TO_VK_EX)); }

KeyCode CharacterToKey(char character) { return VkKeyScanA(character) & 0xFF; }

std::string GetScanCodeName(ScanCode scan, bool upperCase) {
    LONG keyNameLParam = static_cast<LONG>((scan & 0xFF) << 16);
    if ((scan & 0xFF00) != 0) { keyNameLParam |= (1 << 24); }
    return GetKeyNameUtf8(keyNameLParam, upperCase);
}

const char* GetKeyNameOverride(KeyCode) { return nullptr; }

std::uintptr_t GetKeyboardLayoutId() { return reinterpret_cast<std::uintptr_t>(GetKeyboardLayout(0)); }

KeyboardLayoutInfo GetKeyboardLayoutInfo(bool withLabels) {
    KeyboardLayoutInfo info;
    HKL currentHkl = GetKeyboardLayout(0);

    WORD langId = LOWORD((DWORD_PTR)currentHkl) & 0xFF;
    info.iso = langId != LANG_ENGLISH;
    if (!withLabels) return info;

    static const UINT remappableScans[] = {
        0x10,0x11,0x12,0x13,0x14,0x15,0x16,0x17,0x18,0x19,
        0x1E,0x1F,0x20,0x21,0x22,0x23,0x24,0x25,0x26,
        0x2C,0x2D,0x2E,0x2F,0x30,0x31,0x32,
        0x29,0x0C,0x0D,0x1A,0x1B,0x2B,0x27,0x28,
        0x33,0x34,0x35,0x56,
    };
    static const DWORD qwertyVks[] = {
        'Q','W','E','R','T','Y','U','I','O','P',
        'A','S','D','F','G','H','J','K','L',
        'Z','X','C','V','B','N','M',
        VK_OEM_3,VK_OEM_MINUS,VK_OEM_PLUS,VK_OEM_4,VK_OEM_6,VK_OEM_5,VK_OEM_1,VK_OEM_7,
        VK_OEM_COMMA,VK_OEM_PERIOD,VK_OEM_2,VK_OEM_102,
    };
    for (int i = 0; i < sizeof(remappableScans)/sizeof(remappableScans[0]); ++i) {
        DWORD mapped = (DWORD)MapVirtualKeyW(remappableScans[i], MAPVK_VSC_TO_VK);
        if (mapped != 0 && mapped != qwertyVks[i]) {
            info.usToLayout[qwertyVks[i]] = mapped;
        }
    }

    static const DWORD oemVks[] = {
        VK_OEM_1, VK_OEM_2, VK_OEM_3, VK_OEM_4, VK_OEM_5, VK_OEM_6, VK_OEM_7,
        VK_OEM_PLUS, VK_OEM_MINUS, VK_OEM_COMMA, VK_OEM_PERIOD, VK_OEM_102,
    };
    for (DWORD vk : oemVks) {
        DWORD resolvedVk = vk;
        if (auto it = info.usToLayout.find(vk); it != info.usToLayout.end()) resolvedVk = it->second;
        BYTE ks[256] = {};
        wchar_t wbuf[4] = {};
        UINT sc = MapVirtualKeyW(resolvedVk, MAPVK_VK_TO_VSC);
        int ret = ToUnicodeEx(resolvedVk, sc, ks, wbuf, 4, 0, currentHkl);
        if (ret < 0) { ToUnicodeEx(resolvedVk, sc, ks, wbuf, 4, 0, currentHkl); ret = 1; }
        if (ret >= 1 && wbuf[0] >= 32) {
            char buf[8] = {};
            int len = WideCharToMultiByte(CP_UTF8, 0, wbuf, 1, buf, sizeof(buf) - 1, nullptr, nullptr);
            if (len > 0) info.punctuationLabels[vk] = std::string(buf, len);
        }
    }
    return info;
}

char32_t GetKeyText(KeyCode key, bool shift) {
    WCHAR text = 0;
    (void)TryTranslateVkToChar(key, shift, text);
    return text;
}

char32_t GetRebindText(const RebindTextRequest& request) {
    WCHAR outChar = 0;
    BYTE ks[256] = {};
    if (GetKeyboardState(ks)) {
        const KeyCode ignored = request.ignoredModifier;
        if (ignored == VK_SHIFT || ignored == VK_LSHIFT || ignored == VK_RSHIFT) {
            ks[VK_SHIFT] = 0;
            ks[VK_LSHIFT] = 0;
            ks[VK_RSHIFT] = 0;
        } else if (ignored == VK_CONTROL || ignored == VK_LCONTROL || ignored == VK_RCONTROL) {
            ks[VK_CONTROL] = 0;
            ks[VK_LCONTROL] = 0;
            ks[VK_RCONTROL] = 0;
        } else if (ignored == VK_MENU || ignored == VK_LMENU || ignored == VK_RMENU) {
            ks[VK_MENU] = 0;
            ks[VK_LMENU] = 0;
            ks[VK_RMENU] = 0;
        }

        if (request.ignoreCapsLock) { ks[VK_CAPITAL] = 0; }
        if (request.shift) {
            const BYTE shiftState = *request.shift ? 0x80 : 0;
            ks[VK_SHIFT] = shiftState;
            ks[VK_LSHIFT] = shiftState;
            ks[VK_RSHIFT] = shiftState;
        }
        (void)TryTranslateVkToCharWithKeyboardState(request.key, ks, outChar);
    }

    if (outChar == 0) {
        (void)TryTranslateVkToCharPreferShiftState(request.key, request.preferShifted, outChar);
    }
    return outChar;
}

} // namespace platform
