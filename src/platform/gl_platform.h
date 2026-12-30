#pragma once

#ifndef GLEW_STATIC
#define GLEW_STATIC
#endif
#include <GL/glew.h>

namespace platform::gl {

using Context = void*;
// Null when this thread has no context. Compare it, nothing else.
Context GetCurrentContext();
inline bool HasCurrentContext() { return GetCurrentContext() != nullptr; }

// Loads the GL functions with the game's context current. Once per process. False: do not draw.
bool LoadFunctions();
// After LoadFunctions succeeded. Windows hooks the functions that only the driver exports. macOS does nothing.
void OnFunctionsLoaded();

// The first line of ImGui's shaders
const char* GetImGuiGlslVersion();
// After ImGui_ImplOpenGL3_Init. It asks for values that OpenGL 2.1 does not know, so macOS clears the GL errors here before the
// game sees them. Windows does nothing.
void OnImGuiInitialized();
// False where glLineWidth accepts nothing but 1.
bool SupportsWideLines();
// How many render passes the captures of mirrors may take in one frame before mirrors take turns
int GetMirrorPassesPerFrame();
// How many texture samples per pixel drawing a mirror's border on the screen may take instead of separate render passes
int GetMaxMirrorBorderSamples();

} // namespace platform::gl

// Sources are GLSL 330 and may use only what the shaders do today: layout(location) inputs, in/out, one vec4 output and
// texture(). macOS translates them for the OpenGL 2.1 context of old versions. 0 on failure.
GLuint CreateShaderProgram(const char* vert, const char* frag);
// The same with the caller's words in front of the driver's message in the log.
GLuint CreateShaderProgram(const char* vert, const char* frag, const char* compileErrorText, const char* linkErrorText);

// glViewport for Toolscreen's own drawing. Windows sets it when the hook is installed. macOS: the linked glViewport.
using GlViewportFn = void (*)(GLint x, GLint y, GLsizei width, GLsizei height);
extern GlViewportFn oglViewport;

// The real functions. Calls through GLEW or the GL library can end up in Toolscreen's own hooks on Windows.
// ViewportDirect sets g_internalViewportCall (render/game_viewport.h) meanwhile, so that no hook remaps the rectangle.
void ViewportDirect(GLint x, GLint y, GLsizei width, GLsizei height);
void BindTextureDirect(GLenum target, GLuint texture);
void BlitFramebufferDirect(GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1, GLint dstX0, GLint dstY0, GLint dstX1, GLint dstY1,
                           GLbitfield mask, GLenum filter);
