#pragma once

#include "config/config_types.h"
#include "platform/input_event.h"

#include <cstdint>
#include <vector>

// What a key is and what a rebind makes of it. Everything here only answers questions.

// --- Events ---

// A press or a repeat of a key or mouse button. The second press of a double click does not count.
inline bool IsPress(const InputEvent& event) {
    return event.type == InputEventType::KeyDown || (event.type == InputEventType::MouseDown && !event.doubleClick);
}
inline bool IsRelease(const InputEvent& event) { return event.type == InputEventType::KeyUp || event.type == InputEventType::MouseUp; }

// --- Keys ---

bool IsModifierVk(KeyCode vk);
bool IsAltVk(KeyCode vk);
bool IsTabVk(KeyCode vk);
bool IsShiftVk(KeyCode vk);
bool IsMenuActivationModifierVk(KeyCode vk);
bool IsTrackedSpecificModifierVk(KeyCode vk);
KeyCode GetOppositeTrackedModifierVk(KeyCode vk);
bool AreTrackedModifierFamilyMatches(KeyCode a, KeyCode b);
bool IsMouseWheelPseudoVk(KeyCode vk);
bool IsMouseLikeVk(KeyCode vk);
bool IsNonCharKeyVk(KeyCode vk);

// The side of a modifier. A config that names none means the left one.
KeyCode NormalizeModifierVkFromConfig(KeyCode vk, ScanCode scanCodeWithFlags = 0);
KeyCode NormalizeModifierVkFromKeyEvent(KeyCode rawVk, ScanCode scanCodeWithFlags);
bool IsModifierScanCode(ScanCode scanCodeWithFlags);
bool IsValidUnicodeScalar(std::uint32_t cp);

// --- Hotkeys ---

bool MatchesHotkeyMainKeyEvent(const std::vector<KeyCode>& keys, KeyCode vk);
bool ShouldMaskWindowsKeyForHotkey(const std::vector<KeyCode>& keys, bool isKeyDown, bool isAutoRepeatKeyDown);

// --- Rebinds ---

enum class KeyRebindCursorStateMatchPriority {
    None = 0,
    Any = 1,
    Exact = 2,
};

bool IsConsumeOnlyKeyRebind(const KeyRebind& rebind);
KeyRebindCursorStateMatchPriority GetKeyRebindCursorStateMatchPriority(const KeyRebind& rebind, bool cursorVisible);

template <typename Predicate>
const KeyRebind* FindPreferredEnabledKeyRebind(const std::vector<KeyRebind>& rebinds,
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

const KeyRebind* FindPreferredEnabledKeyRebindForInput(const Config& cfg, bool cursorVisible, KeyCode incomingVk, KeyCode incomingRawVk);
bool MatchesRebindSourceKey(KeyCode incomingVk, KeyCode incomingRawVk, KeyCode fromKey);

bool IsShiftDownForIncomingEvent(KeyCode incomingVk, KeyCode incomingRawVk, bool isKeyDown);
bool HasShiftLayerOutputVk(const KeyRebind& rebind);
bool HasShiftLayerOutputUnicode(const KeyRebind& rebind);
bool ShouldIgnoreCapsLockForRebindText(const KeyRebind& rebind);
bool IsShiftLayerActive(const KeyRebind& rebind, bool shiftDown, bool capsLockOn);
bool IsShiftLayerActiveForRebind(const KeyRebind& rebind, KeyCode incomingVk, KeyCode incomingRawVk, bool isKeyDown);
bool IsEffectiveTypedOutputDisabled(const KeyRebind& rebind, bool shiftLayerActive);
bool ResolvePreferredOutputShiftState(const KeyRebind& rebind, bool shiftLayerActive, bool fallbackShifted);
KeyCode ResolveEffectiveCustomOutputVk(const KeyRebind& rebind, bool shiftLayerActive);
KeyCode ResolveRebindTriggerVk(const KeyRebind& rebind, bool shiftLayerActive);
ScanCode ResolveOutputScanCode(KeyCode outputVk, ScanCode configuredScanCodeWithFlags);
bool RebindCannotType(const KeyRebind& rebind);

bool ShouldMaskMenuModifierForRebind(const KeyRebind& rebind, KeyCode incomingVk, KeyCode incomingRawVk, bool isKeyDown,
                                     bool isAutoRepeatKeyDown, KeyCode triggerVk);
bool IsDeepSuppressionEligibleSourceVk(KeyCode vk);
bool ShouldDeepSuppressModifierForRebind(const KeyRebind& rebind, KeyCode incomingVk, KeyCode incomingRawVk, bool isKeyDown,
                                         bool isAutoRepeatKeyDown, KeyCode triggerVk);
const KeyRebind* FindRebindHidingModifierKey(const Config& cfg, KeyCode rawVk);
bool CanHideRebindSourceMouseButton(const Config& cfg, KeyCode buttonVk);

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
bool IsDeepSuppressionEligibleSourceVkForTest(KeyCode vk);
bool ShouldDeepSuppressRebindForTest(KeyCode fromKey, KeyCode toKey);
#endif
