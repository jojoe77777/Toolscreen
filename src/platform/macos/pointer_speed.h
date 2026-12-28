#pragma once

// The tracking speed of macOS while the game shows a cursor. It applies to every program, so the player's own speed is back whenever
// the game holds the cursor or has no focus.
namespace platform::macos {

// Any thread. Compares what should apply now with what does, which is cheap when nothing changed.
void UpdatePointerSpeed();

} // namespace platform::macos
