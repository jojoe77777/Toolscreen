#include <windows.h>
#include <ShlObj.h>
#include <Shlwapi.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <functional>
#include <iostream>
#include <set>
#include <string>
#include <string_view>
#include <vector>

static std::wstring Utf8ToWide(const std::string& utf8_string) {
    if (utf8_string.empty()) return std::wstring();
    int size_needed = MultiByteToWideChar(CP_UTF8, 0, &utf8_string[0], (int)utf8_string.size(), NULL, 0);
    std::wstring wstr_to(size_needed, 0);
    MultiByteToWideChar(CP_UTF8, 0, &utf8_string[0], (int)utf8_string.size(), &wstr_to[0], size_needed);
    return wstr_to;
}

static std::string WideToUtf8(const std::wstring& wstr) {
    if (wstr.empty()) return std::string();
    int size_needed = WideCharToMultiByte(CP_UTF8, 0, &wstr[0], (int)wstr.size(), NULL, 0, NULL, NULL);
    std::string strTo(size_needed, 0);
    WideCharToMultiByte(CP_UTF8, 0, &wstr[0], (int)wstr.size(), &strTo[0], size_needed, NULL, NULL);
    return strTo;
}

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

void HomePrefixCollapsesToTilde() {
    auto out = SanitizePathForDisplayImpl(L"C:\\Users\\testUsername\\AppData\\foo\\image.png", L"C:\\Users\\testUsername");
    CheckStrEq(WideToUtf8(out), "~\\AppData\\foo\\image.png", "home prefix");
}

void HomePrefixExactMatchCollapses() {
    auto out = SanitizePathForDisplayImpl(L"C:\\Users\\testUsername", L"C:\\Users\\testUsername");
    CheckStrEq(WideToUtf8(out), "~", "home prefix exact");
}

void MidStringUsersOccurrenceMasked() {
    auto out = SanitizePathForDisplayImpl(L"failed to open C:\\Users\\testUsername\\config.toml here", L"");
    CheckStrEq(WideToUtf8(out), "failed to open ~\\config.toml here", "mid-string occurrence");
}

void CaseInsensitiveOnDriveAndUsers() {
    auto out = SanitizePathForDisplayImpl(L"c:\\users\\testUsername\\AppData\\img.png", L"C:\\Users\\testUsername");
    CheckStrEq(WideToUtf8(out), "~\\AppData\\img.png", "case-insensitive prefix");

    auto out2 = SanitizePathForDisplayImpl(L"see C:\\USERS\\testUsername\\a.txt", L"");
    CheckStrEq(WideToUtf8(out2), "see ~\\a.txt", "case-insensitive mid-string");
}

void NonHomePathUntouched() {
    auto out = SanitizePathForDisplayImpl(L"D:\\Games\\Minecraft\\saves\\world", L"C:\\Users\\testUsername");
    CheckStrEq(WideToUtf8(out), "D:\\Games\\Minecraft\\saves\\world", "non-home passthrough");
}

void EmptyStringPassthrough() {
    auto out = SanitizePathForDisplayImpl(L"", L"C:\\Users\\testUsername");
    CheckStrEq(WideToUtf8(out), "", "empty string");
}

void HomePrefixDoesNotPartialMatchSegment() {
    auto out = SanitizePathForDisplayImpl(L"C:\\Users\\testUsernameLong\\file.png", L"C:\\Users\\zzz");
    CheckStrEq(WideToUtf8(out), "~\\file.png", "different user segment still masked by Users rule");
}

void Utf8OverloadUsesResolvedHome() {
    auto out = SanitizePathForDisplay(std::string("C:\\Users\\testUsername\\AppData\\image.png"));
    CheckStrEq(out, "~\\AppData\\image.png", "utf8 overload resolves USERPROFILE");
}

void FileNameFromWindowsPath() {
    CheckStrEq(FileNameForDisplay("C:\\Users\\testUsername\\AppData\\foo\\image.png"), "image.png", "windows path filename");
}

void FileNameFromForwardSlashPath() {
    CheckStrEq(FileNameForDisplay("assets/images/icons/cursor.png"), "cursor.png", "forward-slash filename");
}

void FileNameNoSeparatorPassthrough() {
    CheckStrEq(FileNameForDisplay("image.png"), "image.png", "bare filename passthrough");
}

void FileNameEmptyPassthrough() {
    CheckStrEq(FileNameForDisplay(""), "", "empty filename");
}

void AccountArgumentsHidden() {
    CheckStrEq(HideAccountArguments("java --username Steve --version 1.16.1 --accessToken abc.DEF-1_2 --uuid 0123 --gameDir C:\\mc"),
               "java --username <hidden> --version 1.16.1 --accessToken <hidden> --uuid <hidden> --gameDir C:\\mc",
               "space separated values");
    CheckStrEq(HideAccountArguments("--accessToken=abc --version=1.21"), "--accessToken=<hidden> --version=1.21", "equals form");
    CheckStrEq(HideAccountArguments("--ACCESSTOKEN abc --XUID=5"), "--ACCESSTOKEN <hidden> --XUID=<hidden>", "letter case");
    CheckStrEq(HideAccountArguments("--accessToken abc"), "--accessToken <hidden>", "value at the end");
    CheckStrEq(WideToUtf8(HideAccountArguments(std::wstring(L"--accessToken abc --demo"))), "--accessToken <hidden> --demo",
               "wide overload");
}

void AccountArgumentsHiddenWhenQuoted() {
    CheckStrEq(HideAccountArguments("--accessToken \"a b\" --demo"), "--accessToken \"<hidden>\" --demo", "quoted value");
    CheckStrEq(HideAccountArguments("--accessToken=\"a b\" --demo"), "--accessToken=\"<hidden>\" --demo", "quoted value after equals");
    CheckStrEq(HideAccountArguments("\"--accessToken\" \"a b\" --demo"), "\"--accessToken\" \"<hidden>\" --demo", "quoted name");
    CheckStrEq(HideAccountArguments("\"--accessToken=a b\" --demo"), "\"--accessToken=<hidden>\" --demo", "quoted argument");
    CheckStrEq(HideAccountArguments("--userProperties \"{\\\"t\\\":[\\\"x y\\\"]}\" --demo"), "--userProperties \"<hidden>\" --demo",
               "escaped quotes inside a value");
    CheckStrEq(HideAccountArguments("--username \"\" --uuid 0123"), "--username \"\" --uuid <hidden>", "empty quoted value");
}

void AccountArgumentsHiddenInLogText() {
    CheckStrEq(HideAccountArguments("args: [--accessToken, abc, --version, 1.8, --uuid, 0123]\r\nnext line\r\n"),
               "args: [--accessToken, <hidden>, --version, 1.8, --uuid, <hidden>]\r\nnext line\r\n", "Java list form");
    CheckStrEq(HideAccountArguments("cmd --accessToken abc\nnext line"), "cmd --accessToken <hidden>\nnext line", "stops at line end");
    CheckStrEq(HideAccountArguments("cmd --accessToken \"abc\nnext line"), "cmd --accessToken \"<hidden>\nnext line", "unclosed quote");
    CheckStrEq(HideAccountArguments("--username --uuid 0123"), "--username --uuid <hidden>", "missing value");
}

void OtherTextKeepsAccountWords() {
    const std::string text = "\xC3\xA9 -- accessToken abc --usernameHint abc --versionType release username=Steve --accessToken";
    CheckStrEq(HideAccountArguments(text), text, "text without account arguments");
    CheckStrEq(HideAccountArguments(""), "", "empty text");
}

const std::string kUuid = "0123abcd-4567-89ef-0123-456789abcdef";
const std::string kUuidDigits = "0123abcd456789ef0123456789abcdef";

void CheckPlayer(const std::string& text, const std::string& name, const std::string& uuid, const std::string& label) {
    std::set<std::string> names;
    std::set<std::string> uuids;
    FindPlayer(text, names, uuids);
    std::string foundNames;
    std::string foundUuids;
    for (const std::string& found : names) { foundNames += found + ";"; }
    for (const std::string& found : uuids) { foundUuids += found + ";"; }
    CheckStrEq(foundNames, name, label + " (name)");
    CheckStrEq(foundUuids, uuid, label + " (UUID)");
}

void PlayerFound() {
    CheckPlayer("java.exe --username Steve_1 --version 1.21 --UUID " + kUuidDigits + " --accessToken abc", "Steve_1;", kUuidDigits + ";",
                "command line");
    CheckPlayer("[main/INFO]: args: [--username, Steve_1, --version, 1.8]\n", "Steve_1;", "", "printed arguments");
    CheckPlayer("--username <hidden> --uuid <hidden>", "", "", "arguments that are hidden already");
    CheckPlayer("[12:34:56] [Client thread/INFO]: Setting user: Steve_1\r\n[12:35:00] [Client thread/INFO]: [CHAT] <Alex> Setting user: the\r\n"
                "[12:35:01] [Client thread/INFO]: [CHAT] <Alex> add --username and --version\r\n",
                "Steve_1;", "", "start of the game");
    CheckPlayer("[12:34:56] [Client thread/INFO]: (Session ID is token:abc:" + kUuidDigits + ")\r\n", "", kUuidDigits + ";", "session");
    CheckPlayer("[12:34:56] [Server thread/INFO]: Steve_1[local:E:1a2b3c4d] logged in with entity id 1 at (0.5, 64.0, 0.5)\n"
                "[12:34:57] [Server thread/INFO]: Alex[/192.168.1.5:54321] logged in with entity id 2 at (0.5, 64.0, 0.5)\n",
                "Steve_1;", "", "own world");
    CheckPlayer("[12:34:56] [User Authenticator #1/INFO]: UUID of player Alex is 0123ABCD-4567-89EF-0123-456789ABCDEF\n", "", kUuidDigits + ";",
                "login");
    CheckPlayer("--uuid 00000000-0000-0000-0000-000000000000 --username", "", "", "no account");
}

void PlayerHidden() {
    const auto hide = [](const std::string& text, const std::string& name) { return HidePlayer(text, { name }, { kUuidDigits }); };

    CheckStrEq(hide("Steve <Steve> Steve's STeve Steve2 _Steve \xC2\xA7" "aSteve\xC2\xA7r \xE6\xAD\xA1Steve\xE5\x8A\xA0\n", "Steve"),
               "<player> <<player>> <player>'s STeve Steve2 _Steve \xC2\xA7" "a<player>\xC2\xA7r \xE6\xAD\xA1<player>\xE5\x8A\xA0\n", "whole words");
    CheckStrEq(hide(kUuid + ".dat 0123ABCD456789EF0123456789ABCDEF " + kUuidDigits + "0 1123abcd-4567-89ef-0123-456789abcdef", "Steve"),
               "<hidden>.dat <hidden> " + kUuidDigits + "0 1123abcd-4567-89ef-0123-456789abcdef", "UUIDs");
    CheckStrEq(hide("[12:34:56] [Server thread/INFO]: Alex[/192.168.1.5:54321] logged in with entity id 2 at (0.5, 64.0, 0.5)\n", "Steve"),
               "[12:34:56] [Server thread/INFO]: Alex[<hidden>] logged in with entity id 2 at (0.5, 64.0, 0.5)\n", "address");
    CheckStrEq(hide("Steve[/[0:0:0:0:0:0:0:1%5]:54321] logged in with entity id 2", "Steve"), "<player>[<hidden>] logged in with entity id 2",
               "IPv6 address");
    CheckStrEq(hide("Alex (/127.0.0.1:50000) lost connection: a/b\nConnecting to /127.0.0.1:50000", "Steve"),
               "Alex (<hidden>) lost connection: a/b\nConnecting to /127.0.0.1:50000", "address of a player who leaves");
    CheckStrEq(hide("Failed to handle packet for /127.0.0.1:50000", "Steve"), "Failed to handle packet for <hidden>", "address after a network error");
    CheckStrEq(hide("", "Steve"), "", "empty text");
}

void PlayerWithOrdinaryNameHidden() {
    const auto hide = [](const std::string& text, const std::string& name) { return HidePlayer(text, { name }, {}); };

    CheckStrEq(hide("[12:34:56] [Render thread/INFO]: Render joined the game", "Render"),
               "[12:34:56] [Render thread/INFO]: <player> joined the game", "thread name");
    CheckStrEq(hide("[12:34:56] [main/INFO] [main]: Loading main\n[23Dec2026 12:34:56.789] [main/INFO] [net.main/]: main\n", "main"),
               "[12:34:56] [main/INFO] [main]: Loading <player>\n[23Dec2026 12:34:56.789] [main/INFO] [net.main/]: <player>\n", "Forge header");
    CheckStrEq(hide("net.minecraft.client.main.Main: main\n\tat a.b(main:1)\n", "main"),
               "net.minecraft.client.main.Main: <player>\n\tat a.b(main:1)\n", "class names");
    CheckStrEq(hide("[12:34:56] [main/INFO]: [CHAT] [main: x]: main", "main"), "[12:34:56] [main/INFO]: [CHAT] [<player>: x]: <player>",
               "brackets in the message");
    for (const std::string name : { "12", "ab", "2026" }) {
        CheckStrEq(hide("Setting user: " + name + "\n<" + name + "> " + name + "\n" + name + " left the game\n", name),
                   "Setting user: <player>\n<<player>> " + name + "\n<player> left the game\n", "ambiguous name " + name);
    }
}

struct TestCase {
    const char* name;
    std::function<void()> run;
};

const std::vector<TestCase>& Registry() {
    static const std::vector<TestCase> cases = {
        {"home_prefix_collapses_to_tilde", &HomePrefixCollapsesToTilde},
        {"home_prefix_exact_match_collapses", &HomePrefixExactMatchCollapses},
        {"mid_string_users_occurrence_masked", &MidStringUsersOccurrenceMasked},
        {"case_insensitive_on_drive_and_users", &CaseInsensitiveOnDriveAndUsers},
        {"non_home_path_untouched", &NonHomePathUntouched},
        {"empty_string_passthrough", &EmptyStringPassthrough},
        {"home_prefix_does_not_partial_match_segment", &HomePrefixDoesNotPartialMatchSegment},
        {"utf8_overload_uses_resolved_home", &Utf8OverloadUsesResolvedHome},
        {"filename_from_windows_path", &FileNameFromWindowsPath},
        {"filename_from_forward_slash_path", &FileNameFromForwardSlashPath},
        {"filename_no_separator_passthrough", &FileNameNoSeparatorPassthrough},
        {"filename_empty_passthrough", &FileNameEmptyPassthrough},
        {"account_arguments_hidden", &AccountArgumentsHidden},
        {"account_arguments_hidden_when_quoted", &AccountArgumentsHiddenWhenQuoted},
        {"account_arguments_hidden_in_log_text", &AccountArgumentsHiddenInLogText},
        {"other_text_keeps_account_words", &OtherTextKeepsAccountWords},
        {"player_found", &PlayerFound},
        {"player_hidden", &PlayerHidden},
        {"player_with_ordinary_name_hidden", &PlayerWithOrdinaryNameHidden},
    };
    return cases;
}

int RunNamed(const std::string& name) {
    for (const auto& testCase : Registry()) {
        if (name == testCase.name) {
            g_failures = 0;
            std::cout << "RUN " << name << '\n';
            testCase.run();
            if (g_failures == 0) {
                std::cout << "PASS " << name << '\n';
                return 0;
            }
            std::cerr << "FAIL " << name << " (" << g_failures << " assertion(s))\n";
            return 1;
        }
    }
    std::cerr << "Unknown test case: " << name << '\n';
    return 2;
}

int RunAll() {
    int failed = 0;
    for (const auto& testCase : Registry()) {
        if (RunNamed(testCase.name) != 0) ++failed;
    }
    return failed == 0 ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    _putenv_s("USERPROFILE", "C:\\Users\\testUsername");

    if (argc == 1 || (argc == 2 && std::strcmp(argv[1], "--run-all") == 0)) {
        return RunAll();
    }
    if (argc == 2 && std::strcmp(argv[1], "--list") == 0) {
        for (const auto& testCase : Registry()) std::cout << testCase.name << '\n';
        return 0;
    }
    if (argc == 3 && std::strcmp(argv[1], "--run") == 0) {
        return RunNamed(argv[2]);
    }
    std::cerr << "Usage: " << argv[0] << " [--run <case> | --run-all | --list]\n";
    return 2;
}
