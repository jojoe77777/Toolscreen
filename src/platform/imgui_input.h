#pragma once

#include "platform/input_event.h"

namespace platform::imgui {

// Input thread: translates the event and puts it in ImGuiInputQueue. Calls no ImGui function, except to map keys.
void QueueInput(const InputEvent& event);
// The settings closed while a mouse button may be held. Any thread.
void ReleaseMouseCapture(WindowHandle window);

} // namespace platform::imgui
