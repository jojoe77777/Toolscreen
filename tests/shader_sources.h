#pragma once

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <regex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

// Reads the GLSL 330 shaders out of the source files, so that a new shader is tested without being listed anywhere.
struct ShaderSource {
    std::string name; // file:variable
    std::string source;
    bool vertexStage = false;
};

struct ShaderProgramSource {
    std::string name;
    std::string vertex;
    std::string fragment;
};

struct ShaderSources {
    std::vector<ShaderSource> shaders;
    std::vector<ShaderProgramSource> programs;
};

inline void ReadShaderSourcesOfFile(const std::filesystem::path& path, ShaderSources& result) {
    std::ifstream file(path, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    std::erase(text, '\r');
    const std::string fileName = path.filename().string();

    // const char* name = R"(#version 330 ... )";
    struct Definition {
        std::size_t position;
        std::string variable;
        std::string source;
    };
    std::vector<Definition> definitions;
    const auto isWord = [](char c) { return c == '_' || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
    constexpr std::string_view kStart = "(#version 330";
    for (std::size_t start = text.find(kStart); start != std::string::npos; start = text.find(kStart, start + 1)) {
        const std::size_t quote = text.rfind('"', start);
        if (quote == std::string::npos || quote == 0 || text[quote - 1] != 'R') { continue; }
        const std::size_t end = text.find(")" + text.substr(quote + 1, start - quote - 1) + "\"", start);
        std::size_t nameEnd = text.rfind('=', quote);
        if (end == std::string::npos || nameEnd == std::string::npos) { throw std::runtime_error("Cannot read a shader in " + fileName); }
        while (nameEnd > 0 && !isWord(text[nameEnd - 1])) { --nameEnd; }
        std::size_t nameBegin = nameEnd;
        while (nameBegin > 0 && isWord(text[nameBegin - 1])) { --nameBegin; }

        Definition definition{ start, text.substr(nameBegin, nameEnd - nameBegin), text.substr(start + 1, end - start - 1) };
        const bool vertexStage = definition.source.find("gl_Position") != std::string::npos;
        result.shaders.push_back({ fileName + ":" + definition.variable, definition.source, vertexStage });
        definitions.push_back(std::move(definition));
    }
    if (definitions.empty()) { return; }

    // CreateShaderProgram(vertexVariable, fragmentVariable)
    static const std::regex call(R"(CreateShaderProgram\(\s*(\w+)\s*,\s*(\w+)\s*\))");
    for (std::sregex_iterator match(text.begin(), text.end(), call), none; match != none; ++match) {
        const auto find = [&](const std::string& variable) {
            const auto found = std::find_if(definitions.rbegin(), definitions.rend(), [&](const Definition& definition) {
                return definition.variable == variable && definition.position < static_cast<std::size_t>(match->position());
            });
            if (found == definitions.rend()) { throw std::runtime_error("No shader named " + variable + " in " + fileName); }
            return found->source;
        };
        const std::string vertex = (*match)[1].str();
        const std::string fragment = (*match)[2].str();
        result.programs.push_back({ fileName + ":" + vertex + "+" + fragment, find(vertex), find(fragment) });
    }
}

inline ShaderSources ReadShaderSources(const std::filesystem::path& sourceFolder) {
    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(sourceFolder)) {
        const std::string extension = entry.path().extension().string();
        if (extension == ".cpp" || extension == ".h" || extension == ".inl" || extension == ".mm") { files.push_back(entry.path()); }
    }
    std::sort(files.begin(), files.end());
    ShaderSources result;
    for (const std::filesystem::path& file : files) { ReadShaderSourcesOfFile(file, result); }
    if (result.shaders.empty() || result.programs.empty()) {
        throw std::runtime_error("No shaders found in " + sourceFolder.string());
    }
    return result;
}
