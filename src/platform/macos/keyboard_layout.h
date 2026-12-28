#pragma once

namespace platform::macos {

// Main thread. Reads the layout and the type of the keyboard again when one of them changed. Cheap otherwise.
void RefreshKeyboardLayout();
// Any thread. The keyboard that the player used last.
bool IsIsoKeyboard();
// Any thread. The player writes through an input method, for example a Japanese one, and not only with a keyboard layout.
bool IsInputMethodActive();

} // namespace platform::macos
