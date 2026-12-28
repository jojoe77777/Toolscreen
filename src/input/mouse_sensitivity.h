#pragma once

// The mouse sensitivity multiplier in effect: a sensitivity hotkey's temporary override, else the current mode's
// override, else the global setting.
void ResolveMouseSensitivity(float& sensitivityX, float& sensitivityY);
