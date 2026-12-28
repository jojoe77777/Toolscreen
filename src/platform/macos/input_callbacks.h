#pragma once

#include "platform/macos/tracked_window.h"

// What the window files call in the input files. Main thread.
namespace platform::macos {

// A window was listed. GLFW: sets Toolscreen's input callbacks, before the game can set its own. SDL3: installs the event
// filter in front of the one that is there, once per process. LWJGL 2: replaces the event methods of its view, once.
void InstallInputCallbacks(const TrackedWindow& window);
// Another window became the tracked one, or none is left. Releases what rebinds hold and forgets what the game believed.
void OnTrackedWindowChanged(const TrackedWindow& window);

// Around each real poll, pump or wait function that the game calls. The end comes after RefreshWindowMetrics and before
// DrainMainThreadTasks. It makes the key repeats of Toolscreen's own.
void OnEventPumpStart();
void OnEventPumpEnd();

} // namespace platform::macos
