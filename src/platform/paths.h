#pragma once

#include <cstddef>
#include <string>
#include <vector>

// The folder of config.toml: "toolscreen" in the working directory, else ".config/toolscreen" in the home folder.
// Creates it when it is missing. Empty on failure.
std::wstring GetToolscreenPath();

namespace platform {

std::wstring JoinPath(const std::wstring& directory, const std::wstring& name);
bool IsRelativePath(const std::wstring& path);
// A path from the config. Relative ones start at base. macOS accepts the backslashes of a config made on Windows.
std::wstring ResolveConfiguredPath(const std::wstring& base, const std::wstring& configured);

std::wstring GetHomeDirectory(); // No separator at the end
std::wstring GetWorkingDirectory();
std::wstring GetTempDirectory(); // The one Java uses. Ends with a separator.
std::wstring GetDownloadsDirectory();

// The length of "C:\Users\name" or "/Users/name" at this position, to hide the name in logs. 0 when there is none.
std::size_t MatchUserHomePrefix(const std::wstring& path, std::size_t position);

std::vector<std::wstring> GetSystemFontDirectories();
const std::string& GetDefaultFontPath();
const std::vector<std::string>& GetCjkFallbackFontPaths();   // The first that exists is enough
const std::vector<std::string>& GetBroadFallbackFontPaths(); // All that exist

} // namespace platform
