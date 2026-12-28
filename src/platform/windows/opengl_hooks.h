#pragma once

#include "platform/gl_platform.h"
#include "render/game_viewport.h"

#include <Windows.h>

#include <atomic>

// ogl*: past the hook on opengl32.dll's export. g_ogl*Driver: past the hook on the function that the driver returns.
typedef void(WINAPI* GLVIEWPORTPROC)(GLint x, GLint y, GLsizei width, GLsizei height);
extern GLVIEWPORTPROC g_oglViewportDriver;
typedef void(APIENTRY* GLBINDFRAMEBUFFERPROC)(GLenum target, GLuint framebuffer);
extern GLBINDFRAMEBUFFERPROC oglBindFramebuffer;
typedef void(WINAPI* GLBLITNAMEDFRAMEBUFFERPROC)(GLuint readFramebuffer, GLuint drawFramebuffer, GLint srcX0, GLint srcY0, GLint srcX1,
                                                 GLint srcY1, GLint dstX0, GLint dstY0, GLint dstX1, GLint dstY1, GLbitfield mask,
                                                 GLenum filter);
extern GLBLITNAMEDFRAMEBUFFERPROC oglBlitNamedFramebuffer;
typedef void(APIENTRY* PFNGLBLITFRAMEBUFFERPROC_HOOK)(GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1, GLint dstX0, GLint dstY0,
                                                      GLint dstX1, GLint dstY1, GLbitfield mask, GLenum filter);
extern PFNGLBLITFRAMEBUFFERPROC_HOOK oglBlitFramebuffer;
extern PFNGLBLITFRAMEBUFFERPROC_HOOK g_oglBlitFramebufferDriver;
typedef void (APIENTRY* GLBINDTEXTUREPROC)(GLenum target, GLuint texture);
extern GLBINDTEXTUREPROC oglBindTexture;
extern GLBINDTEXTUREPROC g_oglBindTextureDriver;

void WINAPI hkglViewport(GLint x, GLint y, GLsizei width, GLsizei height);
void APIENTRY hkglBindTexture(GLenum target, GLuint texture);
void APIENTRY hkglBindFramebuffer(GLenum target, GLuint framebuffer);
void APIENTRY hkglBlitFramebuffer(GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1, GLint dstX0, GLint dstY0, GLint dstX1, GLint dstY1,
                                  GLbitfield mask, GLenum filter);
void WINAPI hkglBlitNamedFramebuffer(GLuint readFramebuffer, GLuint drawFramebuffer, GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1,
                                     GLint dstX0, GLint dstY0, GLint dstX1, GLint dstY1, GLbitfield mask, GLenum filter);

extern std::atomic<int> g_glViewportHookCount;
extern std::atomic<bool> g_glBlitFramebufferHooked;

// Hooks the detour that OBS puts on glBlitFramebuffer, so that its blits come through here too.
void AttemptHookGlBlitFramebufferThirdParty();
