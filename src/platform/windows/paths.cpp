#include "platform/paths.h"

#include <Windows.h>
#include <ShlObj.h>
#include <Shlwapi.h>

#include <cstdlib>
#include <cwctype>
#include <filesystem>

#pragma comment(lib, "Shlwapi.lib")

static wchar_t NormalizeSlash(wchar_t ch) { return ch == L'/' ? L'\\' : ch; }

static bool MatchesPrefixFolded(const std::wstring& path, size_t at, const std::wstring& prefix) {
    if (at + prefix.size() > path.size()) { return false; }
    for (size_t i = 0; i < prefix.size(); ++i) {
        if (towlower(NormalizeSlash(path[at + i])) != towlower(NormalizeSlash(prefix[i]))) { return false; }
    }
    return true;
}

static std::wstring GetWindowsFontsDirectory() {
    wchar_t windowsDirectory[MAX_PATH] = {};
    const UINT length = GetWindowsDirectoryW(windowsDirectory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) {
        return L"C:\\Windows\\Fonts";
    }

    return (std::filesystem::path(windowsDirectory) / "Fonts").wstring();
}

std::wstring GetToolscreenPath() {
    WCHAR currentDir[MAX_PATH];
    if (GetCurrentDirectoryW(MAX_PATH, currentDir)) {
        std::wstring localPath = std::wstring(currentDir) + L"\\toolscreen";
        DWORD attrs = GetFileAttributesW(localPath.c_str());
        if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY)) { return localPath; }
    }

    WCHAR userProfile[MAX_PATH];
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_PROFILE, NULL, 0, userProfile))) {
        std::wstring path = std::wstring(userProfile) + L"\\.config\\toolscreen";
        if (SHCreateDirectoryExW(NULL, path.c_str(), NULL) == ERROR_SUCCESS || GetLastError() == ERROR_ALREADY_EXISTS) { return path; }
    }
    return L"";
}

namespace platform {

std::wstring JoinPath(const std::wstring& directory, const std::wstring& name) { return directory + L"\\" + name; }

bool IsRelativePath(const std::wstring& path) { return PathIsRelativeW(path.c_str()) != FALSE; }

std::wstring ResolveConfiguredPath(const std::wstring& base, const std::wstring& configured) {
    return IsRelativePath(configured) && !base.empty() ? JoinPath(base, configured) : configured;
}

std::wstring GetHomeDirectory() {
    std::wstring home;

    size_t required = 0;
    wchar_t envValue[MAX_PATH];
    if (_wgetenv_s(&required, envValue, MAX_PATH, L"USERPROFILE") == 0 && required > 1) {
        home.assign(envValue, required - 1);
    }

    if (home.empty()) {
        PWSTR profilePath = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Profile, 0, nullptr, &profilePath)) && profilePath) {
            home.assign(profilePath);
        }
        if (profilePath) { CoTaskMemFree(profilePath); }
    }

    while (!home.empty() && (home.back() == L'\\' || home.back() == L'/')) { home.pop_back(); }
    return home;
}

std::wstring GetWorkingDirectory() {
    WCHAR dir[MAX_PATH];
    const DWORD length = GetCurrentDirectoryW(MAX_PATH, dir);
    return length > 0 && length < MAX_PATH ? std::wstring(dir) : std::wstring();
}

std::wstring GetTempDirectory() {
    WCHAR tempPath[MAX_PATH];
    const DWORD length = GetTempPathW(MAX_PATH, tempPath);
    return length > 0 && length < MAX_PATH ? std::wstring(tempPath) : std::wstring();
}

std::wstring GetDownloadsDirectory() {
    PWSTR downloadsPath = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, KF_FLAG_DEFAULT, NULL, &downloadsPath)) && downloadsPath != nullptr) {
        std::wstring downloads(downloadsPath);
        CoTaskMemFree(downloadsPath);
        return downloads;
    }
    return L"";
}

std::size_t MatchUserHomePrefix(const std::wstring& path, std::size_t position) {
    static const std::wstring kUsersSegment = L"\\Users\\";

    if (position + 1 < path.size() && path[position + 1] == L':' && iswalpha(path[position]) &&
        MatchesPrefixFolded(path, position + 2, kUsersSegment)) {
        size_t cursor = position + 2 + kUsersSegment.size();
        while (cursor < path.size() && path[cursor] != L'\\' && path[cursor] != L'/') { ++cursor; }
        return cursor - position;
    }
    return 0;
}

std::vector<std::wstring> GetSystemFontDirectories() { return { GetWindowsFontsDirectory() }; }

const std::string& GetDefaultFontPath() {
    static const std::string path = R"(c:\Windows\Fonts\Arial.ttf)";
    return path;
}

const std::vector<std::string>& GetCjkFallbackFontPaths() {
    static const std::vector<std::string> paths = {
        "c:\\Windows\\Fonts\\msyh.ttc",
        "c:\\Windows\\Fonts\\msyhbd.ttc",
        "c:\\Windows\\Fonts\\Deng.ttf",
        "c:\\Windows\\Fonts\\simhei.ttf",
        "c:\\Windows\\Fonts\\simsun.ttc",
    };
    return paths;
}

const std::vector<std::string>& GetBroadFallbackFontPaths() {
    static const std::vector<std::string> paths = {
        "c:\\Windows\\Fonts\\segoeui.ttf",
        "c:\\Windows\\Fonts\\tahoma.ttf",
        "c:\\Windows\\Fonts\\malgun.ttf",
    };
    return paths;
}

} // namespace platform
