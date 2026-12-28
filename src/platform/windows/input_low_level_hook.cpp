#include "platform/windows/input_low_level_hook.h"

#include "common/utils.h"
#include "gui/gui.h"
#include "input/hotkeys.h"
#include "input/key_rules.h"
#include "input/rebinds.h"
#include "platform/windows/dll_main.h"
#include "platform/windows/game_window.h"
#include "platform/windows/input_internal.h"
#include "platform/windows/keyboard.h"
#include "platform/windows/window_attach.h"
#include "render/render_backend.h"
#include "runtime/app_state.h"

#include <algorithm>
#include <atomic>
#include <deque>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// The WH_KEYBOARD_LL hook is owned by a dedicated thread (see LowLevelKeyboardHookThreadProc). Windows runs a
// low-level hook callback on the installing thread's message loop, so installing it on the game's window
// thread made every keystroke system-wide wait on that thread, and a stall longer than LowLevelHooksTimeout
// (world loads, GC pauses) made Windows silently remove the hook.
static std::atomic<HHOOK> s_lowLevelKeyboardHook{ NULL };
// Serializes install/uninstall requests to the hook thread.
static std::mutex s_lowLevelKeyboardHookMutex;
static std::atomic<bool> s_guiHotkeyMainDown{ false };
// Event time of the last GUI hotkey press the low-level hook saw while rebinds are on, 0 for none. A rebind can hide its
// modifier from Windows or release it early, so by the time the window gets the press the key states can be wrong.
static std::atomic<DWORD> s_guiHotkeyPhysicalPressTime{ 0 };

// Minecraft's Vulkan window path can leave ordinary WM_KEY* messages queued behind
// presentation work. The low-level hook hands the game window an early copy of
// each key event and still passes the original on to Windows, then the window
// drops the delayed original once it arrives. Events are matched by their input
// timestamp, which the hook and the window message share.
struct VulkanFastPathKeyEvent {
    DWORD rawVk = 0;
    UINT scanCodeWithFlags = 0;
    bool isSystemKey = false;
    bool isKeyDown = false;
    bool wasDown = false;
    DWORD time = 0;
};
// Copies posted by the hook thread that the window has not processed yet.
static std::deque<VulkanFastPathKeyEvent> s_vulkanFastPathQueuedKeys;
// Copies the window processed whose native message has not arrived yet.
static std::deque<VulkanFastPathKeyEvent> s_vulkanFastPathHandledKeys;
// Native messages that went through without a copy. If another program's hook stalls until Windows stops waiting, the
// native message can arrive before its copy is queued. The late copy is then dropped.
static std::deque<VulkanFastPathKeyEvent> s_vulkanFastPathPassedNativeKeys;
// Keys held down per the copies, for the previous-key-state bit of repeats.
static std::unordered_set<DWORD> s_vulkanFastPathDownKeys;
static std::mutex s_vulkanFastPathKeysMutex;

struct LowLevelSuppressedKeyState {
    DWORD rawVk = 0;
    UINT scanCodeWithFlags = 0;
    bool isSystemKey = false;
    bool outputsModifier = false; // Its rebind presses another modifier in its place.
    bool countsForHotkeys = true; // KeyRebind::sourceCountsForHotkeys of its rebind.
};

struct LowLevelExactModifierEvent {
    DWORD vk = 0;
    bool isKeyDown = false;
};
static std::unordered_map<DWORD, LowLevelSuppressedKeyState> s_lowLevelSuppressedKeys;
static std::mutex s_lowLevelSuppressedKeysMutex;
static std::unordered_set<DWORD> s_lowLevelExactModifierKeysDown;
static std::deque<LowLevelExactModifierEvent> s_pendingLowLevelExactModifierEvents;
static std::mutex s_lowLevelExactModifierStateMutex;

void ResetLowLevelExactModifierState() {
    std::lock_guard<std::mutex> lock(s_lowLevelExactModifierStateMutex);
    s_lowLevelExactModifierKeysDown.clear();
    s_pendingLowLevelExactModifierEvents.clear();
}

static void RecordLowLevelExactModifierEvent(DWORD vk, bool isKeyDown) {
    if (!IsTrackedSpecificModifierVk(vk)) {
        return;
    }

    std::lock_guard<std::mutex> lock(s_lowLevelExactModifierStateMutex);
    if (isKeyDown) {
        s_lowLevelExactModifierKeysDown.insert(vk);
        return;
    }

    s_lowLevelExactModifierKeysDown.erase(vk);
    if (s_pendingLowLevelExactModifierEvents.size() >= 16) {
        s_pendingLowLevelExactModifierEvents.pop_front();
    }
    s_pendingLowLevelExactModifierEvents.push_back({ vk, false });
}

// Another hook swallowed this release, so no window message will come to use up its record.
static void ForgetLowLevelExactModifierKeyup(DWORD vk) {
    if (!IsTrackedSpecificModifierVk(vk)) return;
    std::lock_guard<std::mutex> lock(s_lowLevelExactModifierStateMutex);
    auto& pending = s_pendingLowLevelExactModifierEvents;
    const auto it = std::find_if(pending.rbegin(), pending.rend(), [&](const LowLevelExactModifierEvent& event) { return event.vk == vk; });
    if (it != pending.rend()) pending.erase(std::next(it).base());
}

bool IsLowLevelHotkeyKeyDown(DWORD key) {
    if (key == VK_CONTROL || key == VK_LCONTROL || key == VK_RCONTROL ||
        key == VK_SHIFT || key == VK_LSHIFT || key == VK_RSHIFT ||
        key == VK_MENU || key == VK_LMENU || key == VK_RMENU) {
        std::lock_guard<std::mutex> lock(s_lowLevelExactModifierStateMutex);
        switch (key) {
        case VK_CONTROL:
            return s_lowLevelExactModifierKeysDown.contains(VK_LCONTROL) ||
                   s_lowLevelExactModifierKeysDown.contains(VK_RCONTROL);
        case VK_SHIFT:
            return s_lowLevelExactModifierKeysDown.contains(VK_LSHIFT) ||
                   s_lowLevelExactModifierKeysDown.contains(VK_RSHIFT);
        case VK_MENU:
            return s_lowLevelExactModifierKeysDown.contains(VK_LMENU) ||
                   s_lowLevelExactModifierKeysDown.contains(VK_RMENU);
        default:
            return s_lowLevelExactModifierKeysDown.contains(key);
        }
    }

    return (GetLogicalAsyncKeyState(key) & 0x8000) != 0;
}

static bool DoesLowLevelHotkeyChordMatch(const std::vector<DWORD>& keys, DWORD incomingVk) {
    if (keys.empty()) {
        return false;
    }

    const DWORD mainKey = keys.back();
    if (mainKey != incomingVk &&
        !(mainKey == VK_CONTROL && (incomingVk == VK_LCONTROL || incomingVk == VK_RCONTROL)) &&
        !(mainKey == VK_SHIFT && (incomingVk == VK_LSHIFT || incomingVk == VK_RSHIFT)) &&
        !(mainKey == VK_MENU && (incomingVk == VK_LMENU || incomingVk == VK_RMENU))) {
        return false;
    }

    for (size_t i = 0; i + 1 < keys.size(); ++i) {
        if (keys[i] != 0 && !IsLowLevelHotkeyKeyDown(keys[i])) {
            return false;
        }
    }
    return true;
}

static DWORD ConsumePendingLowLevelExactModifierKeyup(DWORD trackedVk) {
    if (!IsTrackedSpecificModifierVk(trackedVk)) {
        return 0;
    }

    std::lock_guard<std::mutex> lock(s_lowLevelExactModifierStateMutex);
    for (auto it = s_pendingLowLevelExactModifierEvents.begin(); it != s_pendingLowLevelExactModifierEvents.end(); ++it) {
        if (it->isKeyDown) {
            continue;
        }
        if (!AreTrackedModifierFamilyMatches(it->vk, trackedVk)) {
            continue;
        }

        const DWORD resolvedVk = it->vk;
        s_pendingLowLevelExactModifierEvents.erase(it);
        return resolvedVk;
    }

    return 0;
}

DWORD ResolveTrackedModifierKeyupFromLowLevelState(DWORD trackedVk) {
    if (!IsTrackedSpecificModifierVk(trackedVk)) {
        return 0;
    }

    if (const DWORD resolvedVk = ConsumePendingLowLevelExactModifierKeyup(trackedVk); resolvedVk != 0) {
        return resolvedVk;
    }

    const DWORD oppositeVk = GetOppositeTrackedModifierVk(trackedVk);
    if (oppositeVk == 0) {
        return 0;
    }

    std::lock_guard<std::mutex> lock(s_lowLevelExactModifierStateMutex);
    const bool trackedIsDown = s_lowLevelExactModifierKeysDown.contains(trackedVk);
    const bool oppositeIsDown = s_lowLevelExactModifierKeysDown.contains(oppositeVk);
    if (trackedIsDown && !oppositeIsDown) {
        return oppositeVk;
    }
    if (!trackedIsDown && oppositeIsDown) {
        return trackedVk;
    }

    return 0;
}

bool DoesSubclassedWindowOwnForegroundInput() {
    const HWND targetHwnd = g_subclassedHwnd.load(std::memory_order_acquire);
    return IsWindowInForegroundTree(targetHwnd);
}

static UINT BuildScanCodeWithFlagsFromLowLevelEvent(const KBDLLHOOKSTRUCT& info) {
    UINT scanCodeWithFlags = static_cast<UINT>(info.scanCode & 0xFF);
    if ((info.flags & LLKHF_EXTENDED) != 0) {
        scanCodeWithFlags |= 0xE000;
    }
    return scanCodeWithFlags;
}

bool IsKeyCurrentlyLowLevelSuppressed(DWORD vk) {
    std::lock_guard<std::mutex> lock(s_lowLevelSuppressedKeysMutex);
    return s_lowLevelSuppressedKeys.find(vk) != s_lowLevelSuppressedKeys.end();
}

void MarkHiddenKeyOutputsModifier(DWORD vk) {
    std::lock_guard<std::mutex> lock(s_lowLevelSuppressedKeysMutex);
    const auto it = s_lowLevelSuppressedKeys.find(vk);
    if (it != s_lowLevelSuppressedKeys.end()) { it->second.outputsModifier = true; }
}

bool IsHiddenKeyIgnoredByHotkeys(DWORD vk) {
    std::lock_guard<std::mutex> lock(s_lowLevelSuppressedKeysMutex);
    const auto it = s_lowLevelSuppressedKeys.find(vk);
    return it != s_lowLevelSuppressedKeys.end() && !it->second.countsForHotkeys;
}

bool DoesHiddenKeyOutputModifier(DWORD vk) {
    std::lock_guard<std::mutex> lock(s_lowLevelSuppressedKeysMutex);
    const auto it = s_lowLevelSuppressedKeys.find(vk);
    return it != s_lowLevelSuppressedKeys.end() && it->second.outputsModifier;
}

static bool IsCapsLockSuppressionEnabled() {
    if (g_isShuttingDown.load(std::memory_order_acquire)) return false;
    if (!DoesSubclassedWindowOwnForegroundInput()) return false;
    if (!g_gameWindowActive.load(std::memory_order_acquire)) return false;
    if (IsHotkeyBindingActive() || IsRebindBindingActive()) return false;

    static std::atomic<uint64_t> cachedVersion{ ~uint64_t{ 0 } };
    static std::atomic<bool> cachedValue{ false };
    const uint64_t version = g_configSnapshotVersion.load(std::memory_order_acquire);
    if (cachedVersion.load(std::memory_order_acquire) != version) {
        const auto cfg = GetConfigSnapshot();
        cachedValue.store(cfg && cfg->keyRebinds.suppressCapsLockToggle, std::memory_order_relaxed);
        cachedVersion.store(version, std::memory_order_release);
    }
    return cachedValue.load(std::memory_order_relaxed);
}

static bool ShouldDeepSuppressLowLevelModifierKey(DWORD rawVk, bool& outCountsForHotkeys) {
    if (!IsDeepSuppressionEligibleSourceVk(rawVk)) return false;
    if (g_isShuttingDown.load(std::memory_order_acquire)) return false;
    if (!DoesSubclassedWindowOwnForegroundInput()) return false;
    if (!g_gameWindowActive.load(std::memory_order_acquire)) return false;
    if (IsHotkeyBindingActive() || IsRebindBindingActive()) return false;

    const auto cfg = GetConfigSnapshot();
    const KeyRebind* rebind = cfg ? FindRebindHidingModifierKey(*cfg, rawVk) : nullptr;
    if (!rebind) return false;
    outCountsForHotkeys = rebind->sourceCountsForHotkeys;
    return true;
}

static bool PostSuppressedLowLevelKeyMessage(HWND hWnd, const LowLevelSuppressedKeyState& state, bool isKeyDown, bool previousKeyState) {
    if (!hWnd || state.rawVk == 0) return false;

    const UINT msg = isKeyDown ? (state.isSystemKey ? WM_SYSKEYDOWN : WM_KEYDOWN) : (state.isSystemKey ? WM_SYSKEYUP : WM_KEYUP);
    const LPARAM msgLParam = BuildKeyboardMessageLParam(state.scanCodeWithFlags, isKeyDown, state.isSystemKey, 1, previousKeyState, !isKeyDown);
    return ::PostMessage(hWnd, msg, static_cast<WPARAM>(state.rawVk), msgLParam) != FALSE;
}

static bool HasConfiguredVulkanModeHotkeys() {
    static std::atomic<uint64_t> cachedVersion{ ~uint64_t{ 0 } };
    static std::atomic<bool> cachedValue{ false };
    const uint64_t version = g_configSnapshotVersion.load(std::memory_order_acquire);
    if (cachedVersion.load(std::memory_order_acquire) != version) {
        bool hasModeHotkey = false;
        if (const auto cfg = GetConfigSnapshot()) {
            for (const auto& hotkey : cfg->hotkeys) {
                if (!hotkey.keys.empty()) {
                    hasModeHotkey = true;
                    break;
                }
                for (const auto& alt : hotkey.altSecondaryModes) {
                    if (!alt.keys.empty()) {
                        hasModeHotkey = true;
                        break;
                    }
                }
                if (hasModeHotkey) break;
            }
        }
        cachedValue.store(hasModeHotkey, std::memory_order_relaxed);
        cachedVersion.store(version, std::memory_order_release);
    }
    return cachedValue.load(std::memory_order_relaxed);
}

static bool HasVulkanModeHotkeyFastPathNeed() {
    return GetRenderBackend() == RenderBackend::Vulkan &&
           DoesSubclassedWindowOwnForegroundInput() &&
           g_gameWindowActive.load(std::memory_order_acquire) &&
           !IsHotkeyBindingActive() && !IsRebindBindingActive() &&
           HasConfiguredVulkanModeHotkeys();
}

// The shell consumes Alt+Tab, Alt+F4, the Start menu and Win+<key> before the game window sees them, so these keys
// only take the native path. An early copy would hand the game keys that the GLFW/OpenGL path never delivers.
static bool ShouldBypassVulkanFastPathForSystemShortcut(const KBDLLHOOKSTRUCT& info) {
    const DWORD rawVk = static_cast<DWORD>(info.vkCode);
    if (IsMenuActivationModifierVk(rawVk)) return true;
    if ((info.flags & LLKHF_ALTDOWN) != 0) return true;
    return (GetAsyncKeyState(VK_LWIN) & 0x8000) != 0 || (GetAsyncKeyState(VK_RWIN) & 0x8000) != 0;
}

static DWORD NormalizeVulkanFastPathMatchVk(DWORD vk) {
    switch (vk) {
    case VK_LSHIFT:
    case VK_RSHIFT: return VK_SHIFT;
    case VK_LCONTROL:
    case VK_RCONTROL: return VK_CONTROL;
    case VK_LMENU:
    case VK_RMENU: return VK_MENU;
    default: return vk;
    }
}

static bool DoesVulkanFastPathKeyEventMatch(const VulkanFastPathKeyEvent& event, bool isKeyDown, DWORD vk, UINT scanCodeWithFlags,
                                            DWORD messageTime) {
    if (event.time != messageTime || event.isKeyDown != isKeyDown) return false;
    if (NormalizeVulkanFastPathMatchVk(event.rawVk) != NormalizeVulkanFastPathMatchVk(vk)) return false;
    // Injected input can carry no scan code, so only compare scan codes when both sides have one.
    return event.scanCodeWithFlags == 0 || scanCodeWithFlags == 0 || event.scanCodeWithFlags == scanCodeWithFlags;
}

// Caller must hold s_vulkanFastPathKeysMutex.
static void PruneVulkanFastPathHandledKeysLocked(DWORD now) {
    // A native message the shell or another program's RegisterHotKey consumed never arrives to clear its record.
    // Records only ever match their exact event time, so a stale one is harmless and can age out generously.
    constexpr DWORD kMaxAgeMs = 30000;
    constexpr size_t kMaxRecords = 512;
    auto& handled = s_vulkanFastPathHandledKeys;
    while (!handled.empty() && (static_cast<DWORD>(now - handled.front().time) > kMaxAgeMs || handled.size() > kMaxRecords)) {
        handled.pop_front();
    }
}

// Runs on the hook thread. Queues an early copy of the key event for the game window and asks it to process the copy
// now. The hook still passes the original event on, so Windows and other programs see every key exactly as they do on
// the GLFW/OpenGL path; the window drops the original once it arrives (see ConsumeNativeVulkanFastPathDuplicate).
static void QueueVulkanFastPathKeyCopy(HWND hWnd, const KBDLLHOOKSTRUCT& info, WPARAM hookMessage, bool isKeyDown) {
    const DWORD rawVk = static_cast<DWORD>(info.vkCode);
    if (!hWnd || rawVk == 0) return;

    {
        std::lock_guard<std::mutex> lock(s_vulkanFastPathKeysMutex);
        if (!isKeyDown) s_vulkanFastPathDownKeys.erase(rawVk);
        if (ShouldBypassVulkanFastPathForSystemShortcut(info)) return;
        // SDL and GLFW release Shift again after each message pump unless GetKeyState already reports it down, which
        // only the native message changes. An early copy could therefore cancel its own press.
        if (IsShiftVk(rawVk)) return;

        VulkanFastPathKeyEvent event{};
        event.rawVk = rawVk;
        event.scanCodeWithFlags = BuildScanCodeWithFlagsFromLowLevelEvent(info);
        event.isSystemKey = (hookMessage == WM_SYSKEYDOWN || hookMessage == WM_SYSKEYUP);
        event.isKeyDown = isKeyDown;
        event.wasDown = isKeyDown ? !s_vulkanFastPathDownKeys.insert(rawVk).second : true;
        event.time = info.time;
        s_vulkanFastPathQueuedKeys.push_back(event);
    }

    // If the post fails the copy stays queued until the native message arrives and claims it instead.
    (void)::PostMessage(hWnd, WM_TOOLSCREEN_VULKAN_FAST_PATH_KEY, 0, 0);
}

// Asks the other keyboard hooks first. A remapper or macro tool that swallows the key usually sends it again, and that
// one gets its own copy, so copying the swallowed key too would press it twice in the game.
template <typename PassToNextHook, typename CanStillReceiveKeys>
static LRESULT PassKeyOnWithVulkanFastPathCopy(HWND hWnd, const KBDLLHOOKSTRUCT& info, WPARAM hookMessage, bool isKeyDown,
                                               PassToNextHook&& passToNextHook, CanStillReceiveKeys&& canStillReceiveKeys) {
    const LRESULT result = passToNextHook();
    if (result != 0) {
        if (!isKeyDown) ForgetLowLevelExactModifierKeyup(static_cast<DWORD>(info.vkCode));
        return result;
    }
    // The other hook may have moved the focus to another window, which then gets the key instead.
    if (!isKeyDown || canStillReceiveKeys()) QueueVulkanFastPathKeyCopy(hWnd, info, hookMessage, isKeyDown);
    return result;
}

static void ResetVulkanFastPathKeyTracking() {
    std::lock_guard<std::mutex> lock(s_vulkanFastPathKeysMutex);
    s_vulkanFastPathDownKeys.clear();
}

static bool s_dispatchingVulkanFastPathKeyCopy = false;
static DWORD s_dispatchingVulkanFastPathKeyTime = 0;

DWORD GetInputEventTime() {
    return s_dispatchingVulkanFastPathKeyCopy ? s_dispatchingVulkanFastPathKeyTime : static_cast<DWORD>(GetMessageTime());
}

bool IsKeyDownForVulkanFastPathCopy(DWORD key) {
    if (!s_dispatchingVulkanFastPathKeyCopy) return false;
    if (key == VK_CONTROL) return IsKeyDownForVulkanFastPathCopy(VK_LCONTROL) || IsKeyDownForVulkanFastPathCopy(VK_RCONTROL);
    if (key == VK_SHIFT) return IsKeyDownForVulkanFastPathCopy(VK_LSHIFT) || IsKeyDownForVulkanFastPathCopy(VK_RSHIFT);
    if (key == VK_MENU) return IsKeyDownForVulkanFastPathCopy(VK_LMENU) || IsKeyDownForVulkanFastPathCopy(VK_RMENU);
    return s_exactKeyboardKeysDown.contains(key);
}

bool IsKeyHeldForVulkanFastPathCopy(DWORD key) {
    // An early Vulkan copy can run before GetKeyState learns about the keys pressed just before it.
    return s_dispatchingVulkanFastPathKeyCopy && (s_exactKeyboardKeysDown.contains(key) || IsLowLevelHotkeyKeyDown(key));
}

bool WasGuiHotkeyPhysicallyPressedAt(DWORD time) {
    const DWORD physicalPressTime = s_guiHotkeyPhysicalPressTime.load(std::memory_order_acquire);
    return physicalPressTime != 0 && physicalPressTime == time;
}

SHORT GetPhysicalAsyncKeyState(DWORD key) {
    if (key == VK_CONTROL) return GetPhysicalAsyncKeyState(VK_LCONTROL) | GetPhysicalAsyncKeyState(VK_RCONTROL);
    if (key == VK_SHIFT) return GetPhysicalAsyncKeyState(VK_LSHIFT) | GetPhysicalAsyncKeyState(VK_RSHIFT);
    if (key == VK_MENU) return GetPhysicalAsyncKeyState(VK_LMENU) | GetPhysicalAsyncKeyState(VK_RMENU);
    const SHORT state = GetLogicalAsyncKeyState(key);
    if (IsKeyCurrentlyLowLevelSuppressed(key)) return static_cast<SHORT>(state | 0x8000);
    return IsKeyHeldOnlyByRebind(key) ? SHORT{ 0 } : state;
}

// Event times of the Left Ctrl presses Windows generates for AltGr. Written by the hook thread; the window thread
// matches them against the message time, which the hook and the window message share.
static std::deque<DWORD> s_altGrControlPressTimes;
static std::mutex s_altGrControlPressTimesMutex;

static void NoteAltGrControlPress(DWORD time) {
    std::lock_guard<std::mutex> lock(s_altGrControlPressTimesMutex);
    if (s_altGrControlPressTimes.size() >= 16) { s_altGrControlPressTimes.pop_front(); }
    s_altGrControlPressTimes.push_back(time);
}

bool ConsumeAltGrControlPress(DWORD time) {
    std::lock_guard<std::mutex> lock(s_altGrControlPressTimesMutex);
    const auto it = std::find(s_altGrControlPressTimes.begin(), s_altGrControlPressTimes.end(), time);
    if (it == s_altGrControlPressTimes.end()) return false;
    s_altGrControlPressTimes.erase(it);
    return true;
}

// Runs on the window thread for WM_TOOLSCREEN_VULKAN_FAST_PATH_KEY. Posted messages are retrieved ahead of queued input,
// so the copy reaches the hotkey pipeline (and the game) before the delayed native WM_KEY* message. Each posted message
// handles one copy, which keeps copies in order with key messages that deep suppression posts directly.
void DispatchQueuedVulkanFastPathKeyCopy(HWND hWnd) {
    VulkanFastPathKeyEvent event{};
    {
        std::lock_guard<std::mutex> lock(s_vulkanFastPathKeysMutex);
        if (s_vulkanFastPathQueuedKeys.empty()) return;
        event = s_vulkanFastPathQueuedKeys.front();
        s_vulkanFastPathQueuedKeys.pop_front();
        auto& passed = s_vulkanFastPathPassedNativeKeys;
        const auto native = std::find_if(passed.begin(), passed.end(), [&](const VulkanFastPathKeyEvent& nativeEvent) {
            return DoesVulkanFastPathKeyEventMatch(event, nativeEvent.isKeyDown, nativeEvent.rawVk, nativeEvent.scanCodeWithFlags, nativeEvent.time);
        });
        if (native != passed.end()) {
            passed.erase(native);
            return;
        }
        PruneVulkanFastPathHandledKeysLocked(GetTickCount());
        s_vulkanFastPathHandledKeys.push_back(event);
    }

    const UINT msg = event.isKeyDown ? (event.isSystemKey ? WM_SYSKEYDOWN : WM_KEYDOWN) : (event.isSystemKey ? WM_SYSKEYUP : WM_KEYUP);
    const LPARAM msgLParam =
        BuildKeyboardMessageLParam(event.scanCodeWithFlags, event.isKeyDown, event.isSystemKey, 1, event.wasDown, !event.isKeyDown);
    s_dispatchingVulkanFastPathKeyCopy = true;
    s_dispatchingVulkanFastPathKeyTime = event.time;
    (void)SubclassedWndProc(hWnd, msg, static_cast<WPARAM>(event.rawVk), msgLParam);
    s_dispatchingVulkanFastPathKeyCopy = false;
}

// Runs on the window thread for each native WM_KEY* message. Returns true when an early copy of the same event was
// already processed, so the native message must be dropped to avoid delivering the key twice.
bool ConsumeNativeVulkanFastPathDuplicate(UINT uMsg, WPARAM wParam, LPARAM lParam) {
    if (s_dispatchingVulkanFastPathKeyCopy) return false;
    if (uMsg != WM_KEYDOWN && uMsg != WM_SYSKEYDOWN && uMsg != WM_KEYUP && uMsg != WM_SYSKEYUP) return false;

    const bool isKeyDown = (uMsg == WM_KEYDOWN || uMsg == WM_SYSKEYDOWN);
    const DWORD vk = static_cast<DWORD>(wParam);
    const UINT scanCodeWithFlags = GetScanCodeWithExtendedFlagFromLParam(lParam);
    const DWORD messageTime = static_cast<DWORD>(GetMessageTime());

    std::lock_guard<std::mutex> lock(s_vulkanFastPathKeysMutex);
    // The native message beat its copy here: let the native message through and discard the copy.
    for (auto it = s_vulkanFastPathQueuedKeys.begin(); it != s_vulkanFastPathQueuedKeys.end(); ++it) {
        if (DoesVulkanFastPathKeyEventMatch(*it, isKeyDown, vk, scanCodeWithFlags, messageTime)) {
            s_vulkanFastPathQueuedKeys.erase(it);
            return false;
        }
    }

    for (auto it = s_vulkanFastPathHandledKeys.begin(); it != s_vulkanFastPathHandledKeys.end(); ++it) {
        if (DoesVulkanFastPathKeyEventMatch(*it, isKeyDown, vk, scanCodeWithFlags, messageTime)) {
            s_vulkanFastPathHandledKeys.erase(it);
            return true;
        }
    }

    constexpr size_t kMaxPassedNativeKeys = 32;
    if (s_vulkanFastPathPassedNativeKeys.size() >= kMaxPassedNativeKeys) { s_vulkanFastPathPassedNativeKeys.pop_front(); }
    VulkanFastPathKeyEvent passed{};
    passed.rawVk = vk;
    passed.scanCodeWithFlags = scanCodeWithFlags;
    passed.isKeyDown = isKeyDown;
    passed.time = messageTime;
    s_vulkanFastPathPassedNativeKeys.push_back(passed);
    return false;
}

static LRESULT CALLBACK LowLevelKeyboardProc(int code, WPARAM wParam, LPARAM lParam) {
    if (code < 0 || lParam == 0) {
        return CallNextHookEx(s_lowLevelKeyboardHook, code, wParam, lParam);
    }

    const KBDLLHOOKSTRUCT* info = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
    if (!info) {
        return CallNextHookEx(s_lowLevelKeyboardHook, code, wParam, lParam);
    }

    if (info->dwExtraInfo == kToolscreenInjectedExtraInfo || info->dwExtraInfo == kToolscreenMenuMaskExtraInfo) {
        return CallNextHookEx(s_lowLevelKeyboardHook, code, wParam, lParam);
    }

    const bool isKeyDown = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
    const bool isKeyUp = (wParam == WM_KEYUP || wParam == WM_SYSKEYUP);
    if (!isKeyDown && !isKeyUp) {
        return CallNextHookEx(s_lowLevelKeyboardHook, code, wParam, lParam);
    }

    const DWORD rawVk = static_cast<DWORD>(info->vkCode);
    const RenderBackend backend = GetRenderBackend();
    const auto cfg = GetInputConfigSnapshotCachedForThread();
    const DWORD configuredGuiMainKey =
        (cfg && !cfg->guiHotkey.empty()) ? cfg->guiHotkey.back() : 0;
    const bool isConfiguredGuiMainKey =
        configuredGuiMainKey != 0 &&
        (rawVk == configuredGuiMainKey ||
        (configuredGuiMainKey == VK_CONTROL &&
         (rawVk == VK_LCONTROL || rawVk == VK_RCONTROL)) ||
        (configuredGuiMainKey == VK_SHIFT &&
         (rawVk == VK_LSHIFT || rawVk == VK_RSHIFT)) ||
        (configuredGuiMainKey == VK_MENU &&
         (rawVk == VK_LMENU || rawVk == VK_RMENU)));

    // Exact-sided modifier resolution for later window messages depends on seeing the
    // low-level transition even if the suppression path declines to act on this event.
    RecordLowLevelExactModifierEvent(rawVk, isKeyDown);

    const HWND targetHwnd = g_subclassedHwnd.load(std::memory_order_acquire);
    if (!targetHwnd) {
        return CallNextHookEx(s_lowLevelKeyboardHook, code, wParam, lParam);
    }
    const bool ownsForeground = IsWindowInForegroundTree(targetHwnd);
    const bool gameWindowActive = g_gameWindowActive.load(std::memory_order_acquire);
    if (!ownsForeground || !gameWindowActive) {
        return CallNextHookEx(s_lowLevelKeyboardHook, code, wParam, lParam);
    }

    if (isConfiguredGuiMainKey && isKeyUp) {
        s_guiHotkeyMainDown.store(false, std::memory_order_release);
    } else if (isConfiguredGuiMainKey && isKeyDown) {
        const bool wasAlreadyDown = s_guiHotkeyMainDown.exchange(true, std::memory_order_acq_rel);
        if (!wasAlreadyDown && DoesLowLevelHotkeyChordMatch(cfg->guiHotkey, rawVk)) {
            if (cfg->keyRebinds.enabled && !cfg->keyRebinds.rebinds.empty()) {
                s_guiHotkeyPhysicalPressTime.store(info->time, std::memory_order_release);
            }
            if (backend == RenderBackend::Vulkan && !IsLongerHotkeyThanGuiHotkeyHeld(*cfg)) {
                NoteVulkanGuiHotkeyPress();
            }
        }
    }

    // While mode hotkeys are configured on Vulkan, copy the complete keyboard stream to the window early. This
    // preserves the ordering required by release/hold hotkeys and lets the existing WndProc hotkey pipeline run
    // immediately instead of waiting for Vulkan-delayed delivery of the original WM_KEY* message. The original
    // event still continues down the hook chain, so the key reaches Windows and other programs as usual.
    const bool useVulkanFastPath =
        backend == RenderBackend::Vulkan && !IsHotkeyBindingActive() && !IsRebindBindingActive() && HasConfiguredVulkanModeHotkeys();
    auto passThrough = [&]() {
        const auto passToNextHook = [&] { return CallNextHookEx(s_lowLevelKeyboardHook, code, wParam, lParam); };
        if (!useVulkanFastPath) return passToNextHook();
        return PassKeyOnWithVulkanFastPathCopy(targetHwnd, *info, wParam, isKeyDown, passToNextHook, [&] {
            return IsWindowInForegroundTree(targetHwnd) && g_gameWindowActive.load(std::memory_order_acquire);
        });
    };

    // AltGr arrives as Right Alt plus this Left Ctrl, which nobody pressed. Windows needs both to type the character.
    constexpr DWORD kAltGrControlScanCode = 0x21D;
    if (rawVk == VK_LCONTROL && info->scanCode == kAltGrControlScanCode) {
        if (isKeyDown) { NoteAltGrControlPress(info->time); }
        return passThrough();
    }

    LowLevelSuppressedKeyState existingState{};
    bool hasExistingState = false;
    {
        std::lock_guard<std::mutex> lock(s_lowLevelSuppressedKeysMutex);
        auto it = s_lowLevelSuppressedKeys.find(rawVk);
        if (it != s_lowLevelSuppressedKeys.end()) {
            existingState = it->second;
            hasExistingState = true;
            if (isKeyUp) {
                s_lowLevelSuppressedKeys.erase(it);
            }
        }
    }

    if (hasExistingState) {
        (void)PostSuppressedLowLevelKeyMessage(targetHwnd, existingState, isKeyDown, true);
        return 1;
    }

    if (!isKeyDown) {
        return passThrough();
    }

    const bool suppressCapsLock = (rawVk == VK_CAPITAL) && IsCapsLockSuppressionEnabled();
    LowLevelSuppressedKeyState newState{};
    if (!suppressCapsLock && !ShouldDeepSuppressLowLevelModifierKey(rawVk, newState.countsForHotkeys)) {
        return passThrough();
    }

    newState.rawVk = rawVk;
    newState.scanCodeWithFlags = BuildScanCodeWithFlagsFromLowLevelEvent(*info);
    newState.isSystemKey = (rawVk == VK_MENU || rawVk == VK_LMENU || rawVk == VK_RMENU);

    {
        std::lock_guard<std::mutex> lock(s_lowLevelSuppressedKeysMutex);
        s_lowLevelSuppressedKeys[rawVk] = newState;
    }

    (void)PostSuppressedLowLevelKeyMessage(targetHwnd, newState, true, false);
    return 1;
}

static constexpr UINT kLowLevelHookThreadSyncMessage = WM_APP + 0x4C4C;
static constexpr DWORD kLowLevelHookThreadRequestTimeoutMs = 1000;
static HANDLE s_lowLevelHookThread = NULL;
static DWORD s_lowLevelHookThreadId = 0;
// Signalled by the hook thread once its message queue exists, and after each sync request is applied.
static HANDLE s_lowLevelHookThreadReadyEvent = NULL;
static HANDLE s_lowLevelHookThreadSyncDoneEvent = NULL;
static std::atomic<bool> s_lowLevelHookDesiredInstalled{ false };

// Runs on the hook thread: installs or removes the hook to match s_lowLevelHookDesiredInstalled.
static void ApplyDesiredLowLevelKeyboardHookStateOnHookThread() {
    const bool wantInstalled = s_lowLevelHookDesiredInstalled.load(std::memory_order_acquire) &&
                               !g_isShuttingDown.load(std::memory_order_acquire);
    const HHOOK current = s_lowLevelKeyboardHook.load(std::memory_order_acquire);

    if (wantInstalled && current == NULL) {
        if (g_hModule == NULL) return;
        const HHOOK hook = SetWindowsHookExW(WH_KEYBOARD_LL, LowLevelKeyboardProc, g_hModule, 0);
        if (hook == NULL) {
            Log("WARNING: Failed to install low-level keyboard hook for deep key rebind suppression.");
            return;
        }
        s_lowLevelKeyboardHook.store(hook, std::memory_order_release);
        LogCategory("init", "Installed low-level keyboard hook for exact modifier tracking and deep key rebind suppression.");
    } else if (!wantInstalled && current != NULL) {
        s_lowLevelKeyboardHook.store(NULL, std::memory_order_release);
        if (UnhookWindowsHookEx(current) == FALSE) {
            Log("WARNING: Failed to uninstall low-level keyboard hook for deep key rebind suppression.");
            return;
        }
        LogCategory("init", "Uninstalled low-level keyboard hook for exact modifier tracking and deep key rebind suppression.");
    }
}

static DWORD WINAPI LowLevelKeyboardHookThreadProc(LPVOID) {
    // Force creation of this thread's message queue before announcing readiness, so posted requests are not lost.
    MSG msg;
    PeekMessageW(&msg, NULL, WM_USER, WM_USER, PM_NOREMOVE);
    SetEvent(s_lowLevelHookThreadReadyEvent);

    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (msg.hwnd == NULL && msg.message == kLowLevelHookThreadSyncMessage) {
            ApplyDesiredLowLevelKeyboardHookStateOnHookThread();
            SetEvent(s_lowLevelHookThreadSyncDoneEvent);
            continue;
        }
        DispatchMessageW(&msg);
    }

    if (const HHOOK hook = s_lowLevelKeyboardHook.exchange(NULL, std::memory_order_acq_rel)) { UnhookWindowsHookEx(hook); }
    return 0;
}

// Caller must hold s_lowLevelKeyboardHookMutex.
static bool EnsureLowLevelKeyboardHookThreadStartedLocked() {
    if (s_lowLevelHookThread != NULL) return true;

    if (s_lowLevelHookThreadReadyEvent == NULL) { s_lowLevelHookThreadReadyEvent = CreateEventW(NULL, FALSE, FALSE, NULL); }
    if (s_lowLevelHookThreadSyncDoneEvent == NULL) { s_lowLevelHookThreadSyncDoneEvent = CreateEventW(NULL, FALSE, FALSE, NULL); }
    if (s_lowLevelHookThreadReadyEvent == NULL || s_lowLevelHookThreadSyncDoneEvent == NULL) {
        Log("WARNING: Failed to create events for the low-level keyboard hook thread.");
        return false;
    }

    DWORD threadId = 0;
    HANDLE thread = CreateThread(NULL, 0, LowLevelKeyboardHookThreadProc, NULL, 0, &threadId);
    if (thread == NULL) {
        Log("WARNING: Failed to start the low-level keyboard hook thread.");
        return false;
    }
    // Keystrokes system-wide wait on this thread while the hook is installed, so keep it responsive.
    SetThreadPriority(thread, THREAD_PRIORITY_HIGHEST);

    if (WaitForSingleObject(s_lowLevelHookThreadReadyEvent, kLowLevelHookThreadRequestTimeoutMs) != WAIT_OBJECT_0) {
        Log("WARNING: Low-level keyboard hook thread did not start in time.");
        PostThreadMessageW(threadId, WM_QUIT, 0, 0);
        CloseHandle(thread);
        return false;
    }

    s_lowLevelHookThread = thread;
    s_lowLevelHookThreadId = threadId;
    return true;
}

// Caller must hold s_lowLevelKeyboardHookMutex. Asks the hook thread to install or remove the hook and waits
// for it to finish. The hook thread never waits on the caller, so this cannot deadlock.
static void RequestLowLevelKeyboardHookStateLocked(bool installed) {
    s_lowLevelHookDesiredInstalled.store(installed, std::memory_order_release);
    if (!EnsureLowLevelKeyboardHookThreadStartedLocked()) return;

    ResetEvent(s_lowLevelHookThreadSyncDoneEvent);
    if (!PostThreadMessageW(s_lowLevelHookThreadId, kLowLevelHookThreadSyncMessage, 0, 0)) {
        Log("WARNING: Failed to send a request to the low-level keyboard hook thread.");
        return;
    }
    if (WaitForSingleObject(s_lowLevelHookThreadSyncDoneEvent, kLowLevelHookThreadRequestTimeoutMs) != WAIT_OBJECT_0) {
        Log("WARNING: Low-level keyboard hook thread did not respond in time.");
    }
}

static void EnsureLowLevelKeyboardHookInstalled() {
    if (s_lowLevelKeyboardHook != NULL) return;
    if (g_isShuttingDown.load(std::memory_order_acquire)) return;

    std::lock_guard<std::mutex> lock(s_lowLevelKeyboardHookMutex);
    if (s_lowLevelKeyboardHook != NULL) return;
    if (g_hModule == NULL) return;

    RequestLowLevelKeyboardHookStateLocked(true);
}

bool GetLowLevelKeyboardHookState(DWORD& outHookThreadId) {
    std::lock_guard<std::mutex> lock(s_lowLevelKeyboardHookMutex);
    outHookThreadId = s_lowLevelHookThreadId;
    return s_lowLevelKeyboardHook != NULL;
}

void StopLowLevelKeyboardHookThread() {
    std::lock_guard<std::mutex> lock(s_lowLevelKeyboardHookMutex);
    s_lowLevelHookDesiredInstalled.store(false, std::memory_order_release);
    if (s_lowLevelHookThread == NULL) return;

    // The thread removes the hook as it exits. Bound the wait: at process exit the thread may already be gone,
    // and under the loader lock it cannot finish exiting, so never block indefinitely here.
    PostThreadMessageW(s_lowLevelHookThreadId, WM_QUIT, 0, 0);
    WaitForSingleObject(s_lowLevelHookThread, 200);
    CloseHandle(s_lowLevelHookThread);
    s_lowLevelHookThread = NULL;
    s_lowLevelHookThreadId = 0;
}

static bool HasDeepSuppressionEligibleEnabledRebind() {
    if (!DoesSubclassedWindowOwnForegroundInput()) return false;
    if (!g_gameWindowActive.load(std::memory_order_acquire)) return false;
    if (IsHotkeyBindingActive() || IsRebindBindingActive()) return false;

    static std::atomic<uint64_t> cachedVersion{ ~uint64_t{ 0 } };
    static std::atomic<bool> cachedValue{ false };
    const uint64_t version = g_configSnapshotVersion.load(std::memory_order_acquire);
    if (cachedVersion.load(std::memory_order_acquire) != version) {
        bool needed = false;
        if (const auto cfg = GetConfigSnapshot(); cfg && cfg->keyRebinds.enabled) {
            for (const auto& rebind : cfg->keyRebinds.rebinds) {
                if (!rebind.enabled || !IsDeepSuppressionEligibleSourceVk(rebind.fromKey)) continue;
                if ((cfg->keyRebinds.allowSystemAltTab || cfg->keyRebinds.allowSystemAltF4) && IsAltVk(rebind.fromKey)) continue;

                const DWORD triggerVk = NormalizeModifierVkFromConfig(
                    rebind.toKey, (rebind.useCustomOutput ? rebind.customOutputScanCode : 0));
                if (ShouldDeepSuppressModifierForRebind(rebind, rebind.fromKey, rebind.fromKey, true, false, triggerVk)) {
                    needed = true;
                    break;
                }
            }
        }
        cachedValue.store(needed, std::memory_order_relaxed);
        cachedVersion.store(version, std::memory_order_release);
    }
    return cachedValue.load(std::memory_order_relaxed);
}

static bool HotkeyKeysNeedExactModifierTracking(const std::vector<DWORD>& keys) {
    for (DWORD key : keys) {
        if (IsTrackedSpecificModifierVk(key)) {
            return true;
        }
    }

    return false;
}

static bool HasExactModifierTrackingNeed() {
    if (!DoesSubclassedWindowOwnForegroundInput()) return false;
    if (!g_gameWindowActive.load(std::memory_order_acquire)) return false;
    if (IsHotkeyBindingActive() || IsRebindBindingActive()) return false;

    static std::atomic<uint64_t> cachedVersion{ ~uint64_t{ 0 } };
    static std::atomic<bool> cachedValue{ false };
    const uint64_t version = g_configSnapshotVersion.load(std::memory_order_acquire);
    if (cachedVersion.load(std::memory_order_acquire) != version) {
        bool needed = false;
        if (const auto cfg = GetConfigSnapshot()) {
            needed = HotkeyKeysNeedExactModifierTracking(cfg->guiHotkey) ||
                     HotkeyKeysNeedExactModifierTracking(cfg->borderlessHotkey) ||
                     HotkeyKeysNeedExactModifierTracking(cfg->imageOverlaysHotkey) ||
                     HotkeyKeysNeedExactModifierTracking(cfg->windowOverlaysHotkey) ||
                     HotkeyKeysNeedExactModifierTracking(cfg->ninjabrainOverlayHotkey) ||
                     HotkeyKeysNeedExactModifierTracking(cfg->keyRebinds.toggleHotkey);

            for (const auto& hotkey : cfg->hotkeys) {
                if (needed || HotkeyKeysNeedExactModifierTracking(hotkey.keys)) {
                    needed = true;
                    break;
                }
                for (const auto& alt : hotkey.altSecondaryModes) {
                    if (HotkeyKeysNeedExactModifierTracking(alt.keys)) {
                        needed = true;
                        break;
                    }
                }
                if (needed) break;
            }

            if (!needed) {
                for (const auto& hotkey : cfg->sensitivityHotkeys) {
                    if (HotkeyKeysNeedExactModifierTracking(hotkey.keys)) {
                        needed = true;
                        break;
                    }
                }
            }

            if (!needed && cfg->keyRebinds.enabled) {
                // Tells a Ctrl the player holds from one that a rebind presses.
                const bool guiHotkeyUsesModifier = std::any_of(cfg->guiHotkey.begin(), cfg->guiHotkey.end(), IsModifierVk);
                for (const auto& rebind : cfg->keyRebinds.rebinds) {
                    if (rebind.enabled && (guiHotkeyUsesModifier || IsTrackedSpecificModifierVk(rebind.fromKey))) {
                        needed = true;
                        break;
                    }
                }
            }
        }
        cachedValue.store(needed, std::memory_order_relaxed);
        cachedVersion.store(version, std::memory_order_release);
    }
    return cachedValue.load(std::memory_order_relaxed);
}

static void UninstallLowLevelKeyboardHook() {
    std::lock_guard<std::mutex> lock(s_lowLevelKeyboardHookMutex);
    if (s_lowLevelKeyboardHook == NULL) return;

    RequestLowLevelKeyboardHookStateLocked(false);
}

void UpdateLowLevelKeyboardHookInstalledState() {
    static std::atomic<uint64_t> lastConfigVersion{ ~uint64_t{ 0 } };
    static std::atomic<HWND> lastTargetHwnd{ NULL };
    static std::atomic<unsigned> lastStateFlags{ ~0u };
    static std::atomic<RenderBackend> lastBackend{ RenderBackend::Unknown };

    const uint64_t configVersion = g_configSnapshotVersion.load(std::memory_order_acquire);
    const HWND targetHwnd = g_subclassedHwnd.load(std::memory_order_acquire);
    const bool shuttingDown = g_isShuttingDown.load(std::memory_order_acquire);
    const bool gameWindowActive = g_gameWindowActive.load(std::memory_order_acquire);
    const bool bindingActive = IsHotkeyBindingActive() || IsRebindBindingActive();
    const RenderBackend backend = GetRenderBackend();
    const unsigned stateFlags = (shuttingDown ? 1u : 0u) | (gameWindowActive ? 2u : 0u) | (bindingActive ? 4u : 0u);

    if (lastConfigVersion.load(std::memory_order_acquire) == configVersion &&
        lastTargetHwnd.load(std::memory_order_acquire) == targetHwnd &&
        lastStateFlags.load(std::memory_order_acquire) == stateFlags &&
        lastBackend.load(std::memory_order_acquire) == backend) {
        return;
    }

    const bool needsDeepSuppression = HasDeepSuppressionEligibleEnabledRebind();
    const bool needsExactModifierTracking = HasExactModifierTrackingNeed();
    const bool needsCapsLockSuppression = IsCapsLockSuppressionEnabled();
    const bool needsVulkanModeHotkeyFastPath = HasVulkanModeHotkeyFastPathNeed();
    const bool hookRequested = !shuttingDown &&
        (needsDeepSuppression || needsExactModifierTracking || needsCapsLockSuppression || needsVulkanModeHotkeyFastPath);
    if (!hookRequested) {
        ReleaseSuppressedLowLevelRebindKeys(targetHwnd);
        ResetVulkanFastPathKeyTracking();
        ResetLowLevelExactModifierState();
        UninstallLowLevelKeyboardHook();
    } else {
        EnsureLowLevelKeyboardHookInstalled();
        if (s_lowLevelKeyboardHook == NULL) {
            // Preserve the old retry behavior if Windows temporarily rejects
            // installation; do not memoize a state that was not achieved.
            return;
        }
    }

    lastConfigVersion.store(configVersion, std::memory_order_release);
    lastTargetHwnd.store(targetHwnd, std::memory_order_release);
    lastStateFlags.store(stateFlags, std::memory_order_release);
    lastBackend.store(backend, std::memory_order_release);
}

void ReleaseSuppressedLowLevelRebindKeys(HWND hWnd) {
    std::vector<LowLevelSuppressedKeyState> activeKeys;
    {
        std::lock_guard<std::mutex> lock(s_lowLevelSuppressedKeysMutex);
        activeKeys.reserve(s_lowLevelSuppressedKeys.size());
        for (const auto& [vk, state] : s_lowLevelSuppressedKeys) {
            (void)vk;
            activeKeys.push_back(state);
        }
        s_lowLevelSuppressedKeys.clear();
    }

    if (hWnd) {
        for (const auto& state : activeKeys) {
            const UINT msg = state.isSystemKey ? WM_SYSKEYUP : WM_KEYUP;
            const LPARAM msgLParam = BuildKeyboardMessageLParam(state.scanCodeWithFlags, false, state.isSystemKey, 1, true, true);
            const InputHandlerResult result = HandleKeyRebinding(hWnd, msg, static_cast<WPARAM>(state.rawVk), msgLParam);
            if (!result.consumed) {
                (void)PostMessage(hWnd, msg, static_cast<WPARAM>(state.rawVk), msgLParam);
            }
        }
    }
}

void ReleaseActiveLowLevelRebindKeys(HWND hWnd) {
    ReleaseSuppressedLowLevelRebindKeys(hWnd);
    ReleaseRebindOutputs(hWnd);
    ForgetHeldRebinds();
}

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
bool CycleLowLevelKeyboardHookForTest(DWORD& outHookThreadId, bool& outInstalled, bool& outRemoved) {
    std::lock_guard<std::mutex> lock(s_lowLevelKeyboardHookMutex);
    // The test executable has no DLL module handle; hook from the executable's module instead.
    const HMODULE previousModule = g_hModule;
    if (g_hModule == NULL) { g_hModule = GetModuleHandleW(nullptr); }
    RequestLowLevelKeyboardHookStateLocked(true);
    outInstalled = s_lowLevelKeyboardHook != NULL;
    outHookThreadId = s_lowLevelHookThreadId;
    RequestLowLevelKeyboardHookStateLocked(false);
    outRemoved = s_lowLevelKeyboardHook == NULL;
    g_hModule = previousModule;
    return outInstalled && outRemoved;
}

void SetDispatchingVulkanFastPathKeyCopyForTest(bool dispatching) { s_dispatchingVulkanFastPathKeyCopy = dispatching; }

// Runs one key press through the hook while another hook swallows it and sends it again. Returns the copies queued.
size_t CountVulkanFastPathCopiesOfResentKeyForTest(HWND hWnd, DWORD vk, bool resend) {
    const auto clear = [] {
        std::lock_guard<std::mutex> lock(s_vulkanFastPathKeysMutex);
        s_vulkanFastPathQueuedKeys.clear();
        s_vulkanFastPathDownKeys.clear();
    };
    clear();
    KBDLLHOOKSTRUCT info{};
    info.vkCode = vk;
    info.time = GetTickCount();
    const auto focused = [] { return true; };
    (void)PassKeyOnWithVulkanFastPathCopy(hWnd, info, WM_KEYDOWN, true, [&]() -> LRESULT {
        if (!resend) return 0;
        (void)PassKeyOnWithVulkanFastPathCopy(hWnd, info, WM_KEYDOWN, true, []() -> LRESULT { return 0; }, focused);
        return 1;
    }, focused);
    size_t count = 0;
    {
        std::lock_guard<std::mutex> lock(s_vulkanFastPathKeysMutex);
        count = s_vulkanFastPathQueuedKeys.size();
        // The one copy has to be a fresh press: a repeat would not trigger hotkeys.
        if (count == 1 && s_vulkanFastPathQueuedKeys.front().wasDown) { count = 0; }
    }
    clear();
    return count;
}

bool IsVulkanFastPathCopyQueuedWithoutFocusForTest(HWND hWnd, DWORD vk) {
    KBDLLHOOKSTRUCT info{};
    info.vkCode = vk;
    (void)PassKeyOnWithVulkanFastPathCopy(hWnd, info, WM_KEYDOWN, true, []() -> LRESULT { return 0; }, [] { return false; });
    std::lock_guard<std::mutex> lock(s_vulkanFastPathKeysMutex);
    const bool queued = !s_vulkanFastPathQueuedKeys.empty();
    s_vulkanFastPathQueuedKeys.clear();
    s_vulkanFastPathDownKeys.clear();
    return queued;
}

size_t CountModifierReleaseRecordsAfterSwallowForTest(HWND hWnd, DWORD vk) {
    ResetLowLevelExactModifierState();
    KBDLLHOOKSTRUCT info{};
    info.vkCode = vk;
    RecordLowLevelExactModifierEvent(vk, false);
    (void)PassKeyOnWithVulkanFastPathCopy(hWnd, info, WM_KEYUP, false, []() -> LRESULT { return 1; }, [] { return true; });
    std::lock_guard<std::mutex> lock(s_lowLevelExactModifierStateMutex);
    return s_pendingLowLevelExactModifierEvents.size();
}

// Queues a copy whose native message, sent before this call with GetMessageTime() == time, already went through.
void QueueLateVulkanFastPathCopyForTest(DWORD vk, UINT scanCodeWithFlags, DWORD time) {
    VulkanFastPathKeyEvent event{};
    event.rawVk = vk;
    event.scanCodeWithFlags = scanCodeWithFlags;
    event.isKeyDown = true;
    event.time = time;
    std::lock_guard<std::mutex> lock(s_vulkanFastPathKeysMutex);
    s_vulkanFastPathQueuedKeys.push_back(event);
}

void SetGuiHotkeyPhysicalPressTimeForTest(DWORD time) { s_guiHotkeyPhysicalPressTime.store(time, std::memory_order_release); }

void NoteAltGrControlPressForTest(DWORD time) { NoteAltGrControlPress(time); }

void ClearLowLevelSuppressedKeysForTest() {
    std::lock_guard<std::mutex> lock(s_lowLevelSuppressedKeysMutex);
    s_lowLevelSuppressedKeys.clear();
}

void ResetLowLevelExactModifierStateForTest() { ResetLowLevelExactModifierState(); }

void SetLowLevelExactModifierDownForTest(DWORD vk, bool isDown) {
    if (!IsTrackedSpecificModifierVk(vk)) {
        return;
    }

    std::lock_guard<std::mutex> lock(s_lowLevelExactModifierStateMutex);
    if (isDown) {
        s_lowLevelExactModifierKeysDown.insert(vk);
    } else {
        s_lowLevelExactModifierKeysDown.erase(vk);
    }
}

bool DoesLowLevelHotkeyChordMatchForTest(const std::vector<DWORD>& keys, DWORD incomingVk) {
    return DoesLowLevelHotkeyChordMatch(keys, incomingVk);
}

void QueueSuppressedLowLevelKeyForTest(DWORD vk, UINT scanCodeWithFlags, bool isSystemKey) {
    if (vk == 0) {
        return;
    }

    LowLevelSuppressedKeyState state{};
    state.rawVk = vk;
    state.scanCodeWithFlags = scanCodeWithFlags;
    state.isSystemKey = isSystemKey;
    if (const KeyRebind* rebind = FindRebindHidingModifierKey(g_config, vk)) { state.countsForHotkeys = rebind->sourceCountsForHotkeys; }

    std::lock_guard<std::mutex> lock(s_lowLevelSuppressedKeysMutex);
    s_lowLevelSuppressedKeys[vk] = state;
}

void QueueLowLevelExactModifierKeydownForTest(DWORD vk) { RecordLowLevelExactModifierEvent(vk, true); }

void QueueLowLevelExactModifierKeyupForTest(DWORD vk) { RecordLowLevelExactModifierEvent(vk, false); }
#endif
