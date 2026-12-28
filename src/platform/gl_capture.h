#pragma once

#ifndef GLEW_STATIC
#define GLEW_STATIC
#endif
#include <GL/glew.h>

// OBS game capture for OpenGL. It copies the frame inside the game process, which lets Toolscreen hand it another picture.
// macOS has no such capture: every function here does nothing or returns false, and g_graphicsHookDetected stays false.
namespace platform::gl_capture {

// Logic thread: looks for the capture hook and updates g_graphicsHookDetected.
void Poll();
// Render thread, when a mirror needs the frame while OBS captures.
void EnsureStarted();

struct FrameSize {
    int windowWidth = 0; // The client area now
    int windowHeight = 0;
    int fullWidth = 0; // The cached size that modes are placed in
    int fullHeight = 0;
};
// Render thread, once per frame before drawing: turns the redirect on or off.
void BeginFrame(const FrameSize& size);

// From the blit hook. True when OBS made this blit and got Toolscreen's picture instead.
bool RedirectBlit(GLint readFramebuffer, GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1, GLint dstX0, GLint dstY0, GLint dstX1,
                  GLint dstY1, GLbitfield mask, GLenum filter);

// The published textures are about to be deleted. GL can give their names to new textures, so the next blit has to attach
// its texture again. Called with the publish lock held.
void ForgetAttachedTexture();

} // namespace platform::gl_capture
