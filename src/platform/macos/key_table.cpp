#include "platform/macos/key_table.h"

#include <atomic>
#include <cstddef>
#include <iterator>

namespace platform::macos {
namespace {

// From cocoa_init.m and win32_init.c of GLFW 3.4 and from scancodes_darwin.h and scancodes_windows.h of SDL 3.4.
// clang-format off
constexpr KeyEntry kKeys[] = {
    { 0x00, 'A', 0x1E, 65, 4, 4, nullptr },
    { 0x01, 'S', 0x1F, 83, 22, 22, nullptr },
    { 0x02, 'D', 0x20, 68, 7, 7, nullptr },
    { 0x03, 'F', 0x21, 70, 9, 9, nullptr },
    { 0x04, 'H', 0x23, 72, 11, 11, nullptr },
    { 0x05, 'G', 0x22, 71, 10, 10, nullptr },
    { 0x06, 'Z', 0x2C, 90, 29, 29, nullptr },
    { 0x07, 'X', 0x2D, 88, 27, 27, nullptr },
    { 0x08, 'C', 0x2E, 67, 6, 6, nullptr },
    { 0x09, 'V', 0x2F, 86, 25, 25, nullptr },
    { 0x0A, Key::IsoExtra, 0x56, 162, 100, 100, nullptr },
    { 0x0B, 'B', 0x30, 66, 5, 5, nullptr },
    { 0x0C, 'Q', 0x10, 81, 20, 20, nullptr },
    { 0x0D, 'W', 0x11, 87, 26, 26, nullptr },
    { 0x0E, 'E', 0x12, 69, 8, 8, nullptr },
    { 0x0F, 'R', 0x13, 82, 21, 21, nullptr },
    { 0x10, 'Y', 0x15, 89, 28, 28, nullptr },
    { 0x11, 'T', 0x14, 84, 23, 23, nullptr },
    { 0x12, '1', 0x02, 49, 30, 30, nullptr },
    { 0x13, '2', 0x03, 50, 31, 31, nullptr },
    { 0x14, '3', 0x04, 51, 32, 32, nullptr },
    { 0x15, '4', 0x05, 52, 33, 33, nullptr },
    { 0x16, '6', 0x07, 54, 35, 35, nullptr },
    { 0x17, '5', 0x06, 53, 34, 34, nullptr },
    { 0x18, Key::Equal, 0x0D, 61, 46, 46, nullptr },
    { 0x19, '9', 0x0A, 57, 38, 38, nullptr },
    { 0x1A, '7', 0x08, 55, 36, 36, nullptr },
    { 0x1B, Key::Minus, 0x0C, 45, 45, 45, nullptr },
    { 0x1C, '8', 0x09, 56, 37, 37, nullptr },
    { 0x1D, '0', 0x0B, 48, 39, 39, nullptr },
    { 0x1E, Key::RightBracket, 0x1B, 93, 48, 48, nullptr },
    { 0x1F, 'O', 0x18, 79, 18, 18, nullptr },
    { 0x20, 'U', 0x16, 85, 24, 24, nullptr },
    { 0x21, Key::LeftBracket, 0x1A, 91, 47, 47, nullptr },
    { 0x22, 'I', 0x17, 73, 12, 12, nullptr },
    { 0x23, 'P', 0x19, 80, 19, 19, nullptr },
    { 0x24, Key::Enter, 0x1C, 257, 40, 40, "Enter" },
    { 0x25, 'L', 0x26, 76, 15, 15, nullptr },
    { 0x26, 'J', 0x24, 74, 13, 13, nullptr },
    { 0x27, Key::Quote, 0x28, 39, 52, 52, nullptr },
    { 0x28, 'K', 0x25, 75, 14, 14, nullptr },
    { 0x29, Key::Semicolon, 0x27, 59, 51, 51, nullptr },
    { 0x2A, Key::Backslash, 0x2B, 92, 49, 49, nullptr },
    { 0x2B, Key::Comma, 0x33, 44, 54, 54, nullptr },
    { 0x2C, Key::Slash, 0x35, 47, 56, 56, nullptr },
    { 0x2D, 'N', 0x31, 78, 17, 17, nullptr },
    { 0x2E, 'M', 0x32, 77, 16, 16, nullptr },
    { 0x2F, Key::Period, 0x34, 46, 55, 55, nullptr },
    { 0x30, Key::Tab, 0x0F, 258, 43, 43, "Tab" },
    { 0x31, Key::Space, 0x39, 32, 44, 44, "Space" },
    { 0x32, Key::Grave, 0x29, 96, 53, 53, nullptr },
    { 0x33, Key::Backspace, 0x0E, 259, 42, 42, "Delete" },
    { 0x35, Key::Escape, 0x01, 256, 41, 41, "Esc" },
    { 0x36, Key::RightSuper, 0xE05C, 347, 231, 231, "Right Cmd" },
    { 0x37, Key::LeftSuper, 0xE05B, 343, 227, 227, "Left Cmd" },
    { 0x38, Key::LeftShift, 0x2A, 340, 225, 225, "Left Shift" },
    { 0x39, Key::CapsLock, 0x3A, 280, 57, 57, "Caps Lock" },
    { 0x3A, Key::LeftAlt, 0x38, 342, 226, 226, "Left Option" },
    { 0x3B, Key::LeftControl, 0x1D, 341, 224, 224, "Left Ctrl" },
    { 0x3C, Key::RightShift, 0x36, 344, 229, 229, "Right Shift" },
    { 0x3D, Key::RightAlt, 0xE038, 346, 230, 230, "Right Option" },
    { 0x3E, Key::RightControl, 0xE01D, 345, 228, 228, "Right Ctrl" },
    { 0x40, Key::F17, 0x68, 306, 108, 108, "F17" },
    { 0x41, Key::NumpadDecimal, 0x53, 330, 99, 99, "Num ." },
    { 0x43, Key::NumpadMultiply, 0x37, 332, 85, 85, "Num *" },
    { 0x45, Key::NumpadAdd, 0x4E, 334, 87, 87, "Num +" },
    { 0x47, Key::NumLock, 0xE045, 282, 83, 83, "Clear" },
    { 0x48, Key::VolumeUp, 0xE030, -1, 128, 128, "Volume Up" },
    { 0x49, Key::VolumeDown, 0xE02E, -1, 129, 129, "Volume Down" },
    { 0x4A, Key::VolumeMute, 0xE020, -1, 127, 127, "Mute" },
    { 0x4B, Key::NumpadDivide, 0xE035, 331, 84, 84, "Num /" },
    { 0x4C, Key::Enter, 0xE01C, 335, 88, 88, "Num Enter" },
    { 0x4E, Key::NumpadSubtract, 0x4A, 333, 86, 86, "Num -" },
    { 0x4F, Key::F18, 0x69, 307, 109, 109, "F18" },
    { 0x50, Key::F19, 0x6A, 308, 110, 110, "F19" },
    { 0x51, Key::NumpadEqual, 0x59, 336, 103, 103, "Num =" },
    { 0x52, Key::Numpad0, 0x52, 320, 98, 98, "Num 0" },
    { 0x53, Key::Numpad1, 0x4F, 321, 89, 89, "Num 1" },
    { 0x54, Key::Numpad2, 0x50, 322, 90, 90, "Num 2" },
    { 0x55, Key::Numpad3, 0x51, 323, 91, 91, "Num 3" },
    { 0x56, Key::Numpad4, 0x4B, 324, 92, 92, "Num 4" },
    { 0x57, Key::Numpad5, 0x4C, 325, 93, 93, "Num 5" },
    { 0x58, Key::Numpad6, 0x4D, 326, 94, 94, "Num 6" },
    { 0x59, Key::Numpad7, 0x47, 327, 95, 95, "Num 7" },
    { 0x5A, Key::F20, 0x6B, 309, 111, 0, "F20" },
    { 0x5B, Key::Numpad8, 0x48, 328, 96, 96, "Num 8" },
    { 0x5C, Key::Numpad9, 0x49, 329, 97, 97, "Num 9" },
    { 0x5D, Key::Backslash, 0x7D, -1, 137, 137, nullptr },
    { 0x5E, Key::IsoExtra, 0x73, -1, 135, 135, nullptr },
    { 0x5F, Key::NumpadSeparator, 0x7E, -1, 133, 133, "Num ," },
    { 0x60, Key::F5, 0x3F, 294, 62, 62, "F5" },
    { 0x61, Key::F6, 0x40, 295, 63, 63, "F6" },
    { 0x62, Key::F7, 0x41, 296, 64, 64, "F7" },
    { 0x63, Key::F3, 0x3D, 292, 60, 60, "F3" },
    { 0x64, Key::F8, 0x42, 297, 65, 65, "F8" },
    { 0x65, Key::F9, 0x43, 298, 66, 66, "F9" },
    { 0x66, Key::ImeNonConvert, 0x7B, -1, 139, 145, "Eisu" },
    { 0x67, Key::F11, 0x57, 300, 68, 68, "F11" },
    { 0x68, Key::ImeConvert, 0x79, -1, 138, 144, "Kana" },
    { 0x69, Key::F13, 0x64, 302, 104, 70, "F13" },
    { 0x6A, Key::F16, 0x67, 305, 107, 107, "F16" },
    { 0x6B, Key::F14, 0x65, 303, 105, 71, "F14" },
    { 0x6D, Key::F10, 0x44, 299, 67, 67, "F10" },
    { 0x6E, Key::ContextMenu, 0xE05D, 348, 101, 101, "Menu" },
    { 0x6F, Key::F12, 0x58, 301, 69, 69, "F12" },
    { 0x71, Key::F15, 0x66, 304, 106, 72, "F15" },
    { 0x72, Key::Insert, 0xE052, 260, 73, 73, "Help/Insert" },
    { 0x73, Key::Home, 0xE047, 268, 74, 74, "Home" },
    { 0x74, Key::PageUp, 0xE049, 266, 75, 75, "Page Up" },
    { 0x75, Key::Delete, 0xE053, 261, 76, 76, "Fwd Delete" },
    { 0x76, Key::F4, 0x3E, 293, 61, 61, "F4" },
    { 0x77, Key::End, 0xE04F, 269, 77, 77, "End" },
    { 0x78, Key::F2, 0x3C, 291, 59, 59, "F2" },
    { 0x79, Key::PageDown, 0xE051, 267, 78, 78, "Page Down" },
    { 0x7A, Key::F1, 0x3B, 290, 58, 58, "F1" },
    { 0x7B, Key::Left, 0xE04B, 263, 80, 80, "Left" },
    { 0x7C, Key::Right, 0xE04D, 262, 79, 79, "Right" },
    { 0x7D, Key::Down, 0xE050, 264, 81, 81, "Down" },
    { 0x7E, Key::Up, 0xE048, 265, 82, 82, "Up" },
    { kNoMacKeyCode, Key::Pause, 0x45, 284, 72, 0, "Pause" },
    { kNoMacKeyCode, Key::ScrollLock, 0x46, 281, 71, 0, "Scroll Lock" },
    { kNoMacKeyCode, Key::PrintScreen, 0xE054, 283, 70, 0, "Print Screen" },
    { kNoMacKeyCode, Key::F21, 0x6C, 310, 112, 112, "F21" },
    { kNoMacKeyCode, Key::F22, 0x6D, 311, 113, 113, "F22" },
    { kNoMacKeyCode, Key::F23, 0x6E, 312, 114, 114, "F23" },
    { kNoMacKeyCode, Key::F24, 0x76, 313, 115, 115, "F24" },
};
// clang-format on

struct ScanCodeAlias {
    ScanCode scanCode;
    ScanCode sameAs;
};
constexpr ScanCodeAlias kAliases[] = {
    { kLegacyPauseScanCode, 0xE01D },
    { 0xE037, 0xE054 }, // Print Screen
    { 0x54, 0xE054 },   // Alt+Print Screen
    { 0xE046, 0x45 },   // Ctrl+Pause
};

constexpr std::size_t kKeyCount = std::size(kKeys);

// The current layout. 0: the US key
constinit std::atomic<std::uint8_t> g_layoutKeys[kKeyCount]{};

constexpr bool IsLetter(char32_t character) { return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z'); }

// Digits keep their place on every layout, as on Windows. The two extra keys of Japanese keyboards share the key of another one.
constexpr bool FollowsLayout(const KeyEntry& entry) {
    return !entry.name && entry.macKeyCode < 0x5D && !(entry.usKey >= '0' && entry.usKey <= '9');
}

KeyCode FindPunctuationKey(char32_t character) {
    switch (character) {
    case ',': return Key::Comma;
    case '.': return Key::Period;
    case '-': return Key::Minus;
    case '=': return Key::Equal;
    case ';': return Key::Semicolon;
    case '\'': return Key::Quote;
    case '/': return Key::Slash;
    case '`': return Key::Grave;
    case '[': return Key::LeftBracket;
    case ']': return Key::RightBracket;
    case '\\': return Key::Backslash;
    case '<': return Key::IsoExtra;
    default: return Key::None;
    }
}

} // namespace

std::span<const KeyEntry> GetKeyTable() { return kKeys; }

int CorrectIsoKeyCode(int macKeyCode, bool isoKeyboard) {
    constexpr int kSection = 0x0A, kGrave = 0x32;
    return isoKeyboard && (macKeyCode == kSection || macKeyCode == kGrave) ? kSection + kGrave - macKeyCode : macKeyCode;
}

const KeyEntry* FindKeyByMacKeyCode(int macKeyCode) {
    if (macKeyCode < 0 || macKeyCode >= kMacKeyCodeCount) return nullptr;
    for (const KeyEntry& entry : kKeys) {
        if (entry.macKeyCode == macKeyCode) return &entry;
    }
    return nullptr;
}

const KeyEntry* FindKeyBySdlScancode(int sdlScancode) {
    if (sdlScancode <= 0) return nullptr;
    for (const KeyEntry& entry : kKeys) {
        if (entry.sdlScancodeOnMac == sdlScancode) return &entry;
    }
    return nullptr;
}

const KeyEntry* FindKeyByScanCode(ScanCode scanCode) {
    for (const ScanCodeAlias& alias : kAliases) {
        if (alias.scanCode == scanCode) scanCode = alias.sameAs;
    }
    if (scanCode == 0) return nullptr;
    for (const KeyEntry& entry : kKeys) {
        if (entry.scanCode == scanCode) return &entry;
    }
    return nullptr;
}

const KeyEntry* FindKeyByKey(KeyCode key) {
    switch (key) {
    case Key::None: return nullptr;
    case Key::Shift: key = Key::LeftShift; break;
    case Key::Control: key = Key::LeftControl; break;
    case Key::Alt: key = Key::LeftAlt; break;
    default: break;
    }
    for (const KeyEntry& entry : kKeys) {
        if (GetKeyOf(entry) == key) return &entry;
    }
    return nullptr;
}

KeyCode GetKeyOf(const KeyEntry& entry) {
    const std::uint8_t key = g_layoutKeys[&entry - kKeys].load(std::memory_order_relaxed);
    return key != 0 ? key : entry.usKey;
}

void SetLayoutCharacters(const LayoutCharacters& characters) {
    std::array<KeyCode, kKeyCount> keys{};
    std::array<bool, 256> used{};
    const auto assign = [&](auto&& choose) {
        for (std::size_t i = 0; i < kKeyCount; ++i) {
            if (!FollowsLayout(kKeys[i]) || keys[i] != Key::None) continue;
            const KeyCode key = choose(kKeys[i], characters[kKeys[i].macKeyCode]);
            if (key == Key::None || used[key]) continue;
            keys[i] = key;
            used[key] = true;
        }
    };
    assign([](const KeyEntry&, char32_t character) -> KeyCode { return IsLetter(character) ? static_cast<KeyCode>(character & ~0x20u) : Key::None; });
    assign([](const KeyEntry&, char32_t character) { return FindPunctuationKey(character); });
    assign([](const KeyEntry&, char32_t character) { return character == '+' ? Key::Equal : Key::None; });
    assign([](const KeyEntry& entry, char32_t) { return entry.usKey; });
    // What is left stands where a US keyboard has a key that this layout has elsewhere.
    assign([&](const KeyEntry&, char32_t) {
        for (const KeyEntry& other : kKeys) {
            if (FollowsLayout(other) && !used[other.usKey]) return other.usKey;
        }
        return Key::None;
    });

    for (std::size_t i = 0; i < kKeyCount; ++i) {
        g_layoutKeys[i].store(static_cast<std::uint8_t>(keys[i]), std::memory_order_relaxed);
    }
}

} // namespace platform::macos

namespace platform {

ScanCode KeyToScanCode(KeyCode key) {
    const macos::KeyEntry* const entry = macos::FindKeyByKey(key);
    return entry ? entry->scanCode : 0;
}

KeyCode ScanCodeToKey(ScanCode scanCode) {
    // The game reads it as Right Ctrl, but as on Windows it is no modifier for rebinds.
    if (scanCode == kLegacyPauseScanCode) return Key::Pause;
    const macos::KeyEntry* const entry = macos::FindKeyByScanCode(scanCode);
    return entry ? macos::GetKeyOf(*entry) : Key::None;
}

const char* GetKeyNameOverride(KeyCode key) {
    switch (key) {
    case Key::LeftSuper: return "LCMD";
    case Key::RightSuper: return "RCMD";
    case Key::Alt: return "OPTION";
    case Key::LeftAlt: return "LOPTION";
    case Key::RightAlt: return "ROPTION";
    case Key::Backspace: return "DELETE";
    case Key::Delete: return "FWD DELETE";
    case Key::Insert: return "HELP/INSERT";
    case Key::NumLock: return "CLEAR";
    // Without these the settings would show the name of another key that shares the low byte of the scan code.
    case Key::ContextMenu: return "MENU";
    case Key::VolumeUp: return "VOLUME UP";
    case Key::VolumeDown: return "VOLUME DOWN";
    case Key::VolumeMute: return "MUTE";
    default: return nullptr;
    }
}

} // namespace platform
