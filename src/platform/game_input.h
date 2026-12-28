#pragma once

#include "platform/input_event.h"

#include <cstdint>

// What the game receives because of Toolscreen. Call these on the thread that handles the game window's input.
// Each function that returns a number returns what the Windows window procedure has to answer. macOS returns 0.
namespace platform::game_input {

struct KeyOutput {
    KeyCode key = Key::None;
    ScanCode scanCode = 0; // Decides which key the game sees. 0: derive it from key.
    bool altContext = false;
};

// The game's input arrives on another thread than the one that draws. Shared code then leaves changes of g_config and of the settings to
// the drawing thread. Only true for LWJGL 2 on macOS.
bool IsInputOnOtherThread();

// Passes the event on as it arrived.
std::intptr_t Forward(const InputEvent& event);
// Passes a button release on, with the button state that the game should see.
std::intptr_t ForwardButtonRelease(const InputEvent& event);

// source is the event that causes the output, or null when Toolscreen releases a key on its own.
std::intptr_t SendKey(WindowHandle window, const KeyOutput& output, bool down, const InputEvent* source);
// Presses a modifier so that IsKeyDown reports it too. The caller counts how many rebinds hold it.
bool SendModifier(ScanCode scanCode, bool down);

// Where mouse output goes. Read it at the press and pass the same value at the release.
// Windows: the SDL window ID while SDL ignores window messages, else 0. macOS: 0.
std::uint32_t GetMouseRoute();
std::intptr_t SendMouseButton(WindowHandle window, KeyCode button, bool down, std::uint32_t route, const InputEvent* source);
// notches is positive when the wheel turns away from the player.
std::intptr_t SendScroll(WindowHandle window, int notches, std::uint32_t route, const InputEvent* source);

// Windows with SDL: takes a press that Toolscreen kept from the game out of SDL's own queue as well. macOS does nothing.
void HideMousePress(KeyCode button);

// Types a character. It goes to the settings instead while they are open, and no rebind changes it again.
std::intptr_t SendText(WindowHandle window, char32_t codePoint, const KeyOutput& typedBy, const InputEvent* source);

} // namespace platform::game_input
