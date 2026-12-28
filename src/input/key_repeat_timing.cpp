#include "input/key_repeat_timing.h"

#include "config/config_defaults.h"
#include "gui/gui.h"
#include "platform/input_settings.h"

#include <algorithm>

int ClampKeyRepeatStartDelay(int value, bool useSystemKeyRepeat) {
    (void)useSystemKeyRepeat;
    if (value < 0) {
        return -1;
    }
    if (value < 100) {
        return 100;
    }

    value = (std::min)(value, 300);
    if (useSystemKeyRepeat) {
        return value;
    }
    return 100 + (((value - 100) + 2) / 5) * 5;
}

int ClampKeyRepeatDelay(int value, bool useSystemKeyRepeat) {
    if (value < 0) {
        return -1;
    }
    value = (std::max)(value, 1);
    return (std::min)(value, useSystemKeyRepeat ? 300 : 50);
}

bool GetEffectiveKeyRepeatTimings(int& outStartDelayMs, int& outRepeatDelayMs) {
    constexpr bool useSystemKeyRepeat = true;
    int configuredStartDelay = ClampKeyRepeatStartDelay(g_config.keyRepeatStartDelay, useSystemKeyRepeat);
    int configuredRepeatDelay = ClampKeyRepeatDelay(g_config.keyRepeatDelay, useSystemKeyRepeat);
    int autoStartDelay = ConfigDefaults::CONFIG_KEY_REPEAT_AUTO_START_DELAY_MS;
    int autoRepeatDelay = ConfigDefaults::CONFIG_KEY_REPEAT_AUTO_DELAY_MS;
    if (useSystemKeyRepeat && (configuredStartDelay < 0 || configuredRepeatDelay < 0)) {
        platform::GetSystemKeyRepeat(autoStartDelay, autoRepeatDelay);
    }
    outStartDelayMs = (configuredStartDelay >= 0) ? configuredStartDelay : autoStartDelay;
    outRepeatDelayMs = (configuredRepeatDelay >= 0) ? configuredRepeatDelay : autoRepeatDelay;
    outStartDelayMs = (std::max)(outStartDelayMs, 1);
    outRepeatDelayMs = (std::max)(outRepeatDelayMs, 1);
    return true;
}
