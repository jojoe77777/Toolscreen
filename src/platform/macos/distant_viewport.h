#pragma once

#include "platform/gl_platform.h"

// Apple's OpenGL starts a viewport at most 4096 pixels outside of the window. When the game's picture has to start further out, as
// with EyeZoom, it moves that edge to 4096 and squeezes the picture, so the middle shows the wrong part. Copying has no such limit.
namespace platform::macos {

// After the game set this viewport for the window
void RememberGameViewport(GLint x, GLint y, GLsizei width, GLsizei height);

void ForgetGameViewport(); // At the end of a frame
bool HasDistantGameViewport();

// Copies the picture to where the last viewport should have put it, once. Before Toolscreen draws, and before the game can delete it.
void FixDistantGameViewport();

} // namespace platform::macos
