#pragma once

#include "platform/key_codes.h"

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>

namespace platform {

// --- Key state ---

// As of the event being handled. Counts modifiers that a rebind presses, not the keys a rebind hides. Input thread only.
bool IsKeyDown(KeyCode key);
// Right now, on any thread. Mouse buttons follow the system setting that swaps them.
bool IsKeyDownNow(KeyCode key);
bool IsCapsLockOn();
// The system's window switcher (Alt+Tab, Cmd+Tab) is being used.
bool IsWindowSwitcherHeld();

// The key as if no rebind existed: a key that a rebind presses is up, a key that a rebind hides is down.
struct PhysicalKeyPoll {
    bool down = false;
    bool pressedSinceLastPoll = false;
};
// For the Vulkan renderer's own check of the GUI hotkey. macOS returns "up": its input handlers see every press.
PhysicalKeyPoll PollPhysicalKey(KeyCode key);

// A held key that a rebind takes away from the game and from the system.
bool IsKeyHidden(KeyCode key);
bool HiddenKeyOutputsModifier(KeyCode key);
bool IsHiddenKeyIgnoredByHotkeys(KeyCode key);
void MarkHiddenKeyOutputsModifier(KeyCode key);

// The player holds this key although IsKeyDown may not know it yet. macOS: false.
bool IsKeyDownForEarlyEvent(KeyCode key);
// The same, and also true for a key that the low-level hook sees held. macOS: false.
bool IsKeyHeldForEarlyEvent(KeyCode key);
// The player holds this modifier. Ignores what rebinds press. Key::Shift, Key::Control and Key::Alt mean either side.
// Same as IsKeyDownNow for every other key.
bool IsModifierPhysicallyDown(KeyCode key);
// The low-level hook saw the GUI hotkey go down at this time, whatever a rebind made of it. macOS: false.
bool WasGuiHotkeyPressedAt(std::uint32_t eventTimeMs);

// Call it when a hotkey used Alt or the Windows key, so that letting go opens no menu. macOS: does nothing.
void SuppressMenuActivation();

// --- Names, scan codes and layout ---

// 0 when the key has none. Pause is 0x45 and Num Lock 0xE045, as in key events. The system's own table gives Pause the
// sequence E1 1D, which the game reads as Right Ctrl (kLegacyPauseScanCode).
ScanCode KeyToScanCode(KeyCode key);
KeyCode ScanCodeToKey(ScanCode scanCode); // Names the side of a modifier. None when unknown.
KeyCode CharacterToKey(char character);
// The system's name for a key position, in UTF-8. Empty when it has none.
std::string GetScanCodeName(ScanCode scanCode, bool upperCase);
// The name printed on this system's keyboards, or null to use the shared name.
const char* GetKeyNameOverride(KeyCode key);

// Changes when the player switches the keyboard layout. Cheap enough to call every frame.
std::uintptr_t GetKeyboardLayoutId();

struct KeyboardLayoutInfo {
    bool iso = false; // Best guess for the "Auto" setting
    // Only keys that differ from a US keyboard: the US key at a position, and the key of the current layout there.
    std::unordered_map<KeyCode, KeyCode> usToLayout;
    std::unordered_map<KeyCode, std::string> punctuationLabels; // By US key, in UTF-8
};
// Without labels only iso is set. Reading the labels can drop a dead key the player just typed.
KeyboardLayoutInfo GetKeyboardLayoutInfo(bool withLabels);

// The character of a key with nothing else held but Shift, whatever the player really holds. 0 when that types nothing.
char32_t GetKeyText(KeyCode key, bool shift);

struct RebindTextRequest {
    KeyCode key = Key::None;              // Its character is wanted
    KeyCode ignoredModifier = Key::None;  // The rebind's source. Its modifier family does not count as held.
    bool ignoreCapsLock = false;
    std::optional<bool> shift;  // Replaces the live state of Shift
    bool preferShifted = false; // Used when the live state gives no character
};
// The character the current layout gives for a key. 0 when it types nothing.
char32_t GetRebindText(const RebindTextRequest& request);

} // namespace platform
