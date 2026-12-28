#pragma once

#include "platform/macos/game_output.h"

#include <cstdint>
#include <string>

// Key repeats with the player's own timing. macOS has none per program, so its repeats are dropped and these take their place.
// Contains no Cocoa. Main thread, except IsCustom and what platform/input_settings.h declares.
namespace platform::macos::key_repeat {

// False while both settings are on "Auto": the system's repeats go through.
bool IsCustom();

// A new press ends the repeats of the key before it, as in the system.
void OnKeyDown(const InputEvent& event, const NativeInput& native, std::u32string_view text);
void OnText(char32_t text); // What the held key typed after its press
void OnKeyUp(KeyCode key);
void Stop();

// Sends the repeats that are due.
void Run(std::uint64_t nowNs);
// 0 when no key is waiting to repeat.
std::uint64_t GetNextRepeatNs();

} // namespace platform::macos::key_repeat
