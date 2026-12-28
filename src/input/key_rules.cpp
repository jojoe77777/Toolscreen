#include "input/key_rules.h"

#include "common/utils.h"
#include "gui/gui.h"
#include "input/hotkey_match.h"
#include "platform/keyboard.h"

#include <algorithm>
#include <atomic>
#include <unordered_map>

bool IsModifierVk(KeyCode vk) {
    return vk == Key::Control || vk == Key::LeftControl || vk == Key::RightControl || vk == Key::Shift || vk == Key::LeftShift || vk == Key::RightShift ||
           vk == Key::Alt || vk == Key::LeftAlt || vk == Key::RightAlt || vk == Key::LeftSuper || vk == Key::RightSuper;
}

bool IsAltVk(KeyCode vk) {
    return vk == Key::Alt || vk == Key::LeftAlt || vk == Key::RightAlt;
}

bool IsTabVk(KeyCode vk) {
    return vk == Key::Tab;
}

bool IsShiftVk(KeyCode vk) {
    return vk == Key::Shift || vk == Key::LeftShift || vk == Key::RightShift;
}

static bool IsCtrlVk(KeyCode vk) {
    return vk == Key::Control || vk == Key::LeftControl || vk == Key::RightControl;
}

bool IsMenuActivationModifierVk(KeyCode vk) {
    return vk == Key::Alt || vk == Key::LeftAlt || vk == Key::RightAlt || vk == Key::LeftSuper || vk == Key::RightSuper;
}

bool MatchesHotkeyMainKeyEvent(const std::vector<KeyCode>& keys, KeyCode vk) {
    if (keys.empty()) return false;
    const KeyCode mainKey = keys.back();
    if (mainKey == vk) return true;
    if (mainKey == Key::Control || mainKey == Key::LeftControl || mainKey == Key::RightControl) {
        return vk == Key::Control || vk == Key::LeftControl || vk == Key::RightControl;
    }
    if (mainKey == Key::Shift || mainKey == Key::LeftShift || mainKey == Key::RightShift) {
        return vk == Key::Shift || vk == Key::LeftShift || vk == Key::RightShift;
    }
    if (mainKey == Key::Alt || mainKey == Key::LeftAlt || mainKey == Key::RightAlt) {
        return vk == Key::Alt || vk == Key::LeftAlt || vk == Key::RightAlt;
    }
    return false;
}

KeyCode NormalizeModifierVkFromConfig(KeyCode vk, ScanCode scanCodeWithFlags) {
    const ScanCode scanLow = scanCodeWithFlags & 0xFF;
    const bool isExtended = (scanCodeWithFlags & 0xFF00) != 0;

    switch (vk) {
    case Key::Shift:
        if (scanLow == 0x36) return Key::RightShift;
        return Key::LeftShift;
    case Key::Control:
        return isExtended ? Key::RightControl : Key::LeftControl;
    case Key::Alt:
        return isExtended ? Key::RightAlt : Key::LeftAlt;
    default:
        return vk;
    }
}

KeyCode NormalizeModifierVkFromKeyEvent(KeyCode rawVk, ScanCode scanCodeWithFlags) {
    KeyCode vk = rawVk;

    const ScanCode scanCode = scanCodeWithFlags & 0xFF;
    const bool isExtended = (scanCodeWithFlags & 0xFF00) != 0;

    if (vk == Key::Shift || vk == Key::LeftShift || vk == Key::RightShift) {
        if (scanCode != 0) {
            KeyCode mapped = platform::ScanCodeToKey(scanCode);
            if (mapped == Key::LeftShift || mapped == Key::RightShift) {
                vk = mapped;
            }
        }
        return vk;
    }

    if (vk == Key::Control || vk == Key::LeftControl || vk == Key::RightControl) {
        return isExtended ? Key::RightControl : Key::LeftControl;
    }
    if (vk == Key::Alt || vk == Key::LeftAlt || vk == Key::RightAlt) {
        return isExtended ? Key::RightAlt : Key::LeftAlt;
    }

    return vk;
}

bool IsTrackedSpecificModifierVk(KeyCode vk) {
    switch (vk) {
    case Key::LeftShift:
    case Key::RightShift:
    case Key::LeftControl:
    case Key::RightControl:
    case Key::LeftAlt:
    case Key::RightAlt:
        return true;
    default:
        return false;
    }
}

KeyCode GetOppositeTrackedModifierVk(KeyCode vk) {
    switch (vk) {
    case Key::LeftShift:
        return Key::RightShift;
    case Key::RightShift:
        return Key::LeftShift;
    case Key::LeftControl:
        return Key::RightControl;
    case Key::RightControl:
        return Key::LeftControl;
    case Key::LeftAlt:
        return Key::RightAlt;
    case Key::RightAlt:
        return Key::LeftAlt;
    default:
        return 0;
    }
}

static KeyCode GetTrackedModifierFamilyVk(KeyCode vk) {
    switch (vk) {
    case Key::Shift:
    case Key::LeftShift:
    case Key::RightShift:
        return Key::Shift;
    case Key::Control:
    case Key::LeftControl:
    case Key::RightControl:
        return Key::Control;
    case Key::Alt:
    case Key::LeftAlt:
    case Key::RightAlt:
        return Key::Alt;
    default:
        return 0;
    }
}

bool AreTrackedModifierFamilyMatches(KeyCode a, KeyCode b) {
    const KeyCode familyA = GetTrackedModifierFamilyVk(a);
    return familyA != 0 && familyA == GetTrackedModifierFamilyVk(b);
}

bool IsConsumeOnlyKeyRebind(const KeyRebind& rebind) {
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

bool IsEffectiveTypedOutputDisabled(const KeyRebind& rebind, bool shiftLayerActive) {
    return shiftLayerActive ? IsShiftLayerTypedOutputDisabled(rebind) : IsBaseTypedOutputDisabled(rebind);
}

KeyRebindCursorStateMatchPriority GetKeyRebindCursorStateMatchPriority(const KeyRebind& rebind, bool cursorVisible) {
    if (rebind.cursorState == kKeyRebindCursorStateCursorFree) {
        return cursorVisible ? KeyRebindCursorStateMatchPriority::Exact : KeyRebindCursorStateMatchPriority::None;
    }
    if (rebind.cursorState == kKeyRebindCursorStateCursorGrabbed) {
        return cursorVisible ? KeyRebindCursorStateMatchPriority::None : KeyRebindCursorStateMatchPriority::Exact;
    }
    return KeyRebindCursorStateMatchPriority::Any;
}

bool MatchesRebindSourceKey(KeyCode incomingVk, KeyCode incomingRawVk, KeyCode fromKey) {
    return MatchesConfiguredInputKeyEvent(incomingVk, incomingRawVk, fromKey);
}

const KeyRebind* FindPreferredEnabledKeyRebindForInput(const Config& cfg,
                                                       bool cursorVisible,
                                                       KeyCode incomingVk,
                                                       KeyCode incomingRawVk) {
    struct CachedLookup {
        uint64_t configVersion = ~uint64_t{ 0 };
        KeyCode incomingVk = 0;
        KeyCode incomingRawVk = 0;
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

bool IsShiftDownForIncomingEvent(KeyCode incomingVk, KeyCode incomingRawVk, bool isKeyDown) {
    if (IsShiftVk(incomingVk) || incomingRawVk == Key::Shift) {
        return isKeyDown;
    }
    return platform::IsKeyDown(Key::Shift);
}

bool HasShiftLayerOutputVk(const KeyRebind& rebind) {
    return rebind.shiftLayerEnabled && !rebind.shiftLayerOutputDisabled && rebind.shiftLayerOutputVK != 0;
}

bool HasShiftLayerOutputUnicode(const KeyRebind& rebind) {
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

    KeyCode baseTextVk = (rebind.useCustomOutput && rebind.customOutputVK != 0) ? rebind.customOutputVK : rebind.fromKey;
    if (baseTextVk == 0) baseTextVk = rebind.fromKey;

    KeyCode triggerVk = rebind.toKey;
    if (triggerVk == 0) triggerVk = rebind.fromKey;

    return baseTextVk != triggerVk;
}

bool ShouldIgnoreCapsLockForRebindText(const KeyRebind& rebind) {
    return IsSplitRebindTextMode(rebind);
}

bool IsShiftLayerActive(const KeyRebind& rebind, bool shiftDown, bool capsLockOn) {
    if (!HasShiftLayerOutputOverride(rebind)) return false;
    if (shiftDown) return true;
    return rebind.shiftLayerUsesCapsLock && capsLockOn;
}

bool IsShiftLayerActiveForRebind(const KeyRebind& rebind, KeyCode incomingVk, KeyCode incomingRawVk, bool isKeyDown) {
    return IsShiftLayerActive(rebind, IsShiftDownForIncomingEvent(incomingVk, incomingRawVk, isKeyDown), platform::IsCapsLockOn());
}

KeyCode ResolveEffectiveCustomOutputVk(const KeyRebind& rebind, bool shiftLayerActive) {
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
KeyCode ResolveRebindTriggerVk(const KeyRebind& rebind, bool shiftLayerActive) {
    if (IsConsumeOnlyKeyRebind(rebind)) { return 0; }
    const KeyCode customOutputVk = ResolveEffectiveCustomOutputVk(rebind, shiftLayerActive);
    if (customOutputVk != 0 && IsNonCharKeyVk(customOutputVk)) { return customOutputVk; }
    return IsTriggerOutputDisabled(rebind) ? 0 : rebind.toKey;
}

static KeyCode ResolveModifierVkFromScanCode(ScanCode scanCodeWithFlags) {
    const ScanCode scanLow = (scanCodeWithFlags & 0xFF);
    if (scanLow == 0) return 0;

    static thread_local std::unordered_map<ScanCode, KeyCode> s_scanCodeToModifierVk;

    KeyCode mappedVk = 0;
    auto it = s_scanCodeToModifierVk.find(scanCodeWithFlags);
    if (it != s_scanCodeToModifierVk.end()) {
        mappedVk = it->second;
    } else {
        mappedVk = platform::ScanCodeToKey(scanCodeWithFlags);
        if (mappedVk == 0 && (scanCodeWithFlags & 0xFF00) != 0) {
            mappedVk = platform::ScanCodeToKey(scanLow);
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

bool IsModifierScanCode(ScanCode scanCodeWithFlags) {
    return ResolveModifierVkFromScanCode(scanCodeWithFlags) != 0;
}

ScanCode ResolveOutputScanCode(KeyCode outputVk, ScanCode configuredScanCodeWithFlags) {
    if (configuredScanCodeWithFlags == 0) { return platform::KeyToScanCode(outputVk); }

    if ((configuredScanCodeWithFlags & 0xFF00) == 0) {
        ScanCode vkScan = platform::KeyToScanCode(outputVk);
        if ((vkScan & 0xFF00) != 0 && ((vkScan & 0xFF) == (configuredScanCodeWithFlags & 0xFF))) { return vkScan; }
    }

    return configuredScanCodeWithFlags;
}

bool IsMouseWheelPseudoVk(KeyCode vk) {
    return vk == Key::ScrollUp || vk == Key::ScrollDown;
}

bool IsMouseLikeVk(KeyCode vk) {
    return IsMouseButtonVk(vk) || IsMouseWheelPseudoVk(vk);
}

bool IsNonCharKeyVk(KeyCode vk) {
    if (IsModifierVk(vk)) return true;
    if (IsMouseLikeVk(vk)) return true;
    if (vk == Key::LeftSuper || vk == Key::RightSuper) return true;
    if (vk >= Key::F1 && vk <= Key::F24) return true;

    switch (vk) {
    case Key::Insert:
    case Key::Delete:
    case Key::Home:
    case Key::End:
    case Key::PageUp:
    case Key::PageDown:
    case Key::Left:
    case Key::Right:
    case Key::Up:
    case Key::Down:
    case Key::Clear:
    case Key::Escape:
    case Key::Pause:
    case Key::PrintScreen:
    case Key::CapsLock:
    case Key::NumLock:
    case Key::ScrollLock:
    case Key::ContextMenu:
        return true;
    default:
        return false;
    }
}

bool RebindCannotType(const KeyRebind& rebind) {
    return DoesKeyRebindTriggerCannotType(rebind);
}

bool ResolvePreferredOutputShiftState(const KeyRebind& rebind, bool shiftLayerActive, bool fallbackShifted) {
    if (shiftLayerActive && HasShiftLayerOutputOverride(rebind)) {
        return rebind.shiftLayerOutputShifted;
    }
    if (rebind.baseOutputShifted) {
        return true;
    }
    return fallbackShifted;
}

bool IsValidUnicodeScalar(std::uint32_t cp) {
    if (cp == 0) return false;
    if (cp > 0x10FFFFu) return false;
    if (cp >= 0xD800u && cp <= 0xDFFFu) return false;
    return true;
}

static bool HotkeyUsesWindowsKey(const std::vector<KeyCode>& keys) {
    return std::find(keys.begin(), keys.end(), Key::LeftSuper) != keys.end() || std::find(keys.begin(), keys.end(), Key::RightSuper) != keys.end();
}

bool ShouldMaskWindowsKeyForHotkey(const std::vector<KeyCode>& keys, bool isKeyDown, bool isAutoRepeatKeyDown) {
    return isKeyDown && !isAutoRepeatKeyDown && HotkeyUsesWindowsKey(keys);
}

static bool DoesRebindPreserveSourceModifier(const KeyRebind& rebind, KeyCode triggerVk) {
    if (rebind.useCustomOutput) return false;

    switch (rebind.fromKey) {
    case Key::Alt:
        return triggerVk == Key::Alt || triggerVk == Key::LeftAlt || triggerVk == Key::RightAlt;
    case Key::LeftAlt:
        return triggerVk == Key::LeftAlt;
    case Key::RightAlt:
        return triggerVk == Key::RightAlt;
    case Key::LeftSuper:
        return triggerVk == Key::LeftSuper;
    case Key::RightSuper:
        return triggerVk == Key::RightSuper;
    case Key::Control:
        return triggerVk == Key::Control || triggerVk == Key::LeftControl || triggerVk == Key::RightControl;
    case Key::LeftControl:
        return triggerVk == Key::LeftControl;
    case Key::RightControl:
        return triggerVk == Key::RightControl;
    case Key::Shift:
        return triggerVk == Key::Shift || triggerVk == Key::LeftShift || triggerVk == Key::RightShift;
    case Key::LeftShift:
        return triggerVk == Key::LeftShift;
    case Key::RightShift:
        return triggerVk == Key::RightShift;
    default:
        return false;
    }
}

bool ShouldMaskMenuModifierForRebind(const KeyRebind& rebind, KeyCode incomingVk, KeyCode incomingRawVk, bool isKeyDown,
                                     bool isAutoRepeatKeyDown, KeyCode triggerVk) {
    if (!isKeyDown || isAutoRepeatKeyDown) return false;
    if (!IsMenuActivationModifierVk(incomingVk) && !IsMenuActivationModifierVk(incomingRawVk) &&
        !IsMenuActivationModifierVk(rebind.fromKey)) {
        return false;
    }

    return !DoesRebindPreserveSourceModifier(rebind, triggerVk);
}

bool IsDeepSuppressionEligibleSourceVk(KeyCode vk) {
    return IsMenuActivationModifierVk(vk) || IsCtrlVk(vk) || IsShiftVk(vk);
}

bool ShouldDeepSuppressModifierForRebind(const KeyRebind& rebind, KeyCode incomingVk, KeyCode incomingRawVk, bool isKeyDown,
                                         bool isAutoRepeatKeyDown, KeyCode triggerVk) {
    if (!isKeyDown || isAutoRepeatKeyDown) return false;
    if (!IsDeepSuppressionEligibleSourceVk(incomingVk) && !IsDeepSuppressionEligibleSourceVk(incomingRawVk) &&
        !IsDeepSuppressionEligibleSourceVk(rebind.fromKey)) {
        return false;
    }
    return !DoesRebindPreserveSourceModifier(rebind, triggerVk);
}

// The enabled rebind that replaces a modifier key, so that the system must not see it, or null.
const KeyRebind* FindRebindHidingModifierKey(const Config& cfg, KeyCode rawVk) {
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

    const KeyCode triggerVk = NormalizeModifierVkFromConfig(matchedRebind->toKey,
                                                          (matchedRebind->useCustomOutput ? matchedRebind->customOutputScanCode : 0));
    return ShouldDeepSuppressModifierForRebind(*matchedRebind, rawVk, rawVk, true, false, triggerVk) ? matchedRebind : nullptr;
}

// False if the button is also a hotkey's main key and that hotkey, as older versions did, leaves the button to the game.
bool CanHideRebindSourceMouseButton(const Config& cfg, KeyCode buttonVk) {
    const auto isMainKey = [&](const std::vector<KeyCode>& keys) { return !keys.empty() && keys.back() == buttonVk; };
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

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
bool IsDeepSuppressionEligibleSourceVkForTest(KeyCode vk) { return IsDeepSuppressionEligibleSourceVk(vk); }

bool ShouldDeepSuppressRebindForTest(KeyCode fromKey, KeyCode toKey) {
    KeyRebind rebind{};
    rebind.enabled = true;
    rebind.fromKey = fromKey;
    rebind.toKey = toKey;
    const KeyCode triggerVk = NormalizeModifierVkFromConfig(rebind.toKey, 0);
    return ShouldDeepSuppressModifierForRebind(rebind, fromKey, fromKey, true, false, triggerVk);
}
#endif
