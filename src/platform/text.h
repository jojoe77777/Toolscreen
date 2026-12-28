#pragma once

#include <string>

// std::wstring holds UTF-16 on Windows and UTF-32 on macOS. Invalid input becomes U+FFFD.
std::wstring Utf8ToWide(const std::string& utf8_string);
std::string WideToUtf8(const std::wstring& wstr);
