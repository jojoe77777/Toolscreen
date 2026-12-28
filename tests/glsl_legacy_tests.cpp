#include "platform/macos/glsl_legacy.h"
#include "shader_sources.h"

#include <GL/glew.h>
#ifdef _WIN32
#include <windows.h>
#endif

#include <cctype>
#include <cstring>
#include <functional>
#include <iostream>
#include <set>
#include <string>
#include <vector>

using platform::macos::LegacyShader;
using platform::macos::TranslateGlsl330To120;

namespace {

constexpr int kSkipped = 77;

int g_failures = 0;
bool g_skipped = false;

void Check(bool condition, const std::string& label) {
    if (!condition) {
        std::cerr << "  ASSERT FAILED: " << label << '\n';
        ++g_failures;
    }
}

void CheckTranslation(const char* source, bool vertexStage, const std::string& expected, const std::string& label) {
    const std::string translated = TranslateGlsl330To120(source, vertexStage).source;
    Check(translated == expected, label + ", got:\n" + translated);
}

void VersionLineBecomes120() {
    CheckTranslation("#version 330 core\nvoid main() {}\n", true, "#version 120\nvoid main() {}\n", "core profile");
    CheckTranslation("#version 330\nvoid main() {}\n", false, "#version 120\nvoid main() {}\n", "no profile");
    CheckTranslation("# version 330 core", false, "#version 120", "blank after #, no line end");
    CheckTranslation("#version 330 core\n#define VERSION 330\n", false, "#version 120\n#define VERSION 330\n", "other directives stay");
}

void VertexInputsBecomeBoundAttributes() {
    const LegacyShader shader = TranslateGlsl330To120("#version 330 core\n"
                                                      "layout(location = 0) in vec2 aPos;\n"
                                                      "layout (location=2) in vec4 aRect;\n"
                                                      "out vec2 TexCoord;\n",
                                                      true);
    Check(shader.source == "#version 120\n   attribute vec2 aPos;\n  attribute vec4 aRect;\nvarying vec2 TexCoord;\n",
          "declarations, got:\n" + shader.source);
    Check(shader.attributes == std::vector<std::pair<unsigned int, std::string>>{ { 0, "aPos" }, { 2, "aRect" } }, "locations are returned");
}

void OnlyGlobalQualifiersChange() {
    CheckTranslation("in vec2 uv, size;\nvoid f(in vec2 a, out vec2 b, inout float c) { b = a; }\nin float w;\n", false,
                     "varying vec2 uv, size;\nvoid f(in vec2 a, out vec2 b, inout float c) { b = a; }\nvarying float w;\n",
                     "parameters keep their qualifiers");
    CheckTranslation("float f(\nin vec2 a,\nout vec4 b);\nin vec2 uv;\n", false, "float f(\nin vec2 a,\nout vec4 b);\nvarying vec2 uv;\n",
                     "parameters at the start of a line");
}

void FragmentOutputBecomesFragColor() {
    CheckTranslation("out vec4 color;\nin vec2 uv;\nvoid main() { color = vec4(uv, mycolor.color, 1); color.a = colors; }\n", false,
                     "  \nvarying vec2 uv;\nvoid main() { gl_FragColor = vec4(uv, mycolor.color, 1); gl_FragColor.a = colors; }\n",
                     "whole names only");
    const std::string withLocation = TranslateGlsl330To120("layout(location = 0) out vec4 c;\nvoid main() { c = vec4(1); }", false).source;
    Check(withLocation.find("layout") == std::string::npos && withLocation.find("gl_FragColor = vec4(1)") != std::string::npos,
          "output with a location");
}

void TextureCallsAreRenamed() {
    CheckTranslation("uniform sampler2D screenTexture;\nvec4 a = texture(screenTexture, uv) + texture (t, texture_size);\n", false,
                     "uniform sampler2D screenTexture;\nvec4 a = texture2D(screenTexture, uv) + texture2D (t, texture_size);\n", "calls only");
}

void CommentsAndLinesAreKept() {
    const char* source = "#version 330 core\n/* out vec4 x;\n texture( */ out vec4 x; // in vec2 uv; x\nin vec2 uv;\r\nvoid main() { x = vec4(0); }";
    const std::string translated = TranslateGlsl330To120(source, false).source;
    Check(translated.find("/* out vec4 x;\n texture( */") != std::string::npos, "block comment");
    Check(translated.find("// in vec2 uv; x\nvarying vec2 uv;\r\n") != std::string::npos, "line comment");
    Check(std::count(translated.begin(), translated.end(), '\n') == 4, "number of lines");
}

void UnsupportedSourceIsLeftToTheCompiler() {
    CheckTranslation("out vec4 a;\nout vec4 b;\nvoid main() { a = b; }", false, "  \nout vec4 b;\nvoid main() { gl_FragColor = b; }",
                     "second output");
    CheckTranslation("out vec3 a;", false, "out vec3 a;", "output of another type");
    CheckTranslation("in vec2 aPos;", true, "in vec2 aPos;", "input without a location");
    CheckTranslation("layout(location = 0) in vec2", true, "layout(location = 0) in vec2", "source that ends early");
    CheckTranslation("", true, "", "empty source");
    CheckTranslation("/* open", true, "/* open", "open comment");
}

const ShaderSources& GetShaders() {
    static const ShaderSources shaders = ReadShaderSources(std::filesystem::path(TOOLSCREEN_SOURCE_DIR) / "src");
    return shaders;
}

// Drivers on Windows accept much more than #version 120 allows, and Apple's compiler does not. This finds the likely mistakes
// without any driver.
void AllShadersStayWithinGlsl120() {
    static const std::set<std::string> kNotIn120 = {
        // Qualifiers, types and statements
        "in", "out", "layout", "flat", "smooth", "noperspective", "uint", "uvec2", "uvec3", "uvec4", "isampler2D", "usampler2D", "samplerBuffer",
        "sampler2DArray", "sampler2DMS", "switch", "case", "default", "precision", "highp", "mediump", "lowp", "double",
        // Functions
        "texture", "textureLod", "textureProj", "textureGrad", "textureOffset", "textureGather", "textureSize", "texelFetch", "round",
        "roundEven", "trunc", "modf", "isnan", "isinf", "sinh", "cosh", "tanh", "asinh", "acosh", "atanh", "determinant", "inverse",
        "floatBitsToInt", "floatBitsToUint", "intBitsToFloat", "uintBitsToFloat", "fma",
        // Variables
        "gl_VertexID", "gl_InstanceID",
        // Reserved words
        "input", "output", "fixed", "half", "long", "short", "unsigned", "inline", "template", "this", "using", "namespace", "cast", "sizeof",
        "static", "extern", "external", "interface", "public", "volatile", "union", "enum", "typedef", "class", "packed", "goto", "asm"
    };
    for (const ShaderSource& shader : GetShaders().shaders) {
        const std::string translated = TranslateGlsl330To120(shader.source, shader.vertexStage).source;
        Check(translated.starts_with("#version 120\n"), shader.name + " starts with its version");
        Check(translated.find(shader.vertexStage ? "gl_Position" : "gl_FragColor") != std::string::npos, shader.name + " has an output");

        std::string code = std::regex_replace(translated, std::regex(R"(//[^\n]*)"), "");
        for (std::size_t begin = code.find("/*"); begin != std::string::npos; begin = code.find("/*")) {
            code.erase(begin, code.find("*/", begin) - begin + 2);
        }
        int depth = 0;
        for (std::size_t i = 0; i < code.size(); ++i) {
            const char c = code[i];
            const char next = i + 1 < code.size() ? code[i + 1] : '\0';
            if (c == '(') { ++depth; }
            if (c == ')') { --depth; }
            const bool logical = (c == '&' || c == '|' || c == '^') && next == c;
            Check(c != '%' && c != '~' && ((c != '&' && c != '|' && c != '^') || logical) && !((c == '<' || c == '>') && next == c),
                  shader.name + " uses the integer operator " + c);
            if (logical) { ++i; }
            if (c != '_' && !std::isalpha(static_cast<unsigned char>(c))) {
                // 1.0f and 1u
                if (std::isdigit(static_cast<unsigned char>(c))) {
                    while (i + 1 < code.size() && (std::isalnum(static_cast<unsigned char>(code[i + 1])) || code[i + 1] == '.')) { ++i; }
                    Check(code[i] != 'u' && code[i] != 'U', shader.name + " has an unsigned number");
                }
                continue;
            }
            const std::size_t begin = i;
            while (i + 1 < code.size() && (code[i + 1] == '_' || std::isalnum(static_cast<unsigned char>(code[i + 1])))) { ++i; }
            const std::string word = code.substr(begin, i - begin + 1);
            const bool parameterQualifier = depth > 0 && (word == "in" || word == "out");
            Check(parameterQualifier || !kNotIn120.contains(word), shader.name + " uses " + word);
        }
    }
}

#ifdef _WIN32
class GlContext {
  public:
    explicit GlContext(bool core) {
        m_window = CreateWindowExW(0, L"STATIC", L"", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        m_dc = GetDC(m_window);
        PIXELFORMATDESCRIPTOR format{};
        format.nSize = sizeof(format);
        format.nVersion = 1;
        format.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
        format.cColorBits = 32;
        SetPixelFormat(m_dc, ChoosePixelFormat(m_dc, &format), &format);
        m_context = wglCreateContext(m_dc);
        wglMakeCurrent(m_dc, m_context);
        if (core) {
            using CreateContextAttribs = HGLRC(WINAPI*)(HDC, HGLRC, const int*);
            const auto create = reinterpret_cast<CreateContextAttribs>(wglGetProcAddress("wglCreateContextAttribsARB"));
            // 4.1, forward compatible, core profile: the kind that macOS makes
            const int attributes[] = { 0x2091, 4, 0x2092, 1, 0x2094, 2, 0x9126, 1, 0 };
            const HGLRC context = create ? create(m_dc, nullptr, attributes) : nullptr;
            wglMakeCurrent(m_dc, context);
            wglDeleteContext(m_context);
            m_context = context;
        }
        glewExperimental = GL_TRUE;
        m_usable = m_context && glewInit() == GLEW_OK && glCreateShader != nullptr;
    }
    ~GlContext() {
        wglMakeCurrent(nullptr, nullptr);
        if (m_context) { wglDeleteContext(m_context); }
        ReleaseDC(m_window, m_dc);
        DestroyWindow(m_window);
    }
    bool IsUsable() const { return m_usable; }

  private:
    HWND m_window = nullptr;
    HDC m_dc = nullptr;
    HGLRC m_context = nullptr;
    bool m_usable = false;
};

GLuint Compile(GLenum type, const std::string& source, const std::string& name) {
    const GLuint shader = glCreateShader(type);
    const char* const text = source.c_str();
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    GLint ok = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    char log[4096] = {};
    glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
    Check(ok == GL_TRUE, name + " compiles: " + log);
    return shader;
}

void CompileAllShaders(bool translated) {
    const GlContext context(!translated);
    if (!context.IsUsable()) {
        std::cout << "No OpenGL context that can compile shaders\n";
        g_skipped = true;
        return;
    }
    std::cout << glGetString(GL_VERSION) << ", " << glGetString(GL_RENDERER) << '\n';
    for (const ShaderProgramSource& source : GetShaders().programs) {
        LegacyShader vertex{ source.vertex, {} };
        LegacyShader fragment{ source.fragment, {} };
        if (translated) {
            vertex = TranslateGlsl330To120(source.vertex, true);
            fragment = TranslateGlsl330To120(source.fragment, false);
        }
        const GLuint program = glCreateProgram();
        glAttachShader(program, Compile(GL_VERTEX_SHADER, vertex.source, source.name + " (vertex)"));
        glAttachShader(program, Compile(GL_FRAGMENT_SHADER, fragment.source, source.name + " (fragment)"));
        for (const auto& [location, name] : vertex.attributes) { glBindAttribLocation(program, location, name.c_str()); }
        glLinkProgram(program);
        GLint ok = GL_FALSE;
        glGetProgramiv(program, GL_LINK_STATUS, &ok);
        char log[4096] = {};
        glGetProgramInfoLog(program, sizeof(log), nullptr, log);
        Check(ok == GL_TRUE, source.name + " links: " + log);
        for (const auto& [location, name] : vertex.attributes) {
            const GLint actual = glGetAttribLocation(program, name.c_str());
            Check(actual == static_cast<GLint>(location) || actual == -1, source.name + " has " + name + " at its location"); // -1: unused
        }
        glDeleteProgram(program);
    }
}

void AllShadersCompileAsGlsl120() { CompileAllShaders(true); }
void AllShadersCompileInCoreProfile() { CompileAllShaders(false); }
#endif // macOS does this with its own functions in tests/macos/gl_platform_tests.cpp

struct TestCase { const char* name; std::function<void()> run; };

const std::vector<TestCase>& Registry() {
    static const std::vector<TestCase> cases = {
        {"version_line_becomes_120", &VersionLineBecomes120},
        {"vertex_inputs_become_bound_attributes", &VertexInputsBecomeBoundAttributes},
        {"only_global_qualifiers_change", &OnlyGlobalQualifiersChange},
        {"fragment_output_becomes_frag_color", &FragmentOutputBecomesFragColor},
        {"texture_calls_are_renamed", &TextureCallsAreRenamed},
        {"comments_and_lines_are_kept", &CommentsAndLinesAreKept},
        {"unsupported_source_is_left_to_the_compiler", &UnsupportedSourceIsLeftToTheCompiler},
        {"all_shaders_stay_within_glsl_120", &AllShadersStayWithinGlsl120},
#ifdef _WIN32
        {"all_shaders_compile_as_glsl_120", &AllShadersCompileAsGlsl120},
        {"all_shaders_compile_in_core_profile", &AllShadersCompileInCoreProfile},
#endif
    };
    return cases;
}

int RunNamed(const std::string& name) {
    for (const auto& test : Registry()) {
        if (name != test.name) continue;
        try {
            test.run();
        } catch (const std::exception& e) {
            Check(false, e.what());
        }
        return g_failures != 0 ? 1 : g_skipped ? kSkipped : 0;
    }
    return 2;
}

// Writes the translated shaders to a folder, for another compiler to read
int Dump(const std::filesystem::path& folder) {
    for (const ShaderSource& shader : GetShaders().shaders) {
        std::string name = shader.name;
        std::replace(name.begin(), name.end(), ':', '_');
        std::string file = name + (shader.vertexStage ? ".vert" : ".frag");
        for (int copy = 2; std::filesystem::exists(folder / file); ++copy) {
            file = name + std::to_string(copy) + (shader.vertexStage ? ".vert" : ".frag");
        }
        std::ofstream(folder / file, std::ios::binary) << TranslateGlsl330To120(shader.source, shader.vertexStage).source;
    }
    std::cout << GetShaders().shaders.size() << " shaders, " << GetShaders().programs.size() << " programs\n";
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::strcmp(argv[1], "--list") == 0) {
        for (const auto& test : Registry()) std::cout << test.name << '\n';
        return 0;
    }
    if (argc == 3 && std::strcmp(argv[1], "--run") == 0) return RunNamed(argv[2]);
    if (argc == 3 && std::strcmp(argv[1], "--dump") == 0) return Dump(argv[2]);
    return 2;
}
