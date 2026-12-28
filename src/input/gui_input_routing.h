#pragma once

#include "input/input_pipeline.h"

// Input for the settings and for a focused window overlay, which the game must not get.

InputHandlerResult HandleImGuiInput(const InputEvent& event);
InputHandlerResult HandleWindowOverlayKeyboard(const InputEvent& event);
InputHandlerResult HandleWindowOverlayMouse(const InputEvent& event);
// Block input when GUI is open (mouse button releases are forwarded to the game)
InputHandlerResult HandleGuiInputBlocking(const InputEvent& event);
