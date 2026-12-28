#import <Foundation/Foundation.h>

#include "platform/paths.h"
#include "platform/text.h"

#include <climits>
#include <cstdlib>
#include <cwctype>
#include <filesystem>
#include <pwd.h>
#include <string_view>
#include <system_error>
#include <unistd.h>

namespace {

bool IsFolder(const std::wstring& path) {
    std::error_code error;
    return std::filesystem::is_directory(std::filesystem::path(path), error);
}

std::string FindHomeDirectory() {
    if (const char* const home = std::getenv("HOME"); home != nullptr && home[0] == '/') { return home; }
    passwd entry{};
    passwd* found = nullptr;
    std::vector<char> text(16384);
    if (getpwuid_r(getuid(), &entry, text.data(), text.size(), &found) == 0 && found != nullptr && found->pw_dir != nullptr) {
        return found->pw_dir;
    }
    return {};
}

} // namespace

std::wstring GetToolscreenPath() {
    if (const std::wstring working = platform::GetWorkingDirectory(); !working.empty()) {
        const std::wstring local = platform::JoinPath(working, L"toolscreen");
        if (IsFolder(local)) { return local; }
    }

    const std::wstring home = platform::GetHomeDirectory();
    if (home.empty()) { return {}; }
    const std::wstring shared = home + L"/.config/toolscreen";
    std::error_code error;
    std::filesystem::create_directories(std::filesystem::path(shared), error);
    return IsFolder(shared) ? shared : std::wstring();
}

namespace platform {

std::wstring JoinPath(const std::wstring& directory, const std::wstring& name) {
    return !directory.empty() && directory.back() == L'/' ? directory + name : directory + L"/" + name;
}

bool IsRelativePath(const std::wstring& path) { return path.empty() || path.front() != L'/'; }

std::wstring ResolveConfiguredPath(const std::wstring& base, const std::wstring& configured) {
    if (!IsRelativePath(configured)) { return configured; }
    std::wstring name = configured;
    for (wchar_t& c : name) {
        if (c == L'\\') { c = L'/'; }
    }
    return JoinPath(base, name);
}

std::wstring GetHomeDirectory() {
    std::string home = FindHomeDirectory();
    while (!home.empty() && home.back() == '/') { home.pop_back(); }
    return Utf8ToWide(home);
}

std::wstring GetWorkingDirectory() {
    char path[PATH_MAX];
    return getcwd(path, sizeof(path)) != nullptr ? Utf8ToWide(path) : std::wstring();
}

std::wstring GetTempDirectory() {
    char path[PATH_MAX];
    const std::size_t length = confstr(_CS_DARWIN_USER_TEMP_DIR, path, sizeof(path));
    std::string directory = length > 1 && length <= sizeof(path) ? path : "/tmp";
    if (directory.back() != '/') { directory.push_back('/'); }
    return Utf8ToWide(directory);
}

std::wstring GetDownloadsDirectory() {
    @autoreleasepool {
        NSString* const path = NSSearchPathForDirectoriesInDomains(NSDownloadsDirectory, NSUserDomainMask, YES).firstObject;
        const char* const text = path.UTF8String;
        return text != nullptr ? Utf8ToWide(text) : std::wstring();
    }
}

std::size_t MatchUserHomePrefix(const std::wstring& path, std::size_t position) {
    constexpr std::wstring_view kUsers = L"/users/";
    if (position > path.size() || path.size() - position <= kUsers.size()) { return 0; }
    for (std::size_t i = 0; i < kUsers.size(); ++i) {
        if (static_cast<wchar_t>(std::towlower(static_cast<std::wint_t>(path[position + i]))) != kUsers[i]) { return 0; }
    }

    const std::size_t nameStart = position + kUsers.size();
    std::size_t end = nameStart;
    // Not at a blank: a home folder that was moved from elsewhere can have one in its name.
    while (end < path.size() && path[end] != L'/' && path[end] != L'\\' && path[end] != L'"' && path[end] >= L' ') { ++end; }
    if (end == nameStart || path.compare(nameStart, end - nameStart, L"Shared") == 0) { return 0; }
    return end - position;
}

std::vector<std::wstring> GetSystemFontDirectories() {
    std::vector<std::wstring> directories = { L"/System/Library/Fonts", L"/System/Library/Fonts/Supplemental", L"/Library/Fonts" };
    if (const std::wstring home = GetHomeDirectory(); !home.empty()) { directories.push_back(home + L"/Library/Fonts"); }
    return directories;
}

const std::string& GetDefaultFontPath() {
    static const std::string path = "/System/Library/Fonts/Supplemental/Arial.ttf";
    return path;
}

const std::vector<std::string>& GetCjkFallbackFontPaths() {
    // Which of them exist depends on the macOS version.
    static const std::vector<std::string> paths = {
        "/System/Library/Fonts/Hiragino Sans GB.ttc",
        "/System/Library/Fonts/STHeiti Medium.ttc",
        "/System/Library/Fonts/PingFang.ttc",
        "/System/Library/Fonts/Supplemental/Songti.ttc",
        "/System/Library/Fonts/Supplemental/Arial Unicode.ttf",
    };
    return paths;
}

const std::vector<std::string>& GetBroadFallbackFontPaths() {
    static const std::vector<std::string> paths = {
        "/System/Library/Fonts/Supplemental/Arial Unicode.ttf",
        "/System/Library/Fonts/Helvetica.ttc",
        "/System/Library/Fonts/AppleSDGothicNeo.ttc",
    };
    return paths;
}

} // namespace platform
