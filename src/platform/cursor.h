#pragma once

#include "platform/platform_types.h"

namespace platform {

// Whether the system shows a cursor over the game. IsCursorVisible() in shared code adds the override for tests.
bool IsSystemCursorShown();

// The cursor in the window's client area. It can lie outside. False when it is unknown.
bool GetCursorInWindow(WindowHandle window, ScreenPoint& position);

// Keeps the cursor in the game window while the setting is on and the game has the focus. False when it did nothing.
bool ApplyCursorConfinement();
void ReleaseCursorConfinement();

// The settings open or close over the game. The game must not notice: it keeps the cursor mode it asked for, and
// what it asks for meanwhile takes effect on closing.
void ShowCursorForGui();
void RestoreCursorAfterGui();

} // namespace platform
