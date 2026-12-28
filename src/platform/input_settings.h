#pragma once

namespace platform {

// These read the values from the published config. Windows changes settings of the whole desktop, so it takes them back when
// the game loses the focus. macOS changes its speed only while the game shows a cursor, and repeats keys itself, inside the game only.
void ApplyPointerSpeed();
void RestorePointerSpeed();
void ApplyKeyRepeat();
void RestoreKeyRepeat();

// The system's own key repeat, for settings on "Auto". Any thread. GetEffectiveKeyRepeatTimings in shared code puts the
// configured values and their limits on top.
void GetSystemKeyRepeat(int& startDelayMs, int& repeatDelayMs);

// The system setting that swaps the left and right button and that events do not contain. macOS: false.
bool AreMouseButtonsSwapped();

} // namespace platform
