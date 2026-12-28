#include "platform/text.h"

#include <cstddef>
#include <cstdint>

namespace {

constexpr char32_t kReplacement = 0xFFFD;

bool IsHighSurrogate(char32_t c) { return c >= 0xD800 && c <= 0xDBFF; }
bool IsLowSurrogate(char32_t c) { return c >= 0xDC00 && c <= 0xDFFF; }

// Reads one character and moves at behind it. A broken sequence becomes one U+FFFD up to the byte that breaks it, as in
// MultiByteToWideChar.
char32_t DecodeUtf8(const std::string& text, std::size_t& at) {
    const auto lead = static_cast<unsigned char>(text[at++]);
    if (lead < 0x80) { return lead; }

    int following = 0;
    char32_t value = 0;
    // The second byte rules out overlong forms, surrogates and values above U+10FFFF.
    unsigned char lowest = 0x80;
    unsigned char highest = 0xBF;
    if (lead >= 0xC2 && lead <= 0xDF) {
        following = 1;
        value = lead & 0x1F;
    } else if (lead >= 0xE0 && lead <= 0xEF) {
        following = 2;
        value = lead & 0x0F;
        if (lead == 0xE0) { lowest = 0xA0; }
        if (lead == 0xED) { highest = 0x9F; }
    } else if (lead >= 0xF0 && lead <= 0xF4) {
        following = 3;
        value = lead & 0x07;
        if (lead == 0xF0) { lowest = 0x90; }
        if (lead == 0xF4) { highest = 0x8F; }
    } else {
        return kReplacement;
    }

    for (; following > 0; --following) {
        if (at >= text.size()) { return kReplacement; }
        const auto next = static_cast<unsigned char>(text[at]);
        if (next < lowest || next > highest) { return kReplacement; }
        value = (value << 6) | (next & 0x3F);
        lowest = 0x80;
        highest = 0xBF;
        ++at;
    }
    return value;
}

void AppendUtf8(std::string& text, char32_t c) {
    if (c < 0x80) {
        text.push_back(static_cast<char>(c));
        return;
    }
    if (c < 0x800) {
        text.push_back(static_cast<char>(0xC0 | (c >> 6)));
    } else {
        if (c < 0x10000) {
            text.push_back(static_cast<char>(0xE0 | (c >> 12)));
        } else {
            text.push_back(static_cast<char>(0xF0 | (c >> 18)));
            text.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3F)));
        }
        text.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
    }
    text.push_back(static_cast<char>(0x80 | (c & 0x3F)));
}

} // namespace

std::wstring Utf8ToWide(const std::string& utf8_string) {
    static_assert(sizeof(wchar_t) == 4);
    std::wstring wide;
    wide.reserve(utf8_string.size());
    for (std::size_t at = 0; at < utf8_string.size();) { wide.push_back(static_cast<wchar_t>(DecodeUtf8(utf8_string, at))); }
    return wide;
}

std::string WideToUtf8(const std::wstring& wstr) {
    std::string utf8;
    utf8.reserve(wstr.size());
    for (std::size_t i = 0; i < wstr.size(); ++i) {
        auto c = static_cast<char32_t>(wstr[i]);
        // Shared code also puts UTF-16 units into a wstring.
        if (IsHighSurrogate(c) && i + 1 < wstr.size() && IsLowSurrogate(static_cast<char32_t>(wstr[i + 1]))) {
            c = 0x10000 + ((c - 0xD800) << 10) + (static_cast<char32_t>(wstr[++i]) - 0xDC00);
        } else if (IsHighSurrogate(c) || IsLowSurrogate(c) || c > 0x10FFFF) {
            c = kReplacement;
        }
        AppendUtf8(utf8, c);
    }
    return utf8;
}
