#pragma once

#include <cstddef>
#include <string>

// "." separates the fraction here whatever the locale of the process is. On macOS the JVM can switch it to one with a comma.

// Like std::strtod. length is the number of characters read, 0 when the text does not start with a number.
double ReadDouble(const std::string& text, std::size_t& length);
// Throws like std::stod.
double ParseDouble(const std::string& text);
