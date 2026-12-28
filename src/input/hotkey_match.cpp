#include "input/hotkey_match.h"

#include "common/i18n.h"
#include "common/profiler.h"
#include "common/utils.h"
#include "gui/gui.h"
#include "input/hotkeys.h"
#include "platform/keyboard.h"

#include <algorithm>
#include <utility>

bool MatchesConfiguredInputKeyEvent(KeyCode incomingVk, KeyCode incomingRawVk, KeyCode configuredKey) {
    if (configuredKey == 0) return false;
    if (incomingVk == configuredKey) return true;

    if (configuredKey == Key::Control) {
        return incomingVk == Key::LeftControl || incomingVk == Key::RightControl || incomingRawVk == Key::Control;
    }
    if (configuredKey == Key::Shift) {
        return incomingVk == Key::LeftShift || incomingVk == Key::RightShift || incomingRawVk == Key::Shift;
    }
    if (configuredKey == Key::Alt) {
        return incomingVk == Key::LeftAlt || incomingVk == Key::RightAlt || incomingRawVk == Key::Alt;
    }

    if (incomingRawVk == Key::Control && incomingVk == Key::Control && (configuredKey == Key::LeftControl || configuredKey == Key::RightControl)) {
        return true;
    }
    if (incomingRawVk == Key::Shift && incomingVk == Key::Shift && (configuredKey == Key::LeftShift || configuredKey == Key::RightShift)) {
        return true;
    }
    if (incomingRawVk == Key::Alt && incomingVk == Key::Alt && (configuredKey == Key::LeftAlt || configuredKey == Key::RightAlt)) {
        return true;
    }

    return false;
}

bool IsConfiguredInputKeyDown(KeyCode key) {
    auto isKeyboardKeyDown = [](KeyCode vk) {
        return platform::IsKeyDown(vk);
    };
    auto isMouseKeyDown = [](KeyCode vk) {
        return platform::IsKeyDownNow(vk);
    };

    switch (key) {
    case Key::Control:
        return isKeyboardKeyDown(Key::LeftControl) || isKeyboardKeyDown(Key::RightControl);
    case Key::LeftControl:
        return isKeyboardKeyDown(Key::LeftControl);
    case Key::RightControl:
        return isKeyboardKeyDown(Key::RightControl);
    case Key::Shift:
        return isKeyboardKeyDown(Key::LeftShift) || isKeyboardKeyDown(Key::RightShift);
    case Key::LeftShift:
        return isKeyboardKeyDown(Key::LeftShift);
    case Key::RightShift:
        return isKeyboardKeyDown(Key::RightShift);
    case Key::Alt:
        return isKeyboardKeyDown(Key::LeftAlt) || isKeyboardKeyDown(Key::RightAlt);
    case Key::LeftAlt:
        return isKeyboardKeyDown(Key::LeftAlt);
    case Key::RightAlt:
        return isKeyboardKeyDown(Key::RightAlt);
    case Key::MouseLeft:
    case Key::MouseRight:
    case Key::MouseMiddle:
    case Key::MouseX1:
    case Key::MouseX2:
        return isMouseKeyDown(key);
    default:
        return isKeyboardKeyDown(key);
    }
}

bool CheckHotkeyMatch(const std::vector<KeyCode>& keys, KeyCode wParam, const std::vector<KeyCode>& exclusionKeys, bool skipLiveKeyStateChecks,
                      size_t minKeyCount, KeyCode rawWParam, bool hasIncomingKeyState, bool incomingIsKeyDown, bool skipExclusionChecks,
                      bool isReleaseHotkey) {
    PROFILE_SCOPE_CAT("Hotkey Match Check", "Game Logic");
    if (keys.empty()) return false;
    if (keys.size() < minKeyCount) return false;

    auto isModifierKey = [](KeyCode key) {
        return key == Key::Control || key == Key::LeftControl || key == Key::RightControl || key == Key::Shift || key == Key::LeftShift || key == Key::RightShift ||
               key == Key::Alt || key == Key::LeftAlt || key == Key::RightAlt;
    };

    const bool lctrl_down = IsConfiguredInputKeyDown(Key::LeftControl);
    const bool rctrl_down = IsConfiguredInputKeyDown(Key::RightControl);
    const bool lshift_down = IsConfiguredInputKeyDown(Key::LeftShift);
    const bool rshift_down = IsConfiguredInputKeyDown(Key::RightShift);
    const bool lalt_down = IsConfiguredInputKeyDown(Key::LeftAlt);
    const bool ralt_down = IsConfiguredInputKeyDown(Key::RightAlt);
    const bool ctrl_down_now = lctrl_down || rctrl_down;
    const bool shift_down_now = lshift_down || rshift_down;
    const bool alt_down_now = lalt_down || ralt_down;

    auto matchesModifierFamilyEvent = [&](KeyCode key) {
        switch (key) {
        case Key::Control:
        case Key::LeftControl:
        case Key::RightControl:
            return wParam == Key::Control || wParam == Key::LeftControl || wParam == Key::RightControl || rawWParam == Key::Control;
        case Key::Shift:
        case Key::LeftShift:
        case Key::RightShift:
            return wParam == Key::Shift || wParam == Key::LeftShift || wParam == Key::RightShift || rawWParam == Key::Shift;
        case Key::Alt:
        case Key::LeftAlt:
        case Key::RightAlt:
            return wParam == Key::Alt || wParam == Key::LeftAlt || wParam == Key::RightAlt || rawWParam == Key::Alt;
        default:
            return false;
        }
    };

    auto getGenericModifierKey = [](KeyCode key) {
        switch (key) {
        case Key::Control:
        case Key::LeftControl:
        case Key::RightControl:
            return Key::Control;
        case Key::Shift:
        case Key::LeftShift:
        case Key::RightShift:
            return Key::Shift;
        case Key::Alt:
        case Key::LeftAlt:
        case Key::RightAlt:
            return Key::Alt;
        default:
            return key;
        }
    };

    auto isModifierDownNow = [&](KeyCode key) {
        switch (key) {
        case Key::Control:
            return ctrl_down_now;
        case Key::LeftControl:
            return lctrl_down;
        case Key::RightControl:
            return rctrl_down;
        case Key::Shift:
            return shift_down_now;
        case Key::LeftShift:
            return lshift_down;
        case Key::RightShift:
            return rshift_down;
        case Key::Alt:
            return alt_down_now;
        case Key::LeftAlt:
            return lalt_down;
        case Key::RightAlt:
            return ralt_down;
        default:
            return IsConfiguredInputKeyDown(key);
        }
    };

    if (!skipExclusionChecks) {
        for (KeyCode excluded_key : exclusionKeys) {
            bool excludedPressed = false;
            if (excluded_key == Key::Control) {
                excludedPressed = ctrl_down_now || platform::IsKeyHidden(Key::LeftControl) || platform::IsKeyHidden(Key::RightControl);
            } else if (excluded_key == Key::LeftControl) {
                excludedPressed = lctrl_down || platform::IsKeyHidden(Key::LeftControl);
            } else if (excluded_key == Key::RightControl) {
                excludedPressed = rctrl_down || platform::IsKeyHidden(Key::RightControl);
            } else if (excluded_key == Key::Shift) {
                excludedPressed = shift_down_now || platform::IsKeyHidden(Key::LeftShift) || platform::IsKeyHidden(Key::RightShift);
            } else if (excluded_key == Key::LeftShift) {
                excludedPressed = lshift_down || platform::IsKeyHidden(Key::LeftShift);
            } else if (excluded_key == Key::RightShift) {
                excludedPressed = rshift_down || platform::IsKeyHidden(Key::RightShift);
            } else if (excluded_key == Key::Alt) {
                excludedPressed = alt_down_now || platform::IsKeyHidden(Key::LeftAlt) || platform::IsKeyHidden(Key::RightAlt);
            } else if (excluded_key == Key::LeftAlt) {
                excludedPressed = lalt_down || platform::IsKeyHidden(Key::LeftAlt);
            } else if (excluded_key == Key::RightAlt) {
                excludedPressed = ralt_down || platform::IsKeyHidden(Key::RightAlt);
            } else {
                excludedPressed = IsConfiguredInputKeyDown(excluded_key) || platform::IsKeyHidden(excluded_key);
            }
            excludedPressed = excludedPressed || platform::IsKeyDownForEarlyEvent(excluded_key);

            if (excludedPressed) {
                if (g_config.debug.showHotkeyDebug) { Log("[Hotkey] FAIL: Exclusion key " + std::to_string(excluded_key) + " is pressed"); }
                return false;
            }
        }
    }

    KeyCode main_key = keys.back();

    bool requires_lctrl = false, requires_rctrl = false, requires_ctrl = false;
    bool requires_lshift = false, requires_rshift = false, requires_shift = false;
    bool requires_lalt = false, requires_ralt = false, requires_alt = false;

    if (!skipLiveKeyStateChecks) {
        for (size_t i = 0; i < keys.size() - 1; ++i) {
            KeyCode key = keys[i];
            if (key == Key::LeftControl)
                requires_lctrl = true;
            else if (key == Key::RightControl)
                requires_rctrl = true;
            else if (key == Key::Control)
                requires_ctrl = true;
            else if (key == Key::LeftShift)
                requires_lshift = true;
            else if (key == Key::RightShift)
                requires_rshift = true;
            else if (key == Key::Shift)
                requires_shift = true;
            else if (key == Key::LeftAlt)
                requires_lalt = true;
            else if (key == Key::RightAlt)
                requires_ralt = true;
            else if (key == Key::Alt)
                requires_alt = true;
        }
    }

    bool s_enableHotkeyDebug = g_config.debug.showHotkeyDebug;
    std::string keyCombo;

    if (s_enableHotkeyDebug) {
        keyCombo = GetKeyComboString(keys);
        Log("[Hotkey] Check: " + keyCombo + " vs keypress " + std::to_string(wParam));
    }

    // Handle modifier keys specially - Windows may report generic modifiers in wParam,
    // and release-style paths need to reason about post-event modifier state.
    const bool isModifierReleaseEvent = skipLiveKeyStateChecks && hasIncomingKeyState && !incomingIsKeyDown && isModifierKey(main_key) &&
                                        matchesModifierFamilyEvent(main_key);

    bool main_key_pressed = false;

    if (isModifierReleaseEvent) {
        const KeyCode genericModifierKey = getGenericModifierKey(main_key);
        const bool isSpecificModifierKey = main_key != genericModifierKey;

        if (isSpecificModifierKey && wParam == main_key) {
            main_key_pressed = true;
        } else if (isSpecificModifierKey && wParam != genericModifierKey) {
            main_key_pressed = false;
        } else {
            main_key_pressed = !isModifierDownNow(main_key);
        }
    } else {
        main_key_pressed = (main_key == wParam);
    }

    if (!main_key_pressed && !isModifierReleaseEvent) {
        switch (main_key) {
        case Key::Control:
            main_key_pressed = (wParam == Key::Control || wParam == Key::LeftControl || wParam == Key::RightControl);
            break;
        case Key::LeftControl:
            main_key_pressed = (wParam == Key::LeftControl) || (wParam == Key::Control && (skipLiveKeyStateChecks ? true : lctrl_down));
            break;
        case Key::RightControl:
            main_key_pressed = (wParam == Key::RightControl) || (wParam == Key::Control && (skipLiveKeyStateChecks ? true : rctrl_down));
            break;
        case Key::Shift:
            main_key_pressed = (wParam == Key::Shift || wParam == Key::LeftShift || wParam == Key::RightShift);
            break;
        case Key::LeftShift:
            main_key_pressed = (wParam == Key::LeftShift) || (wParam == Key::Shift && (skipLiveKeyStateChecks ? true : lshift_down));
            break;
        case Key::RightShift:
            main_key_pressed = (wParam == Key::RightShift) || (wParam == Key::Shift && (skipLiveKeyStateChecks ? true : rshift_down));
            break;
        case Key::Alt:
            main_key_pressed = (wParam == Key::Alt || wParam == Key::LeftAlt || wParam == Key::RightAlt);
            break;
        case Key::LeftAlt:
            main_key_pressed = (wParam == Key::LeftAlt) || (wParam == Key::Alt && (skipLiveKeyStateChecks ? true : lalt_down));
            break;
        case Key::RightAlt:
            main_key_pressed = (wParam == Key::RightAlt) || (wParam == Key::Alt && (skipLiveKeyStateChecks ? true : ralt_down));
            break;
        default:
            break;
        }
    }

    if (!main_key_pressed) {
        if (s_enableHotkeyDebug) { Log("[Hotkey] SKIP: main key " + std::to_string(main_key) + " != " + std::to_string(wParam)); }
        return false;
    }

    if (!skipLiveKeyStateChecks) {
        if (s_enableHotkeyDebug) {
            Log("[Hotkey] Modifiers - Need: LCtrl=" + std::to_string(requires_lctrl) + " RCtrl=" + std::to_string(requires_rctrl) +
                " Ctrl=" + std::to_string(requires_ctrl) + " LShift=" + std::to_string(requires_lshift) + " RShift=" +
                std::to_string(requires_rshift) + " Shift=" + std::to_string(requires_shift) + " LAlt=" + std::to_string(requires_lalt) +
                " RAlt=" + std::to_string(requires_ralt) + " Alt=" + std::to_string(requires_alt));
            Log("[Hotkey] Modifiers - Have: LCtrl=" + std::to_string(lctrl_down) + " RCtrl=" + std::to_string(rctrl_down) +
                " LShift=" + std::to_string(lshift_down) + " RShift=" + std::to_string(rshift_down) + " LAlt=" + std::to_string(lalt_down) +
                " RAlt=" + std::to_string(ralt_down));
        }

        if (requires_lctrl && !IsHotkeyPrefixKeyHeld(Key::LeftControl, isReleaseHotkey)) {
            if (s_enableHotkeyDebug) Log("[Hotkey] FAIL: Left Ctrl required but not pressed");
            return false;
        }
        if (requires_rctrl && !IsHotkeyPrefixKeyHeld(Key::RightControl, isReleaseHotkey)) {
            if (s_enableHotkeyDebug) Log("[Hotkey] FAIL: Right Ctrl required but not pressed");
            return false;
        }
        if (requires_ctrl && !IsHotkeyPrefixKeyHeld(Key::Control, isReleaseHotkey)) {
            if (s_enableHotkeyDebug) Log("[Hotkey] FAIL: Ctrl required but not pressed");
            return false;
        }
        if (requires_lshift && !IsHotkeyPrefixKeyHeld(Key::LeftShift, isReleaseHotkey)) {
            if (s_enableHotkeyDebug) Log("[Hotkey] FAIL: Left Shift required but not pressed");
            return false;
        }
        if (requires_rshift && !IsHotkeyPrefixKeyHeld(Key::RightShift, isReleaseHotkey)) {
            if (s_enableHotkeyDebug) Log("[Hotkey] FAIL: Right Shift required but not pressed");
            return false;
        }
        if (requires_shift && !IsHotkeyPrefixKeyHeld(Key::Shift, isReleaseHotkey)) {
            if (s_enableHotkeyDebug) Log("[Hotkey] FAIL: Shift required but not pressed");
            return false;
        }
        if (requires_lalt && !IsHotkeyPrefixKeyHeld(Key::LeftAlt, isReleaseHotkey)) {
            if (s_enableHotkeyDebug) Log("[Hotkey] FAIL: Left Alt required but not pressed");
            return false;
        }
        if (requires_ralt && !IsHotkeyPrefixKeyHeld(Key::RightAlt, isReleaseHotkey)) {
            if (s_enableHotkeyDebug) Log("[Hotkey] FAIL: Right Alt required but not pressed");
            return false;
        }
        if (requires_alt && !IsHotkeyPrefixKeyHeld(Key::Alt, isReleaseHotkey)) {
            if (s_enableHotkeyDebug) Log("[Hotkey] FAIL: Alt required but not pressed");
            return false;
        }

        for (size_t i = 0; i + 1 < keys.size(); ++i) {
            KeyCode requiredKey = keys[i];
            if (isModifierKey(requiredKey)) continue;
            if (requiredKey == 0) continue;

            if (!IsHotkeyPrefixKeyHeld(requiredKey, isReleaseHotkey)) {
                if (s_enableHotkeyDebug) {
                    Log("[Hotkey] FAIL: Required key " + std::to_string(requiredKey) + " is not pressed");
                }
                return false;
            }
        }
    } else {
        if (s_enableHotkeyDebug) { Log("[Hotkey] Skipping live key-state checks for release-style hotkey evaluation"); }
    }

    if (s_enableHotkeyDebug) {
        if (keyCombo.empty()) keyCombo = GetKeyComboString(keys);
        Log("[Hotkey] ✓ MATCH: " + keyCombo);
    }

    return true;
}

static std::vector<KeyCode> NormalizeKeysForComparison(const std::vector<KeyCode>& keys, bool collapseCtrlSides, bool collapseShiftSides,
                                                     bool collapseAltSides) {
    if (keys.empty()) return {};

    auto normalizeModifier = [collapseCtrlSides, collapseShiftSides, collapseAltSides](KeyCode k) -> KeyCode {
        if (collapseCtrlSides && (k == Key::LeftControl || k == Key::RightControl)) return Key::Control;
        if (collapseShiftSides && (k == Key::LeftShift || k == Key::RightShift)) return Key::Shift;
        if (collapseAltSides && (k == Key::LeftAlt || k == Key::RightAlt)) return Key::Alt;
        return k;
    };

    std::vector<KeyCode> result;
    result.reserve(keys.size());
    for (size_t i = 0; i + 1 < keys.size(); ++i)
        result.push_back(normalizeModifier(keys[i]));
    std::sort(result.begin(), result.end());
    result.push_back(normalizeModifier(keys.back()));
    return result;
}

static bool ContainsGenericAltKey(const std::vector<KeyCode>& keys) {
    return std::find(keys.begin(), keys.end(), Key::Alt) != keys.end();
}

static bool ContainsGenericCtrlKey(const std::vector<KeyCode>& keys) {
    return std::find(keys.begin(), keys.end(), Key::Control) != keys.end();
}

static bool ContainsGenericShiftKey(const std::vector<KeyCode>& keys) {
    return std::find(keys.begin(), keys.end(), Key::Shift) != keys.end();
}

std::string FindHotkeyConflict(const std::vector<KeyCode>& newKeys, const std::string& excludeLabel) {
    if (newKeys.empty()) return "";

    struct Entry {
        const std::vector<KeyCode>* keys;
        std::string label;
        std::string text; // What the user sees
    };

    std::vector<Entry> all;

    auto add = [&](const std::vector<KeyCode>& k, std::string lbl, std::string text) {
        if (!k.empty()) all.push_back({ &k, std::move(lbl), std::move(text) });
    };

    add(g_config.guiHotkey, "GUI Toggle", tr("hotkeys.conflict.gui"));
    add(g_config.borderlessHotkey, "Borderless Toggle", tr("hotkeys.conflict.borderless"));
    add(g_config.imageOverlaysHotkey, "Image Overlays Toggle", tr("hotkeys.conflict.image_overlays"));
    add(g_config.windowOverlaysHotkey, "Window Overlays Toggle", tr("hotkeys.conflict.window_overlays"));
    add(g_config.ninjabrainOverlayHotkey, "Ninjabrain Overlay Toggle", tr("hotkeys.conflict.ninjabrain_overlay"));
    add(g_config.keyRebinds.toggleHotkey, "Key Rebinds Toggle", tr("hotkeys.conflict.key_rebinds"));

    const auto modeName = [](const std::string& modeId) { return modeId.empty() ? tr("hotkeys.none") : modeId; };
    for (size_t i = 0; i < g_config.hotkeys.size(); ++i) {
        const auto& hk = g_config.hotkeys[i];
        const size_t number = i + 1;
        const std::string label = "Mode Hotkey #" + std::to_string(number);
        add(hk.keys, label, tr("hotkeys.conflict.mode", number, modeName(hk.secondaryMode)));
        for (size_t j = 0; j < hk.altSecondaryModes.size(); ++j)
            add(hk.altSecondaryModes[j].keys, label + " Alt #" + std::to_string(j + 1),
                tr("hotkeys.conflict.alt_mode", number, modeName(hk.altSecondaryModes[j].mode)));
    }

    for (size_t i = 0; i < g_config.sensitivityHotkeys.size(); ++i) {
        const size_t number = i + 1;
        add(g_config.sensitivityHotkeys[i].keys, "Sensitivity Hotkey #" + std::to_string(number),
            tr("hotkeys.conflict.sensitivity", number));
    }

    auto normalizedStrict = NormalizeKeysForComparison(newKeys, false, false, false);
    const bool newHasGenericAlt = ContainsGenericAltKey(newKeys);
    const bool newHasGenericCtrl = ContainsGenericCtrlKey(newKeys);
    const bool newHasGenericShift = ContainsGenericShiftKey(newKeys);

    for (const auto& entry : all) {
        if (entry.label == excludeLabel) continue;
        auto existingStrict = NormalizeKeysForComparison(*entry.keys, false, false, false);
        if (existingStrict == normalizedStrict)
            return entry.text;

        const bool existingHasGenericCtrl = ContainsGenericCtrlKey(*entry.keys);
        const bool existingHasGenericShift = ContainsGenericShiftKey(*entry.keys);
        const bool existingHasGenericAlt = ContainsGenericAltKey(*entry.keys);
        const bool collapseCtrlSides = newHasGenericCtrl || existingHasGenericCtrl;
        const bool collapseShiftSides = newHasGenericShift || existingHasGenericShift;
        const bool collapseAltSides = newHasGenericAlt || existingHasGenericAlt;

        if ((collapseCtrlSides || collapseShiftSides || collapseAltSides) &&
            NormalizeKeysForComparison(*entry.keys, collapseCtrlSides, collapseShiftSides, collapseAltSides) ==
                NormalizeKeysForComparison(newKeys, collapseCtrlSides, collapseShiftSides, collapseAltSides)) {
            return entry.text;
        }
    }

    return "";
}

bool IsMouseButtonVk(KeyCode vk) {
    return vk == Key::MouseLeft || vk == Key::MouseRight || vk == Key::MouseMiddle || vk == Key::MouseX1 || vk == Key::MouseX2;
}

KeyCode SwapLeftRightMouseButton(KeyCode vk) {
    if (vk == Key::MouseLeft) return Key::MouseRight;
    if (vk == Key::MouseRight) return Key::MouseLeft;
    return vk;
}

bool IsPrimaryMouseButtonDown() { return platform::IsKeyDownNow(Key::MouseLeft); }
