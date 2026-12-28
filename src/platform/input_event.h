#pragma once

#include "platform/key_codes.h"
#include "platform/platform_types.h"

#include <cstdint>

enum class InputEventType : std::uint8_t { KeyDown, KeyUp, Text, MouseDown, MouseUp, MouseMove, Scroll, FocusGained, FocusLost };

struct InputModifiers {
    bool shift = false;
    bool control = false;
    bool alt = false;
    bool super = false;
    bool capsLock = false;
};

// One input of the game window, before the game gets it. Lives on the stack of the handler that made it.
struct InputEvent {
    InputEventType type = InputEventType::KeyDown;
    platform::WindowHandle window = nullptr;

    KeyCode key = Key::None;    // Modifiers name their side. Mouse buttons and Scroll use Key::Mouse* and Key::Scroll*.
    KeyCode rawKey = Key::None; // As the system named it, for example Key::Shift. macOS: same as key.
    ScanCode scanCode = 0;
    bool repeat = false;
    bool doubleClick = false;    // Windows sends the second press of a double click as this. macOS: false.
    bool altContext = false;     // WM_SYSKEYDOWN and its relatives. macOS: false.
    bool fromToolscreen = false; // Toolscreen made this input itself.

    char32_t text = 0; // Text: a code point on macOS, one UTF-16 unit on Windows.
    bool deadKey = false;
    KeyCode textSourceKey = Key::None; // The key that typed the text. None for an IME.

    ScreenPoint position; // Every mouse event has it. In the client area of the real window, but it can lie outside.
    float scrollX = 0.0f; // Notches, positive to the right
    float scrollY = 0.0f; // Positive away from the player

    InputModifiers modifiers;
    std::uint32_t timeMs = 0;

    const void* native = nullptr; // Belongs to the platform files that made the event.
};
