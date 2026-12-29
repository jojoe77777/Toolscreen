// Launchers run this as: toolscreen-wrapper.exe <java> <java arguments...>
// It adds liblogger and Toolscreen to the JVM as agents. When something is wrong, the game starts without Toolscreen.
// The launcher talks to the game through stdin and can pass the login token as an argument: do not read stdin, do not print arguments.

#include <windows.h>

#include <softpub.h>
#include <wintrust.h>

#include "version.h"

#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <string>

namespace {

constexpr DWORD kTrialTimeoutMs = 30000;
constexpr std::size_t kMaxCommandLine = 32766; // CreateProcessW

void Print(const std::string& text) {
    DWORD written = 0;
    WriteFile(GetStdHandle(STD_ERROR_HANDLE), text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
}

void Say(const std::string& message) { Print("[Toolscreen] " + message + "\r\n"); }

std::string ToUtf8(const std::wstring& text) {
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string result(size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), size, nullptr, nullptr);
    return result;
}

std::wstring Variable(const wchar_t* name) {
    wchar_t value[16]{};
    return GetEnvironmentVariableW(name, value, static_cast<DWORD>(std::size(value))) < std::size(value) ? value : L"";
}

std::wstring FileName(const std::wstring& path) { return path.substr(path.find_last_of(L"\\/") + 1); }

std::wstring Folder(const std::wstring& path) {
    const std::size_t end = path.find_last_of(L"\\/");
    return end == std::wstring::npos ? L"" : path.substr(0, end);
}

std::wstring OwnFolder() {
    std::wstring path(32768, L'\0');
    path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
    return Folder(path);
}

const wchar_t* EndOfArgument(const wchar_t* text) {
    for (bool quoted = false; *text && (quoted || (*text != L' ' && *text != L'\t')); ++text) {
        if (*text == L'"') quoted = !quoted;
    }
    return text;
}

const wchar_t* SkipSpaces(const wchar_t* text) {
    while (*text == L' ' || *text == L'\t') ++text;
    return text;
}

struct Image {
    WORD machine = 0; // 0: not a program or library
    bool hasAgent = false;
};

// Reads the file without running code in it. It can be for another processor.
Image ReadImage(const std::wstring& path) {
    Image image;
    const HMODULE module = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (!module) return image;
    const auto* base = reinterpret_cast<const BYTE*>(reinterpret_cast<ULONG_PTR>(module) & ~static_cast<ULONG_PTR>(3));
    const auto* headers = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    image.machine = headers->FileHeader.Machine;
    if (headers->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        const IMAGE_DATA_DIRECTORY& directory = headers->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
        const DWORD size = headers->OptionalHeader.SizeOfImage;
        const auto fits = [size](DWORD offset, ULONGLONG bytes) { return offset != 0 && offset + bytes <= size; };
        if (fits(directory.VirtualAddress, sizeof(IMAGE_EXPORT_DIRECTORY))) {
            const auto* exports = reinterpret_cast<const IMAGE_EXPORT_DIRECTORY*>(base + directory.VirtualAddress);
            if (fits(exports->AddressOfNames, exports->NumberOfNames * 4ULL)) {
                const auto* names = reinterpret_cast<const DWORD*>(base + exports->AddressOfNames);
                constexpr char kName[] = "Agent_OnLoad";
                for (DWORD i = 0; i < exports->NumberOfNames && !image.hasAgent; ++i) {
                    image.hasAgent = fits(names[i], sizeof(kName)) && std::memcmp(base + names[i], kName, sizeof(kName)) == 0;
                }
            }
        }
    }
    FreeLibrary(module);
    return image;
}

// Compares the file with the checksum in its signature. Whose signature it is does not matter, and none is fine too, because you can
// build Toolscreen yourself.
bool IsDamaged(const std::wstring& path) {
    WINTRUST_FILE_INFO file{ sizeof(file) };
    file.pcwszFilePath = path.c_str();
    WINTRUST_DATA data{ sizeof(data) };
    data.dwUIChoice = WTD_UI_NONE;
    data.fdwRevocationChecks = WTD_REVOKE_NONE;
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.pFile = &file;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    data.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL; // WTD_HASH_ONLY_FLAG reports a changed file as one without a signature.
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const HWND none = static_cast<HWND>(INVALID_HANDLE_VALUE);
    const LONG result = WinVerifyTrust(none, &action, &data);
    data.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(none, &action, &data);
    return result == TRUST_E_BAD_DIGEST;
}

// Java reads its arguments in the language setting of Windows, and "=" ends the path of an agent.
bool JavaCanRead(const std::wstring& path) {
    if (path.find(L'=') != std::wstring::npos) return false;
    if (GetACP() == CP_UTF8) return true;
    BOOL lost = FALSE;
    return WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, path.data(), static_cast<int>(path.size()), nullptr, 0, nullptr, &lost) > 0 && !lost;
}

// Only the folder can be a short one, because Toolscreen looks for itself by its file name. Empty when Java cannot read it either way.
std::wstring FolderForJava(const std::wstring& folder) {
    if (JavaCanRead(folder)) return folder;
    std::wstring name(32768, L'\0');
    const DWORD length = GetShortPathNameW(folder.c_str(), name.data(), static_cast<DWORD>(name.size()));
    name.resize(length < name.size() ? length : 0);
    return JavaCanRead(name) ? name : L"";
}

HANDLE CreateKillingJob(DWORD moreFlags) {
    const HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | moreFlags;
    if (job) SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
    return job;
}

bool StartInJob(const std::wstring& program, std::wstring command, DWORD flags, HANDLE job, STARTUPINFOW& startup, PROCESS_INFORMATION& process) {
    if (!CreateProcessW(program.empty() ? nullptr : program.c_str(), command.data(), nullptr, nullptr, TRUE, flags | CREATE_SUSPENDED, nullptr,
                        nullptr, &startup, &process)) {
        return false;
    }
    if (job) AssignProcessToJobObject(job, process.hProcess); // The game also runs without it.
    ResumeThread(process.hThread);
    CloseHandle(process.hThread);
    return true;
}

// Java ends when it cannot load an agent, and the game with it. So the same Java tries it here without the game.
// Returns what Java says, or an empty string when it can load both.
std::string TryAgents(const std::wstring& java, const std::wstring& agents, const std::wstring& folderForJava) {
    wchar_t temporary[MAX_PATH + 1]{};
    GetTempPathW(static_cast<DWORD>(std::size(temporary)), temporary);
    const std::wstring name = L"\\toolscreen-check-" + std::to_wstring(GetCurrentProcessId());
    const std::wstring temporaryForJava = FolderForJava(Folder(temporary));
    // Java 8 writes a report of a crash only into a new file, else into the folder of the game.
    const std::wstring report = (temporaryForJava.empty() ? folderForJava : temporaryForJava) + name + L"-crash.log";
    DeleteFileW(report.c_str());

    SECURITY_ATTRIBUTES inherit{ sizeof(inherit), nullptr, TRUE };
    const HANDLE output = CreateFileW((Folder(temporary) + name + L".log").c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      &inherit, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (output == INVALID_HANDLE_VALUE) return "Could not write to the folder for temporary files.";
    const HANDLE input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW startup{ sizeof(startup) };
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = input;
    startup.hStdOutput = startup.hStdError = output;

    // Without them, Windows shows a window about a library that does not load, or a crash.
    const UINT oldErrorMode = SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    SetEnvironmentVariableW(L"TOOLSCREEN_CHECK_ONLY", L"1");
    const HANDLE job = CreateKillingJob(0);
    PROCESS_INFORMATION process{};
    const bool started = StartInJob(java, L"\"" + java + L"\" \"-XX:ErrorFile=" + report + L"\"" + agents + L" -version", CREATE_NO_WINDOW, job, startup, process);
    SetEnvironmentVariableW(L"TOOLSCREEN_CHECK_ONLY", nullptr);
    SetErrorMode(oldErrorMode);

    bool ended = false;
    DWORD exitCode = 1;
    if (started) {
        ended = WaitForSingleObject(process.hProcess, kTrialTimeoutMs) == WAIT_OBJECT_0;
        if (!ended) TerminateProcess(process.hProcess, 1);
        GetExitCodeProcess(process.hProcess, &exitCode);
        CloseHandle(process.hProcess);
    }
    if (job) CloseHandle(job);

    std::string answer(16384, '\0');
    DWORD size = 0;
    SetFilePointer(output, 0, nullptr, FILE_BEGIN);
    ReadFile(output, answer.data(), static_cast<DWORD>(answer.size()), &size, nullptr);
    answer.resize(size);
    CloseHandle(output);
    CloseHandle(input);
    DeleteFileW(report.c_str());

    if (!started) return "Could not start it.";
    if (!ended) return "It did not answer.";
    if (exitCode == 0 && answer.find(" version \"") != std::string::npos) return "";
    return answer.empty() ? "It ended with code " + std::to_string(exitCode) + "." : answer;
}

// Returns the arguments that make this Java load liblogger and Toolscreen, or says why there are none.
std::wstring PrepareAgents(const std::wstring& java) {
    const auto without = [](const std::string& reason) {
        Say(reason + " The game starts without Toolscreen.");
        return std::wstring();
    };
    if (Variable(L"TOOLSCREEN_DISABLE") == L"1") return without("TOOLSCREEN_DISABLE is set.");
    const std::wstring program = FileName(java);
    if (_wcsicmp(program.c_str(), L"java.exe") != 0 && _wcsicmp(program.c_str(), L"javaw.exe") != 0) {
        return without("The command after the wrapper is not Java.");
    }
    const WORD machine = ReadImage(java).machine;
    if (machine != IMAGE_FILE_MACHINE_AMD64 && machine != IMAGE_FILE_MACHINE_ARM64) return without("Toolscreen needs a 64-bit Java.");

    const std::wstring folder = OwnFolder();
    const std::wstring folderForJava = FolderForJava(folder);
    if (folderForJava.empty()) return without("Java cannot read the path of the folder " + ToUtf8(folder) + ".");
    std::wstring agents;
    // Java loads them in this order. liblogger records what is loaded into the game, for the moderators of speedrun.com.
    for (const wchar_t* name : { machine == IMAGE_FILE_MACHINE_ARM64 ? L"liblogger_arm64.dll" : L"liblogger_x64.dll", L"Toolscreen.dll" }) {
        const std::wstring path = folder + L"\\" + name;
        const std::string shown = ToUtf8(path);
        if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return without(shown + " is missing. Install Toolscreen again.");
        const Image image = ReadImage(path);
        if (image.machine == 0 || IsDamaged(path)) return without(shown + " is damaged. Install Toolscreen again.");
        if (image.machine != machine) return without(shown + " is for another processor than this Java.");
        if (!image.hasAgent) return without(shown + " is a version that Java cannot load.");
        agents += L" \"-agentpath:" + folderForJava + L"\\" + name + L"\"";
    }

    // javaw can answer with a window.
    const std::wstring console = Folder(java) + L"\\java.exe";
    const std::string problem = TryAgents(GetFileAttributesW(console.c_str()) == INVALID_FILE_ATTRIBUTES ? java : console, agents, folderForJava);
    if (!problem.empty()) {
        Say(problem);
        return without("This Java cannot load Toolscreen. Install Toolscreen again.");
    }
    return agents;
}

bool LoadsToolscreenAlready() {
    for (int i = 2; i < __argc; ++i) {
        std::wstring argument = __wargv[i];
        CharLowerBuffW(argument.data(), static_cast<DWORD>(argument.size()));
        if (argument.rfind(L"-agentpath:", 0) == 0 && argument.find(L"toolscreen.dll") != std::wstring::npos) return true;
    }
    return false;
}

// Behaves like the game for the launcher: it has the same input and output, ends with the same code, and the game ends with it.
int RunGame(const std::wstring& java, const std::wstring& command) {
    // Windows has no exec, so the launcher can only stop the wrapper. Programs that the game starts, such as a browser, stay open.
    const HANDLE job = CreateKillingJob(JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK);
    STARTUPINFOW startup{ sizeof(startup) };
    GetStartupInfoW(&startup);
    startup.lpReserved = nullptr;
    startup.lpReserved2 = nullptr;
    startup.cbReserved2 = 0;
    startup.dwFlags |= STARTF_USESTDHANDLES;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION process{};
    if (!StartInJob(java, command, CREATE_NO_WINDOW | GetPriorityClass(GetCurrentProcess()), job, startup, process)) {
        Say("Could not start Java, error " + std::to_string(GetLastError()) + ".");
        return 1;
    }
    AllowSetForegroundWindow(process.dwProcessId);
    // When you sign out, Windows ends the game first, so that it can save.
    SetProcessShutdownParameters(0x100, SHUTDOWN_NORETRY);
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD exitCode = 1;
    GetExitCodeProcess(process.hProcess, &exitCode);
    return static_cast<int>(exitCode);
}

} // namespace

int APIENTRY wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int) {
    const wchar_t* const javaStart = SkipSpaces(EndOfArgument(GetCommandLineW()));
    if (!*javaStart) {
        MessageBoxW(nullptr, L"Launchers use this file as a wrapper command. The Toolscreen installer sets it up.", L"Toolscreen", MB_ICONINFORMATION);
        return 64;
    }
    // The launcher quoted the arguments for Java already, so they stay as they are.
    const wchar_t* const javaEnd = EndOfArgument(javaStart);
    const std::wstring javaArgument(javaStart, javaEnd);
    std::wstring java(32768, L'\0');
    const DWORD length = SearchPathW(nullptr, __wargv[1], L".exe", static_cast<DWORD>(java.size()), java.data(), nullptr);
    java.resize(length < java.size() ? length : 0);

    std::wstring agents;
    if (LoadsToolscreenAlready()) {
        Say("The Java arguments load Toolscreen already.");
    } else {
        agents = PrepareAgents(java);
    }
    std::wstring command = javaArgument + agents + javaEnd;
    if (!agents.empty() && command.size() > kMaxCommandLine) {
        Say("The Java arguments are too long. The game starts without Toolscreen.");
        agents.clear();
        command = javaArgument + javaEnd;
    }
    if (!agents.empty()) Say("Loading Toolscreen " TOOLSCREEN_VERSION_STRING);
    return RunGame(java, command);
}
