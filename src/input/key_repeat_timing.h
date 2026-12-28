#pragma once

// A configured value within its limits. Negative means "Auto", which stays -1.
int ClampKeyRepeatStartDelay(int value, bool useSystemKeyRepeat);
int ClampKeyRepeatDelay(int value, bool useSystemKeyRepeat);
// The configured values, with the system's own ones in place of "Auto".
bool GetEffectiveKeyRepeatTimings(int& outStartDelayMs, int& outRepeatDelayMs);
