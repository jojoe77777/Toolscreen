#pragma once

#include "platform/platform_types.h"

// The game believes that its window has the size of the mode. These map a point between that window and the real one. Both
// count pixels from the top left corner of the client area.

bool MapGamePointToWindow(platform::WindowHandle window, int& x, int& y);
// False for a point outside the window.
bool MapWindowPointToGame(platform::WindowHandle window, int& x, int& y);

// Maps a point of the real client area to the game's client space. mouseX and mouseY are kept inside the part of the window
// that shows the game.
bool MapWindowClientPointToGame(platform::WindowHandle window, int& mouseX, int& mouseY, int& newX, int& newY, int& clientW, int& clientH);
