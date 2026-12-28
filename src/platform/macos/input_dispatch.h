#pragma once

#include "platform/input_event.h"
#include "platform/macos/game_output.h"
#include "platform/macos/tracked_window.h"

#include <string_view>

// From an input of the game's window to the shared input code, the same for GLFW, SDL3 and LWJGL 2. This is what the window
// procedure does on Windows. Contains no Cocoa. Main thread.
namespace platform::macos {

// False: every input goes on to the game, and no hotkey or rebind runs.
bool AreInputFeaturesReady();

// --- For the three libraries ---

// Window, held modifiers, time and native are filled in. event.position is native.pixel.
InputEvent MakeInputEvent(InputEventType type, const NativeInput& native);
void SetPixelPosition(NativeInput& native); // From x and y

// A press and the text that it types, as far as that is known. Keeps track of what the player holds. key is null for a key that is not
// in the table: the event goes to the game as it is.
void HandleKeyPress(const KeyEntry* key, bool repeat, const NativeInput& native, std::u32string_view text = {});
void HandleKeyRelease(const KeyEntry* key, const NativeInput& native);
// Caps Lock arrives as one event per change of its light. The game and the rebinds get a full press.
void HandleCapsLock(bool on, const NativeInput& native);
// Text that arrives after its key press.
void HandleText(char32_t text, const NativeInput& native);
void HandleMouseButton(KeyCode button, bool down, const NativeInput& native);
// Only while the cursor is free.
void HandleMouseMove(const NativeInput& native);

struct ScrollSource {
    bool isPrecise = false; // Trackpad or Magic Mouse: many small steps
    bool isMomentum = false;
    bool begins = false;
    // Shift makes the system report the steps of a wheel as sideways ones. Then this is what they were.
    double turnedByShift = 0.0;
};
void HandleScroll(const NativeInput& native, const ScrollSource& source);

// From points of the window to the units that the game expects, and back. Both leave the point alone where nothing has to change, so
// that it keeps its fraction.
void MapWindowPointToGameUnits(double& x, double& y);
void MapGameUnitsToWindowPoint(double& x, double& y);

// Runs the shared input code. The game gets the event through game_input::Forward unless something took it.
void DispatchGameInput(InputEvent& event);
// nativeText is what the library's own event types. text differs from it when a rebind changes the modifiers.
void DispatchKeyPress(InputEvent& event, const NativeInput& native, std::u32string_view text, std::u32string_view nativeText);

// The window got or lost the focus. A repeated report does nothing. Call it before the releases that a lost focus causes.
void HandleFocusChange(bool focused);
// After those releases: nothing stays down, neither for the player nor for the game.
void ReleaseHeldInput();

// --- Implemented by each library ---

void InstallGlfwInput(const TrackedWindow& window);
void InstallSdlInput(const TrackedWindow& window);
void InstallLwjgl2Input(const TrackedWindow& window);
// Another window of this library is tracked now. Sets the GameOutput and reads the cursor mode.
void TrackGlfwInput(const TrackedWindow& window);
void TrackSdlInput(const TrackedWindow& window);
void TrackLwjgl2Input(const TrackedWindow& window);

// keyboard.mm. The state of Caps Lock can change while another program has the focus.
bool ReadCapsLock();

} // namespace platform::macos
