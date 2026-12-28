#include "platform/windows/input_local_repeat.h"

#include "common/utils.h"
#include "gui/gui.h"
#include "input/key_repeat_timing.h"
#include "input/key_rules.h"
#include "platform/keyboard.h"
#include "platform/windows/input_internal.h"
#include "platform/windows/window_attach.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

static constexpr UINT_PTR kToolscreenLocalKeyRepeatTimerId = 0x2A51;
static constexpr LPARAM kToolscreenLocalKeyRepeatMessageTag = (static_cast<LPARAM>(1) << 25);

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
static UINT ResolveLocalKeyRepeatOutputScanCode(DWORD rawVk, UINT incomingScanCodeWithFlags);
static bool TryResolveLocalKeyRepeatVkFromChar(WPARAM charCode, DWORD& outVk, UINT& outScanCodeWithFlags);

static bool IsLocalKeyRepeatTrackedKeyboardMessage(UINT uMsg) {
    return uMsg == WM_KEYDOWN || uMsg == WM_SYSKEYDOWN || uMsg == WM_KEYUP || uMsg == WM_SYSKEYUP;
}

static bool IsLocalKeyRepeatTrackedCharMessage(UINT uMsg) {
    return uMsg == WM_CHAR || uMsg == WM_SYSCHAR || uMsg == WM_DEADCHAR || uMsg == WM_SYSDEADCHAR;
}

bool HasLocalKeyRepeatTag(UINT uMsg, LPARAM lParam) {
    if (!IsLocalKeyRepeatTrackedKeyboardMessage(uMsg) && !IsLocalKeyRepeatTrackedCharMessage(uMsg)) {
        return false;
    }
    return (lParam & kToolscreenLocalKeyRepeatMessageTag) != 0;
}

LPARAM StripLocalKeyRepeatTag(LPARAM lParam) {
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
    state.scanCodeWithFlags = (scanCodeWithFlags != 0) ? scanCodeWithFlags : platform::KeyToScanCode(rawVk);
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
    retargetedState.scanCodeWithFlags = (scanCodeWithFlags != 0) ? scanCodeWithFlags : platform::KeyToScanCode(rawVk);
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

InputHandlerResult HandleLocalKeyRepeat(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam, bool isLocalRepeatTagged) {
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

static UINT ResolveLocalKeyRepeatOutputScanCode(DWORD rawVk, UINT incomingScanCodeWithFlags) {
    const UINT canonicalScanCodeWithFlags = platform::KeyToScanCode(rawVk);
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

    outScanCodeWithFlags = platform::KeyToScanCode(outVk);
    return outScanCodeWithFlags != 0;
}
