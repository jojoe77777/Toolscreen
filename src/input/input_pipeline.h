#pragma once

#include "platform/input_event.h"
#include "platform/platform_types.h"

#include <cstdint>

// The stages an input of the game window runs through, in this order. The platform puts its own steps between them and passes
// on to the game what no stage consumed.

struct InputHandlerResult {
    bool consumed;
    std::intptr_t result; // What the Windows window procedure answers. macOS ignores it.
};

struct PressInfo {
    // Such a repeat can trigger its hotkey again, but nothing else gets it.
    bool repeatOfBlockedPress = false;
};

// Ordinary held gameplay keys do not need to traverse Toolscreen again after their press. True for a repeat of a key that no
// hotkey and no rebind uses. Looks at type, rawKey and repeat only.
bool CanSkipInput(const InputEvent& event);
PressInfo BeginInputEvent(const InputEvent& event);
InputHandlerResult RunInputToggles(const InputEvent& event);
InputHandlerResult RunGuiAndOverlayInput(const InputEvent& event, PressInfo press);
InputHandlerResult RunHotkeyInput(const InputEvent& event);
InputHandlerResult RunRebindInput(const InputEvent& event);

// Lets go of everything that the rebinds and hotkeys hold when the focus is lost.
void OnGameFocusChanged(platform::WindowHandle window, bool focused);
