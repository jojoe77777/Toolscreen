#pragma once

// Key repeats with the player's own timing. As on Windows, the system makes every repeat and Toolscreen only changes the system's
// timing while the game has the focus. Toolscreen never makes one itself. macOS allows at most one every 16 ms.
namespace platform::macos::key_repeat {

// False while both settings are on "Auto". Then nothing changes, and all repeats of the system go through.
bool IsCustom();

} // namespace platform::macos::key_repeat
