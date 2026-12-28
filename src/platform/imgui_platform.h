#pragma once

#include "platform/platform_types.h"

// ImGui's platform backend. Every function works on the current ImGui context, on its render thread, with
// GetImGuiContextMutex() held.
namespace platform::imgui {

bool Init(WindowHandle window);
void Shutdown();
// Delta time, display size in pixels and cursor shape. The caller sets DisplaySize again where it knows better.
// DisplayFramebufferScale stays 1.
void NewFrame();
// False when the system hands input to ImGui directly while the config error screen is open (Windows).
bool IsErrorScreenInputQueued();

// The smallest GUI scale that is still readable. Windows: 1.
float GetMinimumGuiScale();
// Height of the system's arrow cursor in pixels, the default for the cursor size setting.
int GetDefaultCursorSize();

} // namespace platform::imgui
