#include "platform/macos/process.h"
#include "platform/paths.h"
#include "platform/text.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <functional>
#include <iostream>
#include <iterator>
#include <set>
#include <string>
#include <string_view>
#include <vector>

std::string SanitizePathForDisplay(const std::string& path);
std::wstring SanitizePathForDisplay(const std::wstring& path);
std::string HideAccountArguments(const std::string& text);
std::wstring HideAccountArguments(const std::wstring& text);
void FindPlayer(const std::string& text, std::set<std::string>& names, std::set<std::string>& uuids);
std::string HidePlayer(const std::string& text, const std::set<std::string>& names, const std::set<std::string>& uuids);

#include "common/path_sanitize.inl"

namespace {

int g_failures = 0;

void CheckStrEq(const std::string& actual, const std::string& expected, const std::string& label) {
    if (actual != expected) {
        std::cerr << "  ASSERT FAILED: " << label << " expected \"" << expected << "\" got \"" << actual << "\"\n";
        ++g_failures;
    }
}

void CheckWideEq(const std::wstring& actual, const std::wstring& expected, const std::string& label) {
    CheckStrEq(WideToUtf8(actual), WideToUtf8(expected), label);
}

void CheckSanitized(const std::wstring& path, const std::wstring& home, const std::wstring& expected, const std::string& label) {
    CheckWideEq(SanitizePathForDisplayImpl(path, home), expected, label);
}

void HomeFolderCollapses() {
    CheckSanitized(L"/Users/test/Library/a.png", L"/Users/test", L"~/Library/a.png", "home prefix");
    CheckSanitized(L"/Users/test", L"/Users/test", L"~", "home itself");
    CheckSanitized(L"/users/TEST/a.png", L"/Users/test", L"~/a.png", "letter case");
    CheckSanitized(L"/Volumes/Games/test/a.png", L"/Volumes/Games/test", L"~/a.png", "home on another volume");
}

void OtherUsersAreMasked() {
    CheckSanitized(L"/Users/someone/a.png", L"/Users/test", L"~/a.png", "another user");
    CheckSanitized(L"/Users/testLonger/a.png", L"/Users/test", L"~/a.png", "name that starts like the own one");
    CheckSanitized(L"failed to open /Users/John Smith/config.toml here", L"", L"failed to open ~/config.toml here", "blank in the name");
    CheckSanitized(L"-Da=\"/Users/someone\" /tmp/b", L"", L"-Da=\"~\" /tmp/b", "name before a quote");
    CheckSanitized(L"home /Users/someone\nnext /tmp/b", L"", L"home ~\nnext /tmp/b", "name at the end of a line");
}

void OtherPathsStay() {
    for (const wchar_t* path : { L"", L"/", L"/Users", L"/Users/", L"/Users//a", L"/Users/Shared/mc/a.png", L"/Applications/a.app", L"images/a.png" }) {
        CheckSanitized(path, L"/Users/test", path, "unchanged path");
    }
}

void OwnHomeComesFromEnvironment() {
    CheckWideEq(platform::GetHomeDirectory(), L"/Volumes/Games/test", "no separator at the end of the home folder");
    CheckStrEq(SanitizePathForDisplay(std::string("/Volumes/Games/test/a.png")), "~/a.png", "utf8 overload");
    CheckStrEq(FileNameForDisplay("/Users/test/image.png"), "image.png", "file name");
}

void ConfiguredPaths() {
    CheckWideEq(platform::JoinPath(L"/a", L"b.toml"), L"/a/b.toml", "join");
    CheckWideEq(platform::JoinPath(L"/a/", L"b.toml"), L"/a/b.toml", "join after a separator");
    CheckWideEq(platform::ResolveConfiguredPath(L"/a", L"images\\b.png"), L"/a/images/b.png", "backslash of a Windows config");
    CheckWideEq(platform::ResolveConfiguredPath(L"/a", L"/x/b\\c.png"), L"/x/b\\c.png", "absolute path");
}

void AccountArgumentsOfTheCommandLine() {
    const auto hidden = [](const std::vector<std::wstring>& arguments) { return HideAccountArguments(platform::macos::JoinArguments(arguments)); };
    CheckWideEq(hidden({ L"java", L"--username", L"Steve", L"--version", L"1.16.1", L"--accessToken", L"abc" }),
                L"java --username <hidden> --version 1.16.1 --accessToken <hidden>", "plain arguments");
    CheckWideEq(hidden({ L"--gameDir", L"/a b/c", L"--accessToken", L"a b", L"--demo" }), L"--gameDir \"/a b/c\" --accessToken \"<hidden>\" --demo",
                "arguments with blanks");
    CheckWideEq(hidden({ L"--accessToken=a b", L"--demo" }), L"\"--accessToken=<hidden>\" --demo", "name and value in one argument");
    CheckWideEq(hidden({ L"--userProperties", L"{\"t\":[\"x y\"]}", L"--demo" }), L"--userProperties \"<hidden>\" --demo", "quotes in a value");
    CheckWideEq(hidden({ L"--accessToken", L"a\nb c", L"--demo" }), L"--accessToken \"<hidden>\" --demo", "line break in a value");
    CheckWideEq(hidden({ L"--username", L"a b\\", L"--accessToken", L"c d" }), L"--username \"<hidden>\" --accessToken \"<hidden>\"",
                "backslash at the end of a value");
    CheckWideEq(hidden({ L"--username", L"'a", L"--demo" }), L"--username \"<hidden>\" --demo", "single quote in a value");
    CheckWideEq(hidden({ L"--username", L"", L"--uuid", L"0123" }), L"--username \"\" --uuid <hidden>", "empty value");
}

void TextConversion() {
    CheckWideEq(Utf8ToWide("a\xC3\xA9\xE4\xB8\xAD\xF0\x9F\x98\x80"), L"a\u00E9\u4E2D\U0001F600", "one to four bytes");
    CheckStrEq(WideToUtf8(std::wstring{ L'\xD83D', L'\xDE00' }), "\xF0\x9F\x98\x80", "surrogate pair");
    CheckStrEq(WideToUtf8(std::wstring{ L'\xD83D', L'x' }), "\xEF\xBF\xBDx", "lone surrogate");
    CheckWideEq(Utf8ToWide("\xE4\xB8x\xC0\xAF\xFF"), L"\uFFFDx\uFFFD\uFFFD\uFFFD", "broken bytes");
    CheckWideEq(Utf8ToWide("\xED\xA0\x80"), L"\uFFFD\uFFFD\uFFFD", "surrogate in UTF-8");
}

} // namespace

int main(int argc, char** argv) {
    // Before the first call that remembers the home folder
    setenv("HOME", "/Volumes/Games/test/", 1);

    const std::vector<std::pair<const char*, std::function<void()>>> tests = {
        { "HomeFolderCollapses", HomeFolderCollapses },
        { "OtherUsersAreMasked", OtherUsersAreMasked },
        { "OtherPathsStay", OtherPathsStay },
        { "OwnHomeComesFromEnvironment", OwnHomeComesFromEnvironment },
        { "ConfiguredPaths", ConfiguredPaths },
        { "AccountArgumentsOfTheCommandLine", AccountArgumentsOfTheCommandLine },
        { "TextConversion", TextConversion },
    };
    const std::string_view option = argc > 1 ? argv[1] : "";
    if (option == "--list") {
        for (const auto& test : tests) std::cout << test.first << "\n";
        return 0;
    }
    const std::string_view wanted = option == "--run" && argc > 2 ? argv[2] : "";
    int ran = 0;
    for (const auto& [name, test] : tests) {
        if (!wanted.empty() && wanted != name) continue;
        ++ran;
        const int before = g_failures;
        test();
        std::cout << (g_failures == before ? "PASS " : "FAIL ") << name << "\n";
    }
    std::cout << ran << " tests, " << g_failures << " failures\n";
    return ran > 0 && g_failures == 0 ? 0 : 1;
}
