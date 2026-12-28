#include "platform/macos/glsl_legacy.h"

#include <charconv>
#include <cstddef>

namespace platform::macos {

namespace {

enum class TokenKind { Blank, Directive, Word, Number, Symbol }; // Comments are blanks

struct Token {
    TokenKind kind;
    std::string_view text;
    std::string_view replacement; // Starts as text
};

bool IsDigit(char c) { return c >= '0' && c <= '9'; }
bool IsWordStart(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
bool IsBlank(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }

std::size_t FindEnd(std::string_view text, std::string_view what, std::size_t from) {
    const std::size_t found = text.find(what, from);
    return found == std::string_view::npos ? text.size() : found;
}

std::vector<Token> Tokenize(std::string_view source) {
    std::vector<Token> tokens;
    bool lineStart = true;
    std::size_t begin = 0;
    while (begin < source.size()) {
        const char c = source[begin];
        const std::string_view rest = source.substr(begin);
        std::size_t end = begin + 1;
        TokenKind kind = TokenKind::Symbol;
        if (IsBlank(c)) {
            kind = TokenKind::Blank;
            if (c == '\n') { lineStart = true; }
        } else if (rest.starts_with("//")) {
            kind = TokenKind::Blank;
            end = FindEnd(source, "\n", begin);
        } else if (rest.starts_with("/*")) {
            kind = TokenKind::Blank;
            end = FindEnd(source, "*/", begin + 2);
            if (end < source.size()) { end += 2; }
        } else if (c == '#' && lineStart) {
            kind = TokenKind::Directive;
            end = FindEnd(source, "\n", begin);
        } else if (IsWordStart(c)) {
            kind = TokenKind::Word;
            while (end < source.size() && (IsWordStart(source[end]) || IsDigit(source[end]))) { ++end; }
        } else if (IsDigit(c)) {
            kind = TokenKind::Number;
            while (end < source.size() && (IsWordStart(source[end]) || IsDigit(source[end]) || source[end] == '.')) { ++end; }
        }
        if (kind != TokenKind::Blank) { lineStart = false; }
        const std::string_view text = source.substr(begin, end - begin);
        tokens.push_back({ kind, text, text });
        begin = end;
    }
    return tokens;
}

class Translator {
  public:
    Translator(std::string_view source, bool vertexStage) : vertexStage(vertexStage), tokens(Tokenize(source)) {
        for (std::size_t i = 0; i < tokens.size(); ++i) {
            if (tokens[i].kind != TokenKind::Blank) { code.push_back(i); }
        }
    }

    LegacyShader Translate() {
        int depth = 0;
        bool statementStart = true;
        for (std::size_t i = 0; i < code.size(); ++i) {
            // in and out are also qualifiers of function parameters, so only a declaration outside of all braces counts.
            if (depth == 0 && statementStart) { TranslateDeclaration(i); }

            const std::string_view text = Text(i);
            const bool directive = tokens[code[i]].kind == TokenKind::Directive;
            if (directive && IsVersion(text)) { Replace(i, "#version 120"); }
            if (text == "texture" && Text(i + 1) == "(") { Replace(i, "texture2D"); }
            if (text == "{" || text == "(") { ++depth; }
            if (text == "}" || text == ")") { --depth; }
            statementStart = directive || text == ";" || text == "}";
        }
        if (!outputName.empty()) {
            for (std::size_t i = 0; i < code.size(); ++i) {
                Token& token = tokens[code[i]];
                const bool field = i > 0 && Text(i - 1) == ".";
                if (token.text == outputName && !token.replacement.empty() && !field) { token.replacement = "gl_FragColor"; }
            }
        }

        for (const Token& token : tokens) { result.source += token.replacement; }
        return std::move(result);
    }

  private:
    // The i-th token that is neither blank nor comment, as it was in the source. Empty after the end.
    std::string_view Text(std::size_t i) const { return i < code.size() ? tokens[code[i]].text : std::string_view(); }
    void Replace(std::size_t i, std::string_view text) { tokens[code[i]].replacement = text; }
    void Remove(std::size_t first, std::size_t count) {
        for (std::size_t i = first; i < first + count; ++i) { Replace(i, ""); }
    }

    static bool IsVersion(std::string_view directive) {
        directive.remove_prefix(1);
        while (!directive.empty() && IsBlank(directive.front())) { directive.remove_prefix(1); }
        return directive.starts_with("version");
    }

    void TranslateDeclaration(std::size_t first) {
        std::size_t qualifier = first;
        unsigned int location = 0;
        const bool hasLocation = ReadLocation(first, location);
        if (hasLocation) { qualifier += 6; }

        const std::string_view direction = Text(qualifier);
        if (direction != "in" && direction != "out") { return; }
        const bool simple = Text(qualifier + 3) == ";"; // in vec2 name;

        if (direction == (vertexStage ? "out" : "in")) {
            if (!hasLocation) { Replace(qualifier, "varying"); }
        } else if (vertexStage) {
            // Without a location or with several names, 1.20 has no place for the numbers that the caller expects.
            if (!hasLocation || !simple) { return; }
            result.attributes.emplace_back(location, Text(qualifier + 2));
            Remove(first, qualifier - first);
            Replace(qualifier, "attribute");
        } else if (simple && Text(qualifier + 1) == "vec4" && outputName.empty()) {
            outputName = Text(qualifier + 2);
            Remove(first, qualifier + 4 - first);
        }
    }

    // layout ( location = N )
    bool ReadLocation(std::size_t i, unsigned int& location) const {
        if (Text(i) != "layout" || Text(i + 1) != "(" || Text(i + 2) != "location" || Text(i + 3) != "=" || Text(i + 5) != ")") {
            return false;
        }
        const std::string_view number = Text(i + 4);
        const char* const end = number.data() + number.size();
        const auto parsed = std::from_chars(number.data(), end, location);
        return parsed.ec == std::errc() && parsed.ptr == end;
    }

    const bool vertexStage;
    std::vector<Token> tokens;
    std::vector<std::size_t> code; // Indices of the tokens that are neither blank nor comment
    std::string_view outputName;
    LegacyShader result;
};

} // namespace

LegacyShader TranslateGlsl330To120(std::string_view source, bool vertexStage) { return Translator(source, vertexStage).Translate(); }

} // namespace platform::macos
