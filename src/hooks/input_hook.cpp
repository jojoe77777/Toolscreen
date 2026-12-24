#include "input_hook.h"

#include "features/fake_cursor.h"
#include "common/mode_dimensions.h"
#include "gui/gui.h"
#include "gui/imgui_cache.h"
#include "runtime/logic_thread.h"
#include "common/profiler.h"
#include "common/resize_perf.h"
#include "render/render_backend.h"
#include "render/render.h"
#include "common/utils.h"
#include "version.h"
#include "features/window_overlay.h"

#include "imgui_impl_win32.h"

#include "gui/imgui_input_queue.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <sstream>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <windowsx.h>

// Hands a message to the game. The profiler is paused meanwhile, so the game's own input handling is not
// reported as Toolscreen time.
static LRESULT CallGameWindowProc(WNDPROC gameProc, HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    Profiler::ScopedPause pause(Profiler::GetInstance());
    return CallWindowProc(gameProc, hWnd, uMsg, wParam, lParam);
}

extern std::atomic<bool> g_showGui;
extern std::atomic<bool> g_nativeCursorGrabbed;
extern std::atomic<bool> g_guiNeedsRecenter;
extern std::atomic<bool> g_wasCursorVisible;
extern std::atomic<bool> g_isShuttingDown;
extern std::atomic<HWND> g_subclassedHwnd;
extern AtomicWndProc g_originalWndProc;
extern std::atomic<bool> g_configLoadFailed;
extern GameVersion g_gameVersion;
extern Config g_config;
extern HMODULE g_hModule;

extern std::string g_currentModeId;
extern std::mutex g_modeIdMutex;
extern std::string g_gameStateBuffers[2];
extern std::atomic<int> g_currentGameStateIndex;
extern std::string g_currentlyEditingMirror;

extern std::atomic<bool> g_imageDragMode;
extern std::atomic<bool> g_windowOverlayDragMode;
extern std::atomic<HCURSOR> g_specialCursorHandle;
// g_glInitialized is declared in render.h as atomic bool
extern std::atomic<bool> g_gameWindowActive;
extern std::atomic<bool> g_ninjabrainOverlayVisible;

extern std::unordered_map<std::string, std::chrono::steady_clock::time_point> g_hotkeyTimestamps;
extern std::mutex g_hotkeyTimestampsMutex;
extern std::unordered_set<DWORD> g_hotkeyMainKeys;
extern std::mutex g_hotkeyMainKeysMutex;

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
static size_t s_bestMatchKeyCount = 0;
// The current key press is the GUI hotkey, and no longer hotkey takes it.
static bool s_isGuiHotkeyPress = false;
static std::unordered_map<DWORD, size_t> s_bestMatchKeyCountByMainVk;
// The WH_KEYBOARD_LL hook is owned by a dedicated thread (see LowLevelKeyboardHookThreadProc). Windows runs a
// low-level hook callback on the installing thread's message loop, so installing it on the game's window
// thread made every keystroke system-wide wait on that thread, and a stall longer than LowLevelHooksTimeout
// (world loads, GC pauses) made Windows silently remove the hook.
static std::atomic<HHOOK> s_lowLevelKeyboardHook{ NULL };
// Serializes install/uninstall requests to the hook thread.
static std::mutex s_lowLevelKeyboardHookMutex;
static std::atomic<bool> s_vulkanGuiHotkeyPending{ false };
static std::atomic<bool> s_guiHotkeyMainDown{ false };
// Event time of the last GUI hotkey press the low-level hook saw while rebinds are on, 0 for none. A rebind can hide its
// modifier from Windows or release it early, so by the time the window gets the press the key states can be wrong.
static std::atomic<DWORD> s_guiHotkeyPhysicalPressTime{ 0 };
// On Vulkan both the frame poll and the window procedure see a GUI hotkey press. These tell one what the other handled.
static std::atomic<bool> s_guiHotkeyHandledByWindow{ false };
static std::atomic<DWORD> s_guiHotkeyPolledTick{ 0 };
static std::atomic<bool> s_deferredFocusRegainWmSizePending{ false };
static constexpr UINT_PTR kToolscreenLocalKeyRepeatTimerId = 0x2A51;
static constexpr UINT_PTR kToolscreenShiftHotkeyPollTimerId = 0x2A52;
static constexpr LPARAM kToolscreenLocalKeyRepeatMessageTag = (static_cast<LPARAM>(1) << 25);
static constexpr ULONG_PTR kToolscreenInjectedExtraInfo = (ULONG_PTR)0x5453434E;
static constexpr ULONG_PTR kToolscreenMenuMaskExtraInfo = (ULONG_PTR)0x54534D4B;
static void UpdateLowLevelKeyboardHookInstalledState();
static void ResetShiftHotkeyPollingState(HWND hWnd);
static void UpdateShiftHotkeyPollingState(HWND hWnd);
static void SyncShiftHotkeyPollingStateFromMessage(UINT uMsg, WPARAM wParam, LPARAM lParam);
static InputHandlerResult HandleShiftHotkeyPolling(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
static bool EnsureLocalKeyRepeatSchedulerInitialized();
static DWORD WINAPI LocalKeyRepeatSchedulerThreadProc(LPVOID parameter);

struct LocalKeyRepeatState {
    DWORD rawVk = 0;
    UINT scanCodeWithFlags = 0;
    bool isSystemKey = false;
    DWORD repeatVk = 0;
    UINT repeatScanCodeWithFlags = 0;
    LPARAM sourceKeyDownLParam = 0;
    DWORD sourceMessageTimeMs = 0;
};

struct SuppressedLocalRepeatChar {
    DWORD rawVk = 0;
    LPARAM lParam = 0;
};

struct LowLevelSuppressedKeyState {
    DWORD rawVk = 0;
    UINT scanCodeWithFlags = 0;
    bool isSystemKey = false;
    bool outputsModifier = false; // Its rebind presses another modifier in its place.
    bool countsForHotkeys = true; // KeyRebind::sourceCountsForHotkeys of its rebind.
};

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

struct LowLevelExactModifierEvent {
    DWORD vk = 0;
    bool isKeyDown = false;
};

struct ExactKeyboardMessageState {
    UINT uMsg = 0;
    WPARAM wParam = 0;
    LPARAM lParam = 0;
    DWORD trackedVk = 0;
    bool isKeyDown = false;
    bool isKeyUp = false;
    bool exactKeyWasDown = false;
};

static std::unordered_map<DWORD, LocalKeyRepeatState> s_localKeyRepeatHeldKeys;
static LocalKeyRepeatState s_localKeyRepeatOwner;
static bool s_localKeyRepeatOwnerActive = false;
static std::vector<SuppressedLocalRepeatChar> s_localKeyRepeatSuppressedChars;
static HANDLE s_localKeyRepeatHighResTimer = NULL;
static HANDLE s_localKeyRepeatWakeEvent = NULL;
static HANDLE s_localKeyRepeatThread = NULL;
static ULONGLONG s_localKeyRepeatDelayGateDeadlineMs = 0;
static std::mutex s_localKeyRepeatSchedulerInitMutex;
static std::atomic<HWND> s_localKeyRepeatScheduledHwnd{ NULL };
static std::atomic<int64_t> s_localKeyRepeatRequestedDelay100ns{ 0 };
static std::unordered_map<DWORD, LowLevelSuppressedKeyState> s_lowLevelSuppressedKeys;
static std::mutex s_lowLevelSuppressedKeysMutex;
static std::unordered_set<DWORD> s_lowLevelExactModifierKeysDown;
static std::deque<LowLevelExactModifierEvent> s_pendingLowLevelExactModifierEvents;
static std::mutex s_lowLevelExactModifierStateMutex;
static bool s_systemAltTabPassthroughActive = false;
static std::unordered_set<DWORD> s_unreboundKeyDownVks;
// Whether the held Left Ctrl is the one Windows adds to AltGr.
static bool s_isLeftControlFromAltGr = false;
static std::unordered_map<DWORD, LowLevelSuppressedKeyState> s_passthroughHeldWhileDisabled;
static std::mutex s_passthroughHeldWhileDisabledMutex;
static std::unordered_set<DWORD> s_exactKeyboardKeysDown;
static thread_local std::vector<ExactKeyboardMessageState> s_exactKeyboardMessageStateStack;
struct ShiftHotkeyPollState {
    bool timerArmed = false;
    bool exactShiftHotkeysEnabled = false;
    bool lastLeftDown = false;
    bool lastRightDown = false;
};
static ShiftHotkeyPollState s_shiftHotkeyPollState;
struct ActiveHoldHotkeyState {
    std::string hotkeyId;
    std::vector<DWORD> keys; // The physical keys that keep the hold active.
};
static std::optional<ActiveHoldHotkeyState> s_activeHoldHotkey;
// What the first key-down of each held key or mouse button did. Its auto-repeats and its key-up follow this record, so
// the game never gets half of a press when modifiers, the game state or the config change in between.
enum class HotkeyKeyDownDisposition : uint8_t {
    None = 0,  // No hotkey took it: the rebinds and the game get it as usual.
    Forwarded, // A hotkey took it and the game got the raw key.
    Blocked,   // A hotkey or a window overlay took it and the game did not see it.
};
static HotkeyKeyDownDisposition s_hotkeyPressDispositions[256];

static HotkeyKeyDownDisposition GetHotkeyPressDisposition(DWORD vk) {
    return vk < 256 ? s_hotkeyPressDispositions[vk] : HotkeyKeyDownDisposition::None;
}

static void SetHotkeyPressDisposition(DWORD vk, HotkeyKeyDownDisposition disposition) {
    if (vk < 256) { s_hotkeyPressDispositions[vk] = disposition; }
}

// Only for the press itself. A repeat must not hide the key-up of a press the game got.
static void MarkHotkeyPressBlocked(DWORD vk) { SetHotkeyPressDisposition(vk, HotkeyKeyDownDisposition::Blocked); }

// A trigger-on-release key combo whose keys went down. The release decides which hotkey fires, by the game state and the
// exclusions at that time.
struct ArmedReleaseHotkey {
    DWORD vk = 0;
    size_t hotkeyIndex = 0; // In Config::hotkeys.
    std::string hotkeyId;
    bool cancelOnAnyKey = false; // HotkeyConfig::cancelReleaseOnAnyKey
    bool cancelable = false;
    bool canceled = false;
};
static std::vector<ArmedReleaseHotkey> s_armedReleaseHotkeys;

static void ResetHotkeyPressRecords() {
    std::fill(std::begin(s_hotkeyPressDispositions), std::end(s_hotkeyPressDispositions), HotkeyKeyDownDisposition::None);
    s_armedReleaseHotkeys.clear();
}
static std::unordered_map<uint64_t, UINT> s_activeSyntheticRebindOutputsBySource;
static std::unordered_map<UINT, size_t> s_activeSyntheticRebindOutputRefCounts;
static std::mutex s_activeSyntheticRebindOutputsMutex;

struct HeldRebindOutput {
    DWORD msgVk = 0;
    UINT outputScanCode = 0;
    bool altContext = false;
    // Non-zero when the rebind output is a mouse button (VK_LBUTTON..VK_XBUTTON2) rather than a key.
    DWORD mouseButtonVk = 0;
    // Non-zero when the mouse button was queued as an SDL event for this SDL window instead of sent as a message.
    uint32_t sdlWindowId = 0;
};
static std::unordered_map<DWORD, HeldRebindOutput> s_heldShiftRebindOutputs;
static std::mutex s_heldShiftRebindOutputsMutex;

static std::unordered_map<uint64_t, HeldRebindOutput> s_heldKeyRebindOutputs;
// The rebind each held source was pressed with. Its repeats and key-up use this one, even if the cursor state picks
// another rebind (or none) by then. Also guarded by s_heldKeyRebindOutputsMutex.
struct HeldKeyRebind {
    KeyRebind rebind;
    bool outputReleased = false; // ReleaseRebindOutputs ran during the hold.
};
static std::unordered_map<uint64_t, HeldKeyRebind> s_heldKeyRebinds;
static std::mutex s_heldKeyRebindOutputsMutex;
// Bit per SDL button whose physical press was hidden from the game. SDL reports the release even so.
static std::atomic<uint32_t> s_hiddenSdlMouseButtons{ 0 };

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
struct SyntheticRebindKeyEventForTest {
    UINT scanCodeWithFlags = 0;
    bool keyDown = false;
};

static std::vector<SyntheticRebindKeyEventForTest> s_syntheticRebindKeyEventsForTests;
static std::unordered_map<DWORD, bool> s_physicalModifierDownOverridesForTests;
#endif

static bool SendMenuMaskKeyTap();
static bool SendSynthKeyByScanCode(UINT scanCodeWithFlags, bool keyDown);
static bool SendSyntheticRebindOutput(UINT scanCodeWithFlags, bool keyDown);
static bool HotkeyUsesWindowsKey(const std::vector<DWORD>& keys);
static bool ShouldMaskWindowsKeyForHotkey(const std::vector<DWORD>& keys, bool isKeyDown, bool isAutoRepeatKeyDown);
static uint64_t BuildSyntheticRebindOutputSourceId(DWORD rawVkCode, LPARAM lParam, bool isMouseButton);
static void TrackSyntheticRebindOutputHold(uint64_t sourceId, UINT outputScanCode);
static bool ReleaseTrackedSyntheticRebindOutputHold(uint64_t sourceId);
static void ReleaseAllTrackedSyntheticRebindOutputHolds();
static void TrackHeldShiftRebindOutput(DWORD sourceVk, const HeldRebindOutput& out);
static void UntrackHeldShiftRebindOutput(DWORD sourceVk);
static void ReconcileHeldShiftRebindOutputs(HWND hWnd, DWORD releasedVk);
static void ReleaseAllHeldShiftRebindOutputs(HWND hWnd);
static void TrackHeldKeyRebindOutput(HWND hWnd, uint64_t sourceId, const HeldRebindOutput& out, bool isAutoRepeat);
static bool ReleaseTrackedHeldKeyRebindOutput(HWND hWnd, uint64_t sourceId, LRESULT& outResult);
static void ReleaseAllHeldKeyRebindOutputs(HWND hWnd);
static std::optional<HeldKeyRebind> FindHeldKeyRebind(uint64_t sourceId, bool take);
static UINT GetScanCodeWithExtendedFlagFromLParam(LPARAM lParam);
static bool IsNonCharKeyVk(DWORD vk);
static DWORD GetInputEventTime();
static bool MatchesPhysicalGuiHotkey(DWORD vkCode, size_t minKeyCount);
static WPARAM ApplyGameMouseKeyFlags(UINT uMsg, WPARAM wParam);
static void HideSdlMousePressFromGame(DWORD buttonVk);
static bool CanHideRebindSourceMouseButton(const Config& cfg, DWORD buttonVk);
static void ForgetHiddenSdlMousePresses();
static bool IsLocalRepeatDebugEnabled();
static const char* GetLocalRepeatMessageName(UINT uMsg);
static std::string FormatLocalKeyRepeatStateForDebug(const LocalKeyRepeatState& state);
static void LogLocalRepeatDebug(const char* phase, UINT uMsg, WPARAM wParam, LPARAM lParam, bool isLocalRepeatTagged);
static bool RetargetLocalKeyRepeatAliasSource(DWORD rawVk, UINT scanCodeWithFlags, bool isSystemKey, LPARAM sourceKeyDownLParam);
static UINT ResolveLocalKeyRepeatOutputScanCode(DWORD rawVk, UINT incomingScanCodeWithFlags);
static bool TryResolveLocalKeyRepeatVkFromChar(WPARAM charCode, DWORD& outVk, UINT& outScanCodeWithFlags);
static InputHandlerResult HandleLocalKeyRepeat(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam, bool isLocalRepeatTagged);
bool GetEffectiveKeyRepeatTimings(int& outStartDelayMs, int& outRepeatDelayMs);
static void ReleaseSuppressedLowLevelRebindKeys(HWND hWnd);

static std::shared_ptr<const Config> GetInputConfigSnapshotCachedForThread() {
    static thread_local uint64_t cachedVersion = ~uint64_t{ 0 };
    static thread_local std::shared_ptr<const Config> cachedSnapshot;
    const uint64_t version = g_configSnapshotVersion.load(std::memory_order_acquire);
    if (cachedVersion != version) {
        cachedSnapshot = GetConfigSnapshot();
        cachedVersion = version;
    }
    return cachedSnapshot;
}

static bool MatchesConfiguredGameStateCondition(const HotkeyConditions& conditions, const std::string& gameState) {
    const std::vector<std::string>& configuredStates = conditions.gameState;
    if (configuredStates.empty()) {
        return true;
    }

    const bool cursorVisible = IsGameCursorFree();
    const bool ignoreGameStates = conditions.ignoreStatesWithoutSource && !g_isStateOutputAvailable.load(std::memory_order_acquire);
    for (const std::string& configuredState : configuredStates) {
        if (configuredState == gameState) {
            return true;
        }
        if (configuredState == "generating" && g_isModernLoadingScreen.load(std::memory_order_acquire)) {
            return true;
        }
        // Without a game state source nobody can tell these states apart, so they do not restrict the hotkey (the
        // Hotkeys tab says so). The cursor states below are read from the system and still apply.
        if (ignoreGameStates && configuredState != "any,cursor_free" && configuredState != "any,cursor_grabbed") {
            return true;
        }
        if (configuredState == "any,cursor_free" && cursorVisible) {
            return true;
        }
        if (configuredState == "any,cursor_grabbed" && !cursorVisible) {
            return true;
        }
    }

    return false;
}

enum class KeyRebindCursorStateMatchPriority {
    None = 0,
    Any = 1,
    Exact = 2,
};

static bool IsConsumeOnlyKeyRebind(const KeyRebind& rebind) {
    return rebind.enabled && rebind.fromKey != 0 && rebind.toKey == 0;
}

static bool IsTriggerOutputDisabled(const KeyRebind& rebind) {
    return !IsConsumeOnlyKeyRebind(rebind) && rebind.triggerOutputDisabled;
}

static bool IsBaseTypedOutputDisabled(const KeyRebind& rebind) {
    return rebind.baseOutputDisabled;
}

static bool IsShiftLayerTypedOutputDisabled(const KeyRebind& rebind) {
    return rebind.shiftLayerEnabled && rebind.shiftLayerOutputDisabled;
}

static bool IsEffectiveTypedOutputDisabled(const KeyRebind& rebind, bool shiftLayerActive) {
    return shiftLayerActive ? IsShiftLayerTypedOutputDisabled(rebind) : IsBaseTypedOutputDisabled(rebind);
}

static KeyRebindCursorStateMatchPriority GetKeyRebindCursorStateMatchPriority(const KeyRebind& rebind, bool cursorVisible) {
    if (rebind.cursorState == kKeyRebindCursorStateCursorFree) {
        return cursorVisible ? KeyRebindCursorStateMatchPriority::Exact : KeyRebindCursorStateMatchPriority::None;
    }
    if (rebind.cursorState == kKeyRebindCursorStateCursorGrabbed) {
        return cursorVisible ? KeyRebindCursorStateMatchPriority::None : KeyRebindCursorStateMatchPriority::Exact;
    }
    return KeyRebindCursorStateMatchPriority::Any;
}

static bool MatchesRebindSourceKey(DWORD incomingVk, DWORD incomingRawVk, DWORD fromKey);

template <typename Predicate>
static const KeyRebind* FindPreferredEnabledKeyRebind(const std::vector<KeyRebind>& rebinds,
                                                      bool cursorVisible,
                                                      Predicate predicate) {
    const KeyRebind* anyMatch = nullptr;

    for (const auto& rebind : rebinds) {
        if (!rebind.enabled || rebind.fromKey == 0) {
            continue;
        }
        if (rebind.toKey == 0 && !IsConsumeOnlyKeyRebind(rebind)) {
            continue;
        }
        if (!predicate(rebind)) {
            continue;
        }

        const KeyRebindCursorStateMatchPriority matchPriority = GetKeyRebindCursorStateMatchPriority(rebind, cursorVisible);
        if (matchPriority == KeyRebindCursorStateMatchPriority::Exact) {
            return &rebind;
        }
        if (matchPriority == KeyRebindCursorStateMatchPriority::Any && anyMatch == nullptr) {
            anyMatch = &rebind;
        }
    }

    return anyMatch;
}

static const KeyRebind* FindPreferredEnabledKeyRebindForInput(const Config& cfg,
                                                              bool cursorVisible,
                                                              DWORD incomingVk,
                                                              DWORD incomingRawVk) {
    struct CachedLookup {
        uint64_t configVersion = ~uint64_t{ 0 };
        DWORD incomingVk = 0;
        DWORD incomingRawVk = 0;
        bool cursorVisible = false;
        bool valid = false;
        size_t matchedIndex = static_cast<size_t>(-1);
    };
    static thread_local CachedLookup cache;

    const uint64_t version = g_configSnapshotVersion.load(std::memory_order_acquire);
    if (cache.valid && cache.configVersion == version && cache.incomingVk == incomingVk &&
        cache.incomingRawVk == incomingRawVk && cache.cursorVisible == cursorVisible) {
        return cache.matchedIndex < cfg.keyRebinds.rebinds.size()
                   ? &cfg.keyRebinds.rebinds[cache.matchedIndex]
                   : nullptr;
    }

    const KeyRebind* match = FindPreferredEnabledKeyRebind(
        cfg.keyRebinds.rebinds,
        cursorVisible,
        [&](const KeyRebind& rebind) { return MatchesRebindSourceKey(incomingVk, incomingRawVk, rebind.fromKey); });

    cache.configVersion = version;
    cache.incomingVk = incomingVk;
    cache.incomingRawVk = incomingRawVk;
    cache.cursorVisible = cursorVisible;
    cache.valid = true;
    cache.matchedIndex = match ? static_cast<size_t>(match - cfg.keyRebinds.rebinds.data()) : static_cast<size_t>(-1);
    return match;
}

static UINT GetScanCodeWithExtendedFlagFromLParam(LPARAM lParam) {
    UINT scanCodeWithFlags = static_cast<UINT>((lParam >> 16) & 0xFF);
    if ((lParam & (1LL << 24)) != 0) {
        scanCodeWithFlags |= 0xE000;
    }
    return scanCodeWithFlags;
}

static void EnsureSystemCursorVisible() {
    if (g_gameVersion < GameVersion(1, 13, 0)) { return; }

    CURSORINFO ci{ sizeof(CURSORINFO) };
    if (GetCursorInfo(&ci) && (ci.flags & CURSOR_SHOWING)) { return; }
    ShowCursor(TRUE);
}

static void EnsureSystemCursorHidden() {
    if (g_gameVersion < GameVersion(1, 13, 0)) { return; }

    CURSORINFO ci{ sizeof(CURSORINFO) };
    if (GetCursorInfo(&ci) && !(ci.flags & CURSOR_SHOWING)) { return; }
    ShowCursor(FALSE);
}

static DWORD NormalizeModifierVkFromKeyMessage(DWORD rawVk, LPARAM lParam) {
    DWORD vk = rawVk;

    const UINT scanCode = static_cast<UINT>((lParam >> 16) & 0xFF);
    const bool isExtended = (lParam & (1LL << 24)) != 0;

    if (vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT) {
        if (scanCode != 0) {
            DWORD mapped = static_cast<DWORD>(::MapVirtualKeyW(scanCode, MAPVK_VSC_TO_VK_EX));
            if (mapped == VK_LSHIFT || mapped == VK_RSHIFT) {
                vk = mapped;
            }
        }
        return vk;
    }

    if (vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL) {
        return isExtended ? VK_RCONTROL : VK_LCONTROL;
    }
    if (vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU) {
        return isExtended ? VK_RMENU : VK_LMENU;
    }

    return vk;
}

static DWORD NormalizeModifierVkFromConfig(DWORD vk, UINT scanCodeWithFlags = 0) {
    const UINT scanLow = scanCodeWithFlags & 0xFF;
    const bool isExtended = (scanCodeWithFlags & 0xFF00) != 0;

    switch (vk) {
    case VK_SHIFT:
        if (scanLow == 0x36) return VK_RSHIFT;
        return VK_LSHIFT;
    case VK_CONTROL:
        return isExtended ? VK_RCONTROL : VK_LCONTROL;
    case VK_MENU:
        return isExtended ? VK_RMENU : VK_LMENU;
    default:
        return vk;
    }
}

static bool IsTrackedSpecificModifierVk(DWORD vk) {
    switch (vk) {
    case VK_LSHIFT:
    case VK_RSHIFT:
    case VK_LCONTROL:
    case VK_RCONTROL:
    case VK_LMENU:
    case VK_RMENU:
        return true;
    default:
        return false;
    }
}

static DWORD GetOppositeTrackedModifierVk(DWORD vk) {
    switch (vk) {
    case VK_LSHIFT:
        return VK_RSHIFT;
    case VK_RSHIFT:
        return VK_LSHIFT;
    case VK_LCONTROL:
        return VK_RCONTROL;
    case VK_RCONTROL:
        return VK_LCONTROL;
    case VK_LMENU:
        return VK_RMENU;
    case VK_RMENU:
        return VK_LMENU;
    default:
        return 0;
    }
}

static bool IsTrackedModifierKeyDownNow(DWORD vk) {
    if (vk == 0) {
        return false;
    }

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
    if (const auto overrideIt = s_physicalModifierDownOverridesForTests.find(vk);
        overrideIt != s_physicalModifierDownOverridesForTests.end()) {
        return ((GetKeyState(static_cast<int>(vk)) & 0x8000) != 0) || overrideIt->second;
    }
#endif

    return ((GetKeyState(static_cast<int>(vk)) & 0x8000) != 0) || ((GetAsyncKeyState(static_cast<int>(vk)) & 0x8000) != 0);
}

static DWORD GetTrackedModifierFamilyVk(DWORD vk) {
    switch (vk) {
    case VK_SHIFT:
    case VK_LSHIFT:
    case VK_RSHIFT:
        return VK_SHIFT;
    case VK_CONTROL:
    case VK_LCONTROL:
    case VK_RCONTROL:
        return VK_CONTROL;
    case VK_MENU:
    case VK_LMENU:
    case VK_RMENU:
        return VK_MENU;
    default:
        return 0;
    }
}

static bool AreTrackedModifierFamilyMatches(DWORD a, DWORD b) {
    const DWORD familyA = GetTrackedModifierFamilyVk(a);
    return familyA != 0 && familyA == GetTrackedModifierFamilyVk(b);
}

static void ResetLowLevelExactModifierState() {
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

static bool IsLowLevelHotkeyKeyDown(DWORD key) {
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

bool IsLongerHotkeyThanGuiHotkeyHeld(const Config& cfg) {
    const std::vector<DWORD>& guiKeys = cfg.guiHotkey;
    if (guiKeys.empty()) return false;

    const auto isHeld = [&](const std::vector<DWORD>& keys) {
        return keys.size() > guiKeys.size() && keys.back() == guiKeys.back() &&
               std::all_of(keys.begin(), keys.end() - 1, [](DWORD key) {
                   return key == 0 || IsLowLevelHotkeyKeyDown(key) || (GetLogicalAsyncKeyState(key) & 0x8000) != 0;
               });
    };
    if (isHeld(cfg.borderlessHotkey) || isHeld(cfg.imageOverlaysHotkey) || isHeld(cfg.windowOverlaysHotkey) ||
        isHeld(cfg.ninjabrainOverlayHotkey) || isHeld(cfg.keyRebinds.toggleHotkey)) {
        return true;
    }
    for (const auto& hotkey : cfg.hotkeys) {
        if (isHeld(hotkey.keys)) return true;
        for (const auto& alt : hotkey.altSecondaryModes) {
            if (isHeld(alt.keys)) return true;
        }
    }
    return std::any_of(cfg.sensitivityHotkeys.begin(), cfg.sensitivityHotkeys.end(),
                       [&](const auto& hotkey) { return isHeld(hotkey.keys); });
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

static DWORD ResolveTrackedModifierKeyupFromLowLevelState(DWORD trackedVk) {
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

static void ForgetHeldKeyRebinds() {
    std::lock_guard<std::mutex> lock(s_heldKeyRebindOutputsMutex);
    s_heldKeyRebinds.clear();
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
    s_unreboundKeyDownVks.clear();
    s_isLeftControlFromAltGr = false;
    {
        std::lock_guard<std::mutex> lock(s_passthroughHeldWhileDisabledMutex);
        s_passthroughHeldWhileDisabled.clear();
    }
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

static bool MatchesRebindSourceKey(DWORD incomingVk, DWORD incomingRawVk, DWORD fromKey) {
    return MatchesConfiguredInputKeyEvent(incomingVk, incomingRawVk, fromKey);
}

static void ActivateHoldHotkeyState(const std::vector<DWORD>& keys, const std::string& hotkeyId) {
    if (keys.empty() || hotkeyId.empty()) return;

    s_activeHoldHotkey = ActiveHoldHotkeyState{ hotkeyId, keys };
}

static void EndHoldHotkey(const Config& cfg, bool enableHotkeyDebug) {
    if (enableHotkeyDebug) {
        Log("[Hotkey] HOLD RELEASE: " + s_activeHoldHotkey->hotkeyId + " -> " + cfg.defaultMode);
    }

    s_activeHoldHotkey.reset();
    if (!cfg.defaultMode.empty()) {
        SwitchToMode(cfg.defaultMode, "hotkey (hold release)");
    }
}

// Ends the active hold hotkey once one of its keys is up. releasedVk is the key this event releases, or 0.
static void ReleaseBrokenHoldHotkey(DWORD releasedVk, const Config& cfg, bool enableHotkeyDebug) {
    if (!s_activeHoldHotkey.has_value()) return;

    const ActiveHoldHotkeyState activeHold = *s_activeHoldHotkey;
    if (std::all_of(activeHold.keys.begin(), activeHold.keys.end(), [&](DWORD key) { return IsHotkeyKeyHeld(key, releasedVk); })) {
        return;
    }

    EndHoldHotkey(cfg, enableHotkeyDebug);
}

static bool IsModifierVk(DWORD vk) {
    return vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL || vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT ||
           vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU || vk == VK_LWIN || vk == VK_RWIN;
}

static bool MatchesHotkeyMainKeyEvent(const std::vector<DWORD>& keys, DWORD vk) {
    if (keys.empty()) return false;
    const DWORD mainKey = keys.back();
    if (mainKey == vk) return true;
    if (mainKey == VK_CONTROL || mainKey == VK_LCONTROL || mainKey == VK_RCONTROL) {
        return vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL;
    }
    if (mainKey == VK_SHIFT || mainKey == VK_LSHIFT || mainKey == VK_RSHIFT) {
        return vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT;
    }
    if (mainKey == VK_MENU || mainKey == VK_LMENU || mainKey == VK_RMENU) {
        return vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU;
    }
    return false;
}

static bool IsToolscreenRoutingKey(DWORD vk) {
    if (vk > 0xFF) {
        std::lock_guard<std::mutex> lock(g_hotkeyMainKeysMutex);
        return g_hotkeyMainKeys.contains(vk);
    }

    struct CachedRoutingKeys {
        uint64_t configVersion = ~uint64_t{ 0 };
        std::array<uint8_t, 256> keys{};
    };
    static thread_local CachedRoutingKeys cache;

    const uint64_t version = g_configSnapshotVersion.load(std::memory_order_acquire);
    if (cache.configVersion != version) {
        cache.keys.fill(0);
        if (const auto cfg = GetInputConfigSnapshotCachedForThread()) {
            const auto addKey = [&](DWORD key) {
                if (key <= 0xFF) cache.keys[key] = 1;
            };
            const auto addMainKey = [&](const std::vector<DWORD>& keys) {
                if (keys.empty()) return;
                const DWORD mainKey = keys.back();
                addKey(mainKey);
                if (mainKey == VK_CONTROL || mainKey == VK_LCONTROL || mainKey == VK_RCONTROL) {
                    addKey(VK_CONTROL);
                    addKey(VK_LCONTROL);
                    addKey(VK_RCONTROL);
                } else if (mainKey == VK_SHIFT || mainKey == VK_LSHIFT || mainKey == VK_RSHIFT) {
                    addKey(VK_SHIFT);
                    addKey(VK_LSHIFT);
                    addKey(VK_RSHIFT);
                } else if (mainKey == VK_MENU || mainKey == VK_LMENU || mainKey == VK_RMENU) {
                    addKey(VK_MENU);
                    addKey(VK_LMENU);
                    addKey(VK_RMENU);
                }
            };

            for (const auto& hotkey : cfg->hotkeys) {
                addMainKey(hotkey.keys);
                for (const auto& alt : hotkey.altSecondaryModes) addMainKey(alt.keys);
            }
            for (const auto& hotkey : cfg->sensitivityHotkeys) addMainKey(hotkey.keys);
            addMainKey(cfg->guiHotkey);
            addMainKey(cfg->borderlessHotkey);
            addMainKey(cfg->imageOverlaysHotkey);
            addMainKey(cfg->windowOverlaysHotkey);
            addMainKey(cfg->ninjabrainOverlayHotkey);
            addMainKey(cfg->keyRebinds.toggleHotkey);
            addKey(VK_ESCAPE);

            if (cfg->keyRebinds.enabled) {
                for (const auto& rebind : cfg->keyRebinds.rebinds) {
                    if (!rebind.enabled || rebind.fromKey == 0) continue;
                    addKey(rebind.fromKey);
                    if (rebind.fromKey == VK_CONTROL || rebind.fromKey == VK_LCONTROL || rebind.fromKey == VK_RCONTROL) {
                        addKey(VK_CONTROL);
                        addKey(VK_LCONTROL);
                        addKey(VK_RCONTROL);
                    } else if (rebind.fromKey == VK_SHIFT || rebind.fromKey == VK_LSHIFT || rebind.fromKey == VK_RSHIFT) {
                        addKey(VK_SHIFT);
                        addKey(VK_LSHIFT);
                        addKey(VK_RSHIFT);
                    } else if (rebind.fromKey == VK_MENU || rebind.fromKey == VK_LMENU || rebind.fromKey == VK_RMENU) {
                        addKey(VK_MENU);
                        addKey(VK_LMENU);
                        addKey(VK_RMENU);
                    }
                }
            }
        }
        cache.configVersion = version;
    }

    return cache.keys[vk] != 0;
}

static bool IsAltVk(DWORD vk) {
    return vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU;
}

static bool IsTabVk(DWORD vk) {
    return vk == VK_TAB;
}

static bool IsShiftVk(DWORD vk) {
    return vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT;
}

static bool IsPhysicalShiftKeyDown(DWORD vk) {
    if (vk == 0) {
        return false;
    }

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
    if (const auto overrideIt = s_physicalModifierDownOverridesForTests.find(vk);
        overrideIt != s_physicalModifierDownOverridesForTests.end()) {
        return overrideIt->second;
    }
#endif

    return (GetLogicalAsyncKeyState(vk) & 0x8000) != 0 || IsKeyCurrentlyLowLevelSuppressed(vk);
}

// The key-up of a hold hotkey released in another window never arrives here, and GetKeyState can still report it down.
static void ReleaseHoldHotkeyLetGoInBackground(const Config& cfg) {
    if (s_activeHoldHotkey && !std::all_of(s_activeHoldHotkey->keys.begin(), s_activeHoldHotkey->keys.end(), IsPhysicalShiftKeyDown)) {
        EndHoldHotkey(cfg, cfg.debug.showHotkeyDebug);
    }
}

static bool IsAltCurrentlyDown() {
    return (GetAsyncKeyState(VK_MENU) & 0x8000) != 0 || (GetAsyncKeyState(VK_LMENU) & 0x8000) != 0 ||
           (GetAsyncKeyState(VK_RMENU) & 0x8000) != 0;
}

static bool IsTabCurrentlyDown() {
    return (GetAsyncKeyState(VK_TAB) & 0x8000) != 0;
}

static void UpdateSystemAltTabPassthroughState() {
    if (!s_systemAltTabPassthroughActive) return;

    if (IsAltCurrentlyDown() || IsTabCurrentlyDown()) {
        return;
    }

    s_systemAltTabPassthroughActive = false;
}

static bool DoesSubclassedWindowOwnForegroundInput() {
    const HWND targetHwnd = g_subclassedHwnd.load(std::memory_order_acquire);
    return IsWindowInForegroundTree(targetHwnd);
}

static bool IsShiftCurrentlyDown() {
    return (GetKeyState(VK_SHIFT) & 0x8000) != 0;
}

static bool IsCapsLockCurrentlyOn() {
    return (GetKeyState(VK_CAPITAL) & 0x0001) != 0;
}

static bool IsShiftDownForIncomingEvent(DWORD incomingVk, DWORD incomingRawVk, bool isKeyDown) {
    if (IsShiftVk(incomingVk) || incomingRawVk == VK_SHIFT) {
        return isKeyDown;
    }
    return IsShiftCurrentlyDown();
}

static bool HasShiftLayerOutputVk(const KeyRebind& rebind) {
    return rebind.shiftLayerEnabled && !rebind.shiftLayerOutputDisabled && rebind.shiftLayerOutputVK != 0;
}

static bool HasShiftLayerOutputUnicode(const KeyRebind& rebind) {
    return rebind.shiftLayerEnabled && !rebind.shiftLayerOutputDisabled && rebind.shiftLayerOutputUnicode != 0;
}

static bool HasBaseOutputUnicode(const KeyRebind& rebind) {
    return rebind.useCustomOutput && rebind.customOutputUnicode != 0;
}

static bool HasShiftLayerOutputOverride(const KeyRebind& rebind) {
    return IsShiftLayerTypedOutputDisabled(rebind) || HasShiftLayerOutputVk(rebind) || HasShiftLayerOutputUnicode(rebind);
}

static bool IsSplitRebindTextMode(const KeyRebind& rebind) {
    if (rebind.triggerOutputDisabled) return true;
    if (rebind.baseOutputDisabled) return true;
    if (rebind.shiftLayerOutputDisabled) return true;
    if (rebind.customOutputUnicode != 0) return true;
    if (rebind.baseOutputShifted) return true;
    if (rebind.shiftLayerUsesCapsLock) return true;
    if (HasShiftLayerOutputOverride(rebind)) return true;

    DWORD baseTextVk = (rebind.useCustomOutput && rebind.customOutputVK != 0) ? rebind.customOutputVK : rebind.fromKey;
    if (baseTextVk == 0) baseTextVk = rebind.fromKey;

    DWORD triggerVk = rebind.toKey;
    if (triggerVk == 0) triggerVk = rebind.fromKey;

    return baseTextVk != triggerVk;
}

static bool ShouldIgnoreCapsLockForRebindText(const KeyRebind& rebind) {
    return IsSplitRebindTextMode(rebind);
}

static bool IsShiftLayerActive(const KeyRebind& rebind, bool shiftDown, bool capsLockOn) {
    if (!HasShiftLayerOutputOverride(rebind)) return false;
    if (shiftDown) return true;
    return rebind.shiftLayerUsesCapsLock && capsLockOn;
}

static bool IsShiftLayerActiveForRebind(const KeyRebind& rebind, DWORD incomingVk, DWORD incomingRawVk, bool isKeyDown) {
    return IsShiftLayerActive(rebind, IsShiftDownForIncomingEvent(incomingVk, incomingRawVk, isKeyDown), IsCapsLockCurrentlyOn());
}

static DWORD ResolveEffectiveCustomOutputVk(const KeyRebind& rebind, bool shiftLayerActive) {
    if (shiftLayerActive && IsShiftLayerTypedOutputDisabled(rebind)) {
        return 0;
    }
    if (!shiftLayerActive && IsBaseTypedOutputDisabled(rebind)) {
        return 0;
    }
    if (shiftLayerActive && HasShiftLayerOutputUnicode(rebind)) {
        return 0;
    }
    if (!shiftLayerActive && HasBaseOutputUnicode(rebind)) {
        return 0;
    }
    if (shiftLayerActive && HasShiftLayerOutputVk(rebind)) {
        return rebind.shiftLayerOutputVK;
    }
    if (rebind.useCustomOutput && rebind.customOutputVK != 0) {
        return rebind.customOutputVK;
    }
    return 0;
}

// The key the game gets pressed, or 0. What the rebind types does not count, unless that is a key without a character.
static DWORD ResolveRebindTriggerVk(const KeyRebind& rebind, bool shiftLayerActive) {
    if (IsConsumeOnlyKeyRebind(rebind)) { return 0; }
    const DWORD customOutputVk = ResolveEffectiveCustomOutputVk(rebind, shiftLayerActive);
    if (customOutputVk != 0 && IsNonCharKeyVk(customOutputVk)) { return customOutputVk; }
    return IsTriggerOutputDisabled(rebind) ? 0 : rebind.toKey;
}

static DWORD ResolveModifierVkFromScanCode(UINT scanCodeWithFlags) {
    const UINT scanLow = (scanCodeWithFlags & 0xFF);
    if (scanLow == 0) return 0;

    static thread_local std::unordered_map<UINT, DWORD> s_scanCodeToModifierVk;

    DWORD mappedVk = 0;
    auto it = s_scanCodeToModifierVk.find(scanCodeWithFlags);
    if (it != s_scanCodeToModifierVk.end()) {
        mappedVk = it->second;
    } else {
        mappedVk = static_cast<DWORD>(::MapVirtualKeyW(scanCodeWithFlags, MAPVK_VSC_TO_VK_EX));
        if (mappedVk == 0 && (scanCodeWithFlags & 0xFF00) != 0) {
            mappedVk = static_cast<DWORD>(::MapVirtualKeyW(scanLow, MAPVK_VSC_TO_VK_EX));
        }
        if (mappedVk != 0) {
            mappedVk = NormalizeModifierVkFromConfig(mappedVk, scanCodeWithFlags);
        }
        if (!IsModifierVk(mappedVk)) {
            mappedVk = 0;
        }
        s_scanCodeToModifierVk.emplace(scanCodeWithFlags, mappedVk);
    }

    return mappedVk;
}

static bool IsModifierScanCode(UINT scanCodeWithFlags) {
    return ResolveModifierVkFromScanCode(scanCodeWithFlags) != 0;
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

bool IsSdlGameSizingWindow();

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

static HCURSOR s_forcedCursorCached = nullptr;
static uint64_t s_forcedCursorCachedConfigVersion = UINT64_MAX;
static std::string s_forcedCursorCachedGameState;

static HCURSOR ResolveForcedVisibleGuiCursor(const std::string& gameState) {
    const uint64_t version = g_configSnapshotVersion.load(std::memory_order_acquire);
    if (s_forcedCursorCached && version == s_forcedCursorCachedConfigVersion &&
        gameState == s_forcedCursorCachedGameState) {
        return s_forcedCursorCached;
    }
    static HCURSOR s_arrowCursor = LoadCursorW(NULL, IDC_ARROW);
    const CursorTextures::CursorData* cursorData = CursorTextures::GetSelectedCursor(gameState, 64);
    HCURSOR resolved = (cursorData && cursorData->hCursor) ? cursorData->hCursor : s_arrowCursor;
    s_forcedCursorCached = resolved;
    s_forcedCursorCachedConfigVersion = version;
    s_forcedCursorCachedGameState = gameState;
    return resolved;
}

static std::string CurrentGameStateForCursor() {
    return GetPublishedGameState();
}

static bool IsCursorHiddenBySdlGame() {
    static const auto cursorVisible = [] {
        const HMODULE sdl = GetModuleHandleW(L"SDL3.dll");
        return sdl ? reinterpret_cast<bool (*)()>(GetProcAddress(sdl, "SDL_CursorVisible")) : nullptr;
    }();
    return cursorVisible && !cursorVisible();
}

InputHandlerResult HandleSetCursor(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam, const std::string& gameState) {
    if (uMsg != WM_SETCURSOR) { return { false, 0 }; }
    PROFILE_SCOPE("HandleSetCursor");

    if (g_showGui.load() && g_forceVisibleCursorWhileGuiOpen.load(std::memory_order_acquire) &&
        g_gameVersion >= GameVersion(1, 13, 0)) {
        EnsureSystemCursorVisible();
        SetCursor(ResolveForcedVisibleGuiCursor(gameState));
        return { true, true };
    }

    // Only the client area belongs to the game. Over the title bar and borders, let
    // DefWindowProc pick the arrow or resize cursor, the same as GLFW and SDL do.
    if (LOWORD(lParam) != HTCLIENT) { return { false, 0 }; }

    const bool isModern = g_gameVersion >= GameVersion(1, 13, 0);
    const bool cursorShouldHide = isModern ? g_nativeCursorGrabbed.load(std::memory_order_acquire) : !IsCursorVisible();
    if (cursorShouldHide && !g_showGui.load()) {
        SetCursor(NULL);
        return { true, true };
    }

    // Minecraft 26.4 hides the cursor in menus after keyboard navigation. SDL keeps it hidden.
    if (!g_showGui.load() && IsCursorHiddenBySdlGame()) { return { false, 0 }; }

    if (isModern) { EnsureSystemCursorVisible(); }

    const CursorTextures::CursorData* cursorData = CursorTextures::GetSelectedCursor(gameState, 64);
    if (cursorData && cursorData->hCursor) {
        SetCursor(cursorData->hCursor);
        return { true, true };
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

InputHandlerResult HandleImGuiInput(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    PROFILE_SCOPE("HandleImGuiInput");

    if (!g_showGui.load()) { return { false, 0 }; }

    // Never call ImGui from this thread.
    // Instead, enqueue the message for the render thread (which owns the ImGui context).
    ImGuiInputQueue_EnqueueWin32Message(hWnd, uMsg, wParam, lParam);
    return { false, 0 };
}

static InputHandlerResult ApplySettingsGuiToggle(HWND hWnd, bool isEscape) {
    if (isEscape && !g_showGui.load()) { return { false, 0 }; }
    // The keys pressed for a new hotkey or rebind can contain the GUI hotkey.
    if (!isEscape && g_showGui.load() && (IsHotkeyBindingActive() || IsRebindCaptureActive())) { return { false, 0 }; }

    const auto now = std::chrono::steady_clock::now();
    const int64_t nowMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            now.time_since_epoch())
            .count();
    const int64_t lastMs =
        g_lastGuiToggleTimeMs.load(std::memory_order_relaxed);
    if (nowMs - lastMs < 200) {
        return { true, 1 };
    }
    g_lastGuiToggleTimeMs.store(nowMs, std::memory_order_relaxed);

    if (!IsRenderBackendReady()) {
        Log("GUI toggle ignored - renderer has not observed a game frame yet");
        return { true, 1 };
    }

    bool isClosing = g_showGui.load();
    if (isEscape && g_imguiAnyItemActive.load(std::memory_order_acquire)) {
        isClosing = false;
    }
    if (isEscape && IsHotkeyBindingActive()) { isClosing = false; }
    if (isEscape && IsRebindBindingActive()) { isClosing = false; }
    if (isEscape && IsMirrorColorPickerPopupActive()) { isClosing = false; }

    if (isClosing) {
        CloseSettingsGuiWindow();
    } else if (!isEscape) {
        g_showGui = true;
        ReleaseRebindOutputs(hWnd);
        InvalidateImGuiCache();
        const bool wasCursorVisible = IsCursorVisible();
        // Closing the settings confines a grabbed cursor, but not one that a menu of the game hides.
        g_wasCursorVisible = IsGameCursorFree();
        g_forceVisibleCursorWhileGuiOpen.store(
            false, std::memory_order_release);
        g_guiNeedsRecenter = true;
        if (!ApplyConfineCursorToGameWindow()) {
            ClipCursor(NULL);
        }
        if (!wasCursorVisible &&
            g_gameVersion >= GameVersion(1, 13, 0)) {
            g_forceVisibleCursorWhileGuiOpen.store(
                true, std::memory_order_release);
            EnsureSystemCursorVisible();
            SetCursor(
                ResolveForcedVisibleGuiCursor(
                    CurrentGameStateForCursor()));
        }

        g_configurePromptDismissedThisSession.store(
            true, std::memory_order_release);
        if (!g_toolscreenPath.empty()) {
            const std::wstring flagPath =
                g_toolscreenPath + L"\\has_opened";
            const HANDLE file = CreateFileW(
                flagPath.c_str(), GENERIC_WRITE, 0, NULL, OPEN_ALWAYS,
                FILE_ATTRIBUTE_NORMAL, NULL);
            if (file != INVALID_HANDLE_VALUE) { CloseHandle(file); }
        }
    }
    return { true, 1 };
}

void ToggleSettingsGuiFromRenderer(HWND hWnd) {
    s_guiHotkeyPolledTick.store(GetTickCount(), std::memory_order_release);
    (void)ApplySettingsGuiToggle(hWnd, false);
}

bool ConsumeVulkanGuiHotkeyPress() {
    return s_vulkanGuiHotkeyPending.exchange(
        false, std::memory_order_acq_rel);
}

bool ConsumeGuiHotkeyHandledByWindow() { return s_guiHotkeyHandledByWindow.exchange(false, std::memory_order_acq_rel); }

// Whether the renderer's poll already toggled the GUI for a press made at eventTime. Vulkan can deliver it much later.
static bool ConsumePolledGuiHotkeyPress(DWORD eventTime) {
    const DWORD polledTick = s_guiHotkeyPolledTick.exchange(0, std::memory_order_acq_rel);
    constexpr DWORD kMaxDelayMs = 10000;
    return polledTick != 0 && static_cast<DWORD>(polledTick - eventTime) <= kMaxDelayMs;
}

InputHandlerResult HandleGuiToggle(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    switch (uMsg) {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
    case WM_XBUTTONDOWN:
        break;
    default:
        return { false, 0 };
    }
    PROFILE_SCOPE("HandleGuiToggle");

    ScopedExactKeyboardMessageState scopedKeyboardMessageState(uMsg, wParam, lParam);

    const bool isAutoRepeatKeyDown = IsTrackedExactAutoRepeatKeyDown(uMsg, wParam, lParam);

    DWORD vkCode = 0;
    bool isEscape = false;
    switch (uMsg) {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN: {
        isEscape = (wParam == VK_ESCAPE);
        vkCode = ResolveEffectiveKeyboardVkForMessage(uMsg, wParam, lParam);
        break;
    }
    case WM_LBUTTONDOWN:
        vkCode = VK_LBUTTON;
        break;
    case WM_RBUTTONDOWN:
        vkCode = VK_RBUTTON;
        break;
    case WM_MBUTTONDOWN:
        vkCode = VK_MBUTTON;
        break;
    case WM_XBUTTONDOWN: {
        WORD xButton = GET_XBUTTON_WPARAM(wParam);
        vkCode = (xButton == XBUTTON1) ? VK_XBUTTON1 : VK_XBUTTON2;
        break;
    }
    default:
        return { false, 0 };
    }

    if (!isEscape && !MatchesPhysicalGuiHotkey(vkCode, s_isGuiHotkeyPress ? 0 : s_bestMatchKeyCount)) { return { false, 0 }; }

    if (!isEscape && ShouldMaskWindowsKeyForHotkey(g_config.guiHotkey, true, isAutoRepeatKeyDown)) {
        (void)SendMenuMaskKeyTap();
    }

    if (!isEscape && ConsumePolledGuiHotkeyPress(GetInputEventTime())) {
        if (!isAutoRepeatKeyDown) { MarkHotkeyPressBlocked(vkCode); }
        return { true, 1 };
    }

    if (g_showGui.load(std::memory_order_acquire) && !isEscape) {
        switch (uMsg) {
        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN:
        case WM_MBUTTONDOWN:
        case WM_XBUTTONDOWN:
            return { false, 0 };
        default:
            break;
        }
    }

    const InputHandlerResult result = ApplySettingsGuiToggle(hWnd, isEscape);
    if (result.consumed) {
        if (!isAutoRepeatKeyDown) { MarkHotkeyPressBlocked(vkCode); }
        if (!isEscape) {
            s_vulkanGuiHotkeyPending.store(false, std::memory_order_release);
            s_guiHotkeyHandledByWindow.store(true, std::memory_order_release);
        }
    }
    return result;
}

// While the user types into a settings text field, keys are text. F keys type nothing, so they still toggle.
static bool IsTypingIntoSettings(UINT uMsg, WPARAM wParam) {
    if (uMsg != WM_KEYDOWN && uMsg != WM_SYSKEYDOWN) return false;
    if (wParam >= VK_F1 && wParam <= VK_F24) return false;
    return g_showGui.load(std::memory_order_acquire) && g_imguiWantTextInput.load(std::memory_order_acquire);
}

InputHandlerResult HandleBorderlessToggle(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    switch (uMsg) {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
    case WM_XBUTTONDOWN:
        break;
    default:
        return { false, 0 };
    }
    PROFILE_SCOPE("HandleBorderlessToggle");

    ScopedExactKeyboardMessageState scopedKeyboardMessageState(uMsg, wParam, lParam);

    const bool isAutoRepeatKeyDown = IsTrackedExactAutoRepeatKeyDown(uMsg, wParam, lParam);

    if (g_showGui.load(std::memory_order_acquire)) { return { false, 0 }; }

    if (g_config.borderlessHotkey.empty()) { return { false, 0 }; }

    if (IsHotkeyBindingActive() || IsRebindBindingActive()) { return { false, 0 }; }

    DWORD vkCode = 0;
    switch (uMsg) {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN: {
        vkCode = ResolveEffectiveKeyboardVkForMessage(uMsg, wParam, lParam);
        break;
    }
    case WM_LBUTTONDOWN:
        vkCode = VK_LBUTTON;
        break;
    case WM_RBUTTONDOWN:
        vkCode = VK_RBUTTON;
        break;
    case WM_MBUTTONDOWN:
        vkCode = VK_MBUTTON;
        break;
    case WM_XBUTTONDOWN: {
        WORD xButton = GET_XBUTTON_WPARAM(wParam);
        vkCode = (xButton == XBUTTON1) ? VK_XBUTTON1 : VK_XBUTTON2;
        break;
    }
    default:
        return { false, 0 };
    }

    if (!MatchesHotkeyMainKeyEvent(g_config.borderlessHotkey, vkCode) ||
        !CheckHotkeyMatch(g_config.borderlessHotkey, vkCode, {}, false, s_bestMatchKeyCount)) { return { false, 0 }; }

    if (ShouldMaskWindowsKeyForHotkey(g_config.borderlessHotkey, true, isAutoRepeatKeyDown)) {
        (void)SendMenuMaskKeyTap();
    }

    if (!isAutoRepeatKeyDown) { MarkHotkeyPressBlocked(vkCode); }

    static std::atomic<int64_t> s_lastToggleMs{ 0 };
    auto now = std::chrono::steady_clock::now();
    int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
    int64_t lastMs = s_lastToggleMs.load(std::memory_order_relaxed);
    if (nowMs - lastMs < 250) { return { true, 1 }; }
    s_lastToggleMs.store(nowMs, std::memory_order_relaxed);

    ToggleBorderlessWindowedFullscreen(hWnd);
    return { true, 1 };
}

InputHandlerResult HandleImageOverlaysToggle(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    switch (uMsg) {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
    case WM_XBUTTONDOWN:
        break;
    default:
        return { false, 0 };
    }
    PROFILE_SCOPE("HandleImageOverlaysToggle");

    ScopedExactKeyboardMessageState scopedKeyboardMessageState(uMsg, wParam, lParam);

    const bool isAutoRepeatKeyDown = IsTrackedExactAutoRepeatKeyDown(uMsg, wParam, lParam);

    if (g_config.imageOverlaysHotkey.empty()) { return { false, 0 }; }

    if (IsHotkeyBindingActive() || IsRebindBindingActive() || IsTypingIntoSettings(uMsg, wParam)) { return { false, 0 }; }

    DWORD vkCode = 0;
    switch (uMsg) {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN: {
        vkCode = ResolveEffectiveKeyboardVkForMessage(uMsg, wParam, lParam);
        break;
    }
    case WM_LBUTTONDOWN:
        vkCode = VK_LBUTTON;
        break;
    case WM_RBUTTONDOWN:
        vkCode = VK_RBUTTON;
        break;
    case WM_MBUTTONDOWN:
        vkCode = VK_MBUTTON;
        break;
    case WM_XBUTTONDOWN: {
        WORD xButton = GET_XBUTTON_WPARAM(wParam);
        vkCode = (xButton == XBUTTON1) ? VK_XBUTTON1 : VK_XBUTTON2;
        break;
    }
    default:
        return { false, 0 };
    }

    if (!MatchesHotkeyMainKeyEvent(g_config.imageOverlaysHotkey, vkCode) ||
        !CheckHotkeyMatch(g_config.imageOverlaysHotkey, vkCode, {}, false, s_bestMatchKeyCount)) { return { false, 0 }; }

    if (ShouldMaskWindowsKeyForHotkey(g_config.imageOverlaysHotkey, true, isAutoRepeatKeyDown)) {
        (void)SendMenuMaskKeyTap();
    }

    if (!isAutoRepeatKeyDown) { MarkHotkeyPressBlocked(vkCode); }

    static std::atomic<int64_t> s_lastToggleMs{ 0 };
    auto now = std::chrono::steady_clock::now();
    int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
    int64_t lastMs = s_lastToggleMs.load(std::memory_order_relaxed);
    if (nowMs - lastMs < 250) { return { true, 1 }; }
    s_lastToggleMs.store(nowMs, std::memory_order_relaxed);

    bool newVisible = !g_imageOverlaysVisible.load(std::memory_order_acquire);
    g_imageOverlaysVisible.store(newVisible, std::memory_order_release);

    return { true, 1 };
}

InputHandlerResult HandleWindowOverlaysToggle(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    switch (uMsg) {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
    case WM_XBUTTONDOWN:
        break;
    default:
        return { false, 0 };
    }
    PROFILE_SCOPE("HandleWindowOverlaysToggle");

    ScopedExactKeyboardMessageState scopedKeyboardMessageState(uMsg, wParam, lParam);

    const bool isAutoRepeatKeyDown = IsTrackedExactAutoRepeatKeyDown(uMsg, wParam, lParam);

    if (g_config.windowOverlaysHotkey.empty()) { return { false, 0 }; }

    if (IsHotkeyBindingActive() || IsRebindBindingActive() || IsTypingIntoSettings(uMsg, wParam)) { return { false, 0 }; }

    DWORD vkCode = 0;
    switch (uMsg) {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN: {
        vkCode = ResolveEffectiveKeyboardVkForMessage(uMsg, wParam, lParam);
        break;
    }
    case WM_LBUTTONDOWN:
        vkCode = VK_LBUTTON;
        break;
    case WM_RBUTTONDOWN:
        vkCode = VK_RBUTTON;
        break;
    case WM_MBUTTONDOWN:
        vkCode = VK_MBUTTON;
        break;
    case WM_XBUTTONDOWN: {
        WORD xButton = GET_XBUTTON_WPARAM(wParam);
        vkCode = (xButton == XBUTTON1) ? VK_XBUTTON1 : VK_XBUTTON2;
        break;
    }
    default:
        return { false, 0 };
    }

    if (!MatchesHotkeyMainKeyEvent(g_config.windowOverlaysHotkey, vkCode) ||
        !CheckHotkeyMatch(g_config.windowOverlaysHotkey, vkCode, {}, false, s_bestMatchKeyCount)) { return { false, 0 }; }

    if (ShouldMaskWindowsKeyForHotkey(g_config.windowOverlaysHotkey, true, isAutoRepeatKeyDown)) {
        (void)SendMenuMaskKeyTap();
    }

    if (!isAutoRepeatKeyDown) { MarkHotkeyPressBlocked(vkCode); }

    static std::atomic<int64_t> s_lastToggleMs{ 0 };
    auto now = std::chrono::steady_clock::now();
    int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
    int64_t lastMs = s_lastToggleMs.load(std::memory_order_relaxed);
    if (nowMs - lastMs < 250) { return { true, 1 }; }
    s_lastToggleMs.store(nowMs, std::memory_order_relaxed);

    bool newVisible = !g_windowOverlaysVisible.load(std::memory_order_acquire);
    g_windowOverlaysVisible.store(newVisible, std::memory_order_release);

    if (!newVisible) {
        UnfocusWindowOverlay();
    }

    return { true, 1 };
}

InputHandlerResult HandleNinjabrainOverlayToggle(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    switch (uMsg) {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
    case WM_XBUTTONDOWN:
        break;
    default:
        return { false, 0 };
    }
    PROFILE_SCOPE("HandleNinjabrainOverlayToggle");

    ScopedExactKeyboardMessageState scopedKeyboardMessageState(uMsg, wParam, lParam);

    const bool isAutoRepeatKeyDown = IsTrackedExactAutoRepeatKeyDown(uMsg, wParam, lParam);

    if (g_config.ninjabrainOverlayHotkey.empty()) { return { false, 0 }; }

    if (IsHotkeyBindingActive() || IsRebindBindingActive() || IsTypingIntoSettings(uMsg, wParam)) { return { false, 0 }; }

    DWORD vkCode = 0;
    switch (uMsg) {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN: {
        vkCode = ResolveEffectiveKeyboardVkForMessage(uMsg, wParam, lParam);
        break;
    }
    case WM_LBUTTONDOWN:
        vkCode = VK_LBUTTON;
        break;
    case WM_RBUTTONDOWN:
        vkCode = VK_RBUTTON;
        break;
    case WM_MBUTTONDOWN:
        vkCode = VK_MBUTTON;
        break;
    case WM_XBUTTONDOWN: {
        WORD xButton = GET_XBUTTON_WPARAM(wParam);
        vkCode = (xButton == XBUTTON1) ? VK_XBUTTON1 : VK_XBUTTON2;
        break;
    }
    default:
        return { false, 0 };
    }

    if (!MatchesHotkeyMainKeyEvent(g_config.ninjabrainOverlayHotkey, vkCode) ||
        !CheckHotkeyMatch(g_config.ninjabrainOverlayHotkey, vkCode, {}, false, s_bestMatchKeyCount)) { return { false, 0 }; }

    if (ShouldMaskWindowsKeyForHotkey(g_config.ninjabrainOverlayHotkey, true, isAutoRepeatKeyDown)) {
        (void)SendMenuMaskKeyTap();
    }

    if (!isAutoRepeatKeyDown) { MarkHotkeyPressBlocked(vkCode); }

    static std::atomic<int64_t> s_lastToggleMs{ 0 };
    auto now = std::chrono::steady_clock::now();
    int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
    int64_t lastMs = s_lastToggleMs.load(std::memory_order_relaxed);
    if (nowMs - lastMs < 250) { return { true, 1 }; }
    s_lastToggleMs.store(nowMs, std::memory_order_relaxed);

    bool newVisible = !g_ninjabrainOverlayVisible.load(std::memory_order_acquire);
    g_ninjabrainOverlayVisible.store(newVisible, std::memory_order_release);

    return { true, 1 };
}

InputHandlerResult HandleKeyRebindsToggle(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    switch (uMsg) {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
    case WM_XBUTTONDOWN:
        break;
    default:
        return { false, 0 };
    }
    PROFILE_SCOPE("HandleKeyRebindsToggle");

    ScopedExactKeyboardMessageState scopedKeyboardMessageState(uMsg, wParam, lParam);

    const bool isAutoRepeatKeyDown = IsTrackedExactAutoRepeatKeyDown(uMsg, wParam, lParam);

    if (g_config.keyRebinds.toggleHotkey.empty()) { return { false, 0 }; }

    if (IsHotkeyBindingActive() || IsRebindBindingActive() || IsTypingIntoSettings(uMsg, wParam)) { return { false, 0 }; }

    DWORD vkCode = 0;
    switch (uMsg) {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN: {
        vkCode = ResolveEffectiveKeyboardVkForMessage(uMsg, wParam, lParam);
        break;
    }
    case WM_LBUTTONDOWN:
        vkCode = VK_LBUTTON;
        break;
    case WM_RBUTTONDOWN:
        vkCode = VK_RBUTTON;
        break;
    case WM_MBUTTONDOWN:
        vkCode = VK_MBUTTON;
        break;
    case WM_XBUTTONDOWN: {
        WORD xButton = GET_XBUTTON_WPARAM(wParam);
        vkCode = (xButton == XBUTTON1) ? VK_XBUTTON1 : VK_XBUTTON2;
        break;
    }
    default:
        return { false, 0 };
    }

    if (!MatchesHotkeyMainKeyEvent(g_config.keyRebinds.toggleHotkey, vkCode) ||
        !CheckHotkeyMatch(g_config.keyRebinds.toggleHotkey, vkCode, {}, false, s_bestMatchKeyCount)) { return { false, 0 }; }

    if (ShouldMaskWindowsKeyForHotkey(g_config.keyRebinds.toggleHotkey, true, isAutoRepeatKeyDown)) {
        (void)SendMenuMaskKeyTap();
    }

    if (!isAutoRepeatKeyDown) { MarkHotkeyPressBlocked(vkCode); }

    static std::atomic<int64_t> s_lastToggleMs{ 0 };
    auto now = std::chrono::steady_clock::now();
    int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
    int64_t lastMs = s_lastToggleMs.load(std::memory_order_relaxed);
    if (nowMs - lastMs < 250) { return { true, 1 }; }
    s_lastToggleMs.store(nowMs, std::memory_order_relaxed);

    const bool wasEnabled = g_config.keyRebinds.enabled;
    if (wasEnabled) {
        ReleaseRebindOutputs(hWnd);
    }

    g_config.keyRebinds.enabled = !wasEnabled;
    g_configIsDirty = true;
    RequestDeferredConfigSave();

    if (!wasEnabled) {
        ReleaseHeldPassthroughRebindSources(hWnd);
    }

    {
        std::lock_guard<std::mutex> hotkeyLock(g_hotkeyMainKeysMutex);
        RebuildHotkeyMainKeys_Internal();
    }

    PublishGuiConfigSnapshot();

    (void)hWnd;
    return { true, 1 };
}

// The release of a key or button pressed before a window overlay took the input. Ends its hold hotkey and its rebind.
// Returns true if the rebind took the release, so the game must not get it.
static bool ReleaseInputHeldBeforeOverlayFocus(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam, DWORD vkCode, uint64_t sourceId) {
    if (const auto cfg = GetInputConfigSnapshotCachedForThread()) { ReleaseBrokenHoldHotkey(vkCode, *cfg, false); }
    return FindHeldKeyRebind(sourceId, false) && HandleKeyRebinding(hWnd, uMsg, wParam, lParam).consumed;
}

InputHandlerResult HandleWindowOverlayKeyboard(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    const bool isChar = uMsg == WM_CHAR || uMsg == WM_DEADCHAR || uMsg == WM_SYSCHAR || uMsg == WM_SYSDEADCHAR;
    const bool isKeyUp = uMsg == WM_KEYUP || uMsg == WM_SYSKEYUP;
    if (uMsg != WM_KEYDOWN && uMsg != WM_SYSKEYDOWN && !isKeyUp && !isChar) { return { false, 0 }; }
    PROFILE_SCOPE("HandleWindowOverlayKeyboard");

    if (!g_windowOverlaysVisible.load(std::memory_order_acquire)) { return { false, 0 }; }

    bool isOverlayInteractionActive = IsWindowOverlayFocused();

    if (!isOverlayInteractionActive) { return { false, 0 }; }

    // Never query ImGui from this thread. Use state published by render thread.
    bool imguiWantsKeyboard = g_showGui.load() && g_imguiWantCaptureKeyboard.load(std::memory_order_acquire);

    if (!imguiWantsKeyboard) {
        // The overlay's own window makes the characters out of the forwarded keys.
        if (isChar) { return { true, 1 }; }
        if (ForwardKeyboardToWindowOverlay(uMsg, wParam, lParam)) {
            // Also release the key in the game so a key held before the overlay took focus does not stick.
            if (isKeyUp) {
                const DWORD vkCode = ResolveEffectiveKeyboardVkForMessage(uMsg, wParam, lParam);
                const uint64_t sourceId = BuildSyntheticRebindOutputSourceId(static_cast<DWORD>(wParam), lParam, false);
                if (!ReleaseInputHeldBeforeOverlayFocus(hWnd, uMsg, wParam, lParam, vkCode, sourceId)) {
                    CallGameWindowProc(g_originalWndProc, hWnd, uMsg, wParam, lParam);
                }
            }
            return { true, 1 };
        }
    }
    return { false, 0 };
}

// Mouse buttons whose press was not blocked by the GUI (L, R, M, X1, X2). Only these get their release
// forwarded to the game while the GUI is open, so clicks made inside the GUI never reach the game unpaired.
static bool s_mouseButtonDownReachedGame[5] = {};

static int GuiBlockingMouseButtonIndex(UINT uMsg, WPARAM wParam) {
    switch (uMsg) {
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
    case WM_LBUTTONUP:
        return 0;
    case WM_RBUTTONDOWN:
    case WM_RBUTTONDBLCLK:
    case WM_RBUTTONUP:
        return 1;
    case WM_MBUTTONDOWN:
    case WM_MBUTTONDBLCLK:
    case WM_MBUTTONUP:
        return 2;
    case WM_XBUTTONDOWN:
    case WM_XBUTTONDBLCLK:
    case WM_XBUTTONUP:
        return GET_XBUTTON_WPARAM(wParam) == XBUTTON2 ? 4 : 3;
    default:
        return -1;
    }
}

InputHandlerResult HandleWindowOverlayMouse(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    if (uMsg < WM_MOUSEFIRST || uMsg > WM_MOUSELAST) { return { false, 0 }; }
    PROFILE_SCOPE("HandleWindowOverlayMouse");

    if (!g_windowOverlaysVisible.load(std::memory_order_acquire)) { return { false, 0 }; }

    const int buttonIndex = GuiBlockingMouseButtonIndex(uMsg, wParam);
    const bool isButtonUp = uMsg == WM_LBUTTONUP || uMsg == WM_RBUTTONUP || uMsg == WM_MBUTTONUP || uMsg == WM_XBUTTONUP;
    // The settings are drawn over the overlays, so the mouse is theirs there. Releases still go to the focused overlay.
    if (!isButtonUp && g_showGui.load() && g_imguiWantCaptureMouse.load(std::memory_order_acquire)) {
        if (buttonIndex >= 0 && IsWindowOverlayFocused()) { UnfocusWindowOverlay(); }
        return { false, 0 };
    }

    int mouseX, mouseY;

    // WM_MOUSEWHEEL and WM_MOUSEHWHEEL use SCREEN coordinates in lParam, not client coordinates
    if (uMsg == WM_MOUSEWHEEL || uMsg == WM_MOUSEHWHEEL) {
        POINT cursorPos;
        GetCursorPos(&cursorPos);
        if (ScreenToClient(hWnd, &cursorPos)) {
            mouseX = cursorPos.x;
            mouseY = cursorPos.y;
        } else {
            mouseX = cursorPos.x;
            mouseY = cursorPos.y;
        }
    } else {
        mouseX = GET_X_LPARAM(lParam);
        mouseY = GET_Y_LPARAM(lParam);
    }

    const int screenW = GetCachedWindowWidth();
    const int screenH = GetCachedWindowHeight();

    bool isOverlayInteractionActive = IsWindowOverlayFocused();

    if (isOverlayInteractionActive) {
        if (uMsg == WM_LBUTTONDOWN || uMsg == WM_RBUTTONDOWN || uMsg == WM_MBUTTONDOWN) {
            std::string focusedName = GetFocusedWindowOverlayName();
            std::string overlayAtPoint = GetWindowOverlayAtPoint(mouseX, mouseY, screenW, screenH);

            if (overlayAtPoint.empty() || overlayAtPoint != focusedName) {
                UnfocusWindowOverlay();
                if (!overlayAtPoint.empty()) {
                    FocusWindowOverlay(overlayAtPoint);
                    ForwardMouseToWindowOverlay(uMsg, mouseX, mouseY, wParam, screenW, screenH);
                    return { true, 1 };
                }
            } else {
                ForwardMouseToWindowOverlay(uMsg, mouseX, mouseY, wParam, screenW, screenH);
                return { true, 1 };
            }
        } else {
            ForwardMouseToWindowOverlay(uMsg, mouseX, mouseY, wParam, screenW, screenH);
            if (isButtonUp) {
                // A button held since before the overlay took focus must not stay held in the game.
                const bool downReachedGame = std::exchange(s_mouseButtonDownReachedGame[buttonIndex], false);
                constexpr DWORD kButtonVks[] = { VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2 };
                const DWORD vkCode = kButtonVks[buttonIndex];
                SetHotkeyPressDisposition(vkCode, HotkeyKeyDownDisposition::None);
                const uint64_t sourceId = BuildSyntheticRebindOutputSourceId(vkCode, 0, true);
                if (!ReleaseInputHeldBeforeOverlayFocus(hWnd, uMsg, wParam, lParam, vkCode, sourceId) && downReachedGame) {
                    CallGameWindowProc(g_originalWndProc, hWnd, uMsg, ApplyGameMouseKeyFlags(uMsg, wParam), lParam);
                }
            }
            return { true, 1 };
        }
    } else if ((uMsg == WM_LBUTTONDOWN || uMsg == WM_RBUTTONDOWN || uMsg == WM_MBUTTONDOWN)) {
        const bool cursorVisible = IsGameCursorFree();
        if (!(g_showGui.load() || cursorVisible)) {
            return { false, 0 };
        }
        std::string overlayAtPoint = GetWindowOverlayAtPoint(mouseX, mouseY, screenW, screenH);
        if (!overlayAtPoint.empty()) {
            FocusWindowOverlay(overlayAtPoint);
            ForwardMouseToWindowOverlay(uMsg, mouseX, mouseY, wParam, screenW, screenH);
            return { true, 1 };
        }
    }
    return { false, 0 };
}

InputHandlerResult HandleGuiInputBlocking(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    bool isButtonUp = false;
    const int buttonIndex = GuiBlockingMouseButtonIndex(uMsg, wParam);
    switch (uMsg) {
    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
    case WM_MBUTTONUP:
    case WM_XBUTTONUP:
        isButtonUp = true;
        break;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    case WM_CHAR:
    case WM_MOUSEMOVE:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONDBLCLK:
    case WM_MBUTTONDOWN:
    case WM_MBUTTONDBLCLK:
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
    case WM_XBUTTONDOWN:
    case WM_XBUTTONDBLCLK:
    case WM_INPUT:
        break;
    default:
        return { false, 0 };
    }

    PROFILE_SCOPE("HandleGuiInputBlocking");

    const bool guiOpen = g_showGui.load();
    if (buttonIndex >= 0) {
        const bool downReachedGame = s_mouseButtonDownReachedGame[buttonIndex];
        s_mouseButtonDownReachedGame[buttonIndex] = !isButtonUp && !guiOpen;
        // A button held before the GUI opened gets its release forwarded (ImGui already queued it) so it does
        // not stay held in the game. Skipping hotkeys and rebinds keeps GUI clicks from firing release hotkeys.
        if (guiOpen && isButtonUp && downReachedGame) {
            return { true, CallGameWindowProc(g_originalWndProc, hWnd, uMsg, ApplyGameMouseKeyFlags(uMsg, wParam), lParam) };
        }
        // The game never sees this press, so messages it gets during the hold must not report the button, even once the
        // settings are closed. SDL3 would take that for a press.
        if (guiOpen) {
            constexpr DWORD kButtonVks[] = { VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2 };
            SetHotkeyPressDisposition(kButtonVks[buttonIndex],
                                      isButtonUp ? HotkeyKeyDownDisposition::None : HotkeyKeyDownDisposition::Blocked);
        }
    }

    if (!guiOpen) { return { false, 0 }; }

    return { true, 1 };
}

void RestoreWindowsMouseSpeed();
void ApplyWindowsMouseSpeed();
void RestoreKeyRepeatSettings();
void ApplyKeyRepeatSettings();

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
    extern std::atomic<bool> g_pendingInitialInputStateApply;
    g_pendingInitialInputStateApply.store(false, std::memory_order_release);

    const bool ownsForeground = becameActive && IsWindowInForegroundTree(hWnd);

    if (becameInactive) {
        ImGuiInputQueue_EnqueueFocus(false);

        ResetExactKeyboardMessageState();
        ResetLowLevelExactModifierState();
        ResetLocalKeyRepeatState(hWnd);
        ReleaseActiveLowLevelRebindKeys(hWnd);
        ForgetHiddenSdlMousePresses();
        ResetHotkeyPressRecords();

        if (auto cs = GetConfigSnapshot(); cs && cs->debug.showHotkeyDebug) {
            Log(std::string("[WINDOW] Window became inactive via ") + focusSource + ".");
        }
        extern std::atomic<bool> g_isGameFocused;
        g_isGameFocused.store(false);
        g_gameWindowActive.store(false);

        if (g_config.confineCursor) {
            ClipCursorDirect(NULL);
        }
        RestoreWindowsMouseSpeed();
        RestoreKeyRepeatSettings();
        UpdateLowLevelKeyboardHookInstalledState();
    } else {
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

        ApplyWindowsMouseSpeed();
        ApplyKeyRepeatSettings();
        ApplyConfineCursorToGameWindow();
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

bool PushSdlGameWindowResize(HWND hwnd, int width, int height, int clientWidth, int clientHeight);
bool ForgetLastSdlGameWindowResize(HWND hwnd);
bool GetSdlWindowUnitsPerClientPixel(HWND hwnd, int clientWidth, int clientHeight, float& outX, float& outY);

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
        auto cfgSnap = GetConfigSnapshot();
        const ModeConfig* mode = cfgSnap ? GetModeFromSnapshotOrFallback(*cfgSnap, currentModeId) : nullptr;
        if (!mode || mode->width <= 0 || mode->height <= 0) { return; }
        if (EqualsIgnoreCase(mode->id, "Fullscreen")) {
            targetW = ResolveModeDisplayWidth(*mode, liveClientW, liveClientH);
            targetH = ResolveModeDisplayHeight(*mode, liveClientW, liveClientH);
        } else {
            targetW = mode->width;
            targetH = mode->height;
        }
        if (targetW <= 0 || targetH <= 0) { return; }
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

InputHandlerResult HandleHotkeys(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam, const std::string& currentModeId,
                                 const std::string& gameState) {
    switch (uMsg) {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYUP:
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
        break;
    default:
        return { false, 0 };
    }
    PROFILE_SCOPE("HandleHotkeys");

    ScopedExactKeyboardMessageState scopedKeyboardMessageState(uMsg, wParam, lParam);

    DWORD rawVkCode = 0;
    DWORD vkCode = 0;
    bool isKeyDown = false;

    if (uMsg == WM_KEYDOWN || uMsg == WM_SYSKEYDOWN) {
        rawVkCode = static_cast<DWORD>(wParam);
        isKeyDown = true;
    } else if (uMsg == WM_KEYUP || uMsg == WM_SYSKEYUP) {
        rawVkCode = static_cast<DWORD>(wParam);
        isKeyDown = false;
    } else if (uMsg == WM_XBUTTONDOWN) {
        WORD xButton = GET_XBUTTON_WPARAM(wParam);
        rawVkCode = (xButton == XBUTTON1) ? VK_XBUTTON1 : VK_XBUTTON2;
        isKeyDown = true;
    } else if (uMsg == WM_XBUTTONUP) {
        WORD xButton = GET_XBUTTON_WPARAM(wParam);
        rawVkCode = (xButton == XBUTTON1) ? VK_XBUTTON1 : VK_XBUTTON2;
        isKeyDown = false;
    } else if (uMsg == WM_LBUTTONDOWN) {
        rawVkCode = VK_LBUTTON;
        isKeyDown = true;
    } else if (uMsg == WM_LBUTTONUP) {
        rawVkCode = VK_LBUTTON;
        isKeyDown = false;
    } else if (uMsg == WM_RBUTTONDOWN) {
        rawVkCode = VK_RBUTTON;
        isKeyDown = true;
    } else if (uMsg == WM_RBUTTONUP) {
        rawVkCode = VK_RBUTTON;
        isKeyDown = false;
    } else if (uMsg == WM_MBUTTONDOWN) {
        rawVkCode = VK_MBUTTON;
        isKeyDown = true;
    } else if (uMsg == WM_MBUTTONUP) {
        rawVkCode = VK_MBUTTON;
        isKeyDown = false;
    } else {
        return { false, 0 };
    }

    const bool isAutoRepeatKeyDown = isKeyDown && IsTrackedExactAutoRepeatKeyDown(uMsg, wParam, lParam);

    // This mirrors imgui_impl_win32 behavior and enables reliable hotkeys + key rebinding.
    vkCode = rawVkCode;
    if (uMsg == WM_KEYDOWN || uMsg == WM_SYSKEYDOWN || uMsg == WM_KEYUP || uMsg == WM_SYSKEYUP) {
        vkCode = ResolveEffectiveKeyboardVkForMessage(uMsg, wParam, lParam);
    }

    const bool isFreshKeyDown = isKeyDown && !isAutoRepeatKeyDown;
    HotkeyKeyDownDisposition press = HotkeyKeyDownDisposition::None;
    if (!isFreshKeyDown) { press = GetHotkeyPressDisposition(vkCode); }
    // The release hotkeys this key armed. A fresh press starts without any.
    std::vector<ArmedReleaseHotkey> armedByPress;
    // A fresh press starts unhandled; a matching hotkey records its block/forward decision below.
    if (!isAutoRepeatKeyDown) {
        SetHotkeyPressDisposition(vkCode, HotkeyKeyDownDisposition::None);
        for (auto& armed : s_armedReleaseHotkeys) {
            if (!isKeyDown && armed.vk == vkCode) { armedByPress.push_back(std::move(armed)); }
        }
        std::erase_if(s_armedReleaseHotkeys, [&](const ArmedReleaseHotkey& armed) { return armed.vk == vkCode; });
    }

    const auto routeLikePress = [&]() -> InputHandlerResult {
        switch (press) {
        case HotkeyKeyDownDisposition::Blocked:
            return { true, 0 };
        case HotkeyKeyDownDisposition::Forwarded:
            return { true, CallGameWindowProc(g_originalWndProc, hWnd, uMsg, wParam, lParam) };
        default:
            return { false, 0 };
        }
    };
    const auto takePress = [&](bool blockKey) -> InputHandlerResult {
        // The key-up follows the press, so a repeat leaves the record alone.
        if (isAutoRepeatKeyDown) { return blockKey ? InputHandlerResult{ true, 0 } : routeLikePress(); }
        press = blockKey ? HotkeyKeyDownDisposition::Blocked : HotkeyKeyDownDisposition::Forwarded;
        SetHotkeyPressDisposition(vkCode, press);
        return routeLikePress();
    };

    // Even if resolution-change features are unsupported, we must not short-circuit the input pipeline.
    if (!IsResolutionChangeSupported(g_gameVersion)) { return routeLikePress(); }

    // Reuse the immutable snapshot for the lifetime of this config version. An
    // atomic shared_ptr load on every repeat otherwise becomes measurable here.
    auto cfgSnap = GetInputConfigSnapshotCachedForThread();
    if (!cfgSnap) { return routeLikePress(); }
    const Config& cfg = *cfgSnap;

    // Repeat traffic can be tens of events per second. Edge events contain the
    // useful diagnostic information without turning debug logging into another
    // input-thread workload.
    bool s_enableHotkeyDebug = cfg.debug.showHotkeyDebug && !isAutoRepeatKeyDown;

    ReleaseBrokenHoldHotkey(isKeyDown ? 0 : vkCode, cfg, s_enableHotkeyDebug);

    const auto isDebounced = [&](const std::string& hotkeyId, int debounceMs) {
        const auto now = std::chrono::steady_clock::now();
        std::lock_guard<std::mutex> tsLock(g_hotkeyTimestampsMutex);
        auto it = g_hotkeyTimestamps.find(hotkeyId);
        if (it != g_hotkeyTimestamps.end() &&
            std::chrono::duration_cast<std::chrono::milliseconds>(now - it->second).count() < debounceMs) {
            return true;
        }
        g_hotkeyTimestamps[hotkeyId] = now;
        return false;
    };

    const auto areConditionsMet = [&](size_t hotkeyIdx) {
        const HotkeyConfig& hotkey = cfg.hotkeys[hotkeyIdx];
        if (MatchesConfiguredGameStateCondition(hotkey.conditions, gameState)) return true;
        if (hotkey.allowExitToFullscreenRegardlessOfGameState) {
            const std::string currentSecMode = GetHotkeySecondaryMode(hotkeyIdx);
            if (!currentSecMode.empty() && EqualsIgnoreCase(currentModeId, currentSecMode)) {
                if (s_enableHotkeyDebug) {
                    Log("[Hotkey] BYPASS: Allowing exit even though game state conditions are not met");
                }
                return true;
            }
        }
        if (s_enableHotkeyDebug) { Log("[Hotkey] SKIP: Game state conditions not met"); }
        return false;
    };

    const auto triggerAltHotkey = [&](size_t hotkeyIdx, const AltSecondaryMode& alt, const std::string& hotkeyId) {
        const HotkeyConfig& hotkey = cfg.hotkeys[hotkeyIdx];
        if (isDebounced(hotkeyId, hotkey.debounce)) {
            if (s_enableHotkeyDebug) { Log("[Hotkey] Alt hotkey matched but debounced: " + hotkeyId); }
            return;
        }

        std::string currentSecMode = GetHotkeySecondaryMode(hotkeyIdx);
        std::string newSecMode = (currentSecMode == alt.mode) ? hotkey.secondaryMode : alt.mode;
        SetHotkeySecondaryMode(hotkeyIdx, newSecMode);

        if (s_enableHotkeyDebug) { Log("[Hotkey] ✓✓✓ ALT HOTKEY TRIGGERED: " + hotkeyId + " -> " + newSecMode); }

        if (!newSecMode.empty()) { SwitchToMode(newSecMode, "alt hotkey"); }
    };

    const auto triggerMainHotkey = [&](size_t hotkeyIdx, const std::string& hotkeyId) {
        if (isDebounced(hotkeyId, cfg.hotkeys[hotkeyIdx].debounce)) {
            if (s_enableHotkeyDebug) { Log("[Hotkey] Main hotkey matched but debounced: " + hotkeyId); }
            return;
        }

        // Lock-free read of current mode ID from double-buffer
        std::string current = GetPublishedCurrentModeId();
        std::string currentSecMode = GetHotkeySecondaryMode(hotkeyIdx);
        std::string targetMode = EqualsIgnoreCase(current, currentSecMode) ? cfg.defaultMode : currentSecMode;

        if (s_enableHotkeyDebug) {
            Log("[Hotkey] ✓✓✓ MAIN HOTKEY TRIGGERED: " + hotkeyId + " (current: " + current + " -> target: " + targetMode + ")");
        }

        if (!targetMode.empty()) { SwitchToMode(targetMode, "main hotkey"); }
    };

    if (!isKeyDown && armedByPress.empty()) { return routeLikePress(); }

    if (isKeyDown && !IsToolscreenRoutingKey(rawVkCode) && !IsToolscreenRoutingKey(vkCode)) {
        if (isAutoRepeatKeyDown) { return routeLikePress(); }
        // Any key press that is not a hotkey cancels the release hotkeys waiting for their release.
        for (auto& armed : s_armedReleaseHotkeys) { armed.canceled |= armed.cancelable; }
        // Do not return "consumed" here.
        return { false, 0 };
    }

    DWORD rebindTargetVk = 0;
    if (cfg.keyRebinds.enabled && cfg.keyRebinds.resolveRebindTargetsForHotkeys) {
        const KeyRebind* matchedRebind = FindPreferredEnabledKeyRebindForInput(cfg, IsGameCursorFree(), vkCode, rawVkCode);
        if (matchedRebind != nullptr) {
            const bool shiftLayerActive = IsShiftLayerActiveForRebind(*matchedRebind, vkCode, rawVkCode, isKeyDown);
            rebindTargetVk = ResolveRebindTriggerVk(*matchedRebind, shiftLayerActive);
        }
    }

    if (s_enableHotkeyDebug) {
        Log(std::string("[Hotkey] Key/button ") + (isKeyDown ? "pressed: " : "released: ") + std::to_string(vkCode) + " (raw=" + std::to_string(rawVkCode) + ") in mode: " +
            currentModeId);
        Log("[Hotkey] Current game state: " + gameState);
        Log("[Hotkey] Evaluating " + std::to_string(cfg.hotkeys.size()) + " configured hotkeys");
    }

    enum class HotkeyMatch { None, Direct, ViaRebind };
    const auto matchKeys = [&](const std::vector<DWORD>& keys, const std::vector<DWORD>& exclusions, bool isReleaseHotkey = false,
                               bool mainKeyOnly = false) {
        if (MatchesHotkeyMainKeyEvent(keys, vkCode) &&
            CheckHotkeyMatch(keys, vkCode, exclusions, mainKeyOnly, s_bestMatchKeyCount, rawVkCode, true, isKeyDown, false,
                             isReleaseHotkey)) {
            return HotkeyMatch::Direct;
        }
        if (rebindTargetVk != 0 && MatchesHotkeyMainKeyEvent(keys, rebindTargetVk) &&
            CheckHotkeyMatch(keys, rebindTargetVk, exclusions, mainKeyOnly, s_bestMatchKeyCount, 0, false, false, false,
                             isReleaseHotkey)) {
            return HotkeyMatch::ViaRebind;
        }
        return HotkeyMatch::None;
    };

    if (!isKeyDown) {
        if (g_showGui.load(std::memory_order_acquire)) { return routeLikePress(); }

        // The first hotkey in the list that applies now gets the release, even if that is not a release hotkey.
        const auto takesRelease = [&](size_t hotkeyIdx, const AltSecondaryMode* alt) {
            const HotkeyConfig& hotkey = cfg.hotkeys[hotkeyIdx];
            const std::vector<DWORD>& keys = alt ? alt->keys : hotkey.keys;
            if (hotkey.triggerOnHold) { return matchKeys(keys, {}, false, true) != HotkeyMatch::None; }
            if (!hotkey.triggerOnRelease) { return matchKeys(keys, hotkey.conditions.exclusions) != HotkeyMatch::None; }

            const std::string hotkeyId = GetKeyComboString(keys);
            const auto armed = std::find_if(armedByPress.begin(), armedByPress.end(), [&](const ArmedReleaseHotkey& candidate) {
                return candidate.hotkeyIndex == hotkeyIdx && candidate.hotkeyId == hotkeyId;
            });
            // The press already matched the keys, so only the exclusions can still stop it.
            if (armed == armedByPress.end() || !CheckHotkeyMatch(keys, keys.back(), hotkey.conditions.exclusions, true)) return false;

            if (armed->canceled) {
                if (s_enableHotkeyDebug) { Log("[Hotkey] Release hotkey canceled (another key was pressed): " + hotkeyId); }
            } else if (alt) {
                triggerAltHotkey(hotkeyIdx, *alt, hotkeyId);
            } else {
                triggerMainHotkey(hotkeyIdx, hotkeyId);
            }
            return true;
        };
        for (size_t hotkeyIdx = 0; hotkeyIdx < cfg.hotkeys.size(); ++hotkeyIdx) {
            const HotkeyConfig& hotkey = cfg.hotkeys[hotkeyIdx];
            // Releasing a hold ends it in any game state.
            if (!hotkey.triggerOnHold && !areConditionsMet(hotkeyIdx)) continue;
            if (std::any_of(hotkey.altSecondaryModes.begin(), hotkey.altSecondaryModes.end(),
                            [&](const AltSecondaryMode& alt) { return takesRelease(hotkeyIdx, &alt); }) ||
                takesRelease(hotkeyIdx, nullptr)) {
                break;
            }
        }
        return routeLikePress();
    }

    // Arm every release hotkey whose keys are down now, whatever the game state is: it may be another one on release.
    for (size_t hotkeyIdx = 0; hotkeyIdx < cfg.hotkeys.size(); ++hotkeyIdx) {
        const HotkeyConfig& hotkey = cfg.hotkeys[hotkeyIdx];
        if (isAutoRepeatKeyDown || !hotkey.triggerOnRelease || hotkey.triggerOnHold) continue;
        const auto arm = [&](const std::vector<DWORD>& keys) {
            if (matchKeys(keys, {}, true) == HotkeyMatch::None) return;
            armedByPress.push_back({ vkCode, hotkeyIdx, GetKeyComboString(keys), hotkey.cancelReleaseOnAnyKey,
                                     hotkey.cancelReleaseOnAnyKey });
        };
        for (const auto& alt : hotkey.altSecondaryModes) { arm(alt.keys); }
        arm(hotkey.keys);
    }
    // Records the armed hotkeys and cancels earlier ones. takenReleaseId is the release hotkey that takes this press, if any.
    const auto finishArming = [&](const std::string& takenReleaseId) {
        if (isAutoRepeatKeyDown) return;
        for (auto& armed : s_armedReleaseHotkeys) {
            if (takenReleaseId.empty() ? armed.cancelOnAnyKey : (armed.cancelable && armed.hotkeyId != takenReleaseId)) {
                armed.canceled = true;
            }
        }
        for (auto& armed : armedByPress) {
            armed.cancelable |= armed.hotkeyId == takenReleaseId;
            s_armedReleaseHotkeys.push_back(std::move(armed));
        }
        armedByPress.clear();
    };

    // Runs a matched hotkey for this press or repeat. Holding a toggling hotkey toggles it again after every debounce.
    // alt is null for the hotkey's own keys.
    const auto handleMatchedHotkey = [&](size_t hotkeyIdx, const AltSecondaryMode* alt, HotkeyMatch match) -> InputHandlerResult {
        const HotkeyConfig& hotkey = cfg.hotkeys[hotkeyIdx];
        const std::vector<DWORD>& keys = alt ? alt->keys : hotkey.keys;
        const bool blockKey = hotkey.blockKeyFromGame || match == HotkeyMatch::ViaRebind;
        const std::string hotkeyId = GetKeyComboString(keys);
        finishArming(hotkey.triggerOnRelease && !hotkey.triggerOnHold ? hotkeyId : std::string());

        if (ShouldMaskWindowsKeyForHotkey(keys, true, isAutoRepeatKeyDown)) { (void)SendMenuMaskKeyTap(); }

        if (hotkey.triggerOnHold && isAutoRepeatKeyDown) {
            // The press already started the hold.
        } else if (hotkey.triggerOnHold) {
            const std::string targetMode = alt ? alt->mode : GetHotkeySecondaryMode(hotkeyIdx);
            // A shared hotkey can target a mode this profile lacks. Holding it would do nothing, but its release would end the
            // current mode.
            if (!isDebounced(hotkeyId, hotkey.debounce) && GetModeFromSnapshot(cfg, targetMode)) {
                // The rebind's target is never physically down, so watch the key the player holds instead.
                std::vector<DWORD> heldKeys = keys;
                if (match == HotkeyMatch::ViaRebind) { heldKeys.back() = vkCode; }
                ActivateHoldHotkeyState(heldKeys, hotkeyId);
                if (s_enableHotkeyDebug) { Log("[Hotkey] HOLD DOWN: " + hotkeyId + " -> " + targetMode); }
                SwitchToMode(targetMode, "hotkey (hold)");
            }
        } else if (hotkey.triggerOnRelease) {
            if (s_enableHotkeyDebug) { Log("[Hotkey] Trigger-on-release hotkey pressed, added to pending: " + hotkeyId); }
        } else if (alt) {
            triggerAltHotkey(hotkeyIdx, *alt, hotkeyId);
        } else {
            triggerMainHotkey(hotkeyIdx, hotkeyId);
        }
        if (blockKey && IsMouseButtonVk(vkCode) &&
            (match == HotkeyMatch::Direct ? hotkey.blockGrabbedMouseButton : CanHideRebindSourceMouseButton(cfg, vkCode))) {
            HideSdlMousePressFromGame(vkCode);
        }
        return takePress(blockKey);
    };

    for (size_t hotkeyIdx = 0; hotkeyIdx < cfg.hotkeys.size(); ++hotkeyIdx) {
        const auto& hotkey = cfg.hotkeys[hotkeyIdx];
        const auto eventCouldMatch = [&](const std::vector<DWORD>& keys) {
            return MatchesHotkeyMainKeyEvent(keys, vkCode) ||
                   (rebindTargetVk != 0 && MatchesHotkeyMainKeyEvent(keys, rebindTargetVk));
        };
        bool hasCandidateBinding = eventCouldMatch(hotkey.keys);
        if (!hasCandidateBinding) {
            for (const auto& alt : hotkey.altSecondaryModes) {
                if (eventCouldMatch(alt.keys)) {
                    hasCandidateBinding = true;
                    break;
                }
            }
        }
        if (!hasCandidateBinding) continue;

        if (s_enableHotkeyDebug) {
            Log("[Hotkey] Checking: " + GetKeyComboString(hotkey.keys) + " (main: " + hotkey.mainMode + ", sec: " + hotkey.secondaryMode +
                ")");
        }

        if (!areConditionsMet(hotkeyIdx)) continue;

        const bool isReleaseHotkey = hotkey.triggerOnRelease && !hotkey.triggerOnHold;
        for (const auto& alt : hotkey.altSecondaryModes) {
            const HotkeyMatch match = matchKeys(alt.keys, hotkey.conditions.exclusions, isReleaseHotkey);
            if (match != HotkeyMatch::None) { return handleMatchedHotkey(hotkeyIdx, &alt, match); }
        }

        const HotkeyMatch match = matchKeys(hotkey.keys, hotkey.conditions.exclusions, isReleaseHotkey);
        if (match != HotkeyMatch::None) { return handleMatchedHotkey(hotkeyIdx, nullptr, match); }
    }

    finishArming({});

    for (size_t sensIdx = 0; sensIdx < cfg.sensitivityHotkeys.size(); ++sensIdx) {
        const auto& sensHotkey = cfg.sensitivityHotkeys[sensIdx];
        if (!MatchesHotkeyMainKeyEvent(sensHotkey.keys, vkCode) &&
            (rebindTargetVk == 0 || !MatchesHotkeyMainKeyEvent(sensHotkey.keys, rebindTargetVk))) {
            continue;
        }
        if (s_enableHotkeyDebug) {
            Log("[Hotkey] Checking sensitivity hotkey: " + GetKeyComboString(sensHotkey.keys) +
                " -> sens=" + std::to_string(sensHotkey.sensitivity));
        }

        bool conditionsMet = MatchesConfiguredGameStateCondition(sensHotkey.conditions, gameState);
        if (!conditionsMet) {
            if (s_enableHotkeyDebug) { Log("[Hotkey] SKIP sensitivity: Game state conditions not met"); }
            continue;
        }

        const HotkeyMatch match = matchKeys(sensHotkey.keys, sensHotkey.conditions.exclusions);
        if (match == HotkeyMatch::None) continue;

        const bool blockKey = match == HotkeyMatch::ViaRebind;
        std::string hotkeyId = "sens_" + GetKeyComboString(sensHotkey.keys);

        if (ShouldMaskWindowsKeyForHotkey(sensHotkey.keys, true, isAutoRepeatKeyDown)) { (void)SendMenuMaskKeyTap(); }

        if (isDebounced(hotkeyId, sensHotkey.debounce)) {
            if (s_enableHotkeyDebug) { Log("[Hotkey] Sensitivity hotkey matched but debounced: " + hotkeyId); }
            return takePress(blockKey);
        }

        {
            extern TempSensitivityOverride g_tempSensitivityOverride;
            extern std::mutex g_tempSensitivityMutex;
            std::lock_guard<std::mutex> lock(g_tempSensitivityMutex);

            if (sensHotkey.toggle && g_tempSensitivityOverride.active &&
                g_tempSensitivityOverride.activeSensHotkeyIndex == static_cast<int>(sensIdx)) {
                g_tempSensitivityOverride.active = false;
                g_tempSensitivityOverride.sensitivityX = 1.0f;
                g_tempSensitivityOverride.sensitivityY = 1.0f;
                g_tempSensitivityOverride.activeSensHotkeyIndex = -1;

                if (s_enableHotkeyDebug) { Log("[Hotkey] ✓✓✓ SENSITIVITY HOTKEY TOGGLED OFF: " + hotkeyId); }
            } else {
                g_tempSensitivityOverride.active = true;
                g_tempSensitivityOverride.sensitivityX = sensHotkey.separateXY ? sensHotkey.sensitivityX : sensHotkey.sensitivity;
                g_tempSensitivityOverride.sensitivityY = sensHotkey.separateXY ? sensHotkey.sensitivityY : sensHotkey.sensitivity;
                g_tempSensitivityOverride.activeSensHotkeyIndex = sensHotkey.toggle ? static_cast<int>(sensIdx) : -1;

                if (s_enableHotkeyDebug) {
                    Log("[Hotkey] ✓✓✓ SENSITIVITY HOTKEY TRIGGERED: " + hotkeyId + " -> sens=" + std::to_string(sensHotkey.sensitivity));
                }
            }
        }
        return takePress(blockKey);
    }

    return routeLikePress();
}

// Where the game's client area is presented inside the real window: geo.width/height is the game's
// size and geo.stretch* is the rect it is drawn into, both in client pixels.
static bool ResolveMouseTranslationViewport(HWND hWnd, ModeViewportInfo& geo, int& clientW, int& clientH) {
    RECT clientRect{};
    if (!GetClientRect(hWnd, &clientRect)) { return false; }
    clientW = clientRect.right - clientRect.left;
    clientH = clientRect.bottom - clientRect.top;
    if (clientW <= 0 || clientH <= 0) { return false; }

    const std::string currentModeId = GetPublishedCurrentModeId();
    auto cfgSnap = GetConfigSnapshot();
    const ModeConfig* currentMode = cfgSnap ? GetModeFromSnapshotOrFallback(*cfgSnap, currentModeId) : nullptr;
    const bool fullscreenMode = currentMode && EqualsIgnoreCase(currentMode->id, "Fullscreen");

    // Start from the same presented viewport helper the GL hooks use, then correct the
    // source size and any screen-sized output rects using live state from this message.
    if (!ResolvePresentedGameViewport(geo)) {
        if (!currentMode || currentMode->width <= 0 || currentMode->height <= 0) {
            return false;
        }

        geo.valid = true;
        geo.x = 0;
        geo.y = 0;
        geo.width = currentMode->width;
        geo.height = currentMode->height;
        geo.stretchEnabled = currentMode->stretch.enabled;
        if (fullscreenMode) {
            geo.stretchX = 0;
            geo.stretchY = 0;
            geo.stretchWidth = clientW;
            geo.stretchHeight = clientH;
        } else if (currentMode->stretch.enabled) {
            geo.stretchX = currentMode->stretch.x;
            geo.stretchY = currentMode->stretch.y;
            geo.stretchWidth = currentMode->stretch.width;
            geo.stretchHeight = currentMode->stretch.height;
        } else {
            geo.stretchWidth = currentMode->width;
            geo.stretchHeight = currentMode->height;
            geo.stretchX = GetCenteredAxisOffset(clientW, geo.stretchWidth);
            geo.stretchY = GetCenteredAxisOffset(clientH, geo.stretchHeight);
        }
    }

    int liveViewportW = 0;
    int liveViewportH = 0;
    if (GetLatestGameViewportSize(liveViewportW, liveViewportH)) {
        geo.width = liveViewportW;
        geo.height = liveViewportH;
    }

    if (fullscreenMode) {
        geo.stretchEnabled = true;
        geo.stretchX = 0;
        geo.stretchY = 0;
        geo.stretchWidth = clientW;
        geo.stretchHeight = clientH;
    } else if (!geo.stretchEnabled) {
        const int outputWidth = geo.stretchWidth > 0 ? geo.stretchWidth : (currentMode ? currentMode->width : geo.width);
        const int outputHeight = geo.stretchHeight > 0 ? geo.stretchHeight : (currentMode ? currentMode->height : geo.height);
        if (outputWidth <= 0 || outputHeight <= 0) {
            return false;
        }

        geo.stretchWidth = outputWidth;
        geo.stretchHeight = outputHeight;
        geo.stretchX = GetCenteredAxisOffset(clientW, outputWidth);
        geo.stretchY = GetCenteredAxisOffset(clientH, outputHeight);
    }

    return geo.valid && geo.width > 0 && geo.height > 0 && geo.stretchWidth > 0 && geo.stretchHeight > 0;
}

bool MapGameClientPointToWindowClient(HWND hWnd, int& x, int& y) {
    ModeViewportInfo geo;
    int clientW = 0;
    int clientH = 0;
    if (!ResolveMouseTranslationViewport(hWnd, geo, clientW, clientH)) { return false; }

    const float scaleX = static_cast<float>(geo.stretchWidth) / static_cast<float>(geo.width);
    const float scaleY = static_cast<float>(geo.stretchHeight) / static_cast<float>(geo.height);
    const int mappedX = geo.stretchX + static_cast<int>(std::lround(static_cast<float>(x) * scaleX));
    const int mappedY = geo.stretchY + static_cast<int>(std::lround(static_cast<float>(y) * scaleY));
    x = (std::clamp)(mappedX, 0, clientW - 1);
    y = (std::clamp)(mappedY, 0, clientH - 1);
    return true;
}

struct SdlTranslatedMousePoint {
    bool active = false;
    float x = 0.0f;
    float y = 0.0f;
};
static thread_local SdlTranslatedMousePoint t_sdlTranslatedMousePoint;

bool TryGetSdlTranslatedMousePoint(float& x, float& y) {
    if (!t_sdlTranslatedMousePoint.active) { return false; }
    x = t_sdlTranslatedMousePoint.x;
    y = t_sdlTranslatedMousePoint.y;
    return true;
}

ScopedSdlGameMousePoint::ScopedSdlGameMousePoint(float x, float y)
    : m_previousActive(t_sdlTranslatedMousePoint.active), m_previousX(t_sdlTranslatedMousePoint.x), m_previousY(t_sdlTranslatedMousePoint.y) {
    t_sdlTranslatedMousePoint = { true, x, y };
}

ScopedSdlGameMousePoint::~ScopedSdlGameMousePoint() { t_sdlTranslatedMousePoint = { m_previousActive, m_previousX, m_previousY }; }

// Maps a point of the real client area to the game's client space. mouseX and mouseY are kept inside the part of the window
// that shows the game.
static bool MapWindowClientPointToGame(HWND hWnd, int& mouseX, int& mouseY, int& newX, int& newY, int& clientW, int& clientH) {
    ModeViewportInfo geo;
    if (!ResolveMouseTranslationViewport(hWnd, geo, clientW, clientH)) { return false; }

    const int viewportLeft = geo.stretchX;
    const int viewportTop = geo.stretchY;
    const int viewportRight = geo.stretchX + geo.stretchWidth;
    const int viewportBottom = geo.stretchY + geo.stretchHeight;

    const int visibleLeft = (std::max)(0, viewportLeft);
    const int visibleTop = (std::max)(0, viewportTop);
    const int visibleRight = (std::min)(clientW, viewportRight);
    const int visibleBottom = (std::min)(clientH, viewportBottom);

    const int visibleW = visibleRight - visibleLeft;
    const int visibleH = visibleBottom - visibleTop;
    if (visibleW <= 0 || visibleH <= 0) { return false; }

    if (mouseX < visibleLeft) mouseX = visibleLeft;
    if (mouseX >= visibleRight) mouseX = visibleRight - 1;
    if (mouseY < visibleTop) mouseY = visibleTop;
    if (mouseY >= visibleBottom) mouseY = visibleBottom - 1;

    const float scaleX = static_cast<float>(geo.width) / static_cast<float>(geo.stretchWidth);
    const float scaleY = static_cast<float>(geo.height) / static_cast<float>(geo.stretchHeight);

    const float srcOffsetX = static_cast<float>(visibleLeft - viewportLeft) * scaleX;
    const float srcOffsetY = static_cast<float>(visibleTop - viewportTop) * scaleY;

    const float localVisibleX = static_cast<float>(mouseX - visibleLeft);
    const float localVisibleY = static_cast<float>(mouseY - visibleTop);

    newX = static_cast<int>(srcOffsetX + localVisibleX * scaleX);
    newY = static_cast<int>(srcOffsetY + localVisibleY * scaleY);

    if (newX < 0) newX = 0;
    if (newY < 0) newY = 0;
    if (newX >= geo.width) newX = geo.width - 1;
    if (newY >= geo.height) newY = geo.height - 1;
    return true;
}

bool MapWindowClientPointToGameClient(HWND hWnd, int& x, int& y) {
    int gameX = 0;
    int gameY = 0;
    int clientW = 0;
    int clientH = 0;
    RECT client{};
    if (!GetClientRect(hWnd, &client) || x < 0 || y < 0 || x >= client.right || y >= client.bottom) { return false; }
    if (!MapWindowClientPointToGame(hWnd, x, y, gameX, gameY, clientW, clientH)) { return false; }
    x = gameX;
    y = gameY;
    return true;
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
        t_sdlTranslatedMousePoint = { true, static_cast<float>(newX) * sdlUnitsX, static_cast<float>(newY) * sdlUnitsY };
        lParam = MAKELPARAM(mouseX, mouseY);
        return { false, 0 };
    }

    lParam = MAKELPARAM(newX, newY);
    return { false, 0 };
}

static UINT GetScanCodeWithExtendedFlag(DWORD vkCode) {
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

static LPARAM BuildKeyboardMessageLParam(UINT scanCodeWithFlags, bool isKeyDown, bool isSystemKey, UINT repeatCount, bool previousKeyState,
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

static bool IsLocalKeyRepeatTrackedKeyboardMessage(UINT uMsg) {
    return uMsg == WM_KEYDOWN || uMsg == WM_SYSKEYDOWN || uMsg == WM_KEYUP || uMsg == WM_SYSKEYUP;
}

static bool IsLocalKeyRepeatTrackedCharMessage(UINT uMsg) {
    return uMsg == WM_CHAR || uMsg == WM_SYSCHAR || uMsg == WM_DEADCHAR || uMsg == WM_SYSDEADCHAR;
}

static bool HasLocalKeyRepeatTag(UINT uMsg, LPARAM lParam) {
    if (!IsLocalKeyRepeatTrackedKeyboardMessage(uMsg) && !IsLocalKeyRepeatTrackedCharMessage(uMsg)) {
        return false;
    }
    return (lParam & kToolscreenLocalKeyRepeatMessageTag) != 0;
}

static LPARAM StripLocalKeyRepeatTag(LPARAM lParam) {
    return lParam & ~kToolscreenLocalKeyRepeatMessageTag;
}

static bool IsLocalRepeatDebugEnabled() {
    static thread_local uint64_t cachedVersion = ~uint64_t{ 0 };
    static thread_local bool cachedEnabled = false;
    const uint64_t version = g_configSnapshotVersion.load(std::memory_order_acquire);
    if (cachedVersion != version) {
        const auto cfgSnap = GetConfigSnapshot();
        cachedEnabled = cfgSnap && cfgSnap->debug.showHotkeyDebug;
        cachedVersion = version;
    }
    return cachedEnabled;
}

static const char* GetLocalRepeatMessageName(UINT uMsg) {
    switch (uMsg) {
    case WM_KEYDOWN: return "WM_KEYDOWN";
    case WM_SYSKEYDOWN: return "WM_SYSKEYDOWN";
    case WM_KEYUP: return "WM_KEYUP";
    case WM_SYSKEYUP: return "WM_SYSKEYUP";
    case WM_CHAR: return "WM_CHAR";
    case WM_SYSCHAR: return "WM_SYSCHAR";
    case WM_DEADCHAR: return "WM_DEADCHAR";
    case WM_SYSDEADCHAR: return "WM_SYSDEADCHAR";
    case WM_TIMER: return "WM_TIMER";
    case WM_TOOLSCREEN_LOCAL_KEY_REPEAT: return "WM_TOOLSCREEN_LOCAL_KEY_REPEAT";
    default: return "OTHER";
    }
}

static std::string FormatLocalKeyRepeatStateForDebug(const LocalKeyRepeatState& state) {
    std::ostringstream stream;
    stream << "{rawVk=" << state.rawVk << ",scan=" << state.scanCodeWithFlags << ",sys=" << (state.isSystemKey ? 1 : 0)
           << ",repeatVk=" << state.repeatVk << ",repeatScan=" << state.repeatScanCodeWithFlags
           << ",srcLParam=" << static_cast<long long>(state.sourceKeyDownLParam)
           << ",srcTime=" << state.sourceMessageTimeMs << "}";
    return stream.str();
}

static void LogLocalRepeatDebug(const char* phase, UINT uMsg, WPARAM wParam, LPARAM lParam, bool isLocalRepeatTagged) {
    if (!IsLocalRepeatDebugEnabled()) {
        return;
    }

    const bool previousState = (lParam & (static_cast<LPARAM>(1) << 30)) != 0;
    const bool transitionState = (lParam & (static_cast<LPARAM>(1) << 31)) != 0;
    std::ostringstream stream;
    stream << "[LocalRepeat] " << phase << " msg=" << GetLocalRepeatMessageName(uMsg) << " wParam="
           << static_cast<unsigned long long>(wParam) << " scan=" << GetScanCodeWithExtendedFlagFromLParam(lParam)
           << " prev=" << (previousState ? 1 : 0) << " up=" << (transitionState ? 1 : 0)
           << " tagged=" << (isLocalRepeatTagged ? 1 : 0)
           << " extraInfo=" << static_cast<unsigned long long>(GetMessageExtraInfo())
           << " owner=" << FormatLocalKeyRepeatStateForDebug(s_localKeyRepeatOwner)
           << " held=" << s_localKeyRepeatHeldKeys.size();
    Log(stream.str());
}

static DWORD WINAPI LocalKeyRepeatSchedulerThreadProc(LPVOID) {
    HANDLE handles[2] = { s_localKeyRepeatWakeEvent, s_localKeyRepeatHighResTimer };
    for (;;) {
        const DWORD waitResult = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
        if (waitResult == WAIT_OBJECT_0) {
            if (s_localKeyRepeatHighResTimer) {
                (void)CancelWaitableTimer(s_localKeyRepeatHighResTimer);
            }

            const HWND targetHwnd = s_localKeyRepeatScheduledHwnd.load(std::memory_order_acquire);
            const int64_t delay100ns = s_localKeyRepeatRequestedDelay100ns.load(std::memory_order_acquire);
            if (!targetHwnd || !IsWindow(targetHwnd) || delay100ns <= 0 || !s_localKeyRepeatHighResTimer) {
                continue;
            }

            LARGE_INTEGER dueTime;
            dueTime.QuadPart = -static_cast<LONGLONG>(delay100ns);
            if (!SetWaitableTimer(s_localKeyRepeatHighResTimer, &dueTime, 0, NULL, NULL, FALSE)) {
                Log("WARNING: Failed to arm high-resolution local key repeat timer");
            }
            continue;
        }

        if (waitResult == (WAIT_OBJECT_0 + 1)) {
            const HWND targetHwnd = s_localKeyRepeatScheduledHwnd.load(std::memory_order_acquire);
            if (targetHwnd && IsWindow(targetHwnd)) {
                if (::PostMessageW(targetHwnd, WM_TOOLSCREEN_LOCAL_KEY_REPEAT, 0, 0) == FALSE) {
                    Log("WARNING: Failed to post high-resolution local key repeat tick");
                }
            }
            continue;
        }

        break;
    }

    return 0;
}

static bool EnsureLocalKeyRepeatSchedulerInitialized() {
    if (s_localKeyRepeatWakeEvent && s_localKeyRepeatHighResTimer && s_localKeyRepeatThread) {
        return true;
    }

    std::lock_guard<std::mutex> lock(s_localKeyRepeatSchedulerInitMutex);
    if (s_localKeyRepeatWakeEvent && s_localKeyRepeatHighResTimer && s_localKeyRepeatThread) {
        return true;
    }

    if (!s_localKeyRepeatWakeEvent) {
        s_localKeyRepeatWakeEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
        if (!s_localKeyRepeatWakeEvent) {
            Log("WARNING: Failed to create local key repeat wake event; falling back to WM_TIMER");
            return false;
        }
    }

    if (!s_localKeyRepeatHighResTimer) {
        s_localKeyRepeatHighResTimer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        if (!s_localKeyRepeatHighResTimer) {
            s_localKeyRepeatHighResTimer = CreateWaitableTimerW(NULL, FALSE, NULL);
        }
        if (!s_localKeyRepeatHighResTimer) {
            Log("WARNING: Failed to create high-resolution local key repeat timer; falling back to WM_TIMER");
            return false;
        }
    }

    if (!s_localKeyRepeatThread) {
        s_localKeyRepeatThread = CreateThread(NULL, 0, &LocalKeyRepeatSchedulerThreadProc, NULL, 0, NULL);
        if (!s_localKeyRepeatThread) {
            Log("WARNING: Failed to create local key repeat scheduler thread; falling back to WM_TIMER");
            return false;
        }
    }

    return true;
}

static void StopLocalKeyRepeatTimer(HWND hWnd) {
    const HWND targetHwnd = hWnd ? hWnd : g_subclassedHwnd.load(std::memory_order_acquire);
    if (targetHwnd && IsWindow(targetHwnd)) {
        (void)KillTimer(targetHwnd, kToolscreenLocalKeyRepeatTimerId);
    }

    s_localKeyRepeatDelayGateDeadlineMs = 0;

    if (s_localKeyRepeatWakeEvent && s_localKeyRepeatHighResTimer) {
        s_localKeyRepeatScheduledHwnd.store(NULL, std::memory_order_release);
        s_localKeyRepeatRequestedDelay100ns.store(0, std::memory_order_release);
        (void)SetEvent(s_localKeyRepeatWakeEvent);
    }
}

static void ArmLocalKeyRepeatTimer(HWND hWnd, int delayMs) {
    if (!hWnd || !IsWindow(hWnd)) {
        return;
    }

    const int intervalMs = (std::max)(delayMs, 1);
    (void)KillTimer(hWnd, kToolscreenLocalKeyRepeatTimerId);

    if (EnsureLocalKeyRepeatSchedulerInitialized()) {
        s_localKeyRepeatScheduledHwnd.store(hWnd, std::memory_order_release);
        s_localKeyRepeatRequestedDelay100ns.store(static_cast<int64_t>(intervalMs) * 10000,
                                                  std::memory_order_release);
        if (SetEvent(s_localKeyRepeatWakeEvent) != FALSE) {
            return;
        }

        Log("WARNING: Failed to signal high-resolution local key repeat timer; falling back to WM_TIMER");
    }

    const UINT fallbackIntervalMs = static_cast<UINT>((std::max)(intervalMs, 1));
    if (SetTimer(hWnd, kToolscreenLocalKeyRepeatTimerId, fallbackIntervalMs, NULL) == 0) {
        Log("WARNING: Failed to arm local key repeat timer");
    }
}

void ResetLocalKeyRepeatState(HWND hWnd) {
    StopLocalKeyRepeatTimer(hWnd);
    s_localKeyRepeatHeldKeys.clear();
    s_localKeyRepeatOwner = {};
    s_localKeyRepeatOwnerActive = false;
    s_localKeyRepeatSuppressedChars.clear();
}

static bool IsLocalKeyRepeatOwnerStillHeld() {
    if (!s_localKeyRepeatOwnerActive || s_localKeyRepeatOwner.rawVk == 0) {
        return false;
    }

    return s_localKeyRepeatHeldKeys.find(s_localKeyRepeatOwner.rawVk) != s_localKeyRepeatHeldKeys.end();
}

static void RestartLocalKeyRepeatStartDelay(HWND hWnd) {
    if (!hWnd || !IsWindow(hWnd) || !IsLocalKeyRepeatOwnerStillHeld()) {
        return;
    }

    int startDelayMs = 250;
    int repeatDelayMs = 33;
    (void)GetEffectiveKeyRepeatTimings(startDelayMs, repeatDelayMs);
    s_localKeyRepeatDelayGateDeadlineMs = GetTickCount64() + static_cast<ULONGLONG>((std::max)(startDelayMs, 1));
    ArmLocalKeyRepeatTimer(hWnd, startDelayMs);
}

static void BeginLocalKeyRepeatTracking(HWND hWnd, DWORD rawVk, UINT scanCodeWithFlags, bool isSystemKey, LPARAM sourceKeyDownLParam) {
    if (!hWnd || rawVk == 0) {
        return;
    }

    LocalKeyRepeatState state;
    state.rawVk = rawVk;
    state.scanCodeWithFlags = (scanCodeWithFlags != 0) ? scanCodeWithFlags : GetScanCodeWithExtendedFlag(rawVk);
    state.isSystemKey = isSystemKey;
    state.repeatVk = rawVk;
    state.repeatScanCodeWithFlags = ResolveLocalKeyRepeatOutputScanCode(rawVk, state.scanCodeWithFlags);
    state.sourceKeyDownLParam = sourceKeyDownLParam;
    state.sourceMessageTimeMs = static_cast<DWORD>(GetMessageTime());

    s_localKeyRepeatHeldKeys[rawVk] = state;
    s_localKeyRepeatOwner = state;
    s_localKeyRepeatOwnerActive = true;

    int startDelayMs = 250;
    int repeatDelayMs = 33;
    (void)GetEffectiveKeyRepeatTimings(startDelayMs, repeatDelayMs);
    ArmLocalKeyRepeatTimer(hWnd, startDelayMs);
}

static bool RetargetLocalKeyRepeatAliasSource(DWORD rawVk, UINT scanCodeWithFlags, bool isSystemKey, LPARAM sourceKeyDownLParam) {
    if (!s_localKeyRepeatOwnerActive) {
        return false;
    }
    if (!IsNonCharKeyVk(rawVk)) {
        return false;
    }
    if (IsModifierVk(rawVk)) {
        return false;
    }
    if (s_localKeyRepeatHeldKeys.size() != 1) {
        return false;
    }
    if (s_localKeyRepeatOwner.rawVk != s_localKeyRepeatOwner.repeatVk) {
        return false;
    }
    if (s_localKeyRepeatOwner.repeatVk == 0 || IsNonCharKeyVk(s_localKeyRepeatOwner.repeatVk)) {
        return false;
    }

    const DWORD messageTimeMs = static_cast<DWORD>(GetMessageTime());
    if (messageTimeMs < s_localKeyRepeatOwner.sourceMessageTimeMs ||
        (messageTimeMs - s_localKeyRepeatOwner.sourceMessageTimeMs) > 2) {
        return false;
    }

    LocalKeyRepeatState retargetedState = s_localKeyRepeatOwner;
    retargetedState.rawVk = rawVk;
    retargetedState.scanCodeWithFlags = (scanCodeWithFlags != 0) ? scanCodeWithFlags : GetScanCodeWithExtendedFlag(rawVk);
    retargetedState.isSystemKey = isSystemKey;
    retargetedState.sourceKeyDownLParam = sourceKeyDownLParam;
    retargetedState.sourceMessageTimeMs = messageTimeMs;

    s_localKeyRepeatHeldKeys.clear();
    s_localKeyRepeatHeldKeys[rawVk] = retargetedState;
    s_localKeyRepeatOwner = retargetedState;

    if (IsLocalRepeatDebugEnabled()) {
        Log("[LocalRepeat] retarget alias source owner=" + FormatLocalKeyRepeatStateForDebug(s_localKeyRepeatOwner));
    }

    return true;
}

static bool PostLocalKeyRepeatKeyDown(HWND hWnd) {
    if (!hWnd || !IsWindow(hWnd) || !IsLocalKeyRepeatOwnerStillHeld()) {
        if (IsLocalRepeatDebugEnabled()) {
            Log("[LocalRepeat] post-repeat skipped because owner is not held owner=" + FormatLocalKeyRepeatStateForDebug(s_localKeyRepeatOwner));
        }
        return false;
    }

    const UINT msg = s_localKeyRepeatOwner.isSystemKey ? WM_SYSKEYDOWN : WM_KEYDOWN;
    LPARAM repeatLParam =
        BuildKeyboardMessageLParam(s_localKeyRepeatOwner.repeatScanCodeWithFlags,
                                   true,
                                   s_localKeyRepeatOwner.isSystemKey,
                                   1,
                                   true,
                                   false);
    repeatLParam |= kToolscreenLocalKeyRepeatMessageTag;
    if (IsLocalRepeatDebugEnabled()) {
        Log("[LocalRepeat] post-repeat vk=" + std::to_string(s_localKeyRepeatOwner.repeatVk) +
            " scan=" + std::to_string(s_localKeyRepeatOwner.repeatScanCodeWithFlags) +
            " owner=" + FormatLocalKeyRepeatStateForDebug(s_localKeyRepeatOwner));
    }
    return ::PostMessage(hWnd, msg, static_cast<WPARAM>(s_localKeyRepeatOwner.repeatVk), repeatLParam) != FALSE;
}

static InputHandlerResult HandleLocalKeyRepeat(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam, bool isLocalRepeatTagged) {
    const bool isRepeatTickMessage =
        (uMsg == WM_TIMER && static_cast<UINT_PTR>(wParam) == kToolscreenLocalKeyRepeatTimerId) || uMsg == WM_TOOLSCREEN_LOCAL_KEY_REPEAT;

    const bool isSystemAutoRepeat =
        (IsLocalKeyRepeatTrackedKeyboardMessage(uMsg) || IsLocalKeyRepeatTrackedCharMessage(uMsg)) &&
        (lParam & (static_cast<LPARAM>(1) << 30)) != 0;
    if (!isSystemAutoRepeat &&
        (isRepeatTickMessage || IsLocalKeyRepeatTrackedKeyboardMessage(uMsg) || IsLocalKeyRepeatTrackedCharMessage(uMsg))) {
        LogLocalRepeatDebug("enter", uMsg, wParam, lParam, isLocalRepeatTagged);
    }

    if (true) {
        if (s_localKeyRepeatOwnerActive || !s_localKeyRepeatHeldKeys.empty()) {
            ResetLocalKeyRepeatState(hWnd);
        }
        if (isRepeatTickMessage) {
            if (IsLocalRepeatDebugEnabled()) {
                Log("[LocalRepeat] consume repeat tick because system repeat is enabled");
            }
            return { true, 0 };
        }
        return { false, 0 };
    }

    if (isRepeatTickMessage) {
        if (!IsLocalKeyRepeatOwnerStillHeld()) {
            if (IsLocalRepeatDebugEnabled()) {
                Log("[LocalRepeat] reset on repeat tick because owner is no longer held");
            }
            ResetLocalKeyRepeatState(hWnd);
            return { true, 0 };
        }

        const ULONGLONG nowMs = GetTickCount64();
        if (s_localKeyRepeatDelayGateDeadlineMs != 0 && nowMs < s_localKeyRepeatDelayGateDeadlineMs) {
            const ULONGLONG remainingDelayMs64 = s_localKeyRepeatDelayGateDeadlineMs - nowMs;
            const int remainingDelayMs =
                remainingDelayMs64 > static_cast<ULONGLONG>(0x7fffffff) ? 0x7fffffff : static_cast<int>(remainingDelayMs64);
            if (IsLocalRepeatDebugEnabled()) {
                Log("[LocalRepeat] ignore repeat tick before due time remainingMs=" + std::to_string(remainingDelayMs));
            }
            ArmLocalKeyRepeatTimer(hWnd, remainingDelayMs);
            return { true, 0 };
        }
        s_localKeyRepeatDelayGateDeadlineMs = 0;

        int startDelayMs = 250;
        int repeatDelayMs = 33;
        (void)GetEffectiveKeyRepeatTimings(startDelayMs, repeatDelayMs);
        if (!PostLocalKeyRepeatKeyDown(hWnd)) {
            if (IsLocalRepeatDebugEnabled()) {
                Log("[LocalRepeat] reset on repeat tick because posting repeat keydown failed");
            }
            ResetLocalKeyRepeatState(hWnd);
            return { true, 0 };
        }

        ArmLocalKeyRepeatTimer(hWnd, repeatDelayMs);
        return { true, 0 };
    }

    if (IsLocalKeyRepeatTrackedCharMessage(uMsg)) {
        if (!isLocalRepeatTagged && s_localKeyRepeatOwnerActive && s_localKeyRepeatOwner.sourceKeyDownLParam == lParam &&
            IsNonCharKeyVk(s_localKeyRepeatOwner.rawVk)) {
            DWORD repeatVk = 0;
            UINT repeatScanCodeWithFlags = 0;
            if (TryResolveLocalKeyRepeatVkFromChar(wParam, repeatVk, repeatScanCodeWithFlags)) {
                if (IsLocalRepeatDebugEnabled()) {
                    Log("[LocalRepeat] learn repeat from char=" + std::to_string(static_cast<unsigned int>(wParam)) +
                        " repeatVk=" + std::to_string(repeatVk) + " repeatScan=" + std::to_string(repeatScanCodeWithFlags));
                }
                s_localKeyRepeatOwner.repeatVk = repeatVk;
                s_localKeyRepeatOwner.repeatScanCodeWithFlags = repeatScanCodeWithFlags;

                auto heldIt = s_localKeyRepeatHeldKeys.find(s_localKeyRepeatOwner.rawVk);
                if (heldIt != s_localKeyRepeatHeldKeys.end()) {
                    heldIt->second.repeatVk = repeatVk;
                    heldIt->second.repeatScanCodeWithFlags = repeatScanCodeWithFlags;
                }
            }
        }

        if (!isLocalRepeatTagged) {
            auto pendingSuppressedChar = std::find_if(s_localKeyRepeatSuppressedChars.begin(),
                                                      s_localKeyRepeatSuppressedChars.end(),
                                                      [&](const SuppressedLocalRepeatChar& entry) { return entry.lParam == lParam; });
            if (pendingSuppressedChar != s_localKeyRepeatSuppressedChars.end()) {
                if (IsLocalRepeatDebugEnabled()) {
                    Log("[LocalRepeat] suppress char because a duplicate held keydown was swallowed");
                }
                s_localKeyRepeatSuppressedChars.erase(pendingSuppressedChar);
                return { true, 0 };
            }
        }

        const bool isRepeatChar = (lParam & (static_cast<LPARAM>(1) << 30)) != 0;
        if (isRepeatChar && !isLocalRepeatTagged) {
            if (IsLocalRepeatDebugEnabled()) {
                Log("[LocalRepeat] suppress char because bit30 marks it as repeat");
            }
            return { true, 0 };
        }
        return { false, 0 };
    }

    if (!IsLocalKeyRepeatTrackedKeyboardMessage(uMsg)) {
        return { false, 0 };
    }

    const ULONG_PTR extraInfo = GetMessageExtraInfo();
    if (extraInfo == kToolscreenInjectedExtraInfo || extraInfo == kToolscreenMenuMaskExtraInfo) {
        if (IsLocalRepeatDebugEnabled()) {
            Log("[LocalRepeat] ignore keyboard event because Toolscreen injected it extraInfo=" +
                std::to_string(static_cast<unsigned long long>(extraInfo)));
        }
        return { false, 0 };
    }

    if (isLocalRepeatTagged) {
        if (IsLocalRepeatDebugEnabled()) {
            Log("[LocalRepeat] allow tagged synthetic repeat to continue through the normal pipeline");
        }
        return { false, 0 };
    }

    const bool isKeyDown = (uMsg == WM_KEYDOWN || uMsg == WM_SYSKEYDOWN);
    const DWORD rawVk = static_cast<DWORD>(wParam);
    if (rawVk == 0) {
        return { false, 0 };
    }

    DWORD trackedVk = NormalizeModifierVkFromKeyMessage(rawVk, lParam);
    if (trackedVk == 0) {
        trackedVk = rawVk;
    }

    if (isKeyDown) {
        const bool alreadyHeld = s_localKeyRepeatHeldKeys.find(trackedVk) != s_localKeyRepeatHeldKeys.end();
        if ((lParam & (static_cast<LPARAM>(1) << 30)) != 0 && alreadyHeld) {
            if (IsLocalRepeatDebugEnabled()) {
                Log("[LocalRepeat] suppress keydown because bit30 marks exact key as repeat rawVk=" + std::to_string(rawVk) +
                    " trackedVk=" + std::to_string(trackedVk));
            }
            return { true, 0 };
        }

        if ((lParam & (static_cast<LPARAM>(1) << 30)) != 0 && IsLocalRepeatDebugEnabled()) {
            Log("[LocalRepeat] allow keydown despite bit30 because exact key is not held rawVk=" + std::to_string(rawVk) +
                " trackedVk=" + std::to_string(trackedVk));
        }

        if (alreadyHeld) {
            if (!IsNonCharKeyVk(trackedVk)) {
                s_localKeyRepeatSuppressedChars.push_back({ trackedVk, lParam });
            }
            if (IsLocalRepeatDebugEnabled()) {
                Log("[LocalRepeat] suppress duplicate held keydown rawVk=" + std::to_string(rawVk) +
                    " trackedVk=" + std::to_string(trackedVk) +
                    " owner=" + FormatLocalKeyRepeatStateForDebug(s_localKeyRepeatOwner));
            }
            return { true, 0 };
        }

        if (RetargetLocalKeyRepeatAliasSource(trackedVk, GetScanCodeWithExtendedFlagFromLParam(lParam), uMsg == WM_SYSKEYDOWN, lParam)) {
            return { false, 0 };
        }

        if (IsModifierVk(trackedVk)) {
            if (s_localKeyRepeatOwnerActive || !s_localKeyRepeatHeldKeys.empty()) {
                if (IsLocalRepeatDebugEnabled()) {
                    Log("[LocalRepeat] interrupt active repeat on modifier keydown rawVk=" + std::to_string(rawVk) +
                        " trackedVk=" + std::to_string(trackedVk));
                }
                ResetLocalKeyRepeatState(hWnd);
            } else if (IsLocalRepeatDebugEnabled()) {
                Log("[LocalRepeat] allow modifier keydown with no active repeat to interrupt rawVk=" + std::to_string(rawVk) +
                    " trackedVk=" + std::to_string(trackedVk));
            }
            return { false, 0 };
        }

        BeginLocalKeyRepeatTracking(hWnd, trackedVk, GetScanCodeWithExtendedFlagFromLParam(lParam), uMsg == WM_SYSKEYDOWN, lParam);
        if (IsLocalRepeatDebugEnabled()) {
            Log("[LocalRepeat] begin tracking owner=" + FormatLocalKeyRepeatStateForDebug(s_localKeyRepeatOwner));
        }
        return { false, 0 };
    }

    std::erase_if(s_localKeyRepeatSuppressedChars, [trackedVk](const SuppressedLocalRepeatChar& entry) { return entry.rawVk == trackedVk; });

    const bool matchesRemappedOwnerKeyUp =
        s_localKeyRepeatOwnerActive && IsNonCharKeyVk(s_localKeyRepeatOwner.rawVk) && s_localKeyRepeatOwner.repeatVk != 0 &&
        s_localKeyRepeatOwner.repeatVk == trackedVk;

    size_t erasedHeldCount = s_localKeyRepeatHeldKeys.erase(trackedVk);
    if (erasedHeldCount == 0 && matchesRemappedOwnerKeyUp) {
        erasedHeldCount = s_localKeyRepeatHeldKeys.erase(s_localKeyRepeatOwner.rawVk);
    }

    if (s_localKeyRepeatOwnerActive && (s_localKeyRepeatOwner.rawVk == trackedVk || matchesRemappedOwnerKeyUp)) {
        if (IsLocalRepeatDebugEnabled()) {
            Log("[LocalRepeat] release owner rawVk=" + std::to_string(rawVk) +
                " trackedVk=" + std::to_string(trackedVk) +
                " remappedMatch=" + std::to_string(matchesRemappedOwnerKeyUp ? 1 : 0) +
                " owner=" + FormatLocalKeyRepeatStateForDebug(s_localKeyRepeatOwner));
        }
        s_localKeyRepeatOwner = {};
        s_localKeyRepeatOwnerActive = false;
        StopLocalKeyRepeatTimer(hWnd);
    }

    if (IsModifierVk(trackedVk) && IsLocalKeyRepeatOwnerStillHeld()) {
        if (IsLocalRepeatDebugEnabled()) {
            Log("[LocalRepeat] restart repeat delay after modifier keyup trackedVk=" + std::to_string(trackedVk) +
                " owner=" + FormatLocalKeyRepeatStateForDebug(s_localKeyRepeatOwner));
        }
        RestartLocalKeyRepeatStartDelay(hWnd);
    }

    return { false, 0 };
}

static UINT ResolveOutputScanCode(DWORD outputVk, UINT configuredScanCodeWithFlags) {
    if (configuredScanCodeWithFlags == 0) { return GetScanCodeWithExtendedFlag(outputVk); }

    if ((configuredScanCodeWithFlags & 0xFF00) == 0) {
        UINT vkScan = GetScanCodeWithExtendedFlag(outputVk);
        if ((vkScan & 0xFF00) != 0 && ((vkScan & 0xFF) == (configuredScanCodeWithFlags & 0xFF))) { return vkScan; }
    }

    return configuredScanCodeWithFlags;
}

static bool IsMouseWheelPseudoVk(DWORD vk) {
    return vk == VK_TOOLSCREEN_SCROLL_UP || vk == VK_TOOLSCREEN_SCROLL_DOWN;
}

static short GetMouseWheelDeltaForPseudoVk(DWORD vk) {
    return (vk == VK_TOOLSCREEN_SCROLL_DOWN) ? static_cast<short>(-WHEEL_DELTA) : static_cast<short>(WHEEL_DELTA);
}

static bool IsMouseLikeVk(DWORD vk) {
    return IsMouseButtonVk(vk) || IsMouseWheelPseudoVk(vk);
}

static bool IsNonCharKeyVk(DWORD vk) {
    if (IsModifierVk(vk)) return true;
    if (IsMouseLikeVk(vk)) return true;
    if (vk == VK_LWIN || vk == VK_RWIN) return true;
    if (vk >= VK_F1 && vk <= VK_F24) return true;

    switch (vk) {
    case VK_INSERT:
    case VK_DELETE:
    case VK_HOME:
    case VK_END:
    case VK_PRIOR:
    case VK_NEXT:
    case VK_LEFT:
    case VK_RIGHT:
    case VK_UP:
    case VK_DOWN:
    case VK_CLEAR:
    case VK_ESCAPE:
    case VK_PAUSE:
    case VK_SNAPSHOT:
    case VK_CAPITAL:
    case VK_NUMLOCK:
    case VK_SCROLL:
    case VK_APPS:
        return true;
    default:
        return false;
    }
}

static UINT ResolveLocalKeyRepeatOutputScanCode(DWORD rawVk, UINT incomingScanCodeWithFlags) {
    const UINT canonicalScanCodeWithFlags = GetScanCodeWithExtendedFlag(rawVk);
    if (incomingScanCodeWithFlags == 0) {
        return canonicalScanCodeWithFlags;
    }
    if (rawVk == 0) {
        return incomingScanCodeWithFlags;
    }

    DWORD incomingMappedVk = static_cast<DWORD>(::MapVirtualKeyW(incomingScanCodeWithFlags, MAPVK_VSC_TO_VK_EX));
    if (incomingMappedVk == 0 && (incomingScanCodeWithFlags & 0xFF00) != 0) {
        incomingMappedVk = static_cast<DWORD>(::MapVirtualKeyW(incomingScanCodeWithFlags & 0xFF, MAPVK_VSC_TO_VK_EX));
    }
    if (incomingMappedVk == 0 || incomingMappedVk == rawVk) {
        return incomingScanCodeWithFlags;
    }

    if (!IsNonCharKeyVk(rawVk) && IsNonCharKeyVk(incomingMappedVk) && canonicalScanCodeWithFlags != 0) {
        return canonicalScanCodeWithFlags;
    }

    return incomingScanCodeWithFlags;
}

static bool TryResolveLocalKeyRepeatVkFromChar(WPARAM charCode, DWORD& outVk, UINT& outScanCodeWithFlags) {
    outVk = 0;
    outScanCodeWithFlags = 0;

    if (charCode == 0 || charCode > 0xFFFFu) {
        return false;
    }

    const HKL keyboardLayout = GetKeyboardLayout(0);
    const SHORT vkAndShiftState = VkKeyScanExW(static_cast<WCHAR>(charCode), keyboardLayout);
    if (vkAndShiftState == -1) {
        return false;
    }

    const BYTE shiftState = HIBYTE(vkAndShiftState);
    if ((shiftState & ~static_cast<BYTE>(1)) != 0) {
        return false;
    }

    outVk = static_cast<DWORD>(LOBYTE(vkAndShiftState));
    if (outVk == 0) {
        return false;
    }

    outScanCodeWithFlags = GetScanCodeWithExtendedFlag(outVk);
    return outScanCodeWithFlags != 0;
}

static bool RebindCannotType(const KeyRebind& rebind) {
    return DoesKeyRebindTriggerCannotType(rebind);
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

    UINT scanCode = GetScanCodeWithExtendedFlag(vkCode) & 0xFF;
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
    UINT scanCode = GetScanCodeWithExtendedFlag(vkCode) & 0xFF;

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

static bool TryTranslateVkToCharPreferShiftState(DWORD vkCode, bool preferShifted, WCHAR& outChar);
static LRESULT SendUnicodeScalarAsCharMessage(HWND hWnd, UINT charMsg, uint32_t cp, LPARAM lParam);

static bool ResolvePreferredOutputShiftState(const KeyRebind& rebind, bool shiftLayerActive, bool fallbackShifted) {
    if (shiftLayerActive && HasShiftLayerOutputOverride(rebind)) {
        return rebind.shiftLayerOutputShifted;
    }
    if (rebind.baseOutputShifted) {
        return true;
    }
    return fallbackShifted;
}

static void ApplyPreferredOutputShiftState(const KeyRebind& rebind, bool shiftLayerActive, BYTE keyboardState[256]) {
    if (!keyboardState) return;

    if (ShouldIgnoreCapsLockForRebindText(rebind)) {
        keyboardState[VK_CAPITAL] = 0;
    }

    bool shouldOverrideShiftState = false;
    BYTE shiftState = 0;
    if (shiftLayerActive && HasShiftLayerOutputVk(rebind)) {
        shouldOverrideShiftState = true;
        shiftState = rebind.shiftLayerOutputShifted ? 0x80 : 0;
    } else if (rebind.baseOutputShifted) {
        shouldOverrideShiftState = true;
        shiftState = 0x80;
    }
    if (!shouldOverrideShiftState) return;

    keyboardState[VK_SHIFT] = shiftState;
    keyboardState[VK_LSHIFT] = shiftState;
    keyboardState[VK_RSHIFT] = shiftState;
}

static void EmitRebindTypedChar(HWND hWnd, const KeyRebind& rebind, bool shiftLayerActive, DWORD textVK,
                                bool preferShiftedText, UINT charMsg, LPARAM charLParam) {
    const uint32_t configuredUnicodeText =
        (shiftLayerActive && HasShiftLayerOutputUnicode(rebind))
            ? static_cast<uint32_t>(rebind.shiftLayerOutputUnicode)
            : ((!shiftLayerActive && rebind.useCustomOutput && rebind.customOutputUnicode != 0)
                   ? static_cast<uint32_t>(rebind.customOutputUnicode)
                   : 0u);

    if (configuredUnicodeText != 0) {
        if (configuredUnicodeText <= 0xFFFFu) {
            SendMessage(hWnd, WM_TOOLSCREEN_CHAR_NO_REBIND, static_cast<WPARAM>(static_cast<WCHAR>(configuredUnicodeText)), charLParam);
        } else {
            SendUnicodeScalarAsCharMessage(hWnd, charMsg, configuredUnicodeText, charLParam);
        }
        return;
    }

    if (textVK == 0) {
        return;
    }

    WCHAR outChar = 0;

    if (textVK == VK_RETURN) {
        outChar = L'\r';
    } else if (textVK == VK_TAB) {
        outChar = L'\t';
    } else if (textVK == VK_BACK) {
        outChar = L'\b';
    } else {
        BYTE ks[256] = {};
        if (GetKeyboardState(ks)) {
            if (rebind.fromKey == VK_SHIFT || rebind.fromKey == VK_LSHIFT || rebind.fromKey == VK_RSHIFT) {
                ks[VK_SHIFT] = 0;
                ks[VK_LSHIFT] = 0;
                ks[VK_RSHIFT] = 0;
            } else if (rebind.fromKey == VK_CONTROL || rebind.fromKey == VK_LCONTROL || rebind.fromKey == VK_RCONTROL) {
                ks[VK_CONTROL] = 0;
                ks[VK_LCONTROL] = 0;
                ks[VK_RCONTROL] = 0;
            } else if (rebind.fromKey == VK_MENU || rebind.fromKey == VK_LMENU || rebind.fromKey == VK_RMENU) {
                ks[VK_MENU] = 0;
                ks[VK_LMENU] = 0;
                ks[VK_RMENU] = 0;
            }

            ApplyPreferredOutputShiftState(rebind, shiftLayerActive, ks);
            (void)TryTranslateVkToCharWithKeyboardState(textVK, ks, outChar);
        }

        if (outChar == 0) {
            (void)TryTranslateVkToCharPreferShiftState(textVK, preferShiftedText, outChar);
        }
    }

    if (outChar != 0) {
        SendMessage(hWnd, WM_TOOLSCREEN_CHAR_NO_REBIND, static_cast<WPARAM>(outChar), charLParam);
    }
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

static bool IsValidUnicodeScalar(uint32_t cp) {
    if (cp == 0) return false;
    if (cp > 0x10FFFFu) return false;
    if (cp >= 0xD800u && cp <= 0xDFFFu) return false;
    return true;
}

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

static constexpr WORD kToolscreenMenuMaskVk = 0xFF;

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

static bool SendMenuMaskKeyTap() {
    const bool downSent = SendSynthKeyByVirtualKey(kToolscreenMenuMaskVk, true, kToolscreenMenuMaskExtraInfo);
    const bool upSent = SendSynthKeyByVirtualKey(kToolscreenMenuMaskVk, false, kToolscreenMenuMaskExtraInfo);
    return downSent && upSent;
}

static bool HotkeyUsesWindowsKey(const std::vector<DWORD>& keys) {
    return std::find(keys.begin(), keys.end(), VK_LWIN) != keys.end() || std::find(keys.begin(), keys.end(), VK_RWIN) != keys.end();
}

static bool ShouldMaskWindowsKeyForHotkey(const std::vector<DWORD>& keys, bool isKeyDown, bool isAutoRepeatKeyDown) {
    return isKeyDown && !isAutoRepeatKeyDown && HotkeyUsesWindowsKey(keys);
}

static bool IsMenuActivationModifierVk(DWORD vk) {
    return vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU || vk == VK_LWIN || vk == VK_RWIN;
}

static bool DoesRebindPreserveSourceModifier(const KeyRebind& rebind, DWORD triggerVk) {
    if (rebind.useCustomOutput) return false;

    switch (rebind.fromKey) {
    case VK_MENU:
        return triggerVk == VK_MENU || triggerVk == VK_LMENU || triggerVk == VK_RMENU;
    case VK_LMENU:
        return triggerVk == VK_LMENU;
    case VK_RMENU:
        return triggerVk == VK_RMENU;
    case VK_LWIN:
        return triggerVk == VK_LWIN;
    case VK_RWIN:
        return triggerVk == VK_RWIN;
    case VK_CONTROL:
        return triggerVk == VK_CONTROL || triggerVk == VK_LCONTROL || triggerVk == VK_RCONTROL;
    case VK_LCONTROL:
        return triggerVk == VK_LCONTROL;
    case VK_RCONTROL:
        return triggerVk == VK_RCONTROL;
    case VK_SHIFT:
        return triggerVk == VK_SHIFT || triggerVk == VK_LSHIFT || triggerVk == VK_RSHIFT;
    case VK_LSHIFT:
        return triggerVk == VK_LSHIFT;
    case VK_RSHIFT:
        return triggerVk == VK_RSHIFT;
    default:
        return false;
    }
}

static bool ShouldMaskMenuModifierForRebind(const KeyRebind& rebind, DWORD incomingVk, DWORD incomingRawVk, bool isKeyDown,
                                            bool isAutoRepeatKeyDown, DWORD triggerVk) {
    if (!isKeyDown || isAutoRepeatKeyDown) return false;
    if (!IsMenuActivationModifierVk(incomingVk) && !IsMenuActivationModifierVk(incomingRawVk) &&
        !IsMenuActivationModifierVk(rebind.fromKey)) {
        return false;
    }

    return !DoesRebindPreserveSourceModifier(rebind, triggerVk);
}

static bool IsCtrlVk(DWORD vk) {
    return vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL;
}

static bool IsDeepSuppressionEligibleSourceVk(DWORD vk) {
    return IsMenuActivationModifierVk(vk) || IsCtrlVk(vk) || IsShiftVk(vk);
}

static bool ShouldDeepSuppressModifierForRebind(const KeyRebind& rebind, DWORD incomingVk, DWORD incomingRawVk, bool isKeyDown,
                                                bool isAutoRepeatKeyDown, DWORD triggerVk) {
    if (!isKeyDown || isAutoRepeatKeyDown) return false;
    if (!IsDeepSuppressionEligibleSourceVk(incomingVk) && !IsDeepSuppressionEligibleSourceVk(incomingRawVk) &&
        !IsDeepSuppressionEligibleSourceVk(rebind.fromKey)) {
        return false;
    }
    return !DoesRebindPreserveSourceModifier(rebind, triggerVk);
}

static UINT BuildScanCodeWithFlagsFromLowLevelEvent(const KBDLLHOOKSTRUCT& info) {
    UINT scanCodeWithFlags = static_cast<UINT>(info.scanCode & 0xFF);
    if ((info.flags & LLKHF_EXTENDED) != 0) {
        scanCodeWithFlags |= 0xE000;
    }
    return scanCodeWithFlags;
}

static InputHandlerResult ExecuteMatchedKeyRebind(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam, DWORD rawVkCode, DWORD vkCode,
                                                  bool isMouseButton, bool isKeyDown, bool isAutoRepeatKeyDown,
                                                  const KeyRebind& rebind);

bool IsKeyCurrentlyLowLevelSuppressed(DWORD vk) {
    std::lock_guard<std::mutex> lock(s_lowLevelSuppressedKeysMutex);
    return s_lowLevelSuppressedKeys.find(vk) != s_lowLevelSuppressedKeys.end();
}

static void MarkHiddenKeyOutputsModifier(DWORD vk) {
    std::lock_guard<std::mutex> lock(s_lowLevelSuppressedKeysMutex);
    const auto it = s_lowLevelSuppressedKeys.find(vk);
    if (it != s_lowLevelSuppressedKeys.end()) { it->second.outputsModifier = true; }
}

static bool IsHiddenKeyIgnoredByHotkeys(DWORD vk) {
    std::lock_guard<std::mutex> lock(s_lowLevelSuppressedKeysMutex);
    const auto it = s_lowLevelSuppressedKeys.find(vk);
    return it != s_lowLevelSuppressedKeys.end() && !it->second.countsForHotkeys;
}

static bool DoesHiddenKeyOutputModifier(DWORD vk) {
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

// The enabled rebind that replaces a modifier key, so that Windows must not see it, or null.
static const KeyRebind* FindRebindHidingModifierKey(const Config& cfg, DWORD rawVk) {
    if (!cfg.keyRebinds.enabled || !IsDeepSuppressionEligibleSourceVk(rawVk)) return nullptr;

    const KeyRebind* matchedRebind = FindPreferredEnabledKeyRebind(
        cfg.keyRebinds.rebinds,
        IsGameCursorFree(),
        [&](const KeyRebind& rebind) {
            if (!IsDeepSuppressionEligibleSourceVk(rebind.fromKey)) return false;
            if (!MatchesRebindSourceKey(rawVk, rawVk, rebind.fromKey)) return false;
            if ((cfg.keyRebinds.allowSystemAltTab || cfg.keyRebinds.allowSystemAltF4) && IsAltVk(rawVk) && IsAltVk(rebind.fromKey)) {
                return false;
            }
            return true;
        });
    if (matchedRebind == nullptr) return nullptr;

    const DWORD triggerVk = NormalizeModifierVkFromConfig(matchedRebind->toKey,
                                                          (matchedRebind->useCustomOutput ? matchedRebind->customOutputScanCode : 0));
    return ShouldDeepSuppressModifierForRebind(*matchedRebind, rawVk, rawVk, true, false, triggerVk) ? matchedRebind : nullptr;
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

static DWORD GetInputEventTime() {
    return s_dispatchingVulkanFastPathKeyCopy ? s_dispatchingVulkanFastPathKeyTime : static_cast<DWORD>(GetMessageTime());
}

bool IsKeyDownForVulkanFastPathCopy(DWORD key) {
    if (!s_dispatchingVulkanFastPathKeyCopy) return false;
    if (key == VK_CONTROL) return IsKeyDownForVulkanFastPathCopy(VK_LCONTROL) || IsKeyDownForVulkanFastPathCopy(VK_RCONTROL);
    if (key == VK_SHIFT) return IsKeyDownForVulkanFastPathCopy(VK_LSHIFT) || IsKeyDownForVulkanFastPathCopy(VK_RSHIFT);
    if (key == VK_MENU) return IsKeyDownForVulkanFastPathCopy(VK_LMENU) || IsKeyDownForVulkanFastPathCopy(VK_RMENU);
    return s_exactKeyboardKeysDown.contains(key);
}

bool IsHotkeyKeyHeld(DWORD key, DWORD releasedVk) {
    if (key == VK_CONTROL) return IsHotkeyKeyHeld(VK_LCONTROL, releasedVk) || IsHotkeyKeyHeld(VK_RCONTROL, releasedVk);
    if (key == VK_SHIFT) return IsHotkeyKeyHeld(VK_LSHIFT, releasedVk) || IsHotkeyKeyHeld(VK_RSHIFT, releasedVk);
    if (key == VK_MENU) return IsHotkeyKeyHeld(VK_LMENU, releasedVk) || IsHotkeyKeyHeld(VK_RMENU, releasedVk);
    if (key == 0 || key == releasedVk) return false;

    if (IsConfiguredInputKeyDown(key)) return true;
    // The modifier it outputs counts instead. Counting both would make one key two modifiers.
    if (DoesHiddenKeyOutputModifier(key)) return false;
    if (IsKeyCurrentlyLowLevelSuppressed(key)) return true;
    // An early Vulkan copy can run before GetKeyState learns about the keys pressed just before it.
    return s_dispatchingVulkanFastPathKeyCopy && (s_exactKeyboardKeysDown.contains(key) || IsLowLevelHotkeyKeyDown(key));
}

bool IsHotkeyPrefixKeyHeld(DWORD key, bool isReleaseHotkey) {
    if (key == VK_CONTROL) return IsHotkeyPrefixKeyHeld(VK_LCONTROL, isReleaseHotkey) || IsHotkeyPrefixKeyHeld(VK_RCONTROL, isReleaseHotkey);
    if (key == VK_SHIFT) return IsHotkeyPrefixKeyHeld(VK_LSHIFT, isReleaseHotkey) || IsHotkeyPrefixKeyHeld(VK_RSHIFT, isReleaseHotkey);
    if (key == VK_MENU) return IsHotkeyPrefixKeyHeld(VK_LMENU, isReleaseHotkey) || IsHotkeyPrefixKeyHeld(VK_RMENU, isReleaseHotkey);
    // Older versions could not see such a key, except that release hotkeys worked with it.
    if (IsHiddenKeyIgnoredByHotkeys(key)) return isReleaseHotkey || IsConfiguredInputKeyDown(key);
    return IsHotkeyKeyHeld(key);
}

// Whether a rebind presses this key while the player does not.
static bool IsKeyHeldOnlyByRebind(DWORD key) {
    {
        std::lock_guard<std::mutex> lock(s_activeSyntheticRebindOutputsMutex);
        const bool isOutput = std::any_of(
            s_activeSyntheticRebindOutputRefCounts.begin(), s_activeSyntheticRebindOutputRefCounts.end(),
            [&](const auto& output) { return output.second != 0 && MapVirtualKeyW(output.first, MAPVK_VSC_TO_VK_EX) == key; });
        if (!isOutput) return false;
    }
    if (IsKeyCurrentlyLowLevelSuppressed(key)) return false;
    // The low-level hook skips what rebinds press.
    return !IsTrackedSpecificModifierVk(key) || !IsLowLevelHotkeyKeyDown(key);
}

static bool IsKeyPhysicallyHeld(DWORD key) {
    if (key == VK_CONTROL) return IsKeyPhysicallyHeld(VK_LCONTROL) || IsKeyPhysicallyHeld(VK_RCONTROL);
    if (key == VK_SHIFT) return IsKeyPhysicallyHeld(VK_LSHIFT) || IsKeyPhysicallyHeld(VK_RSHIFT);
    if (key == VK_MENU) return IsKeyPhysicallyHeld(VK_LMENU) || IsKeyPhysicallyHeld(VK_RMENU);
    return IsKeyCurrentlyLowLevelSuppressed(key) || (IsHotkeyKeyHeld(key) && !IsKeyHeldOnlyByRebind(key));
}

// The GUI hotkey looks at the keys the player presses and never at what rebinds turn them into, so that no rebind can
// lock the player out of the settings.
static bool MatchesPhysicalGuiHotkey(DWORD vkCode, size_t minKeyCount) {
    const std::vector<DWORD>& keys = g_config.guiHotkey;
    if (!MatchesHotkeyMainKeyEvent(keys, vkCode) || !CheckHotkeyMatch(keys, vkCode, {}, true, minKeyCount)) return false;
    if (GetMessageExtraInfo() == kToolscreenInjectedExtraInfo || IsKeyHeldOnlyByRebind(vkCode)) return false;
    const DWORD physicalPressTime = s_guiHotkeyPhysicalPressTime.load(std::memory_order_acquire);
    if (physicalPressTime != 0 && physicalPressTime == GetInputEventTime()) return true;
    return std::all_of(keys.begin(), keys.end() - 1, [](DWORD key) { return key == 0 || IsKeyPhysicallyHeld(key); });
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

static bool ConsumeAltGrControlPress(DWORD time) {
    std::lock_guard<std::mutex> lock(s_altGrControlPressTimesMutex);
    const auto it = std::find(s_altGrControlPressTimes.begin(), s_altGrControlPressTimes.end(), time);
    if (it == s_altGrControlPressTimes.end()) return false;
    s_altGrControlPressTimes.erase(it);
    return true;
}

// Runs on the window thread for WM_TOOLSCREEN_VULKAN_FAST_PATH_KEY. Posted messages are retrieved ahead of queued input,
// so the copy reaches the hotkey pipeline (and the game) before the delayed native WM_KEY* message. Each posted message
// handles one copy, which keeps copies in order with key messages that deep suppression posts directly.
static void DispatchQueuedVulkanFastPathKeyCopy(HWND hWnd) {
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
static bool ConsumeNativeVulkanFastPathDuplicate(UINT uMsg, WPARAM wParam, LPARAM lParam) {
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
                s_vulkanGuiHotkeyPending.store(true, std::memory_order_release);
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

static void UpdateLowLevelKeyboardHookInstalledState() {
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

static uint64_t BuildSyntheticRebindOutputSourceId(DWORD rawVkCode, LPARAM lParam, bool isMouseButton) {
    const uint64_t sourceKindBit = isMouseButton ? (1ull << 32) : 0ull;
    const DWORD sourceVk = isMouseButton ? rawVkCode : NormalizeModifierVkFromKeyMessage(rawVkCode, lParam);
    return sourceKindBit | static_cast<uint64_t>(sourceVk);
}

static void TrackSyntheticRebindOutputHold(uint64_t sourceId, UINT outputScanCode) {
    if (sourceId == 0 || outputScanCode == 0) return;

    UINT releaseScanCode = 0;
    bool sendKeyDown = false;
    {
        std::lock_guard<std::mutex> lock(s_activeSyntheticRebindOutputsMutex);

        auto existing = s_activeSyntheticRebindOutputsBySource.find(sourceId);
        if (existing != s_activeSyntheticRebindOutputsBySource.end()) {
            if (existing->second == outputScanCode) {
                return;
            }

            auto oldRef = s_activeSyntheticRebindOutputRefCounts.find(existing->second);
            if (oldRef != s_activeSyntheticRebindOutputRefCounts.end()) {
                if (oldRef->second <= 1) {
                    releaseScanCode = existing->second;
                    s_activeSyntheticRebindOutputRefCounts.erase(oldRef);
                } else {
                    --oldRef->second;
                }
            }

            existing->second = outputScanCode;
        } else {
            s_activeSyntheticRebindOutputsBySource[sourceId] = outputScanCode;
        }

        size_t& refCount = s_activeSyntheticRebindOutputRefCounts[outputScanCode];
        sendKeyDown = (refCount == 0);
        ++refCount;
    }

    if (releaseScanCode != 0) {
        (void)SendSyntheticRebindOutput(releaseScanCode, false);
    }
    if (sendKeyDown) {
        (void)SendSyntheticRebindOutput(outputScanCode, true);
    }
}

static bool ReleaseTrackedSyntheticRebindOutputHold(uint64_t sourceId) {
    if (sourceId == 0) return false;

    UINT releaseScanCode = 0;
    {
        std::lock_guard<std::mutex> lock(s_activeSyntheticRebindOutputsMutex);

        const auto existing = s_activeSyntheticRebindOutputsBySource.find(sourceId);
        if (existing == s_activeSyntheticRebindOutputsBySource.end()) {
            return false;
        }

        releaseScanCode = existing->second;
        s_activeSyntheticRebindOutputsBySource.erase(existing);

        auto refCount = s_activeSyntheticRebindOutputRefCounts.find(releaseScanCode);
        if (refCount == s_activeSyntheticRebindOutputRefCounts.end()) {
            releaseScanCode = 0;
        } else if (refCount->second <= 1) {
            s_activeSyntheticRebindOutputRefCounts.erase(refCount);
        } else {
            --refCount->second;
            releaseScanCode = 0;
        }
    }

    if (releaseScanCode != 0) {
        (void)SendSyntheticRebindOutput(releaseScanCode, false);
    }
    return true;
}

static void ReleaseAllTrackedSyntheticRebindOutputHolds() {
    std::vector<UINT> scanCodesToRelease;
    {
        std::lock_guard<std::mutex> lock(s_activeSyntheticRebindOutputsMutex);
        if (s_activeSyntheticRebindOutputRefCounts.empty()) {
            s_activeSyntheticRebindOutputsBySource.clear();
            return;
        }

        scanCodesToRelease.reserve(s_activeSyntheticRebindOutputRefCounts.size());
        for (const auto& [scanCodeWithFlags, refCount] : s_activeSyntheticRebindOutputRefCounts) {
            if (refCount != 0) {
                scanCodesToRelease.push_back(scanCodeWithFlags);
            }
        }

        s_activeSyntheticRebindOutputsBySource.clear();
        s_activeSyntheticRebindOutputRefCounts.clear();
    }

    for (const UINT scanCodeWithFlags : scanCodesToRelease) {
        (void)SendSyntheticRebindOutput(scanCodeWithFlags, false);
    }
}

static void ReleaseSuppressedLowLevelRebindKeys(HWND hWnd) {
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

void ReleaseHeldPassthroughRebindSources(HWND hWnd) {
    std::vector<LowLevelSuppressedKeyState> toRelease;
    {
        // A source held since before the rebinds went off: its repeats may have pressed the raw key in the game.
        std::lock_guard<std::mutex> lock(s_heldKeyRebindOutputsMutex);
        for (const auto& [sourceId, held] : s_heldKeyRebinds) {
            const DWORD sourceVk = static_cast<DWORD>(sourceId);
            const bool isMouseButton = sourceId != sourceVk;
            if (held.outputReleased && !isMouseButton) { toRelease.push_back({ sourceVk, GetScanCodeWithExtendedFlag(sourceVk) }); }
        }
    }
    {
        std::lock_guard<std::mutex> lock(s_passthroughHeldWhileDisabledMutex);
        // Only the keys a rebind now takes over. The game keeps getting the others, so they stay held.
        for (const auto& [vk, state] : s_passthroughHeldWhileDisabled) {
            const auto matches = [&, heldVk = vk](const KeyRebind& rebind) {
                return MatchesRebindSourceKey(heldVk, state.rawVk, rebind.fromKey);
            };
            if (FindPreferredEnabledKeyRebind(g_config.keyRebinds.rebinds, false, matches) ||
                FindPreferredEnabledKeyRebind(g_config.keyRebinds.rebinds, true, matches)) {
                toRelease.push_back(state);
            }
        }
        s_passthroughHeldWhileDisabled.clear();
    }

    if (!hWnd) { return; }
    for (const auto& state : toRelease) {
        const UINT msg = state.isSystemKey ? WM_SYSKEYUP : WM_KEYUP;
        const LPARAM lp = BuildKeyboardMessageLParam(state.scanCodeWithFlags, false, state.isSystemKey, 1, true, true);
        (void)CallGameWindowProc(g_originalWndProc, hWnd, msg, static_cast<WPARAM>(state.rawVk), lp);
    }
}

void ReleaseRebindOutputs(HWND hWnd) {
    s_systemAltTabPassthroughActive = false;

    ReleaseAllTrackedSyntheticRebindOutputHolds();
    ReleaseAllHeldShiftRebindOutputs(hWnd);
    ReleaseAllHeldKeyRebindOutputs(hWnd);

    std::lock_guard<std::mutex> lock(s_heldKeyRebindOutputsMutex);
    for (auto& [sourceId, held] : s_heldKeyRebinds) {
        (void)sourceId;
        held.outputReleased = true;
    }
}

void ReleaseActiveLowLevelRebindKeys(HWND hWnd) {
    ReleaseSuppressedLowLevelRebindKeys(hWnd);
    ReleaseRebindOutputs(hWnd);
    ForgetHeldKeyRebinds();

    {
        std::lock_guard<std::mutex> lock(s_passthroughHeldWhileDisabledMutex);
        s_passthroughHeldWhileDisabled.clear();
    }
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

static bool SendSyntheticRebindOutput(UINT scanCodeWithFlags, bool keyDown) {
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

size_t GetActiveSyntheticRebindOutputCountForTest() {
    std::lock_guard<std::mutex> lock(s_activeSyntheticRebindOutputsMutex);
    return s_activeSyntheticRebindOutputsBySource.size();
}

void ResetExactKeyboardMessageStateForTest() {
    ResetExactKeyboardMessageState();
    ForgetHeldKeyRebinds();
}

size_t GetUnreboundKeyDownCountForTest() { return s_unreboundKeyDownVks.size(); }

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

void ResetHotkeyRuntimeStateForTest() {
    s_bestMatchKeyCount = 0;
    s_bestMatchKeyCountByMainVk.clear();
    s_activeHoldHotkey.reset();
    ResetHotkeyPressRecords();
    s_shiftHotkeyPollState = {};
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

void SetPhysicalModifierDownForTest(DWORD vk, bool isDown) { s_physicalModifierDownOverridesForTests[vk] = isDown; }

void ResetPhysicalModifierStateForTest() { s_physicalModifierDownOverridesForTests.clear(); }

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

DWORD ResolveTrackedKeyboardVkFromMessageForTest(UINT uMsg, WPARAM wParam, LPARAM lParam) {
    return ResolveTrackedKeyboardVkFromMessage(uMsg, wParam, lParam);
}

bool IsDeepSuppressionEligibleSourceVkForTest(DWORD vk) { return IsDeepSuppressionEligibleSourceVk(vk); }

bool ShouldDeepSuppressRebindForTest(DWORD fromKey, DWORD toKey) {
    KeyRebind rebind{};
    rebind.enabled = true;
    rebind.fromKey = fromKey;
    rebind.toKey = toKey;
    const DWORD triggerVk = NormalizeModifierVkFromConfig(rebind.toKey, 0);
    return ShouldDeepSuppressModifierForRebind(rebind, fromKey, fromKey, true, false, triggerVk);
}
#endif

static SdlMouseApi s_sdlMouseApi;
// Set while this thread queues a rebind's own mouse output, which must not be mistaken for the physical button.
static thread_local bool t_pushingSdlMouseOutput = false;

// The SDL3 window that has the keyboard focus and is in relative mouse mode, or 0 (always 0 on GLFW and LWJGL 2).
static uint32_t GetRelativeMouseSdlWindowId() {
    if (!s_sdlMouseApi.pushEvent) {
        const HMODULE sdl = GetModuleHandleW(L"SDL3.dll");
        if (!sdl) return 0;
        SdlMouseApi api;
        const auto resolve = [&](auto& function, const char* name) {
            function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(GetProcAddress(sdl, name));
        };
        resolve(api.getKeyboardFocus, "SDL_GetKeyboardFocus");
        resolve(api.getWindowId, "SDL_GetWindowID");
        resolve(api.getWindowRelativeMouseMode, "SDL_GetWindowRelativeMouseMode");
        resolve(api.pushEvent, "SDL_PushEvent");
        resolve(api.getMouseState, "SDL_GetMouseState");
        resolve(api.filterEvents, "SDL_FilterEvents");
        if (!api.getKeyboardFocus || !api.getWindowId || !api.getWindowRelativeMouseMode || !api.pushEvent || !api.getMouseState) return 0;
        s_sdlMouseApi = api;
    }

    void* window = s_sdlMouseApi.getKeyboardFocus();
    if (!window || !s_sdlMouseApi.getWindowRelativeMouseMode(window)) return 0;
    return s_sdlMouseApi.getWindowId(window);
}

static constexpr uint32_t kSdlEventMouseButtonDown = 0x401;
static constexpr uint32_t kSdlEventMouseButtonUp = 0x402;
static constexpr uint32_t kSdlEventMouseWheel = 0x403;

// Layouts of SDL3's SDL_MouseButtonEvent and SDL_MouseWheelEvent inside the 128-byte SDL_Event union.
struct SdlMouseButtonEvent {
    uint32_t type;
    uint32_t reserved;
    uint64_t timestamp;
    uint32_t windowID;
    uint32_t which;
    uint8_t button;
    bool down;
    uint8_t clicks;
    uint8_t padding;
    float x;
    float y;
};
struct SdlMouseWheelEvent {
    uint32_t type;
    uint32_t reserved;
    uint64_t timestamp;
    uint32_t windowID;
    uint32_t which;
    float x;
    float y;
    uint32_t direction;
    float mouseX;
    float mouseY;
    int32_t integerX;
    int32_t integerY;
};
union SdlMouseEvent {
    SdlMouseButtonEvent button;
    SdlMouseWheelEvent wheel;
    uint8_t padding[128];
};
static_assert(offsetof(SdlMouseButtonEvent, x) == 28 && offsetof(SdlMouseWheelEvent, y) == 28 && sizeof(SdlMouseEvent) == 128,
              "SDL mouse event layout");

static constexpr DWORD kSdlMouseButtonVks[] = { 0, VK_LBUTTON, VK_MBUTTON, VK_RBUTTON, VK_XBUTTON1, VK_XBUTTON2 };
// In SdlMouseButtonEvent::padding, which SDL does not use: marks a rebind's output in the event queue.
static constexpr uint8_t kSdlRebindOutputMark = 0xA7;

static void PushSdlMouseEvent(SdlMouseEvent& event) {
    t_pushingSdlMouseOutput = true;
    (void)s_sdlMouseApi.pushEvent(&event);
    t_pushingSdlMouseOutput = false;
}

static void PushSdlMouseButton(uint32_t windowId, DWORD buttonVk, bool down) {
    const auto button = std::find(std::begin(kSdlMouseButtonVks), std::end(kSdlMouseButtonVks), buttonVk);
    if (button == std::end(kSdlMouseButtonVks)) return;

    SdlMouseEvent event{};
    event.button.type = down ? kSdlEventMouseButtonDown : kSdlEventMouseButtonUp;
    event.button.windowID = windowId;
    event.button.button = static_cast<uint8_t>(button - std::begin(kSdlMouseButtonVks));
    event.button.down = down;
    event.button.clicks = 1;
    event.button.padding = kSdlRebindOutputMark;
    (void)s_sdlMouseApi.getMouseState(&event.button.x, &event.button.y);
    PushSdlMouseEvent(event);
}

static void PushSdlMouseWheel(uint32_t windowId, int wheelDelta) {
    SdlMouseEvent event{};
    event.wheel.type = kSdlEventMouseWheel;
    event.wheel.windowID = windowId;
    event.wheel.y = static_cast<float>(wheelDelta) / WHEEL_DELTA;
    event.wheel.integerY = wheelDelta / WHEEL_DELTA;
    (void)s_sdlMouseApi.getMouseState(&event.wheel.mouseX, &event.wheel.mouseY);
    PushSdlMouseEvent(event);
}

static bool DoesRebindReplaceSdlMouseSource(DWORD sourceVk) {
    if (!g_nativeCursorGrabbed.load(std::memory_order_acquire)) return false;

    const auto cfg = GetConfigSnapshot();
    if (!cfg || !cfg->keyRebinds.enabled) return false;
    // A hotkey on this button can take the press instead of the rebind and leave the raw button to the game. Only the
    // window thread can tell; it removes the press from the queue if the rebind takes it.
    const auto isMainKey = [&](const std::vector<DWORD>& keys) { return !keys.empty() && keys.back() == sourceVk; };
    for (const auto& hotkey : cfg->hotkeys) {
        if (isMainKey(hotkey.keys)) return false;
        for (const auto& alt : hotkey.altSecondaryModes) {
            if (isMainKey(alt.keys)) return false;
        }
    }
    for (const auto& hotkey : cfg->sensitivityHotkeys) {
        if (isMainKey(hotkey.keys)) return false;
    }
    return FindPreferredEnabledKeyRebind(cfg->keyRebinds.rebinds, false,
                                         [&](const KeyRebind& rebind) { return rebind.fromKey == sourceVk; }) != nullptr;
}

// The last press of an SDL button that ran through the event filter.
struct SdlMousePress {
    uint64_t timestamp = 0; // SDL's own. The queued event keeps it.
    DWORD tick = 0;
    bool seen = false;
    bool hidden = false;
};
static SdlMousePress s_lastSdlMousePresses[std::size(kSdlMouseButtonVks)];
// The message time of a press the window procedure took before SDL queued it.
static std::optional<DWORD> s_hideLateSdlMousePresses[std::size(kSdlMouseButtonVks)];
static std::mutex s_sdlMousePressMutex;

// SDL's raw input thread and the window procedure get the same press at about the same time.
static bool IsSameMousePressTime(DWORD sdlTick, DWORD messageTime) {
    constexpr int kMaxDifferenceMs = 50;
    return std::abs(static_cast<int>(sdlTick - messageTime)) <= kMaxDifferenceMs;
}

static void ForgetHiddenSdlMousePresses() {
    std::lock_guard<std::mutex> lock(s_sdlMousePressMutex);
    s_hiddenSdlMouseButtons.store(0);
    for (auto& messageTime : s_hideLateSdlMousePresses) { messageTime.reset(); }
}

struct SdlMousePressRemoval {
    uint8_t button = 0;
    uint64_t timestamp = 0;
    bool removedPress = false;
    bool removedRelease = false;
};

static bool KeepSdlEventDuringPressRemoval(void* userdata, void* sdlEvent) {
    auto& removal = *static_cast<SdlMousePressRemoval*>(userdata);
    const auto& event = static_cast<const SdlMouseEvent*>(sdlEvent)->button;
    const bool isPress = event.type == kSdlEventMouseButtonDown;
    if ((!isPress && event.type != kSdlEventMouseButtonUp) || event.button != removal.button || event.padding == kSdlRebindOutputMark) {
        return true;
    }
    bool& removed = isPress ? removal.removedPress : removal.removedRelease;
    if (removed || (isPress ? event.timestamp != removal.timestamp : !removal.removedPress)) return true;
    removed = true;
    return false;
}

// Called for a mouse press the window procedure keeps from the game. In relative mouse mode the press also went to SDL's
// queue, which the game reads after the window messages. Takes it out again, together with its release. If the game
// already has the press, it gets the release too.
static void HideSdlMousePressFromGame(DWORD buttonVk) {
    if (GetRelativeMouseSdlWindowId() == 0 || !s_sdlMouseApi.filterEvents) return;
    const auto found = std::find(std::begin(kSdlMouseButtonVks), std::end(kSdlMouseButtonVks), buttonVk);
    if (found == std::end(kSdlMouseButtonVks)) return;
    const size_t button = static_cast<size_t>(found - std::begin(kSdlMouseButtonVks));
    const DWORD messageTime = GetInputEventTime();

    std::lock_guard<std::mutex> lock(s_sdlMousePressMutex);
    SdlMousePress& press = s_lastSdlMousePresses[button];
    if (!press.seen || !IsSameMousePressTime(press.tick, messageTime)) {
        s_hideLateSdlMousePresses[button] = messageTime;
        return;
    }
    press.seen = false; // each press has one message
    if (press.hidden) return;

    SdlMousePressRemoval removal;
    removal.button = static_cast<uint8_t>(button);
    removal.timestamp = press.timestamp;
    s_sdlMouseApi.filterEvents(&KeepSdlEventDuringPressRemoval, &removal);
    if (removal.removedPress && !removal.removedRelease) { s_hiddenSdlMouseButtons.fetch_or(1u << button); }
}

// False if the button is also a hotkey's main key and that hotkey, as older versions did, leaves the button to the game.
static bool CanHideRebindSourceMouseButton(const Config& cfg, DWORD buttonVk) {
    const auto isMainKey = [&](const std::vector<DWORD>& keys) { return !keys.empty() && keys.back() == buttonVk; };
    return std::none_of(cfg.hotkeys.begin(), cfg.hotkeys.end(),
                        [&](const HotkeyConfig& hotkey) {
                            return !hotkey.blockGrabbedMouseButton &&
                                   (isMainKey(hotkey.keys) ||
                                    std::any_of(hotkey.altSecondaryModes.begin(), hotkey.altSecondaryModes.end(),
                                                [&](const AltSecondaryMode& alt) { return isMainKey(alt.keys); }));
                        }) &&
           std::none_of(cfg.sensitivityHotkeys.begin(), cfg.sensitivityHotkeys.end(),
                        [&](const SensitivityHotkeyConfig& hotkey) { return isMainKey(hotkey.keys); });
}

// Runs on SDL's raw input thread, and on the window thread for events SDL queues from window messages.
bool ShouldHideSdlMouseEventFromGame(const void* sdlEvent) {
    if (!sdlEvent || t_pushingSdlMouseOutput) return false;

    const auto& event = *static_cast<const SdlMouseEvent*>(sdlEvent);
    if (event.button.type == kSdlEventMouseWheel && event.wheel.y != 0.0f) {
        return DoesRebindReplaceSdlMouseSource(event.wheel.y > 0.0f ? VK_TOOLSCREEN_SCROLL_UP : VK_TOOLSCREEN_SCROLL_DOWN);
    }
    if (event.button.type != kSdlEventMouseButtonDown && event.button.type != kSdlEventMouseButtonUp) return false;
    if (event.button.button == 0 || event.button.button >= std::size(kSdlMouseButtonVks)) return false;

    // A release follows its press, whatever the config and the cursor do in between. The game would take the release of
    // a press it never saw for the release of the same button held by another rebind.
    const uint32_t buttonBit = 1u << event.button.button;
    std::lock_guard<std::mutex> lock(s_sdlMousePressMutex);
    if (event.button.type == kSdlEventMouseButtonUp) return (s_hiddenSdlMouseButtons.fetch_and(~buttonBit) & buttonBit) != 0;

    const DWORD tick = GetTickCount();
    const std::optional<DWORD> lateMessageTime = std::exchange(s_hideLateSdlMousePresses[event.button.button], std::nullopt);
    const bool hide = DoesRebindReplaceSdlMouseSource(kSdlMouseButtonVks[event.button.button]) ||
                      (lateMessageTime && IsSameMousePressTime(tick, *lateMessageTime));
    s_lastSdlMousePresses[event.button.button] = { event.button.timestamp, tick, true, hide };
    if (hide) {
        s_hiddenSdlMouseButtons.fetch_or(buttonBit);
    } else {
        s_hiddenSdlMouseButtons.fetch_and(~buttonBit);
    }
    return hide;
}

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
void SetSdlMouseApiForTest(const SdlMouseApi& api) { s_sdlMouseApi = api; }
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

    std::lock_guard<std::mutex> lock(s_heldKeyRebindOutputsMutex);
    for (const auto& button : kButtons) {
        if (button.vk == ownButtonVk || (flags & button.flag) == 0) continue;
        if (s_heldKeyRebinds.contains(BuildSyntheticRebindOutputSourceId(button.vk, 0, true)) ||
            s_hotkeyPressDispositions[button.vk] == HotkeyKeyDownDisposition::Blocked) {
            flags &= ~button.flag;
        }
    }
    for (const auto& [sourceId, out] : s_heldKeyRebindOutputs) {
        (void)sourceId;
        // SDL never recorded a queued press, so a flag for it would press the button a second time.
        if (out.mouseButtonVk == 0 || out.mouseButtonVk == ownButtonVk || out.sdlWindowId != 0) continue;
        for (const auto& button : kButtons) {
            if (button.vk == out.mouseButtonVk) { flags |= button.flag; }
        }
    }
    return flags;
}

static WPARAM ApplyGameMouseKeyFlags(UINT uMsg, WPARAM wParam) {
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

static InputHandlerResult ExecuteMatchedKeyRebind(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam, DWORD rawVkCode, DWORD vkCode,
                                                  bool isMouseButton, bool isKeyDown, bool isAutoRepeatKeyDown,
                                                  const KeyRebind& rebind) {
    if (IsConsumeOnlyKeyRebind(rebind)) {
        return { true, 0 };
    }

    const bool shiftLayerActive = IsShiftLayerActiveForRebind(rebind, vkCode, rawVkCode, isKeyDown);
    const DWORD defaultTextVK = NormalizeModifierVkFromConfig(rebind.fromKey);
    const DWORD effectiveCustomOutputVk = ResolveEffectiveCustomOutputVk(rebind, shiftLayerActive);
    const DWORD textVK = NormalizeModifierVkFromConfig((effectiveCustomOutputVk != 0) ? effectiveCustomOutputVk : defaultTextVK);
    const bool typedOutputDisabled = IsEffectiveTypedOutputDisabled(rebind, shiftLayerActive);
    const bool preferShiftedText =
        ResolvePreferredOutputShiftState(rebind, shiftLayerActive, IsShiftDownForIncomingEvent(vkCode, rawVkCode, isKeyDown));
    const bool sourceIsScrollWheel =
        IsMouseWheelPseudoVk(rebind.fromKey) || IsMouseWheelPseudoVk(vkCode) || IsMouseWheelPseudoVk(rawVkCode);

    const DWORD triggerVK = NormalizeModifierVkFromConfig(ResolveRebindTriggerVk(rebind, shiftLayerActive),
                                                          (rebind.useCustomOutput ? rebind.customOutputScanCode : 0));

    const bool isSystemKeyMsg = (uMsg == WM_SYSKEYDOWN || uMsg == WM_SYSKEYUP);
    const bool sourceIsAlt = IsAltVk(vkCode) || IsAltVk(rawVkCode);
    const bool altContextActive = isSystemKeyMsg && !sourceIsAlt;
    const bool outputIsAlt = IsAltVk(triggerVK);
    const bool outputHasAltContext = altContextActive || outputIsAlt;
    const bool outputUsesSystemMessage = outputHasAltContext;
    const UINT outputCharMsg = outputHasAltContext ? WM_SYSCHAR : WM_CHAR;

    if (ShouldMaskMenuModifierForRebind(rebind, vkCode, rawVkCode, isKeyDown, isAutoRepeatKeyDown, triggerVK)) {
        (void)SendMenuMaskKeyTap();
    }

    UINT outputScanCode = GetScanCodeWithExtendedFlag(triggerVK);
    if (rebind.useCustomOutput && rebind.customOutputScanCode != 0) {
        outputScanCode = ResolveOutputScanCode(triggerVK, rebind.customOutputScanCode);
    } else if (rebind.legacyPauseScanCode && triggerVK == VK_PAUSE) {
        outputScanCode = MapVirtualKey(VK_PAUSE, MAPVK_VK_TO_VSC_EX); // E1 1D, which the game reads as Right Ctrl.
    }
    const bool outputScanIsModifier = IsModifierScanCode(outputScanCode);

    auto buildMouseKeyState = [&](DWORD buttonVk, bool buttonDown) -> WORD {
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
    };

    auto resolveMouseButtonLParam = [&]() -> LPARAM {
        if (isMouseButton && uMsg != WM_MOUSEWHEEL && uMsg != WM_MOUSEHWHEEL) {
            return lParam;
        }

        POINT pt{};
        if (GetCursorPos(&pt) && ScreenToClient(hWnd, &pt)) {
            return MAKELPARAM(pt.x, pt.y);
        }

        RECT clientRect{};
        if (GetClientRect(hWnd, &clientRect)) {
            return MAKELPARAM((clientRect.right - clientRect.left) / 2, (clientRect.bottom - clientRect.top) / 2);
        }

        return lParam;
    };

    auto resolveMouseWheelLParam = [&]() -> LPARAM {
        if (uMsg == WM_MOUSEWHEEL || uMsg == WM_MOUSEHWHEEL) {
            return lParam;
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

        return lParam;
    };

    const bool fromKeyIsNonChar = isMouseButton || IsNonCharKeyVk(rebind.fromKey);
    auto emitTypedCharForSource = [&](LPARAM charLParam) {
        if (typedOutputDisabled) {
            return;
        }
        EmitRebindTypedChar(hWnd, rebind, shiftLayerActive, textVK, preferShiftedText, outputCharMsg, charLParam);
    };

    if (triggerVK == 0) {
        if (isKeyDown && fromKeyIsNonChar) {
            const UINT textScanCode = GetScanCodeWithExtendedFlag((effectiveCustomOutputVk != 0) ? textVK : defaultTextVK);
            const LPARAM charLParam = BuildKeyboardMessageLParam(textScanCode, true, outputHasAltContext, 1, false, false);
            emitTypedCharForSource(charLParam);
        }
        return { true, 0 };
    }

    if (IsMouseLikeVk(triggerVK)) {
        LRESULT mouseResult = 0;
        const bool fromKeyIsNonCharMouse = fromKeyIsNonChar;
        const uint32_t sdlWindowId = GetRelativeMouseSdlWindowId();

        // Letting the key go is not another notch.
        if (IsMouseWheelPseudoVk(triggerVK) && !isKeyDown && !rebind.scrollsAgainOnRelease) { return { true, 0 }; }

        if (IsMouseWheelPseudoVk(triggerVK) && sdlWindowId != 0) {
            PushSdlMouseWheel(sdlWindowId, GetMouseWheelDeltaForPseudoVk(triggerVK));
        } else if (IsMouseWheelPseudoVk(triggerVK)) {
            const WORD mkState = buildMouseKeyState(0, false);
            const WPARAM newWParam = MAKEWPARAM(mkState, static_cast<WORD>(GetMouseWheelDeltaForPseudoVk(triggerVK)));
            mouseResult = CallGameWindowProc(g_originalWndProc, hWnd, WM_MOUSEWHEEL, newWParam, resolveMouseWheelLParam());
        } else {
            const LPARAM mouseLParam = resolveMouseButtonLParam();
            auto dispatchMouseButton = [&](bool buttonDown) {
                if (sdlWindowId != 0) {
                    PushSdlMouseButton(sdlWindowId, triggerVK, buttonDown);
                    return;
                }

                UINT newMsg = 0;
                WORD mkState = buildMouseKeyState(triggerVK, buttonDown);
                WPARAM newWParam = mkState;

                if (triggerVK == VK_LBUTTON) {
                    newMsg = buttonDown ? WM_LBUTTONDOWN : WM_LBUTTONUP;
                } else if (triggerVK == VK_RBUTTON) {
                    newMsg = buttonDown ? WM_RBUTTONDOWN : WM_RBUTTONUP;
                } else if (triggerVK == VK_MBUTTON) {
                    newMsg = buttonDown ? WM_MBUTTONDOWN : WM_MBUTTONUP;
                } else if (triggerVK == VK_XBUTTON1) {
                    newMsg = buttonDown ? WM_XBUTTONDOWN : WM_XBUTTONUP;
                    newWParam = MAKEWPARAM(mkState, XBUTTON1);
                } else if (triggerVK == VK_XBUTTON2) {
                    newMsg = buttonDown ? WM_XBUTTONDOWN : WM_XBUTTONUP;
                    newWParam = MAKEWPARAM(mkState, XBUTTON2);
                }

                if (newMsg != 0) {
                    mouseResult = CallGameWindowProc(g_originalWndProc, hWnd, newMsg, newWParam, mouseLParam);
                }
            };

            if (sourceIsScrollWheel) {
                dispatchMouseButton(true);
                dispatchMouseButton(false);
            } else if (!isAutoRepeatKeyDown || sdlWindowId == 0) {
                // SDL ignores a press of a button that is already down, but takes every queued event as a new one, so repeats queue
                // none.
                //
                // Track the pressed button like a held key output, so the source's release (or a focus loss, GUI
                // open or rebind change in between) releases it even when this rebind no longer matches the keyup.
                // A repeat sends another press, which can follow such a release, so repeats are tracked as well.
                if (isKeyDown) {
                    HeldRebindOutput held;
                    held.mouseButtonVk = triggerVK;
                    held.sdlWindowId = sdlWindowId;
                    TrackHeldKeyRebindOutput(hWnd, BuildSyntheticRebindOutputSourceId(rawVkCode, lParam, isMouseButton), held,
                                             isAutoRepeatKeyDown);
                }
                dispatchMouseButton(isKeyDown);
            }
        }

        if (isKeyDown && fromKeyIsNonCharMouse) {
            const UINT textScanCode = GetScanCodeWithExtendedFlag(textVK);
            LPARAM charLParam = BuildKeyboardMessageLParam(textScanCode, true, outputHasAltContext, 1, false, false);
            emitTypedCharForSource(charLParam);
        }

        return { true, mouseResult };
    }
    UINT outputMsg = isKeyDown ? (outputUsesSystemMessage ? WM_SYSKEYDOWN : WM_KEYDOWN)
                               : (outputUsesSystemMessage ? WM_SYSKEYUP : WM_KEYUP);

    UINT repeatCount = 1;
    bool previousState = !isKeyDown;
    bool transitionState = !isKeyDown;
    if (!isMouseButton) {
        repeatCount = static_cast<UINT>(lParam & 0xFFFF);
        if (repeatCount == 0) repeatCount = 1;

        previousState = ((lParam & (1LL << 30)) != 0);
        transitionState = ((lParam & (1LL << 31)) != 0);
    }

    if (IsModifierVk(triggerVK) || outputScanIsModifier) {
        const uint64_t syntheticOutputSourceId = BuildSyntheticRebindOutputSourceId(rawVkCode, lParam, isMouseButton);
        const bool sourceIsModifier = IsModifierVk(rebind.fromKey) || IsModifierVk(vkCode) || IsModifierVk(rawVkCode);
        if (isAutoRepeatKeyDown && !sourceIsModifier) {
            return { true, 0 };
        }

        if (sourceIsScrollWheel) {
            (void)SendSyntheticRebindOutput(outputScanCode, true);
            (void)SendSyntheticRebindOutput(outputScanCode, false);
        } else {
            if (isKeyDown) {
                if (!isMouseButton) { MarkHiddenKeyOutputsModifier(static_cast<DWORD>(syntheticOutputSourceId)); }
                TrackSyntheticRebindOutputHold(syntheticOutputSourceId, outputScanCode);
            } else if (!ReleaseTrackedSyntheticRebindOutputHold(syntheticOutputSourceId)) {
                (void)SendSyntheticRebindOutput(outputScanCode, false);
            }
        }

        if (isKeyDown && fromKeyIsNonChar && !outputScanIsModifier) {
            const UINT textScanCode = GetScanCodeWithExtendedFlag(textVK);
            LPARAM charLParam =
                BuildKeyboardMessageLParam(textScanCode, true, outputHasAltContext, repeatCount, previousState, transitionState);
            emitTypedCharForSource(charLParam);
        }

        return { true, 0 };
    }

    const DWORD msgVk = [&]() -> DWORD {
        if (triggerVK == VK_LSHIFT || triggerVK == VK_RSHIFT) return VK_SHIFT;
        if (triggerVK == VK_LCONTROL || triggerVK == VK_RCONTROL) return VK_CONTROL;
        if (triggerVK == VK_LMENU || triggerVK == VK_RMENU) return VK_MENU;
        return triggerVK;
    }();

    if (sourceIsScrollWheel) {
        const UINT keyDownMsg = outputUsesSystemMessage ? WM_SYSKEYDOWN : WM_KEYDOWN;
        const UINT keyUpMsg = outputUsesSystemMessage ? WM_SYSKEYUP : WM_KEYUP;
        const LPARAM keyDownLParam = BuildKeyboardMessageLParam(outputScanCode, true, outputHasAltContext, 1, false, false);
        LRESULT keyResult = CallGameWindowProc(g_originalWndProc, hWnd, keyDownMsg, msgVk, keyDownLParam);
        const LPARAM keyUpLParam = BuildKeyboardMessageLParam(outputScanCode, false, outputHasAltContext, 1, true, true);
        keyResult = CallGameWindowProc(g_originalWndProc, hWnd, keyUpMsg, msgVk, keyUpLParam);

        if (fromKeyIsNonChar) {
            emitTypedCharForSource(keyDownLParam);
        }

        return { true, keyResult };
    }

    LPARAM newLParam =
        BuildKeyboardMessageLParam(outputScanCode, isKeyDown, outputHasAltContext, repeatCount, previousState, transitionState);

    const DWORD shiftSourceVk = isMouseButton ? 0 : NormalizeModifierVkFromKeyMessage(rawVkCode, lParam);
    if (shiftSourceVk == VK_LSHIFT || shiftSourceVk == VK_RSHIFT) {
        if (isKeyDown) {
            TrackHeldShiftRebindOutput(shiftSourceVk, { msgVk, outputScanCode, outputHasAltContext });
        } else {
            UntrackHeldShiftRebindOutput(shiftSourceVk);
        }
    } else {
        // The game takes a repeat of a key it does not consider down as a press, so repeats are tracked as well.
        if (isKeyDown) {
            const uint64_t heldKeySourceId = BuildSyntheticRebindOutputSourceId(rawVkCode, lParam, isMouseButton);
            TrackHeldKeyRebindOutput(hWnd, heldKeySourceId, { msgVk, outputScanCode, outputHasAltContext }, isAutoRepeatKeyDown);
        }
    }

    LRESULT keyResult = CallGameWindowProc(g_originalWndProc, hWnd, outputMsg, msgVk, newLParam);

    if (isKeyDown && fromKeyIsNonChar) {
        emitTypedCharForSource(newLParam);
    }

    return { true, keyResult };
}

static void TrackHeldShiftRebindOutput(DWORD sourceVk, const HeldRebindOutput& out) {
    std::lock_guard<std::mutex> lock(s_heldShiftRebindOutputsMutex);
    s_heldShiftRebindOutputs[sourceVk] = out;
}

static void UntrackHeldShiftRebindOutput(DWORD sourceVk) {
    std::lock_guard<std::mutex> lock(s_heldShiftRebindOutputsMutex);
    s_heldShiftRebindOutputs.erase(sourceVk);
}

// Sends the button-up for a held mouse-button rebind output, with the current modifier and button state and the
// cursor's client position, as the rebind's own release would.
static LRESULT InjectHeldMouseRebindOutputUp(HWND hWnd, const HeldRebindOutput& out) {
    const DWORD buttonVk = out.mouseButtonVk;
    const uint32_t sdlWindowId = out.sdlWindowId != 0 ? out.sdlWindowId : GetRelativeMouseSdlWindowId();
    if (sdlWindowId != 0) {
        PushSdlMouseButton(sdlWindowId, buttonVk, false);
        return 0;
    }

    WORD mk = 0;
    if ((GetKeyState(VK_CONTROL) & 0x8000) != 0) mk |= MK_CONTROL;
    if ((GetKeyState(VK_SHIFT) & 0x8000) != 0) mk |= MK_SHIFT;
    const auto addButton = [&](int vk, WORD mask) {
        if (vk != static_cast<int>(buttonVk) && (GetKeyState(vk) & 0x8000) != 0) mk |= mask;
    };
    addButton(VK_LBUTTON, MK_LBUTTON);
    addButton(VK_RBUTTON, MK_RBUTTON);
    addButton(VK_MBUTTON, MK_MBUTTON);
    addButton(VK_XBUTTON1, MK_XBUTTON1);
    addButton(VK_XBUTTON2, MK_XBUTTON2);
    mk = ResolveGameMouseKeyFlags(mk, buttonVk);

    UINT msg = 0;
    WPARAM wParam = mk;
    switch (buttonVk) {
    case VK_LBUTTON: msg = WM_LBUTTONUP; break;
    case VK_RBUTTON: msg = WM_RBUTTONUP; break;
    case VK_MBUTTON: msg = WM_MBUTTONUP; break;
    case VK_XBUTTON1: msg = WM_XBUTTONUP; wParam = MAKEWPARAM(mk, XBUTTON1); break;
    case VK_XBUTTON2: msg = WM_XBUTTONUP; wParam = MAKEWPARAM(mk, XBUTTON2); break;
    default: return 0;
    }

    LPARAM lParam = 0;
    POINT pt{};
    if (GetCursorPos(&pt) && ScreenToClient(hWnd, &pt)) {
        lParam = MAKELPARAM(pt.x, pt.y);
    } else {
        RECT clientRect{};
        if (GetClientRect(hWnd, &clientRect)) {
            lParam = MAKELPARAM((clientRect.right - clientRect.left) / 2, (clientRect.bottom - clientRect.top) / 2);
        }
    }
    return CallGameWindowProc(g_originalWndProc, hWnd, msg, wParam, lParam);
}

static LRESULT InjectHeldShiftRebindOutputKeyUp(HWND hWnd, const HeldRebindOutput& out) {
    if (out.mouseButtonVk != 0) return InjectHeldMouseRebindOutputUp(hWnd, out);
    const UINT keyUpMsg = out.altContext ? WM_SYSKEYUP : WM_KEYUP;
    const LPARAM lp = BuildKeyboardMessageLParam(out.outputScanCode, false, out.altContext, 1, true, true);
    return CallGameWindowProc(g_originalWndProc, hWnd, keyUpMsg, out.msgVk, lp);
}

static bool IsHeldShiftRebindOutputTracked(DWORD sourceVk) {
    std::lock_guard<std::mutex> lock(s_heldShiftRebindOutputsMutex);
    return s_heldShiftRebindOutputs.contains(sourceVk);
}

// releasedVk is the key the current event releases, or 0. HandleKeyRebinding releases its own output.
static void ReconcileHeldShiftRebindOutputs(HWND hWnd, DWORD releasedVk) {
    for (const DWORD shiftVk : { VK_LSHIFT, VK_RSHIFT }) {
        if (shiftVk != releasedVk && !IsPhysicalShiftKeyDown(shiftVk)) { (void)ReleaseTrackedSyntheticRebindOutputHold(shiftVk); }
    }

    std::vector<HeldRebindOutput> toRelease;
    {
        std::lock_guard<std::mutex> lock(s_heldShiftRebindOutputsMutex);
        if (s_heldShiftRebindOutputs.empty()) { return; }
        for (auto it = s_heldShiftRebindOutputs.begin(); it != s_heldShiftRebindOutputs.end();) {
            if (IsPhysicalShiftKeyDown(it->first)) {
                ++it;
            } else {
                toRelease.push_back(it->second);
                it = s_heldShiftRebindOutputs.erase(it);
            }
        }
    }
    for (const HeldRebindOutput& out : toRelease) {
        InjectHeldShiftRebindOutputKeyUp(hWnd, out);
    }
}

static void ReleaseAllHeldShiftRebindOutputs(HWND hWnd) {
    std::vector<HeldRebindOutput> toRelease;
    {
        std::lock_guard<std::mutex> lock(s_heldShiftRebindOutputsMutex);
        if (s_heldShiftRebindOutputs.empty()) { return; }
        for (const auto& entry : s_heldShiftRebindOutputs) { toRelease.push_back(entry.second); }
        s_heldShiftRebindOutputs.clear();
    }
    for (const HeldRebindOutput& out : toRelease) {
        InjectHeldShiftRebindOutputKeyUp(hWnd, out);
    }
}

static void TrackHeldKeyRebindOutput(HWND hWnd, uint64_t sourceId, const HeldRebindOutput& out, bool isAutoRepeat) {
    if (sourceId == 0 || (out.outputScanCode == 0 && out.mouseButtonVk == 0)) { return; }
    std::optional<HeldRebindOutput> replaced;
    {
        std::lock_guard<std::mutex> lock(s_heldKeyRebindOutputsMutex);
        const auto [it, inserted] = s_heldKeyRebindOutputs.try_emplace(sourceId, out);
        if (!inserted) {
            if (isAutoRepeat && (it->second.msgVk != out.msgVk || it->second.outputScanCode != out.outputScanCode ||
                                 it->second.mouseButtonVk != out.mouseButtonVk)) {
                replaced = it->second;
            }
            it->second = out;
        }
    }
    // A shift layer can change the output while the source stays held; the old output would never be released.
    if (replaced) { InjectHeldShiftRebindOutputKeyUp(hWnd, *replaced); }
}

// A source's key-up takes its rebind out of the record; a repeat only looks it up.
static std::optional<HeldKeyRebind> FindHeldKeyRebind(uint64_t sourceId, bool take) {
    std::lock_guard<std::mutex> lock(s_heldKeyRebindOutputsMutex);
    const auto it = s_heldKeyRebinds.find(sourceId);
    if (it == s_heldKeyRebinds.end()) { return std::nullopt; }
    std::optional<HeldKeyRebind> held = it->second;
    if (take) { s_heldKeyRebinds.erase(it); }
    return held;
}

static bool ReleaseTrackedHeldKeyRebindOutput(HWND hWnd, uint64_t sourceId, LRESULT& outResult) {
    if (sourceId == 0) { return false; }
    HeldRebindOutput out;
    {
        std::lock_guard<std::mutex> lock(s_heldKeyRebindOutputsMutex);
        auto it = s_heldKeyRebindOutputs.find(sourceId);
        if (it == s_heldKeyRebindOutputs.end()) { return false; }
        out = it->second;
        s_heldKeyRebindOutputs.erase(it);
    }
    outResult = InjectHeldShiftRebindOutputKeyUp(hWnd, out);
    return true;
}

static void ReleaseAllHeldKeyRebindOutputs(HWND hWnd) {
    std::vector<HeldRebindOutput> toRelease;
    {
        std::lock_guard<std::mutex> lock(s_heldKeyRebindOutputsMutex);
        if (s_heldKeyRebindOutputs.empty()) { return; }
        for (const auto& entry : s_heldKeyRebindOutputs) { toRelease.push_back(entry.second); }
        s_heldKeyRebindOutputs.clear();
    }
    for (const HeldRebindOutput& out : toRelease) {
        InjectHeldShiftRebindOutputKeyUp(hWnd, out);
    }
}

InputHandlerResult HandleKeyRebinding(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    switch (uMsg) {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYUP:
    case WM_MOUSEWHEEL:
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
        break;
    default:
        return { false, 0 };
    }
    PROFILE_SCOPE("HandleKeyRebinding");

    ScopedExactKeyboardMessageState scopedKeyboardMessageState(uMsg, wParam, lParam);

    if (uMsg == WM_KEYDOWN || uMsg == WM_SYSKEYDOWN || uMsg == WM_KEYUP || uMsg == WM_SYSKEYUP) {
        if (GetMessageExtraInfo() == kToolscreenInjectedExtraInfo) {
            return { false, 0 };
        }
    }

    DWORD rawVkCode = 0;
    DWORD vkCode = 0;
    bool isMouseButton = false;
    bool isKeyDown = false;

    if (uMsg == WM_KEYDOWN || uMsg == WM_SYSKEYDOWN) {
        rawVkCode = static_cast<DWORD>(wParam);
        isKeyDown = true;
    } else if (uMsg == WM_KEYUP || uMsg == WM_SYSKEYUP) {
        rawVkCode = static_cast<DWORD>(wParam);
        isKeyDown = false;
    } else if (uMsg == WM_MOUSEWHEEL) {
        const short wheelDelta = GET_WHEEL_DELTA_WPARAM(wParam);
        if (wheelDelta == 0) return { false, 0 };
        rawVkCode = (wheelDelta > 0) ? VK_TOOLSCREEN_SCROLL_UP : VK_TOOLSCREEN_SCROLL_DOWN;
        isMouseButton = true;
        isKeyDown = true;
    } else if (uMsg == WM_XBUTTONDOWN) {
        WORD xButton = GET_XBUTTON_WPARAM(wParam);
        rawVkCode = (xButton == XBUTTON1) ? VK_XBUTTON1 : VK_XBUTTON2;
        isMouseButton = true;
        isKeyDown = true;
    } else if (uMsg == WM_XBUTTONUP) {
        WORD xButton = GET_XBUTTON_WPARAM(wParam);
        rawVkCode = (xButton == XBUTTON1) ? VK_XBUTTON1 : VK_XBUTTON2;
        isMouseButton = true;
        isKeyDown = false;
    } else if (uMsg == WM_LBUTTONDOWN) {
        rawVkCode = VK_LBUTTON;
        isMouseButton = true;
        isKeyDown = true;
    } else if (uMsg == WM_LBUTTONUP) {
        rawVkCode = VK_LBUTTON;
        isMouseButton = true;
        isKeyDown = false;
    } else if (uMsg == WM_RBUTTONDOWN) {
        rawVkCode = VK_RBUTTON;
        isMouseButton = true;
        isKeyDown = true;
    } else if (uMsg == WM_RBUTTONUP) {
        rawVkCode = VK_RBUTTON;
        isMouseButton = true;
        isKeyDown = false;
    } else if (uMsg == WM_MBUTTONDOWN) {
        rawVkCode = VK_MBUTTON;
        isMouseButton = true;
        isKeyDown = true;
    } else if (uMsg == WM_MBUTTONUP) {
        rawVkCode = VK_MBUTTON;
        isMouseButton = true;
        isKeyDown = false;
    } else {
        return { false, 0 };
    }

    vkCode = rawVkCode;
    if (!isMouseButton && (uMsg == WM_KEYDOWN || uMsg == WM_SYSKEYDOWN || uMsg == WM_KEYUP || uMsg == WM_SYSKEYUP)) {
        vkCode = ResolveEffectiveKeyboardVkForMessage(uMsg, wParam, lParam);
    }

    const uint64_t syntheticOutputSourceId = BuildSyntheticRebindOutputSourceId(rawVkCode, lParam, isMouseButton);
    const bool isAutoRepeatKeyDown = !isMouseButton && isKeyDown && IsTrackedExactAutoRepeatKeyDown(uMsg, wParam, lParam);
    std::optional<HeldKeyRebind> heldRebind = FindHeldKeyRebind(syntheticOutputSourceId, !isAutoRepeatKeyDown);
    if (isKeyDown && !isAutoRepeatKeyDown) { heldRebind.reset(); }
    if (!isMouseButton && (rawVkCode == VK_SHIFT || rawVkCode == VK_LSHIFT || rawVkCode == VK_RSHIFT)) {
        ReconcileHeldShiftRebindOutputs(hWnd, isKeyDown ? 0 : static_cast<DWORD>(syntheticOutputSourceId));
    }
    if (!isKeyDown && ReleaseTrackedSyntheticRebindOutputHold(syntheticOutputSourceId)) {
        return { true, 0 };
    }
    if (!isKeyDown) {
        LRESULT releasedResult = 0;
        if (ReleaseTrackedHeldKeyRebindOutput(hWnd, syntheticOutputSourceId, releasedResult)) {
            return { true, releasedResult };
        }
    }

    const DWORD passthroughVk = isMouseButton ? rawVkCode : NormalizeModifierVkFromKeyMessage(rawVkCode, lParam);
    if (!isKeyDown && s_unreboundKeyDownVks.erase(passthroughVk) != 0) {
        return { false, 0 };
    }

    if (isMouseButton && g_showGui.load(std::memory_order_acquire)) { return { false, 0 }; }

    // Use config snapshot for thread-safe access to key rebinds
    auto rebindCfg = GetInputConfigSnapshotCachedForThread();
    const bool rebindsEnabled = rebindCfg && rebindCfg->keyRebinds.enabled;
    if (!rebindsEnabled) {
        if (!isMouseButton && !isAutoRepeatKeyDown) {
            std::lock_guard<std::mutex> lock(s_passthroughHeldWhileDisabledMutex);
            if (isKeyDown) {
                s_passthroughHeldWhileDisabled[passthroughVk] =
                    { rawVkCode, GetScanCodeWithExtendedFlagFromLParam(lParam), uMsg == WM_SYSKEYDOWN };
            } else {
                s_passthroughHeldWhileDisabled.erase(passthroughVk);
            }
        }
        return { false, 0 };
    }
    // The output is already up and the game never saw this press. A second release could end another key's hold.
    if (!isKeyDown && heldRebind && heldRebind->outputReleased && !IsHeldShiftRebindOutputTracked(passthroughVk)) {
        return { true, 0 };
    }
    const bool cursorVisible = IsGameCursorFree();

    const bool allowSystemAltTab = !isMouseButton && rebindCfg->keyRebinds.allowSystemAltTab;
    const bool currentIsAlt = !isMouseButton && (IsAltVk(vkCode) || IsAltVk(rawVkCode));
    const bool currentIsTab = !isMouseButton && (IsTabVk(vkCode) || IsTabVk(rawVkCode));

    if (allowSystemAltTab && currentIsTab && isKeyDown && IsAltCurrentlyDown()) {
        s_systemAltTabPassthroughActive = true;
    }

    if (allowSystemAltTab && currentIsTab && s_systemAltTabPassthroughActive) {
        if (!isKeyDown) {
            UpdateSystemAltTabPassthroughState();
        }
        return { false, 0 };
    }

    if (isAutoRepeatKeyDown && s_unreboundKeyDownVks.contains(passthroughVk)) { return { false, 0 }; }

    const DWORD matchVk = isMouseButton ? vkCode : NormalizeModifierVkFromKeyMessage(rawVkCode, lParam);
    const KeyRebind* matchedRebind =
        heldRebind ? &heldRebind->rebind : FindPreferredEnabledKeyRebindForInput(*rebindCfg, cursorVisible, matchVk, rawVkCode);
    const bool sourceStaysDown = isKeyDown && !IsMouseWheelPseudoVk(rawVkCode);
    if (matchedRebind != nullptr) {
        if (isKeyDown && !isAutoRepeatKeyDown) {
            s_unreboundKeyDownVks.erase(passthroughVk);
        }
        if (sourceStaysDown && !heldRebind) {
            std::lock_guard<std::mutex> lock(s_heldKeyRebindOutputsMutex);
            s_heldKeyRebinds[syntheticOutputSourceId] = { *matchedRebind };
        }
        if (isMouseButton && sourceStaysDown && CanHideRebindSourceMouseButton(*rebindCfg, rawVkCode)) {
            HideSdlMousePressFromGame(rawVkCode);
        }
        return ExecuteMatchedKeyRebind(hWnd, uMsg, wParam, lParam, rawVkCode, vkCode, isMouseButton, isKeyDown,
                                       isAutoRepeatKeyDown, *matchedRebind);
    }

    if (sourceStaysDown && !isAutoRepeatKeyDown) {
        s_unreboundKeyDownVks.insert(passthroughVk);
    }

    if (allowSystemAltTab && !isKeyDown && (currentIsAlt || currentIsTab)) {
        UpdateSystemAltTabPassthroughState();
    }

    return { false, 0 };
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

static const KeyRebind* FindPreferredEnabledKeyRebindForChar(const Config& cfg, bool cursorVisible, WCHAR inputChar,
                                                             DWORD sourceVk) {
    struct CachedLookup {
        uint64_t configVersion = ~uint64_t{ 0 };
        HKL keyboardLayout = nullptr;
        WCHAR inputChar = 0;
        DWORD sourceVk = 0;
        bool cursorVisible = false;
        bool valid = false;
        size_t matchedIndex = static_cast<size_t>(-1);
    };
    static thread_local CachedLookup cache;

    const uint64_t version = g_configSnapshotVersion.load(std::memory_order_acquire);
    const HKL keyboardLayout = GetKeyboardLayout(0);
    if (cache.valid && cache.configVersion == version && cache.keyboardLayout == keyboardLayout &&
        cache.inputChar == inputChar && cache.sourceVk == sourceVk && cache.cursorVisible == cursorVisible) {
        return cache.matchedIndex < cfg.keyRebinds.rebinds.size()
                   ? &cfg.keyRebinds.rebinds[cache.matchedIndex]
                   : nullptr;
    }

    const KeyRebind* match = FindPreferredEnabledKeyRebind(
        cfg.keyRebinds.rebinds,
        cursorVisible,
        [inputChar, sourceVk](const KeyRebind& rebind) {
            if (rebind.fromKey == 0 || (rebind.toKey == 0 && !IsConsumeOnlyKeyRebind(rebind))) return false;
            // Another key can type the same character, such as 1 on the numpad.
            if (sourceVk != 0 && !MatchesRebindSourceKey(sourceVk, sourceVk, rebind.fromKey)) return false;

            WCHAR fromUnshifted = 0;
            WCHAR fromShifted = 0;
            const bool hasFromUnshifted = TryTranslateVkToChar(rebind.fromKey, false, fromUnshifted);
            const bool hasFromShifted = TryTranslateVkToChar(rebind.fromKey, true, fromShifted);
            return (hasFromUnshifted && inputChar == fromUnshifted) ||
                   (hasFromShifted && inputChar == fromShifted);
        });

    cache.configVersion = version;
    cache.keyboardLayout = keyboardLayout;
    cache.inputChar = inputChar;
    cache.sourceVk = sourceVk;
    cache.cursorVisible = cursorVisible;
    cache.valid = true;
    cache.matchedIndex = match ? static_cast<size_t>(match - cfg.keyRebinds.rebinds.data()) : static_cast<size_t>(-1);
    return match;
}

InputHandlerResult HandleCharRebinding(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    if (uMsg != WM_CHAR && uMsg != WM_SYSCHAR) { return { false, 0 }; }
    PROFILE_SCOPE("HandleCharRebinding");

    auto charRebindCfg = GetInputConfigSnapshotCachedForThread();
    if (!charRebindCfg || !charRebindCfg->keyRebinds.enabled) { return { false, 0 }; }
    const bool logHotkeyDebug = charRebindCfg->debug.showHotkeyDebug &&
                                (lParam & (static_cast<LPARAM>(1) << 30)) == 0;
    const bool cursorVisible = IsGameCursorFree();

    WCHAR inputChar = static_cast<WCHAR>(wParam);
    const KeyRebind* matchedRebind =
        FindPreferredEnabledKeyRebindForChar(*charRebindCfg, cursorVisible, inputChar, GetPressedVkForChar(lParam));
    if (matchedRebind != nullptr) {
        const KeyRebind& rebind = *matchedRebind;
        if (IsConsumeOnlyKeyRebind(rebind)) {
            return { true, 0 };
        }

        const bool shiftDown = IsShiftCurrentlyDown();
        const bool shiftLayerActive = IsShiftLayerActive(rebind, shiftDown, IsCapsLockCurrentlyOn());
        const bool typedOutputDisabled = IsEffectiveTypedOutputDisabled(rebind, shiftLayerActive);
        const bool preferShiftedText = ResolvePreferredOutputShiftState(rebind, shiftLayerActive, shiftDown);

        if (typedOutputDisabled) {
            return { true, 0 };
        }

        if (shiftLayerActive && HasShiftLayerOutputUnicode(rebind)) {
            LRESULT r = SendUnicodeScalarAsCharMessage(hWnd, uMsg, (uint32_t)rebind.shiftLayerOutputUnicode, lParam);
            return { true, r };
        }

        if (!shiftLayerActive && rebind.useCustomOutput && rebind.customOutputUnicode != 0) {
            LRESULT r = SendUnicodeScalarAsCharMessage(hWnd, uMsg, (uint32_t)rebind.customOutputUnicode, lParam);
            return { true, r };
        }

        DWORD outputVK = ResolveEffectiveCustomOutputVk(rebind, shiftLayerActive);

        if (outputVK == 0) {
            if (RebindCannotType(rebind)) {
                if (logHotkeyDebug) {
                    Log("[REBIND WM_CHAR] Consuming char code " + std::to_string(static_cast<unsigned int>(inputChar)) +
                        " (trigger cannot type)");
                }
                return { true, 0 };
            }
            return { false, 0 };
        }

        outputVK = NormalizeModifierVkFromConfig(outputVK);

        WCHAR outputChar = 0;
        if (outputVK == VK_RETURN) {
            outputChar = L'\r';
        } else if (outputVK == VK_TAB) {
            outputChar = L'\t';
        } else if (outputVK == VK_BACK) {
            outputChar = L'\b';
        } else {
            BYTE ks[256] = {};
            if (GetKeyboardState(ks)) {
                ApplyPreferredOutputShiftState(rebind, shiftLayerActive, ks);
                (void)TryTranslateVkToCharWithKeyboardState(outputVK, ks, outputChar);
            }

            if (outputChar == 0) {
                (void)TryTranslateVkToCharPreferShiftState(outputVK, preferShiftedText, outputChar);
            }
        }

        if (outputChar == 0) {
            if (logHotkeyDebug) {
                Log("[REBIND WM_CHAR] Consuming char code " + std::to_string(static_cast<unsigned int>(inputChar)) +
                    " (output VK has no WM_CHAR)");
            }
            return { true, 0 };
        }

        if (logHotkeyDebug) {
            Log("[REBIND WM_CHAR] Remapping char code " + std::to_string(static_cast<unsigned int>(inputChar)) + " -> " +
                std::to_string(static_cast<unsigned int>(outputChar)));
        }

        return { true, CallGameWindowProc(g_originalWndProc, hWnd, uMsg, outputChar, lParam) };
    }
    return { false, 0 };
}

static void ResolveHotkeyPriority(UINT uMsg, WPARAM wParam, LPARAM lParam) {
    s_isGuiHotkeyPress = false;
    DWORD vkCode = 0;
    bool isKeyDownMessage = false;
    bool isKeyUpMessage = false;
    switch (uMsg) {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        vkCode = ResolveEffectiveKeyboardVkForMessage(uMsg, wParam, lParam);
        isKeyDownMessage = true;
        break;
    case WM_KEYUP:
    case WM_SYSKEYUP:
        vkCode = ResolveEffectiveKeyboardVkForMessage(uMsg, wParam, lParam);
        isKeyUpMessage = true;
        break;
    case WM_LBUTTONDOWN:
        vkCode = VK_LBUTTON;
        isKeyDownMessage = true;
        break;
    case WM_RBUTTONDOWN:
        vkCode = VK_RBUTTON;
        isKeyDownMessage = true;
        break;
    case WM_MBUTTONDOWN:
        vkCode = VK_MBUTTON;
        isKeyDownMessage = true;
        break;
    case WM_LBUTTONUP:
        vkCode = VK_LBUTTON;
        isKeyUpMessage = true;
        break;
    case WM_RBUTTONUP:
        vkCode = VK_RBUTTON;
        isKeyUpMessage = true;
        break;
    case WM_MBUTTONUP:
        vkCode = VK_MBUTTON;
        isKeyUpMessage = true;
        break;
    case WM_XBUTTONDOWN:
        vkCode = (GET_XBUTTON_WPARAM(wParam) == XBUTTON1) ? VK_XBUTTON1 : VK_XBUTTON2;
        isKeyDownMessage = true;
        break;
    case WM_XBUTTONUP:
        vkCode = (GET_XBUTTON_WPARAM(wParam) == XBUTTON1) ? VK_XBUTTON1 : VK_XBUTTON2;
        isKeyUpMessage = true;
        break;
    default:
        s_bestMatchKeyCount = 0;
        return;
    }

    if (isKeyUpMessage) {
        auto it = s_bestMatchKeyCountByMainVk.find(vkCode);
        s_bestMatchKeyCount = (it != s_bestMatchKeyCountByMainVk.end()) ? it->second : 0;
        if (it != s_bestMatchKeyCountByMainVk.end()) {
            s_bestMatchKeyCountByMainVk.erase(it);
        }
        return;
    }

    if (!isKeyDownMessage) {
        s_bestMatchKeyCount = 0;
        return;
    }

    s_bestMatchKeyCount = 0;

    // Skip resolution entirely for keys that aren't bound to any hotkey.
    if (!IsToolscreenRoutingKey(vkCode)) {
        s_bestMatchKeyCountByMainVk.erase(vkCode);
        return;
    }

    auto check = [&](const std::vector<DWORD>& keys, const std::vector<DWORD>& exclusions = {}) {
        if (MatchesHotkeyMainKeyEvent(keys, vkCode) && CheckHotkeyMatch(keys, vkCode, exclusions, false))
            s_bestMatchKeyCount = (std::max)(s_bestMatchKeyCount, keys.size());
    };

    const bool guiHotkeyMatches = MatchesPhysicalGuiHotkey(vkCode, 0);
    if (guiHotkeyMatches) { s_bestMatchKeyCount = g_config.guiHotkey.size(); }
    check(g_config.borderlessHotkey);
    check(g_config.imageOverlaysHotkey);
    check(g_config.windowOverlaysHotkey);
    check(g_config.ninjabrainOverlayHotkey);
    check(g_config.keyRebinds.toggleHotkey);

    for (const auto& hk : g_config.hotkeys) {
        check(hk.keys, hk.conditions.exclusions);
        for (const auto& alt : hk.altSecondaryModes)
            check(alt.keys, hk.conditions.exclusions);
    }

    for (const auto& sh : g_config.sensitivityHotkeys)
        check(sh.keys, sh.conditions.exclusions);

    s_bestMatchKeyCountByMainVk[vkCode] = s_bestMatchKeyCount;

    // A rebind can make another hotkey with as many keys match the same press. The GUI hotkey goes first.
    if (guiHotkeyMatches && s_bestMatchKeyCount == g_config.guiHotkey.size()) {
        s_isGuiHotkeyPress = true;
        ++s_bestMatchKeyCount;
    }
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

// The key or mouse button a message presses (or repeats), else 0.
static DWORD ResolveInputDownVk(UINT uMsg, WPARAM wParam, LPARAM lParam) {
    switch (uMsg) {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN: return ResolveEffectiveKeyboardVkForMessage(uMsg, wParam, lParam);
    case WM_LBUTTONDOWN: return VK_LBUTTON;
    case WM_RBUTTONDOWN: return VK_RBUTTON;
    case WM_MBUTTONDOWN: return VK_MBUTTON;
    case WM_XBUTTONDOWN: return GET_XBUTTON_WPARAM(wParam) == XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2;
    default: return 0;
    }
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
        BuildKeyboardMessageLParam(GetScanCodeWithExtendedFlag(vkCode), isKeyDown, false, 1, previousWasDown, !isKeyDown);

    ScopedExactKeyboardMessageState scopedKeyboardMessageState(uMsg, static_cast<WPARAM>(vkCode), lParam);

    ResolveHotkeyPriority(uMsg, static_cast<WPARAM>(vkCode), lParam);

    InputHandlerResult result = HandleBorderlessToggle(hWnd, uMsg, static_cast<WPARAM>(vkCode), lParam);
    if (result.consumed) return result;

    result = HandleImageOverlaysToggle(hWnd, uMsg, static_cast<WPARAM>(vkCode), lParam);
    if (result.consumed) return result;

    result = HandleWindowOverlaysToggle(hWnd, uMsg, static_cast<WPARAM>(vkCode), lParam);
    if (result.consumed) return result;

    result = HandleNinjabrainOverlayToggle(hWnd, uMsg, static_cast<WPARAM>(vkCode), lParam);
    if (result.consumed) return result;

    result = HandleKeyRebindsToggle(hWnd, uMsg, static_cast<WPARAM>(vkCode), lParam);
    if (result.consumed) return result;

    result = HandleGuiToggle(hWnd, uMsg, static_cast<WPARAM>(vkCode), lParam);
    if (result.consumed) return result;

    const std::string currentModeId = GetPublishedCurrentModeId();
    const std::string localGameState = GetPublishedGameState();
    return HandleHotkeys(hWnd, uMsg, static_cast<WPARAM>(vkCode), lParam, currentModeId, localGameState);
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
        !isLocalRepeatTagged && !g_showGui.load(std::memory_order_acquire) && !IsWindowOverlayFocused()) {
        const DWORD rawVk = static_cast<DWORD>(wParam);
        if (!IsToolscreenRoutingKey(rawVk)) {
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
    if (IsConfinedCursorAreaChange(hWnd, uMsg, lParam)) { (void)ApplyConfineCursorToGameWindow(); }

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

    // Such a repeat can trigger its hotkey again, but nothing else gets it.
    bool isRepeatOfBlockedPress = false;
    if (const DWORD downVk = ResolveInputDownVk(uMsg, wParam, lParam); downVk != 0) {
        if (IsTrackedExactAutoRepeatKeyDown(uMsg, wParam, lParam)) {
            if (downVk == VK_LCONTROL && s_isLeftControlFromAltGr) {
                if (g_showGui.load(std::memory_order_acquire) || IsWindowOverlayFocused()) return 0;
                return CallGameWindowProc(g_originalWndProc, hWnd, uMsg, wParam, lParam);
            }
            isRepeatOfBlockedPress = GetHotkeyPressDisposition(downVk) == HotkeyKeyDownDisposition::Blocked;
        } else {
            SetHotkeyPressDisposition(downVk, HotkeyKeyDownDisposition::None);
            if (downVk == VK_LCONTROL) { s_isLeftControlFromAltGr = false; }
            // The settings can take the release of a rebound mouse button, which leaves its record behind.
            if (IsMouseButtonVk(downVk)) { (void)FindHeldKeyRebind(BuildSyntheticRebindOutputSourceId(downVk, 0, true), true); }
            if (downVk == VK_LCONTROL && ConsumeAltGrControlPress(GetInputEventTime()) && !g_showGui.load(std::memory_order_acquire) &&
                !IsWindowOverlayFocused()) {
                // Nobody pressed this Ctrl, so it is no hotkey or rebind source. Its repeats and key-up follow it.
                s_unreboundKeyDownVks.insert(VK_LCONTROL);
                s_isLeftControlFromAltGr = true;
                return CallGameWindowProc(g_originalWndProc, hWnd, uMsg, wParam, lParam);
            }
        }
    }

    switch (uMsg) {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYUP:
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
    case WM_MBUTTONUP:
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP:
        ResolveHotkeyPriority(uMsg, wParam, lParam);
        break;
    default:
        s_bestMatchKeyCount = 0;
        break;
    }

    result = HandleBorderlessToggle(hWnd, uMsg, wParam, lParam);
    if (result.consumed) return result.result;

    result = HandleImageOverlaysToggle(hWnd, uMsg, wParam, lParam);
    if (result.consumed) return result.result;
    result = HandleWindowOverlaysToggle(hWnd, uMsg, wParam, lParam);
    if (result.consumed) return result.result;
    result = HandleNinjabrainOverlayToggle(hWnd, uMsg, wParam, lParam);
    if (result.consumed) return result.result;
    result = HandleKeyRebindsToggle(hWnd, uMsg, wParam, lParam);
    if (result.consumed) return result.result;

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

    if (!isRepeatOfBlockedPress) {
        result = HandleImGuiInput(hWnd, uMsg, wParam, lParam);
        if (result.consumed) return result.result;
    }

    result = HandleGuiToggle(hWnd, uMsg, wParam, lParam);
    if (result.consumed) return result.result;

    if (isRepeatOfBlockedPress && IsWindowOverlayFocused()) return 0;

    result = HandleWindowOverlayKeyboard(hWnd, uMsg, wParam, lParam);
    if (result.consumed) return result.result;

    result = HandleWindowOverlayMouse(hWnd, uMsg, wParam, lParam);
    if (result.consumed) {
        // The game did not see this press, so messages it gets during the hold must not report the button.
        if (const DWORD downVk = ResolveInputDownVk(uMsg, wParam, lParam); downVk != 0) { MarkHotkeyPressBlocked(downVk); }
        return result.result;
    }

    result = HandleGuiInputBlocking(hWnd, uMsg, wParam, lParam);
    if (result.consumed) return result.result;

    result = HandleActivate(hWnd, uMsg, wParam, lParam);
    if (result.consumed) return result.result;

    if (uMsg == WM_SIZE) {
        const std::string currentModeId = GetPublishedCurrentModeId();
        ForwardWmSizeToSdlWindow(hWnd, wParam, lParam, currentModeId);
        result = HandleWmSizeModeDimensions(hWnd, uMsg, wParam, lParam, currentModeId);
        if (result.consumed) return result.result;
    }

    wParam = ApplyGameMouseKeyFlags(uMsg, wParam);

    switch (uMsg) {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYUP:
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP: {
        const std::string currentModeId = GetPublishedCurrentModeId();
        const std::string localGameState = GetPublishedGameState();
        result = HandleHotkeys(hWnd, uMsg, wParam, lParam, currentModeId, localGameState);
        if (result.consumed) return result.result;
        break;
    }
    default:
        break;
    }
    if (isRepeatOfBlockedPress) return 0;

    // The translated SDL point belongs to this message only, however the message leaves.
    struct SdlTranslatedMousePointScope {
        ~SdlTranslatedMousePointScope() { t_sdlTranslatedMousePoint.active = false; }
    } sdlTranslatedMousePointScope;
    result = HandleMouseCoordinateTranslationPhase(hWnd, uMsg, wParam, lParam);
    if (result.consumed) return result.result;

    result = HandleCustomKeyNoRebind(hWnd, uMsg, wParam, lParam);
    if (result.consumed) return result.result;

    result = HandleKeyRebinding(hWnd, uMsg, wParam, lParam);
    if (result.consumed) return result.result;

    result = HandleCustomCharNoRebind(hWnd, uMsg, wParam, lParam);
    if (result.consumed) return result.result;

    result = HandleCharRebinding(hWnd, uMsg, wParam, lParam);
    if (result.consumed) return result.result;

    const LRESULT forwarded = CallGameWindowProc(g_originalWndProc, hWnd, uMsg, wParam, lParam);
    if (IsFocusGainMessage(uMsg) && s_deferredFocusRegainWmSizePending.exchange(false, std::memory_order_relaxed)) {
        QueueDeferredFocusRegainWmSize(hWnd);
    }
    return forwarded;
}


