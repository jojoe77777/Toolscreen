#include "platform/process.h"

#include <Windows.h>
#include <shellapi.h>

static uint64_t FileTimeToUint64(const FILETIME& fileTime) {
    ULARGE_INTEGER value{};
    value.LowPart = fileTime.dwLowDateTime;
    value.HighPart = fileTime.dwHighDateTime;
    return value.QuadPart;
}

std::wstring GetEnvironmentVariableWide(const wchar_t* name) {
    std::wstring value;
    DWORD length = GetEnvironmentVariableW(name, nullptr, 0);
    while (length > value.size()) {
        value.resize(length);
        length = GetEnvironmentVariableW(name, value.data(), static_cast<DWORD>(value.size()));
    }
    value.resize(length);
    return value;
}

namespace platform {

std::uint32_t GetOwnProcessId() { return GetCurrentProcessId(); }

unsigned long GetOwnThreadId() { return GetCurrentThreadId(); }

bool GetProcessStartTicks(std::uint32_t processId, std::uint64_t& ticks) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
    if (!process) {
        return false;
    }

    FILETIME creationTime{};
    FILETIME exitTime{};
    FILETIME kernelTime{};
    FILETIME userTime{};
    const BOOL success = GetProcessTimes(process, &creationTime, &exitTime, &kernelTime, &userTime);
    CloseHandle(process);

    if (!success) {
        return false;
    }

    ticks = FileTimeToUint64(creationTime);
    return true;
}

std::uint64_t GetSystemTicks() {
    FILETIME nowFileTime{};
    GetSystemTimeAsFileTime(&nowFileTime);
    return FileTimeToUint64(nowFileTime);
}

std::wstring GetCommandLineText() {
    const LPWSTR cmdLine = GetCommandLineW();
    return cmdLine ? std::wstring(cmdLine) : std::wstring();
}

std::vector<std::wstring> GetCommandLineArguments() {
    std::vector<std::wstring> result;
    int count = 0;
    LPWSTR* arguments = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!arguments) { return result; }
    result.assign(arguments, arguments + count);
    LocalFree(arguments);
    return result;
}

void WriteDebugOutput(const std::string& text) { OutputDebugStringA(text.c_str()); }

} // namespace platform
