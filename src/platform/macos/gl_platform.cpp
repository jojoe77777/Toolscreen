#include "platform/gl_platform.h"

#include "platform/macos/glsl_legacy.h"
#include "platform/macos/guard.h"
#include "render/game_viewport.h"

#include <OpenGL/OpenGL.h>
#include <dlfcn.h>

#include <string>
#include <vector>

// macOS has two kinds of contexts: OpenGL 2.1, which Minecraft 1.16.5 and older get, and a core profile of up to 4.1.
// OpenGL.framework exports the functions of both in every context, so a function that exists proves nothing.
static bool s_legacyContext = false;

GlViewportFn oglViewport = &glViewport;

namespace {

// Everything above OpenGL 2.1 that Toolscreen and ImGui call without asking first.
struct GlFunction {
    const char* name;
    void** pointer;
};
template <typename Function> GlFunction Use(const char* name, Function& pointer) { return { name, reinterpret_cast<void**>(&pointer) }; }

const GlFunction kFunctions[] = {
    Use("glGenFramebuffers", __glewGenFramebuffers),
    Use("glBindFramebuffer", __glewBindFramebuffer),
    Use("glDeleteFramebuffers", __glewDeleteFramebuffers),
    Use("glFramebufferTexture2D", __glewFramebufferTexture2D),
    Use("glCheckFramebufferStatus", __glewCheckFramebufferStatus),
    Use("glGetFramebufferAttachmentParameteriv", __glewGetFramebufferAttachmentParameteriv),
    Use("glBlitFramebuffer", __glewBlitFramebuffer),
    Use("glGenVertexArrays", __glewGenVertexArrays),
    Use("glBindVertexArray", __glewBindVertexArray),
    Use("glDeleteVertexArrays", __glewDeleteVertexArrays),
    Use("glIsVertexArray", __glewIsVertexArray),
    Use("glVertexAttribDivisor", __glewVertexAttribDivisor),
    Use("glDrawArraysInstanced", __glewDrawArraysInstanced),
    Use("glMapBufferRange", __glewMapBufferRange),
    Use("glFenceSync", __glewFenceSync),
    Use("glIsSync", __glewIsSync),
    Use("glDeleteSync", __glewDeleteSync),
    Use("glClientWaitSync", __glewClientWaitSync),
    Use("glWaitSync", __glewWaitSync),
};

// Only the core profile has these. GLEW leaves glBindSampler null when the driver does not list ARB_sampler_objects, which is
// part of OpenGL 3.3 anyway.
const GlFunction kCoreFunctions[] = {
    Use("glBindSampler", __glewBindSampler),
    Use("glGetStringi", __glewGetStringi),
    Use("glDrawElementsBaseVertex", __glewDrawElementsBaseVertex),
};

// It is unknown whether the divisor belongs to Apple's vertex array object in the 2.1 context. If it does not, a divisor that
// stays set changes the game's own draws. So it is set for the instanced draw only.
struct ArrayDivisor {
    GLuint vertexArray;
    GLuint index;
    GLuint divisor;
};
std::vector<ArrayDivisor> s_divisors;

GLuint GetBoundVertexArray() {
    GLint vertexArray = 0;
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING_APPLE, &vertexArray);
    return static_cast<GLuint>(vertexArray);
}

void LegacyVertexAttribDivisor(GLuint index, GLuint divisor) {
    const GLuint vertexArray = GetBoundVertexArray();
    std::erase_if(s_divisors, [&](const ArrayDivisor& entry) { return entry.vertexArray == vertexArray && entry.index == index; });
    if (divisor != 0) { s_divisors.push_back({ vertexArray, index, divisor }); }
}

void LegacyDrawArraysInstanced(GLenum mode, GLint first, GLsizei count, GLsizei instances) {
    const GLuint vertexArray = GetBoundVertexArray();
    for (const ArrayDivisor& entry : s_divisors) {
        if (entry.vertexArray == vertexArray) { glVertexAttribDivisorARB(entry.index, entry.divisor); }
    }
    glDrawArraysInstancedARB(mode, first, count, instances);
    for (const ArrayDivisor& entry : s_divisors) {
        if (entry.vertexArray == vertexArray) { glVertexAttribDivisorARB(entry.index, 0); }
    }
}

void LegacyGenVertexArrays(GLsizei count, GLuint* arrays) { glGenVertexArraysAPPLE(count, arrays); }

void LegacyDeleteVertexArrays(GLsizei count, const GLuint* arrays) {
    for (GLsizei i = 0; i < count; ++i) {
        std::erase_if(s_divisors, [&](const ArrayDivisor& entry) { return entry.vertexArray == arrays[i]; });
    }
    glDeleteVertexArraysAPPLE(count, arrays);
}

// The invalidate and unsynchronized flags only allow the driver to be faster, so they can be ignored.
void* LegacyMapBufferRange(GLenum target, GLintptr offset, GLsizeiptr, GLbitfield access) {
    const bool read = (access & GL_MAP_READ_BIT) != 0;
    const bool write = (access & GL_MAP_WRITE_BIT) != 0;
    void* const mapped = glMapBuffer(target, read && write ? GL_READ_WRITE : write ? GL_WRITE_ONLY : GL_READ_ONLY);
    return mapped ? static_cast<char*>(mapped) + offset : nullptr;
}

// Returns the name of what is missing, or null.
const char* UseLegacyFunctions() {
    for (const char* extension : { "GL_ARB_framebuffer_object", "GL_APPLE_vertex_array_object", "GL_ARB_instanced_arrays", "GL_ARB_sync",
                                   "GL_ARB_texture_rg" }) {
        if (!glewGetExtension(extension)) { return extension; }
    }
    if (!glGenVertexArraysAPPLE || !glDeleteVertexArraysAPPLE) { return "glGenVertexArraysAPPLE"; }
    if (!glVertexAttribDivisorARB || !glDrawArraysInstancedARB) { return "glDrawArraysInstancedARB"; }

    __glewGenVertexArrays = &LegacyGenVertexArrays;
    __glewDeleteVertexArrays = &LegacyDeleteVertexArrays;
    __glewBindVertexArray = glBindVertexArrayAPPLE;
    __glewIsVertexArray = glIsVertexArrayAPPLE;
    __glewVertexAttribDivisor = &LegacyVertexAttribDivisor;
    __glewDrawArraysInstanced = &LegacyDrawArraysInstanced;
    __glewMapBufferRange = &LegacyMapBufferRange;
    return nullptr;
}

const char* UseCoreFunctions() {
    void* const library = dlopen("/System/Library/Frameworks/OpenGL.framework/Versions/Current/OpenGL", RTLD_LAZY | RTLD_LOCAL);
    if (!library) { return "OpenGL.framework"; }
    const auto load = [&](const GlFunction& function) {
        if (!*function.pointer) { *function.pointer = dlsym(library, function.name); }
    };
    for (const GlFunction& function : kFunctions) { load(function); }
    for (const GlFunction& function : kCoreFunctions) {
        load(function);
        if (!*function.pointer) { return function.name; }
    }
    return nullptr;
}

// When a buffer changes that the current frame has already drawn from, Apple's driver sends the unfinished frame to the GPU and the
// next one waits for it. New storage avoids that. The old contents are lost, so callers replace everything that they draw.
PFNGLBUFFERSUBDATAPROC s_bufferSubData = nullptr;

void BufferSubDataWithNewStorage(GLenum target, GLintptr offset, GLsizeiptr size, const void* data) {
    GLint capacity = 0;
    glGetBufferParameteriv(target, GL_BUFFER_SIZE, &capacity);
    if (offset == 0 && size > 0 && size <= capacity) { glBufferData(target, capacity, nullptr, GL_STREAM_DRAW); }
    s_bufferSubData(target, offset, size, data);
}

std::string GetGlText(GLenum name) {
    const GLubyte* const text = glGetString(name);
    return text ? reinterpret_cast<const char*>(text) : "unknown";
}

void ClearGlErrors() {
    for (int i = 0; i < 16 && glGetError() != GL_NO_ERROR; ++i) {}
}

GLuint CompileShader(GLenum type, const char* source, const char* errorText) {
    const GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint ok = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok == GL_TRUE) { return shader; }

    char log[1024] = {};
    glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
    Log(errorText + std::string(log));
    glDeleteShader(shader);
    return 0;
}

} // namespace

namespace platform::gl {

Context GetCurrentContext() { return CGLGetCurrentContext(); }

bool LoadFunctions() {
    // The caller asks again with every frame. What a context lacks does not come later.
    static Context s_refusedContext = nullptr;
    const Context context = GetCurrentContext();
    if (!context || context == s_refusedContext) { return false; }

    // With GL_TRUE, GLEW reports whatever the library exports, and that is OpenGL 4.1 in a 2.1 context too.
    glewExperimental = GL_FALSE;
    const GLenum status = glewInit();
    // GLEW asks for things that a core profile refuses. The game must not find those errors, also when the context is refused.
    ClearGlErrors();
    const std::string version = GetGlText(GL_VERSION);
    const std::string description = "OpenGL " + version + " on " + GetGlText(GL_RENDERER);
    if (status != GLEW_OK) {
        Log("[RENDER] ERROR: Failed to initialize GLEW for " + description + ": " +
            reinterpret_cast<const char*>(glewGetErrorString(status)));
        s_refusedContext = context;
        return false;
    }

    s_legacyContext = version < "3";
    const char* missing = s_legacyContext ? UseLegacyFunctions() : UseCoreFunctions();
    for (const GlFunction& function : kFunctions) {
        if (!missing && !*function.pointer) { missing = function.name; }
    }
    if (missing) {
        Log("[RENDER] ERROR: Toolscreen cannot draw with " + description + ", because it has no " + missing + ".");
        if (s_legacyContext) { Log("[RENDER] Extensions: " + GetGlText(GL_EXTENSIONS)); }
        s_refusedContext = context;
        return false;
    }

    s_bufferSubData = __glewBufferSubData;
    __glewBufferSubData = &BufferSubDataWithNewStorage;

    Log("[RENDER] " + description + (s_legacyContext ? ", shaders translated to GLSL 1.20." : "."));
    return true;
}

void OnFunctionsLoaded() {}

const char* GetImGuiGlslVersion() { return s_legacyContext ? "#version 120" : "#version 330"; }

void OnImGuiInitialized() { ClearGlErrors(); }

bool SupportsWideLines() { return s_legacyContext; }

// With 12 of them in one frame, Apple's driver sends the unfinished frame to the GPU, and Minecraft 1.16.1 falls from 300 to 110 FPS.
// 10 were fine, and the game's own passes count too.
int GetMirrorPassesPerFrame() { return 8; }

int GetMaxMirrorBorderSamples() { return 25; }

} // namespace platform::gl

GLuint CreateShaderProgram(const char* vert, const char* frag, const char* compileErrorText, const char* linkErrorText) {
    platform::macos::LegacyShader legacyVertex;
    platform::macos::LegacyShader legacyFragment;
    if (s_legacyContext) {
        legacyVertex = platform::macos::TranslateGlsl330To120(vert, true);
        legacyFragment = platform::macos::TranslateGlsl330To120(frag, false);
        vert = legacyVertex.source.c_str();
        frag = legacyFragment.source.c_str();
    }

    const GLuint vertexShader = CompileShader(GL_VERTEX_SHADER, vert, compileErrorText);
    const GLuint fragmentShader = CompileShader(GL_FRAGMENT_SHADER, frag, compileErrorText);
    GLuint program = 0;
    if (vertexShader != 0 && fragmentShader != 0) {
        program = glCreateProgram();
        glAttachShader(program, vertexShader);
        glAttachShader(program, fragmentShader);
        for (const auto& [location, name] : legacyVertex.attributes) { glBindAttribLocation(program, location, name.c_str()); }
        glLinkProgram(program);
        GLint ok = GL_FALSE;
        glGetProgramiv(program, GL_LINK_STATUS, &ok);
        if (ok != GL_TRUE) {
            char log[1024] = {};
            glGetProgramInfoLog(program, sizeof(log), nullptr, log);
            Log(linkErrorText + std::string(log));
            glDeleteProgram(program);
            program = 0;
        }
    }
    glDeleteShader(vertexShader); // Ignores 0
    glDeleteShader(fragmentShader);
    return program;
}

GLuint CreateShaderProgram(const char* vert, const char* frag) {
    return CreateShaderProgram(vert, frag, "ERROR: Shader compile failed: ", "ERROR: Shader link failed: ");
}

void ViewportDirect(GLint x, GLint y, GLsizei width, GLsizei height) {
    InternalViewportCallScope scope;
    glViewport(x, y, width, height);
}

void BindTextureDirect(GLenum target, GLuint texture) { glBindTexture(target, texture); }

void BlitFramebufferDirect(GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1, GLint dstX0, GLint dstY0, GLint dstX1, GLint dstY1,
                           GLbitfield mask, GLenum filter) {
    glBlitFramebuffer(srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, mask, filter);
}
