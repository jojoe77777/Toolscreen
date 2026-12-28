#pragma once

#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Minecraft 1.16.5 and older get an OpenGL 2.1 context on macOS, whose compiler stops at GLSL 1.20. No GL calls in here, so
// that the tests run on every system.
namespace platform::macos {

struct LegacyShader {
    std::string source;
    // GLSL 1.20 has no layout(location = N). Bind these before the program is linked.
    std::vector<std::pair<unsigned int, std::string>> attributes;
};

// Handles what platform/gl_platform.h allows in a shader. Everything else stays as it is, so that the compiler reports it.
// Line numbers do not change.
LegacyShader TranslateGlsl330To120(std::string_view source, bool vertexStage);

} // namespace platform::macos
