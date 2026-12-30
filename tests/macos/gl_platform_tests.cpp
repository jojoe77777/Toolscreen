// Runs platform/macos/gl_platform.cpp in the two kinds of contexts that Minecraft gets on macOS. No window is needed.
#include "platform/gl_platform.h"
#include "render/game_viewport.h"
#include "shader_sources.h"

#include <OpenGL/OpenGL.h>

#include <cstdint>
#include <cstring>
#include <functional>
#include <iostream>
#include <string>
#include <vector>

thread_local bool g_internalViewportCall = false;
void Log(const std::string& message) { std::cout << message << '\n'; }

namespace {

constexpr int kSkipped = 77;

int g_failures = 0;

void Check(bool condition, const std::string& label) {
    if (!condition) {
        std::cerr << "  ASSERT FAILED: " << label << '\n';
        ++g_failures;
    }
}

struct NoContext {};

CGLContextObj MakeContextCurrent(CGLOpenGLProfile profile) {
    const CGLPixelFormatAttribute attributes[] = { kCGLPFAOpenGLProfile, static_cast<CGLPixelFormatAttribute>(profile),
                                                   kCGLPFAAllowOfflineRenderers, static_cast<CGLPixelFormatAttribute>(0) };
    CGLPixelFormatObj format = nullptr;
    GLint count = 0;
    CGLContextObj context = nullptr;
    if (CGLChoosePixelFormat(attributes, &format, &count) != kCGLNoError || !format) { throw NoContext(); }
    CGLCreateContext(format, nullptr, &context);
    CGLDestroyPixelFormat(format);
    if (!context || CGLSetCurrentContext(context) != kCGLNoError) { throw NoContext(); }
    return context;
}

void CheckNoGlError(const std::string& where) {
    const GLenum error = glGetError();
    Check(error == GL_NO_ERROR, where + " leaves OpenGL error " + std::to_string(error));
}

void LinkAllPrograms() {
    for (const ShaderProgramSource& source : ReadShaderSources(std::filesystem::path(TOOLSCREEN_SOURCE_DIR) / "src").programs) {
        const GLuint program = CreateShaderProgram(source.vertex.c_str(), source.fragment.c_str());
        Check(program != 0, source.name + " links");
        glDeleteProgram(program);
    }
    CheckNoGlError("Linking");
}

// What a mirror with two input regions does: one draw with a rectangle per instance, then an asynchronous read.
void DrawInstancesAndReadBack(bool legacy) {
    constexpr int kWidth = 4;
    constexpr int kHeight = 2;
    GLuint texture = 0;
    glGenTextures(1, &texture);
    BindTextureDirect(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, kWidth, kHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    GLuint framebuffer = 0;
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    Check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "framebuffer is complete");

    const GLuint program = CreateShaderProgram(R"(#version 330 core
layout(location = 0) in vec2 aPos;
layout(location = 2) in vec4 aInstance;
out vec4 Color;
void main() {
    gl_Position = vec4(aPos.x * 0.5 + aInstance.x, aPos.y, 0.0, 1.0);
    Color = vec4(aInstance.yzw, 1.0);
})",
                                               R"(#version 330 core
in vec4 Color;
out vec4 FragColor;
void main() { FragColor = Color; })");
    Check(program != 0, "the instancing program links");
    Check(glGetAttribLocation(program, "aInstance") == 2, "aInstance has location 2");

    static const float data[] = { // The corners of both triangles, then offset and color of two instances
                                  -1, -1, 1, -1, 1, 1, -1, -1, 1, 1, -1, 1, -0.5f, 1, 0, 0, 0.5f, 0, 0, 1
    };
    GLuint vertexArray = 0;
    GLuint buffer = 0;
    glGenVertexArrays(1, &vertexArray);
    glBindVertexArray(vertexArray);
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glBufferData(GL_ARRAY_BUFFER, sizeof(data), nullptr, GL_STREAM_DRAW);
    void* const upload =
        glMapBufferRange(GL_ARRAY_BUFFER, 0, sizeof(data), GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT | GL_MAP_UNSYNCHRONIZED_BIT);
    Check(upload != nullptr, "the vertex buffer can be mapped");
    if (upload) { std::memcpy(upload, data, sizeof(data)); }
    glUnmapBuffer(GL_ARRAY_BUFFER);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, 0, reinterpret_cast<const void*>(12 * sizeof(float)));
    glEnableVertexAttribArray(2);
    glVertexAttribDivisor(2, 1);

    Check(!g_internalViewportCall, "no viewport call is running");
    ViewportDirect(0, 0, kWidth, kHeight);
    Check(!g_internalViewportCall, "ViewportDirect resets its mark");
    glClearColor(0, 1, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glUseProgram(program);
    glDrawArraysInstanced(GL_TRIANGLES, 0, 6, 2);
    glUseProgram(0);

    glBindVertexArray(0);
    GLint divisor = -1;
    if (legacy) { // A core profile has no vertex state without an array object, and asking for it can be an error.
        glGetVertexAttribiv(2, GL_VERTEX_ATTRIB_ARRAY_DIVISOR, &divisor);
        Check(divisor == 0, "the game's own vertex state has no divisor");
    }
    CheckNoGlError("Drawing");

    GLuint pack = 0;
    glGenBuffers(1, &pack);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, pack);
    glBufferData(GL_PIXEL_PACK_BUFFER, kWidth * kHeight * 4, nullptr, GL_STREAM_READ);
    glReadPixels(0, 0, kWidth, kHeight, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    const GLsync fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    Check(fence != nullptr && glIsSync(fence), "fence exists");
    const GLenum waited = glClientWaitSync(fence, GL_SYNC_FLUSH_COMMANDS_BIT, 5'000'000'000);
    Check(waited == GL_ALREADY_SIGNALED || waited == GL_CONDITION_SATISFIED, "fence is signaled");
    glDeleteSync(fence);
    // Starts at the second pixel, so that the offset counts
    const auto* pixels = static_cast<const std::uint8_t*>(glMapBufferRange(GL_PIXEL_PACK_BUFFER, 4, 8, GL_MAP_READ_BIT));
    Check(pixels != nullptr, "the read buffer can be mapped");
    if (pixels) {
        Check(std::memcmp(pixels, "\xff\x00\x00\xff\x00\x00\xff\xff", 8) == 0, "each instance has its own place and color");
        glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);

    // A new array with an old name must not inherit the divisor.
    glDeleteVertexArrays(1, &vertexArray);
    glGenVertexArrays(1, &vertexArray);
    glBindVertexArray(vertexArray);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    glEnableVertexAttribArray(0);
    glUseProgram(program);
    glDrawArraysInstanced(GL_TRIANGLES, 0, 6, 1);
    glUseProgram(0);
    glGetVertexAttribiv(2, GL_VERTEX_ATTRIB_ARRAY_DIVISOR, &divisor);
    Check(divisor == 0, "a new vertex array has no divisor");
    glBindVertexArray(0);

    if (GLEW_VERSION_3_3) {
        glBindSampler(0, 0);
        GLint sampler = -1;
        glGetIntegerv(GL_SAMPLER_BINDING, &sampler);
        Check(sampler == 0, "samplers work");
    }
    CheckNoGlError("Reading");
}

// What several overlays do in one frame: each draw replaces the corners in the same buffer.
void ReplaceBufferBetweenDraws() {
    GLuint texture = 0;
    glGenTextures(1, &texture);
    BindTextureDirect(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 2, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    GLuint framebuffer = 0;
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    const GLuint program = CreateShaderProgram("#version 330 core\nlayout(location = 0) in vec2 aPos;\nvoid main() { gl_Position = vec4(aPos, 0.0, 1.0); }",
                                               "#version 330 core\nuniform vec4 color;\nout vec4 FragColor;\nvoid main() { FragColor = color; }");
    GLuint vertexArray = 0;
    GLuint buffer = 0;
    glGenVertexArrays(1, &vertexArray);
    glBindVertexArray(vertexArray);
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    constexpr GLint kCapacity = 192 * sizeof(float);
    glBufferData(GL_ARRAY_BUFFER, kCapacity, nullptr, GL_DYNAMIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    glEnableVertexAttribArray(0);
    ViewportDirect(0, 0, 2, 1);
    glUseProgram(program);
    static const float left[] = { -1, -1, 0, -1, 0, 1, -1, -1, 0, 1, -1, 1 };
    static const float right[] = { 0, -1, 1, -1, 1, 1, 0, -1, 1, 1, 0, 1 };
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(left), left);
    glUniform4f(glGetUniformLocation(program, "color"), 1, 0, 0, 1);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(right), right);
    glUniform4f(glGetUniformLocation(program, "color"), 0, 0, 1, 1);
    glDrawArrays(GL_TRIANGLES, 0, 6);

    std::uint8_t pixels[8] = {};
    glReadPixels(0, 0, 2, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    Check(std::memcmp(pixels, "\xff\x00\x00\xff\x00\x00\xff\xff", 8) == 0, "each draw has its own corners");
    GLint size = 0;
    GLint usage = 0;
    glGetBufferParameteriv(GL_ARRAY_BUFFER, GL_BUFFER_SIZE, &size);
    glGetBufferParameteriv(GL_ARRAY_BUFFER, GL_BUFFER_USAGE, &usage);
    Check(size == kCapacity, "the buffer keeps its size");
    Check(usage == GL_STREAM_DRAW, "the buffer has new storage, so that the driver does not split the frame");
    glUseProgram(0);
    glBindVertexArray(0);
    CheckNoGlError("Replacing a buffer");
}

void TestContext(CGLOpenGLProfile profile) {
    const bool legacy = profile == kCGLOGLPVersion_Legacy;
    Check(!platform::gl::HasCurrentContext() && !platform::gl::LoadFunctions(), "nothing works without a context");
    const CGLContextObj context = MakeContextCurrent(profile);
    Check(platform::gl::GetCurrentContext() == context, "the current context is reported");
    if (!platform::gl::LoadFunctions()) {
        Check(false, "the functions load");
        return;
    }
    CheckNoGlError("LoadFunctions");
    Check(std::strcmp(platform::gl::GetImGuiGlslVersion(), legacy ? "#version 120" : "#version 330") == 0, "version of ImGui's shaders");
    Check(platform::gl::SupportsWideLines() == legacy, "wide lines");
    Check(!!GLEW_VERSION_3_2 == !legacy, "GLEW reports the version of the context, not of the library");
    LinkAllPrograms();
    DrawInstancesAndReadBack(legacy);
    ReplaceBufferBetweenDraws();
}

void LegacyContext() { TestContext(kCGLOGLPVersion_Legacy); }
void CoreContext() { TestContext(kCGLOGLPVersion_GL4_Core); }

struct TestCase { const char* name; std::function<void()> run; };

const std::vector<TestCase>& Registry() {
    static const std::vector<TestCase> cases = {
        {"legacy_context", &LegacyContext},
        {"core_context", &CoreContext},
    };
    return cases;
}

int RunNamed(const std::string& name) {
    for (const auto& test : Registry()) {
        if (name != test.name) continue;
        try {
            test.run();
        } catch (const NoContext&) {
            std::cout << "This machine has no such OpenGL context\n";
            return kSkipped;
        } catch (const std::exception& e) {
            Check(false, e.what());
        }
        return g_failures == 0 ? 0 : 1;
    }
    return 2;
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::strcmp(argv[1], "--list") == 0) {
        for (const auto& test : Registry()) std::cout << test.name << '\n';
        return 0;
    }
    if (argc == 3 && std::strcmp(argv[1], "--run") == 0) return RunNamed(argv[2]);
    return 2;
}
