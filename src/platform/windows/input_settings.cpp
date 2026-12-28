#include "platform/windows/input_settings.h"

#include "common/utils.h"
#include "gui/gui.h"
#include "input/key_repeat_timing.h"
#include "platform/windows/game_window.h"
#include "platform/windows/input_local_repeat.h"
#include "platform/windows/input_setting_override.h"
#include "platform/windows/window_attach.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <string>

int g_originalWindowsMouseSpeed = 0;                      // Original Windows mouse speed to restore on exit
std::atomic<bool> g_windowsMouseSpeedApplied{ false };
FILTERKEYS g_originalFilterKeys = { sizeof(FILTERKEYS) };
std::atomic<bool> g_filterKeysApplied{ false };
std::atomic<bool> g_originalFilterKeysCaptured{ false };

static constexpr wchar_t kMouseSpeedRecord[] = L"MouseSpeed";
static constexpr wchar_t kFilterKeysRecord[] = L"FilterKeys";

static bool ReadWindowsMouseSpeed(int& speed) { return SystemParametersInfo(SPI_GETMOUSESPEED, 0, &speed, 0) != FALSE; }

static bool WriteWindowsMouseSpeed(int speed) {
    return SystemParametersInfo(SPI_SETMOUSESPEED, 0, reinterpret_cast<void*>(static_cast<intptr_t>(speed)), 0) != FALSE;
}

static bool ReadFilterKeys(FILTERKEYS& filterKeys) {
    filterKeys.cbSize = sizeof(FILTERKEYS);
    return SystemParametersInfo(SPI_GETFILTERKEYS, sizeof(FILTERKEYS), &filterKeys, 0) != FALSE;
}

static bool WriteFilterKeys(FILTERKEYS filterKeys) {
    return SystemParametersInfo(SPI_SETFILTERKEYS, sizeof(FILTERKEYS), &filterKeys, 0) != FALSE;
}

// Flags are left out: Windows and the keyboard shortcut can change them without touching the timings.
static bool SameFilterKeysTimings(const FILTERKEYS& a, const FILTERKEYS& b) {
    return a.iWaitMSec == b.iWaitMSec && a.iDelayMSec == b.iDelayMSec && a.iRepeatMSec == b.iRepeatMSec && a.iBounceMSec == b.iBounceMSec;
}

// Undoes the mouse speed and key repeat of a game that was killed while it had focus.
void RestoreAbandonedInputSettings() {
    const InputSettingOverride::Lock lock;
    if (InputSettingOverride::RestoreAbandoned<int>(HKEY_CURRENT_USER, kMouseSpeedRecord, ReadWindowsMouseSpeed, std::equal_to<int>(),
                                                    WriteWindowsMouseSpeed)) {
        Log("Restored the Windows mouse speed left behind by a game that did not exit normally.");
    }
    if (InputSettingOverride::RestoreAbandoned<FILTERKEYS>(HKEY_CURRENT_USER, kFilterKeysRecord, ReadFilterKeys, SameFilterKeysTimings,
                                                           WriteFilterKeys)) {
        Log("Restored the key repeat settings left behind by a game that did not exit normally.");
    }
}

// Save the original Windows mouse speed setting
void SaveOriginalWindowsMouseSpeed() {
    int originalSpeed = 0;
    if (InputSettingOverride::ReadOriginal<int>(HKEY_CURRENT_USER, kMouseSpeedRecord, ReadWindowsMouseSpeed, std::equal_to<int>(),
                                                originalSpeed)) {
        g_originalWindowsMouseSpeed = originalSpeed;
        LogCategory("init", "Saved original Windows mouse speed: " + std::to_string(originalSpeed));
    } else {
        Log("WARNING: Failed to get current Windows mouse speed");
        if (g_originalWindowsMouseSpeed == 0) g_originalWindowsMouseSpeed = 10;
    }
}

static bool ShouldOwnGlobalInputState() {
    const HWND hwnd = g_minecraftHwnd.load(std::memory_order_relaxed);
    return IsWindowInForegroundTree(hwnd);
}

// Apply the configured Windows mouse speed (if enabled)
void platform::ApplyPointerSpeed() {
    const InputSettingOverride::Lock lock;
    if (!ShouldOwnGlobalInputState()) {
        platform::RestorePointerSpeed();
        return;
    }

    int targetSpeed = g_config.windowsMouseSpeed;

    if (targetSpeed == 0) {
        platform::RestorePointerSpeed();
        return;
    }

    if (targetSpeed < 1) targetSpeed = 1;
    if (targetSpeed > 20) targetSpeed = 20;

    // Not at startup: another instance may have had its own speed applied then.
    if (!g_windowsMouseSpeedApplied.load()) SaveOriginalWindowsMouseSpeed();
    InputSettingOverride::WriteRecord(HKEY_CURRENT_USER, kMouseSpeedRecord, g_originalWindowsMouseSpeed, targetSpeed);

    if (WriteWindowsMouseSpeed(targetSpeed)) {
        g_windowsMouseSpeedApplied.store(true);
        Log("Applied Windows mouse speed: " + std::to_string(targetSpeed));
    } else {
        Log("WARNING: Failed to set Windows mouse speed to: " + std::to_string(targetSpeed));
    }
}

// Restore the original Windows mouse speed on shutdown
void platform::RestorePointerSpeed() {
    const InputSettingOverride::Lock lock;
    if (g_windowsMouseSpeedApplied.load()) {
        if (InputSettingOverride::TakenOver<int>(HKEY_CURRENT_USER, kMouseSpeedRecord)) {
            Log("Left the Windows mouse speed to the instance that has focus now.");
        } else if (WriteWindowsMouseSpeed(g_originalWindowsMouseSpeed)) {
            InputSettingOverride::DeleteRecord(HKEY_CURRENT_USER, kMouseSpeedRecord);
            Log("Restored Windows mouse speed to: " + std::to_string(g_originalWindowsMouseSpeed));
        } else {
            Log("WARNING: Failed to restore Windows mouse speed");
        }
        g_windowsMouseSpeedApplied.store(false);
    }
}

void SaveOriginalKeyRepeatSettings() {
    FILTERKEYS original = { sizeof(FILTERKEYS) };
    if (InputSettingOverride::ReadOriginal<FILTERKEYS>(HKEY_CURRENT_USER, kFilterKeysRecord, ReadFilterKeys, SameFilterKeysTimings,
                                                       original)) {
        g_originalFilterKeys = original;
        g_originalFilterKeysCaptured.store(true);
        LogCategory("init", "Saved original FILTERKEYS: flags=0x" + std::to_string(g_originalFilterKeys.dwFlags) +
                                ", iDelayMSec=" + std::to_string(g_originalFilterKeys.iDelayMSec) +
                                ", iRepeatMSec=" + std::to_string(g_originalFilterKeys.iRepeatMSec));
    } else {
        Log("WARNING: Failed to get current FILTERKEYS settings");
    }
}

static int GetFallbackKeyboardDelayMs() {
    UINT keyboardDelay = 0;
    if (SystemParametersInfo(SPI_GETKEYBOARDDELAY, 0, &keyboardDelay, 0)) {
        keyboardDelay = (std::min)(keyboardDelay, 3u);
        return static_cast<int>((keyboardDelay + 1u) * 250u);
    }
    return 250;
}

static int GetFallbackKeyboardRepeatMs() {
    UINT keyboardSpeed = 31;
    if (SystemParametersInfo(SPI_GETKEYBOARDSPEED, 0, &keyboardSpeed, 0)) {
        keyboardSpeed = (std::min)(keyboardSpeed, 31u);
        const double repeatsPerSecond = 2.5 + (27.5 * (static_cast<double>(keyboardSpeed) / 31.0));
        if (repeatsPerSecond > 0.0) {
            return (std::max)(1, static_cast<int>(std::lround(1000.0 / repeatsPerSecond)));
        }
    }
    return 33;
}

// Windows fills in the FilterKeys timings even while FilterKeys is off, when they do not affect key repeat. Older
// versions used them anyway, and keyRepeatLegacyAuto keeps that for the configs they saved.
static bool UseOriginalFilterKeysTimings() {
    return g_originalFilterKeysCaptured.load(std::memory_order_acquire) &&
           (g_config.keyRepeatLegacyAuto || (g_originalFilterKeys.dwFlags & FKF_FILTERKEYSON) != 0);
}

static int GetSystemDefaultKeyRepeatStartDelayMs() {
    if (UseOriginalFilterKeysTimings() && g_originalFilterKeys.iDelayMSec > 0) {
        return g_originalFilterKeys.iDelayMSec;
    }
    return GetFallbackKeyboardDelayMs();
}

static int GetSystemDefaultKeyRepeatDelayMs() {
    if (UseOriginalFilterKeysTimings() && g_originalFilterKeys.iRepeatMSec > 0) {
        return g_originalFilterKeys.iRepeatMSec;
    }
    return GetFallbackKeyboardRepeatMs();
}

static bool ApplySystemKeyRepeatFilterKeys() {
    int configuredStartDelay = ClampKeyRepeatStartDelay(g_config.keyRepeatStartDelay, true);
    int configuredRepeatDelay = ClampKeyRepeatDelay(g_config.keyRepeatDelay, true);

    if (configuredStartDelay == -1 && configuredRepeatDelay == -1) {
        platform::RestoreKeyRepeat();
        return true;
    }

    // Not at startup: another instance may have had its own settings applied then.
    if (!g_filterKeysApplied.load(std::memory_order_acquire)) SaveOriginalKeyRepeatSettings();

    FILTERKEYS targetFilterKeys = { sizeof(FILTERKEYS) };
    targetFilterKeys.dwFlags = FKF_FILTERKEYSON;
    targetFilterKeys.iWaitMSec = 0;
    targetFilterKeys.iDelayMSec = (configuredStartDelay >= 0) ? configuredStartDelay : GetSystemDefaultKeyRepeatStartDelayMs();
    targetFilterKeys.iRepeatMSec = (configuredRepeatDelay >= 0) ? configuredRepeatDelay : GetSystemDefaultKeyRepeatDelayMs();
    targetFilterKeys.iBounceMSec = 0;

    InputSettingOverride::WriteRecord(HKEY_CURRENT_USER, kFilterKeysRecord, g_originalFilterKeys, targetFilterKeys);
    if (WriteFilterKeys(targetFilterKeys)) {
        g_filterKeysApplied.store(true, std::memory_order_release);
        Log("Applied FILTERKEYS settings: iDelayMSec=" + std::to_string(targetFilterKeys.iDelayMSec) +
            ", iRepeatMSec=" + std::to_string(targetFilterKeys.iRepeatMSec));
        return true;
    }

    Log("WARNING: Failed to apply FILTERKEYS settings: iDelayMSec=" + std::to_string(targetFilterKeys.iDelayMSec) +
        ", iRepeatMSec=" + std::to_string(targetFilterKeys.iRepeatMSec));
    return false;
}

void platform::ApplyKeyRepeat() {
    ResetLocalKeyRepeatState(g_subclassedHwnd.load(std::memory_order_acquire));
    const InputSettingOverride::Lock lock;
    if (!ShouldOwnGlobalInputState()) {
        platform::RestoreKeyRepeat();
        return;
    }

    (void)ApplySystemKeyRepeatFilterKeys();
}

void platform::RestoreKeyRepeat() {
    const InputSettingOverride::Lock lock;
    if (g_filterKeysApplied.load()) {
        if (InputSettingOverride::TakenOver<FILTERKEYS>(HKEY_CURRENT_USER, kFilterKeysRecord)) {
            Log("Left the FILTERKEYS settings to the instance that has focus now.");
        } else if (WriteFilterKeys(g_originalFilterKeys)) {
            InputSettingOverride::DeleteRecord(HKEY_CURRENT_USER, kFilterKeysRecord);
            Log("Restored original FILTERKEYS settings");
        } else {
            Log("WARNING: Failed to restore FILTERKEYS settings");
        }
        g_filterKeysApplied.store(false);
    }
}

namespace platform {

void GetSystemKeyRepeat(int& startDelayMs, int& repeatDelayMs) {
    startDelayMs = GetSystemDefaultKeyRepeatStartDelayMs();
    repeatDelayMs = GetSystemDefaultKeyRepeatDelayMs();
}

bool AreMouseButtonsSwapped() { return GetSystemMetrics(SM_SWAPBUTTON) != 0; }

} // namespace platform
