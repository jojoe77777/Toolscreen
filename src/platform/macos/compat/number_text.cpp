// See number_text.h. printf rounds correctly, so its digits are right, and only the shortest form needs a search.
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <type_traits>
#include <xlocale.h>

namespace {

constexpr locale_t kPlainLocale = nullptr; // "C": a point and no separators, whatever the player's language

template <typename Number> std::string Print(char conversion, int precision, Number value) {
    char format[8] = "%.*";
    char* end = format + 3;
    if constexpr (std::is_same_v<Number, long double>) { *end++ = 'L'; }
    *end = conversion;
    char buffer[128];
    const int length = snprintf_l(buffer, sizeof(buffer), kPlainLocale, format, precision, value);
    if (length < 0) { return {}; }
    if (static_cast<std::size_t>(length) < sizeof(buffer)) { return std::string(buffer, static_cast<std::size_t>(length)); }
    std::string text(static_cast<std::size_t>(length) + 1, '\0');
    snprintf_l(text.data(), text.size(), kPlainLocale, format, precision, value);
    text.pop_back();
    return text;
}

template <typename Number> Number Parse(const std::string& text) {
    if constexpr (std::is_same_v<Number, float>) {
        return strtof_l(text.c_str(), nullptr, kPlainLocale);
    } else if constexpr (std::is_same_v<Number, double>) {
        return strtod_l(text.c_str(), nullptr, kPlainLocale);
    } else {
        return strtold_l(text.c_str(), nullptr, kPlainLocale);
    }
}

std::string PrintHex(std::string text) {
    const std::size_t prefix = text.find("0x");
    return prefix == std::string::npos ? text : text.erase(prefix, 2);
}

// The fewest digits that give the same number when a program reads them.
template <typename Number> std::string PrintShortest(Number value, std::chars_format format, bool chooseFormat) {
    if (format == std::chars_format::hex) { return PrintHex(Print('a', -1, value)); }
    int decimals = 0;
    std::string scientific = Print('e', 0, value);
    while (decimals < std::numeric_limits<Number>::max_digits10 - 1 && Parse<Number>(scientific) != value) {
        scientific = Print('e', ++decimals, value);
    }
    const int exponent = std::atoi(scientific.c_str() + scientific.find('e') + 1);
    if (format == std::chars_format::scientific || (format == std::chars_format::general && !chooseFormat && (exponent < -4 || exponent >= 6))) {
        return scientific;
    }
    std::string fixed = Print('f', decimals > exponent ? decimals - exponent : 0, value);
    return chooseFormat && scientific.size() < fixed.size() ? scientific : fixed;
}

template <typename Number> std::string PrintPrecise(Number value, std::chars_format format, int precision) {
    switch (format) {
    case std::chars_format::hex:
        return PrintHex(Print('a', precision, value));
    case std::chars_format::scientific:
        return Print('e', precision, value);
    case std::chars_format::fixed:
        return Print('f', precision, value);
    default:
        return Print('g', precision, value);
    }
}

std::to_chars_result Copy(const std::string& text, char* first, char* last) {
    if (static_cast<std::size_t>(last - first) < text.size()) { return { last, std::errc::value_too_large }; }
    std::memcpy(first, text.data(), text.size());
    return { first + text.size(), std::errc{} };
}

template <typename Number> std::to_chars_result Write(char* first, char* last, Number value) {
    if (!std::isfinite(value)) { return Copy(Print('f', 0, value), first, last); }
    return Copy(PrintShortest(value, std::chars_format::general, true), first, last);
}

template <typename Number> std::to_chars_result Write(char* first, char* last, Number value, std::chars_format format) {
    if (!std::isfinite(value)) { return Copy(Print('f', 0, value), first, last); }
    return Copy(PrintShortest(value, format, false), first, last);
}

template <typename Number> std::to_chars_result Write(char* first, char* last, Number value, std::chars_format format, int precision) {
    if (!std::isfinite(value)) { return Copy(Print('f', 0, value), first, last); }
    return Copy(PrintPrecise(value, format, precision), first, last);
}

} // namespace

std::to_chars_result std::to_chars(char* first, char* last, float value) { return Write(first, last, value); }
std::to_chars_result std::to_chars(char* first, char* last, double value) { return Write(first, last, value); }
std::to_chars_result std::to_chars(char* first, char* last, long double value) { return Write(first, last, value); }

std::to_chars_result std::to_chars(char* first, char* last, float value, chars_format format) { return Write(first, last, value, format); }
std::to_chars_result std::to_chars(char* first, char* last, double value, chars_format format) { return Write(first, last, value, format); }
std::to_chars_result std::to_chars(char* first, char* last, long double value, chars_format format) { return Write(first, last, value, format); }

std::to_chars_result std::to_chars(char* first, char* last, float value, chars_format format, int precision) {
    return Write(first, last, value, format, precision);
}
std::to_chars_result std::to_chars(char* first, char* last, double value, chars_format format, int precision) {
    return Write(first, last, value, format, precision);
}
std::to_chars_result std::to_chars(char* first, char* last, long double value, chars_format format, int precision) {
    return Write(first, last, value, format, precision);
}
