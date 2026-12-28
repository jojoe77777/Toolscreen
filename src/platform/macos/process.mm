#include "platform/macos/process.h"
#include "platform/process.h"
#include "platform/text.h"

#include <cerrno>
#include <crt_externs.h>
#include <cstdlib>
#include <ctime>
#include <libproc.h>
#include <pthread.h>
#include <sys/proc_info.h>
#include <unistd.h>

std::wstring GetEnvironmentVariableWide(const wchar_t* name) {
    const char* const value = std::getenv(WideToUtf8(name).c_str());
    return value != nullptr ? Utf8ToWide(value) : std::wstring();
}

namespace platform {

namespace macos {

std::wstring JoinArguments(const std::vector<std::wstring>& arguments) {
    std::wstring line;
    for (const std::wstring& argument : arguments) {
        if (!line.empty()) { line.push_back(L' '); }
        if (!argument.empty() && argument.find_first_of(L" \t\r\n\"'") == std::wstring::npos) {
            line += argument;
            continue;
        }
        line.push_back(L'"');
        for (const wchar_t c : argument) {
            if (c == L'"') { line.push_back(L'\\'); }
            line.push_back(c == L'\r' || c == L'\n' ? L' ' : c);
        }
        // Else the closing quote would look escaped.
        if (line.back() == L'\\') { line.push_back(L' '); }
        line.push_back(L'"');
    }
    return line;
}

} // namespace macos

std::uint32_t GetOwnProcessId() { return static_cast<std::uint32_t>(getpid()); }

unsigned long GetOwnThreadId() {
    std::uint64_t id = 0;
    pthread_threadid_np(nullptr, &id);
    return static_cast<unsigned long>(id);
}

bool GetProcessStartTicks(std::uint32_t processId, std::uint64_t& ticks) {
    proc_bsdinfo info{};
    const int size = proc_pidinfo(static_cast<int>(processId), PROC_PIDTBSDINFO, 0, &info, sizeof(info));
    if (size != static_cast<int>(sizeof(info))) { return false; }
    ticks = info.pbi_start_tvsec * 10'000'000u + info.pbi_start_tvusec * 10u;
    return true;
}

std::uint64_t GetSystemTicks() {
    timespec now{};
    clock_gettime(CLOCK_REALTIME, &now);
    return static_cast<std::uint64_t>(now.tv_sec) * 10'000'000u + static_cast<std::uint64_t>(now.tv_nsec) / 100u;
}

std::vector<std::wstring> GetCommandLineArguments() {
    std::vector<std::wstring> arguments;
    const int count = *_NSGetArgc();
    char** const values = *_NSGetArgv();
    for (int i = 0; values != nullptr && i < count && values[i] != nullptr; ++i) { arguments.push_back(Utf8ToWide(values[i])); }
    return arguments;
}

std::wstring GetCommandLineText() { return macos::JoinArguments(GetCommandLineArguments()); }

void WriteDebugOutput(const std::string& text) {
    for (std::size_t offset = 0; offset < text.size();) {
        const ssize_t written = write(STDERR_FILENO, text.data() + offset, text.size() - offset);
        if (written < 0 && errno == EINTR) { continue; }
        if (written <= 0) { return; }
        offset += static_cast<std::size_t>(written);
    }
}

} // namespace platform
