#include "platform/gl_platform.h"

#include "common/profiler.h"
#include "common/utils.h"
#include "platform/windows/opengl_hooks.h"

#include <Windows.h>
#include <climits>

namespace platform::gl {

Context GetCurrentContext() { return wglGetCurrentContext(); }

bool LoadFunctions() {
    glewExperimental = GL_TRUE;
    if (glewInit() != GLEW_OK) {
        Log("[RENDER] ERROR: Failed to initialize GLEW.");
        return false;
    }
    return true;
}

const char* GetImGuiGlslVersion() { return "#version 330"; }

void OnImGuiInitialized() {}

bool SupportsWideLines() { return true; }

int GetMirrorPassesPerFrame() { return INT_MAX; }

// More would cost weak graphics cards more than the passes do.
int GetMaxMirrorBorderSamples() { return 9; }

} // namespace platform::gl

static GLuint CompileShader(GLenum type, const char* source, const char* errorText) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, NULL);
    glCompileShader(shader);
    GLint ok;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512];
        glGetShaderInfoLog(shader, 512, NULL, log);
        Log(errorText + std::string(log));
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

GLuint CreateShaderProgram(const char* vert, const char* frag, const char* compileErrorText, const char* linkErrorText) {
    GLuint v = CompileShader(GL_VERTEX_SHADER, vert, compileErrorText);
    GLuint f = CompileShader(GL_FRAGMENT_SHADER, frag, compileErrorText);
    if (v == 0 || f == 0) {
        glDeleteShader(v);
        glDeleteShader(f);
        return 0;
    }
    GLuint p = glCreateProgram();
    glAttachShader(p, v);
    glAttachShader(p, f);
    glLinkProgram(p);
    GLint ok;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[512];
        glGetProgramInfoLog(p, 512, NULL, log);
        Log(linkErrorText + std::string(log));
        glDeleteProgram(p);
        p = 0;
    }
    glDeleteShader(v);
    glDeleteShader(f);
    return p;
}

GLuint CreateShaderProgram(const char* vert, const char* frag) {
    PROFILE_SCOPE_CAT("Shader Program Creation", "GPU Operations");
    return CreateShaderProgram(vert, frag, "ERROR: Shader compile failed: ", "ERROR: Shader link failed: ");
}

void ViewportDirect(GLint x, GLint y, GLsizei width, GLsizei height) {
    GLVIEWPORTPROC next = g_oglViewportDriver ? g_oglViewportDriver : oglViewport;
    InternalViewportCallScope scope;
    if (next) {
        next(x, y, width, height);
        return;
    }

    glViewport(x, y, width, height);
}

void BindTextureDirect(GLenum target, GLuint texture) {
    GLBINDTEXTUREPROC next = oglBindTexture ? oglBindTexture : g_oglBindTextureDriver;
    if (next) {
        next(target, texture);
        return;
    }
    glBindTexture(target, texture);
}

void BlitFramebufferDirect(GLint srcX0,
                           GLint srcY0,
                           GLint srcX1,
                           GLint srcY1,
                           GLint dstX0,
                           GLint dstY0,
                           GLint dstX1,
                           GLint dstY1,
                           GLbitfield mask,
                           GLenum filter) {
    PFNGLBLITFRAMEBUFFERPROC_HOOK next = g_oglBlitFramebufferDriver ? g_oglBlitFramebufferDriver : oglBlitFramebuffer;
    if (next) {
        next(srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, mask, filter);
        return;
    }

    glBlitFramebuffer(srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, mask, filter);
}
