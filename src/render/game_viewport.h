#pragma once

#include "platform/gl_platform.h"

// What Toolscreen does when the game itself calls OpenGL. The platform's hooks call these with the real function as next.
// OnGameViewport and the two blit functions call next as their last step, the other two call it first.

using GlBindTextureFn = void (*)(GLenum target, GLuint texture);
using GlBindFramebufferFn = void (*)(GLenum target, GLuint framebuffer);
using GlBlitFramebufferFn = void (*)(GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1, GLint dstX0, GLint dstY0, GLint dstX1, GLint dstY1,
                                     GLbitfield mask, GLenum filter);
using GlBlitNamedFramebufferFn = void (*)(GLuint readFramebuffer, GLuint drawFramebuffer, GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1,
                                          GLint dstX0, GLint dstY0, GLint dstX1, GLint dstY1, GLbitfield mask, GLenum filter);

// Thread-local flag to track if glViewport is being called from our own code
extern thread_local bool g_internalViewportCall;

struct InternalViewportCallScope {
    bool previous = false;

    InternalViewportCallScope() : previous(g_internalViewportCall) {
        g_internalViewportCall = true;
    }

    ~InternalViewportCallScope() {
        g_internalViewportCall = previous;
    }
};

void OnGameViewport(GlViewportFn next, GLint x, GLint y, GLsizei width, GLsizei height);
void OnGameBindTexture(GlBindTextureFn next, GLenum target, GLuint texture);
void OnGameBindFramebuffer(GlBindFramebufferFn next, GLenum target, GLuint framebuffer);
void OnGameBlitFramebuffer(GlBlitFramebufferFn next, GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1, GLint dstX0, GLint dstY0,
                           GLint dstX1, GLint dstY1, GLbitfield mask, GLenum filter);
void OnGameBlitNamedFramebuffer(GlBlitNamedFramebufferFn next, GLuint readFramebuffer, GLuint drawFramebuffer, GLint srcX0, GLint srcY0,
                                GLint srcX1, GLint srcY1, GLint dstX0, GLint dstY0, GLint dstX1, GLint dstY1, GLbitfield mask, GLenum filter);
// From glNamedFramebufferTexture, which only drivers with direct state access have.
void TrackNamedFramebufferTextureAttachment(GLenum attachment, GLuint texture);

bool GetTexture2DLevel0Size(GLuint texture, int& outWidth, int& outHeight);
