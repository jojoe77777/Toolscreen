// Launchers run this as: toolscreen-wrapper.exe <java> <java arguments...>
// First it runs the copy of the installer beside it, which runs prelaunch.txt and asks about updates. Then it adds liblogger and
// Toolscreen to the JVM as agents. When something is wrong, the game starts without Toolscreen.
// The launcher talks to the game through stdin and can pass the login token as an argument: do not read stdin, do not print arguments.

#include <windows.h>

#include <softpub.h>
#include <tlhelp32.h>
#include <wintrust.h>

#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <string>

namespace {

constexpr DWORD kTrialTimeoutMs = 30000;
constexpr DWORD kInstallTimeoutMs = 60000;
constexpr int kNotRun = -1; // Exit codes of the installer, see RunInstaller
constexpr int kUpdateReady = 20;
constexpr int kPrelaunchFailed = 21;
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

bool Exists(const std::wstring& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

bool IsJava(const std::wstring& path) {
    const std::wstring name = FileName(path);
    return _wcsicmp(name.c_str(), L"java.exe") == 0 || _wcsicmp(name.c_str(), L"javaw.exe") == 0;
}

// javaw can answer with a window.
std::wstring ConsoleJava(const std::wstring& java) {
    const std::wstring console = Folder(java) + L"\\java.exe";
    return Exists(console) ? console : java;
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
    std::string version;
};

std::string ReadVersion(HMODULE module) {
    const HRSRC resource = FindResourceW(module, MAKEINTRESOURCEW(VS_VERSION_INFO), RT_VERSION);
    const HGLOBAL data = resource ? LoadResource(module, resource) : nullptr;
    constexpr DWORD kStart = 40; // After three numbers and the text "VS_VERSION_INFO"
    if (!data || SizeofResource(module, resource) < kStart + sizeof(VS_FIXEDFILEINFO)) return "";
    const auto* info = reinterpret_cast<const VS_FIXEDFILEINFO*>(static_cast<const BYTE*>(LockResource(data)) + kStart);
    if (info->dwSignature != VS_FFI_SIGNATURE) return "";
    return std::to_string(HIWORD(info->dwFileVersionMS)) + "." + std::to_string(LOWORD(info->dwFileVersionMS)) + "." +
           std::to_string(HIWORD(info->dwFileVersionLS));
}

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
    image.version = ReadVersion(module);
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

struct Ending {
    bool started = false;
    bool ended = false;
    DWORD exitCode = 1;
};

// Runs a program that gets no input, and ends it when it takes too long or when the launcher stops the wrapper.
Ending RunToEnd(const std::wstring& program, const std::wstring& command, HANDLE output, DWORD flags, DWORD jobFlags, DWORD timeoutMs) {
    SECURITY_ATTRIBUTES inherit{ sizeof(inherit), nullptr, TRUE };
    const HANDLE input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW startup{ sizeof(startup) };
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = input;
    startup.hStdOutput = startup.hStdError = output;

    // Without them, Windows shows a window about a program or library that does not load, or a crash.
    const UINT oldErrorMode = SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    const HANDLE job = CreateKillingJob(jobFlags);
    PROCESS_INFORMATION process{};
    Ending ending;
    ending.started = StartInJob(program, command, CREATE_NO_WINDOW | flags, job, startup, process);
    SetErrorMode(oldErrorMode);
    if (ending.started) {
        AllowSetForegroundWindow(process.dwProcessId);
        ending.ended = WaitForSingleObject(process.hProcess, timeoutMs) == WAIT_OBJECT_0;
        if (!ending.ended) {
            TerminateProcess(process.hProcess, 1);
            WaitForSingleObject(process.hProcess, 5000);
        }
        GetExitCodeProcess(process.hProcess, &ending.exitCode);
        CloseHandle(process.hProcess);
    }
    if (job) CloseHandle(job);
    CloseHandle(input);
    return ending;
}

// Runs the Toolscreen.exe or Toolscreen.jar in the folder. Returns its exit code, or says why there is none.
// It does not get the arguments of the game, because the login token can be one of them.
int RunInstaller(const std::wstring& folder, const std::wstring& java, const std::wstring& option, DWORD timeoutMs) {
    std::wstring file = folder + L"\\Toolscreen.exe";
    std::wstring program = file;
    std::wstring command = L"\"" + file + L"\" " + option;
    if (!Exists(file)) {
        file = folder + L"\\Toolscreen.jar";
        if (!Exists(file)) {
            Say("There is no Toolscreen.exe or Toolscreen.jar in " + ToUtf8(folder) + ". Install Toolscreen again.");
            return kNotRun;
        }
        program = ConsoleJava(java);
        const std::wstring folderForJava = FolderForJava(folder);
        if (!IsJava(program) || folderForJava.empty()) {
            Say("This Java cannot open " + ToUtf8(file) + ".");
            return kNotRun;
        }
        command = L"\"" + program + L"\" -jar \"" + folderForJava + L"\\Toolscreen.jar\" " + option;
    }
    // Programs that prelaunch.txt starts stay open. Our error mode is not for them.
    const Ending ending = RunToEnd(program, command, GetStdHandle(STD_ERROR_HANDLE), CREATE_DEFAULT_ERROR_MODE,
                                   JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK, timeoutMs);
    if (!ending.started) Say("Could not start " + ToUtf8(file) + ".");
    else if (!ending.ended) Say(ToUtf8(file) + " did not finish.");
    return ending.ended ? static_cast<int>(ending.exitCode) : kNotRun;
}

void DeleteFolder(const std::wstring& folder) {
    // Windows can hold a program for a moment after it ended.
    for (int attempt = 0; attempt < 10 && Exists(folder); ++attempt) {
        if (attempt > 0) Sleep(100);
        WIN32_FIND_DATAW entry{};
        const HANDLE search = FindFirstFileW((folder + L"\\*").c_str(), &entry);
        if (search == INVALID_HANDLE_VALUE) return;
        do {
            const std::wstring path = folder + L"\\" + entry.cFileName;
            if (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL); // A copy can be read-only.
            DeleteFileW(path.c_str());
        } while (FindNextFileW(search, &entry));
        FindClose(search);
        RemoveDirectoryW(folder.c_str());
    }
}

// The folder of one launch: a copy of Toolscreen.jar, and the update.
void DeleteRun(const std::wstring& run) {
    DeleteFolder(run + L"\\update");
    DeleteFolder(run);
}

// By the name with which the process started, because an update renames the file of a running wrapper.
bool IsOtherWrapper(DWORD id) {
    if (id == GetCurrentProcessId()) return false;
    const HANDLE processes = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (processes == INVALID_HANDLE_VALUE) return true;
    PROCESSENTRY32W entry{ sizeof(entry) };
    bool found = false;
    for (BOOL more = Process32FirstW(processes, &entry); more && !found; more = Process32NextW(processes, &entry)) {
        found = entry.th32ProcessID == id && _wcsicmp(entry.szExeFile, L"toolscreen-wrapper.exe") == 0;
    }
    CloseHandle(processes);
    return found;
}

// A launch that the launcher stopped leaves its folder behind.
void DeleteOldRuns(const std::wstring& runs) {
    WIN32_FIND_DATAW entry{};
    const HANDLE search = FindFirstFileW((runs + L"\\*").c_str(), &entry);
    if (search == INVALID_HANDLE_VALUE) return;
    do {
        const std::wstring name = entry.cFileName;
        if (name != L"." && name != L".." && !IsOtherWrapper(std::wcstoul(name.c_str(), nullptr, 10))) DeleteRun(runs + L"\\" + name);
    } while (FindNextFileW(search, &entry));
    FindClose(search);
}

// Runs prelaunch.txt, asks about an update and installs it. Returns false when the game must not start.
bool PrepareLaunch(const std::wstring& java) {
    const std::wstring folder = OwnFolder();
    const std::wstring id = std::to_wstring(GetCurrentProcessId());
    const std::wstring runs = folder + L"\\run";
    const std::wstring run = runs + L"\\" + id;
    DeleteOldRuns(runs);
    CreateDirectoryW(runs.c_str(), nullptr);
    CreateDirectoryW(run.c_str(), nullptr);
    // Nobody can replace a JAR that Java has open, and another launch can wait at its question for long.
    const bool isCopied = !Exists(folder + L"\\Toolscreen.exe") &&
                          CopyFileW((folder + L"\\Toolscreen.jar").c_str(), (run + L"\\Toolscreen.jar").c_str(), FALSE);

    const int result = RunInstaller(isCopied ? run : folder, java, L"--before-launch " + id, INFINITE);
    if (result == kPrelaunchFailed) {
        Say("A command in prelaunch.txt failed. The game does not start.");
    } else if (result == kUpdateReady) {
        if (RunInstaller(run + L"\\update", java, L"--install-files", kInstallTimeoutMs) != 0) Say("Could not install the update. The installed version stays.");
    } else if (result != 0 && result != kNotRun) {
        Say("The search for updates did not work, code " + std::to_string(result) + ".");
    }
    DeleteRun(run);
    return result != kPrelaunchFailed;
}

// Java ends when it cannot load an agent, and the game with it. So the same Java tries it here without the game.
// Returns what Java says, or an empty string when it can load both.
std::string TryAgents(const std::wstring& java, const std::wstring& agents, const std::wstring& folderForJava, bool& isJava8) {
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
    SetEnvironmentVariableW(L"TOOLSCREEN_CHECK_ONLY", L"1");
    const Ending ending = RunToEnd(java, L"\"" + java + L"\" \"-XX:ErrorFile=" + report + L"\"" + agents + L" -version", output, 0, 0, kTrialTimeoutMs);
    SetEnvironmentVariableW(L"TOOLSCREEN_CHECK_ONLY", nullptr);

    std::string answer(16384, '\0');
    DWORD size = 0;
    SetFilePointer(output, 0, nullptr, FILE_BEGIN);
    ReadFile(output, answer.data(), static_cast<DWORD>(answer.size()), &size, nullptr);
    answer.resize(size);
    CloseHandle(output);
    DeleteFileW(report.c_str());

    if (!ending.started) return "Could not start it.";
    if (!ending.ended) return "It did not answer.";
    isJava8 = answer.find(" version \"1.8") != std::string::npos;
    if (ending.exitCode == 0 && answer.find(" version \"") != std::string::npos) return "";
    return answer.empty() ? "It ended with code " + std::to_string(ending.exitCode) + "." : answer;
}

// Returns the arguments that make this Java load liblogger and Toolscreen, or says why there are none.
std::wstring PrepareAgents(const std::wstring& java, std::string& version, bool& isJava8) {
    const auto without = [](const std::string& reason) {
        Say(reason + " The game starts without Toolscreen.");
        return std::wstring();
    };
    if (Variable(L"TOOLSCREEN_DISABLE") == L"1") return without("TOOLSCREEN_DISABLE is set.");
    if (!IsJava(java)) return without("The command after the wrapper is not Java.");
    const WORD machine = ReadImage(java).machine;
    if (machine != IMAGE_FILE_MACHINE_AMD64 && machine != IMAGE_FILE_MACHINE_ARM64) return without("Toolscreen needs a 64-bit Java.");

    const bool arm64 = machine == IMAGE_FILE_MACHINE_ARM64;
    const std::wstring folder = OwnFolder() + (arm64 ? L"\\arm64" : L"\\x64");
    const std::wstring folderForJava = FolderForJava(folder);
    if (folderForJava.empty()) return without("Java cannot read the path of the folder " + ToUtf8(folder) + ".");
    std::wstring agents;
    // Java loads them in this order. liblogger records what is loaded into the game, for the moderators of speedrun.com.
    for (const wchar_t* name : { arm64 ? L"liblogger_arm64.dll" : L"liblogger_x64.dll", L"Toolscreen.dll" }) {
        const std::wstring path = folder + L"\\" + name;
        const std::string shown = ToUtf8(path);
        if (!Exists(path)) return without(shown + " is missing. Install Toolscreen again.");
        const Image image = ReadImage(path);
        if (image.machine == 0 || IsDamaged(path)) return without(shown + " is damaged. Install Toolscreen again.");
        if (image.machine != machine) return without(shown + " is for another processor than this Java.");
        if (!image.hasAgent) return without(shown + " is a version that Java cannot load.");
        version = image.version;
        agents += L" \"-agentpath:" + folderForJava + L"\\" + name + L"\"";
    }

    const std::string problem = TryAgents(ConsoleJava(java), agents, folderForJava, isJava8);
    if (!problem.empty()) {
        Say(problem);
        return without("This Java cannot load Toolscreen. Install Toolscreen again.");
    }
    return agents;
}

// lwjgl3ify and Cleanroom Relauncher start the game a second time in a newer Java, with arguments of their own. Java 9 and later also
// reads arguments from this variable, and Java 8 does not, so the first game loads nothing twice.
void PassOnToNewerJava(const std::wstring& agents) {
    USHORT process = 0;
    USHORT windows = 0;
    // On ARM64 Windows the second Java can be for the other processor, and then it would not start.
    if (!IsWow64Process2(GetCurrentProcess(), &process, &windows) || windows != IMAGE_FILE_MACHINE_AMD64) return;
    constexpr wchar_t kName[] = L"JDK_JAVA_OPTIONS";
    std::wstring value(32767, L'\0');
    const DWORD length = GetEnvironmentVariableW(kName, value.data(), static_cast<DWORD>(value.size()));
    value.resize(length < value.size() ? length : 0);
    SetEnvironmentVariableW(kName, (value + agents).c_str());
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

    if (Variable(L"TOOLSCREEN_DISABLE") != L"1" && !PrepareLaunch(java)) return 1;

    std::wstring agents;
    std::string version;
    bool isJava8 = false;
    if (LoadsToolscreenAlready()) {
        Say("The Java arguments load Toolscreen already.");
    } else {
        agents = PrepareAgents(java, version, isJava8);
    }
    std::wstring command = javaArgument + agents + javaEnd;
    if (!agents.empty() && command.size() > kMaxCommandLine) {
        Say("The Java arguments are too long. The game starts without Toolscreen.");
        agents.clear();
        command = javaArgument + javaEnd;
    }
    if (!agents.empty() && isJava8) PassOnToNewerJava(agents);
    if (!agents.empty()) Say("Loading Toolscreen " + version);
    return RunGame(java, command);
}
