#pragma once

#include "platform/keyboard.h"

#include <array>
#include <cstdint>
#include <span>

// Which key each keyCode, scan code, GLFW key and SDL scancode stands for. Contains no Cocoa. Any thread.
namespace platform::macos {

inline constexpr int kNoMacKeyCode = 0xFF; // Also what recent systems send for Caps Lock
inline constexpr int kMacKeyCodeCount = 128;

struct KeyEntry {
    std::uint8_t macKeyCode; // -[NSEvent keyCode], after CorrectIsoKeyCode. kNoMacKeyCode: Mac keyboards do not have this key
    KeyCode usKey;           // On a US keyboard. GetKeyOf follows the layout
    ScanCode scanCode;
    // What the game gets for this scan code on Windows, so that a rebind gives it the same key on both systems
    std::int16_t glfwKey;
    std::int16_t sdlScancode;
    std::int16_t sdlScancodeOnMac; // What SDL reports on macOS. 0: nothing, or no such key
    const char* name;              // Null when the layout decides what the key types
};

std::span<const KeyEntry> GetKeyTable();

// ISO keyboards swap the key below Escape and the one next to the left Shift. SDL corrects that itself.
int CorrectIsoKeyCode(int macKeyCode, bool isoKeyboard);

// All four return null for an unknown key.
const KeyEntry* FindKeyByMacKeyCode(int macKeyCode);
const KeyEntry* FindKeyBySdlScancode(int sdlScancode);
// As the game reads scan codes: kLegacyPauseScanCode is Right Ctrl.
const KeyEntry* FindKeyByScanCode(ScanCode scanCode);
// Follows the layout. A key that exists twice gives the one of the main block.
const KeyEntry* FindKeyByKey(KeyCode key);

// Letters and punctuation follow the layout, as on Windows. Everything else is positional.
KeyCode GetKeyOf(const KeyEntry& entry);

// What each key types without Shift, by macKeyCode. 0: nothing. Two positions never get the same key.
using LayoutCharacters = std::array<char32_t, kMacKeyCodeCount>;
void SetLayoutCharacters(const LayoutCharacters& characters);

} // namespace platform::macos
