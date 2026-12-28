#pragma once

// config.toml stores these numbers, so they must not change. They equal the Windows virtual-key codes.
// unsigned long is DWORD's own type, which keeps std::vector<DWORD> and std::vector<KeyCode> the same type on Windows.
using KeyCode = unsigned long;
// PC set 1 scan code, plus 0xE000 for extended keys. Also stored in config.toml.
using ScanCode = unsigned int;
// What old versions sent for Pause. The game reads it as Right Ctrl. Only for rebinds with legacyPauseScanCode.
inline constexpr ScanCode kLegacyPauseScanCode = 0xE11D;

namespace Key {

inline constexpr KeyCode None = 0x00;

inline constexpr KeyCode MouseLeft = 0x01;
inline constexpr KeyCode MouseRight = 0x02;
inline constexpr KeyCode MouseMiddle = 0x04;
inline constexpr KeyCode MouseX1 = 0x05;
inline constexpr KeyCode MouseX2 = 0x06;

inline constexpr KeyCode Backspace = 0x08;
inline constexpr KeyCode Tab = 0x09;
inline constexpr KeyCode Clear = 0x0C;
inline constexpr KeyCode Enter = 0x0D;
// Either side. LeftShift and the like name one side.
inline constexpr KeyCode Shift = 0x10;
inline constexpr KeyCode Control = 0x11;
inline constexpr KeyCode Alt = 0x12;
inline constexpr KeyCode Pause = 0x13;
inline constexpr KeyCode CapsLock = 0x14;
inline constexpr KeyCode Escape = 0x1B;
inline constexpr KeyCode ImeConvert = 0x1C;
inline constexpr KeyCode ImeNonConvert = 0x1D;
inline constexpr KeyCode Space = 0x20;
inline constexpr KeyCode PageUp = 0x21;
inline constexpr KeyCode PageDown = 0x22;
inline constexpr KeyCode End = 0x23;
inline constexpr KeyCode Home = 0x24;
inline constexpr KeyCode Left = 0x25;
inline constexpr KeyCode Up = 0x26;
inline constexpr KeyCode Right = 0x27;
inline constexpr KeyCode Down = 0x28;
inline constexpr KeyCode PrintScreen = 0x2C;
inline constexpr KeyCode Insert = 0x2D;
inline constexpr KeyCode Delete = 0x2E;

// Digits and letters are their ASCII codes: '0' to '9' and 'A' to 'Z'.

// Windows key, or Command on a Mac.
inline constexpr KeyCode LeftSuper = 0x5B;
inline constexpr KeyCode RightSuper = 0x5C;
inline constexpr KeyCode ContextMenu = 0x5D;

inline constexpr KeyCode Numpad0 = 0x60;
inline constexpr KeyCode Numpad1 = 0x61;
inline constexpr KeyCode Numpad2 = 0x62;
inline constexpr KeyCode Numpad3 = 0x63;
inline constexpr KeyCode Numpad4 = 0x64;
inline constexpr KeyCode Numpad5 = 0x65;
inline constexpr KeyCode Numpad6 = 0x66;
inline constexpr KeyCode Numpad7 = 0x67;
inline constexpr KeyCode Numpad8 = 0x68;
inline constexpr KeyCode Numpad9 = 0x69;
inline constexpr KeyCode NumpadMultiply = 0x6A;
inline constexpr KeyCode NumpadAdd = 0x6B;
inline constexpr KeyCode NumpadSeparator = 0x6C;
inline constexpr KeyCode NumpadSubtract = 0x6D;
inline constexpr KeyCode NumpadDecimal = 0x6E;
inline constexpr KeyCode NumpadDivide = 0x6F;

inline constexpr KeyCode F1 = 0x70;
inline constexpr KeyCode F2 = 0x71;
inline constexpr KeyCode F3 = 0x72;
inline constexpr KeyCode F4 = 0x73;
inline constexpr KeyCode F5 = 0x74;
inline constexpr KeyCode F6 = 0x75;
inline constexpr KeyCode F7 = 0x76;
inline constexpr KeyCode F8 = 0x77;
inline constexpr KeyCode F9 = 0x78;
inline constexpr KeyCode F10 = 0x79;
inline constexpr KeyCode F11 = 0x7A;
inline constexpr KeyCode F12 = 0x7B;
inline constexpr KeyCode F13 = 0x7C;
inline constexpr KeyCode F14 = 0x7D;
inline constexpr KeyCode F15 = 0x7E;
inline constexpr KeyCode F16 = 0x7F;
inline constexpr KeyCode F17 = 0x80;
inline constexpr KeyCode F18 = 0x81;
inline constexpr KeyCode F19 = 0x82;
inline constexpr KeyCode F20 = 0x83;
inline constexpr KeyCode F21 = 0x84;
inline constexpr KeyCode F22 = 0x85;
inline constexpr KeyCode F23 = 0x86;
inline constexpr KeyCode F24 = 0x87;

inline constexpr KeyCode NumLock = 0x90;
inline constexpr KeyCode ScrollLock = 0x91;
inline constexpr KeyCode NumpadEqual = 0x92;

inline constexpr KeyCode LeftShift = 0xA0;
inline constexpr KeyCode RightShift = 0xA1;
inline constexpr KeyCode LeftControl = 0xA2;
inline constexpr KeyCode RightControl = 0xA3;
inline constexpr KeyCode LeftAlt = 0xA4;
inline constexpr KeyCode RightAlt = 0xA5;

inline constexpr KeyCode VolumeMute = 0xAD;
inline constexpr KeyCode VolumeDown = 0xAE;
inline constexpr KeyCode VolumeUp = 0xAF;

// Punctuation has the name it has on a US keyboard.
inline constexpr KeyCode Semicolon = 0xBA;
inline constexpr KeyCode Equal = 0xBB;
inline constexpr KeyCode Comma = 0xBC;
inline constexpr KeyCode Minus = 0xBD;
inline constexpr KeyCode Period = 0xBE;
inline constexpr KeyCode Slash = 0xBF;
inline constexpr KeyCode Grave = 0xC0;
inline constexpr KeyCode LeftBracket = 0xDB;
inline constexpr KeyCode Backslash = 0xDC;
inline constexpr KeyCode RightBracket = 0xDD;
inline constexpr KeyCode Quote = 0xDE;
inline constexpr KeyCode IsoExtra = 0xE2; // Next to the left Shift on ISO keyboards.

inline constexpr KeyCode ImeProcess = 0xE5;
inline constexpr KeyCode UnicodePacket = 0xE7;

// Toolscreen's own numbers for one notch of the mouse wheel.
inline constexpr KeyCode ScrollUp = 0x1000;
inline constexpr KeyCode ScrollDown = 0x1001;

} // namespace Key
