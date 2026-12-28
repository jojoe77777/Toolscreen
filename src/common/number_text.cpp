#include "common/number_text.h"

#include <algorithm>
#include <cerrno>
#include <clocale>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

double ReadDouble(const std::string& text, std::size_t& length) {
    const std::lconv* locale = std::localeconv();
    const char* separator = locale && locale->decimal_point && *locale->decimal_point ? locale->decimal_point : ".";
    char* end = nullptr;
    if (std::strcmp(separator, ".") == 0) {
        const double value = std::strtod(text.c_str(), &end);
        length = static_cast<std::size_t>(end - text.c_str());
        return value;
    }

    // Ends the number at a separator of the locale, which "." must stand for.
    std::string local(text.c_str());
    local.resize((std::min)(local.size(), local.find(separator)));
    const std::size_t dot = local.find('.');
    const std::size_t separatorLength = std::strlen(separator);
    if (dot != std::string::npos) { local.replace(dot, 1, separator); }
    const double value = std::strtod(local.c_str(), &end);
    length = static_cast<std::size_t>(end - local.c_str());
    if (dot != std::string::npos && length > dot) { length -= separatorLength - 1; }
    return value;
}

double ParseDouble(const std::string& text) {
    std::size_t length = 0;
    errno = 0;
    const double value = ReadDouble(text, length);
    if (length == 0) { throw std::invalid_argument("invalid stod argument"); }
    if (errno == ERANGE) { throw std::out_of_range("stod argument out of range"); }
    return value;
}
