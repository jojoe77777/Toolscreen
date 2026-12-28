#pragma once

#include <cstdint>
#include <string>
#include <vector>

// Empty when the variable is not set.
std::wstring GetEnvironmentVariableWide(const wchar_t* name);

namespace platform {

std::uint32_t GetOwnProcessId();
unsigned long GetOwnThreadId(); // Never 0. Compare it, nothing else.
// 100 ns ticks with the same start as GetFileWriteTicks. False when the process does not run.
bool GetProcessStartTicks(std::uint32_t processId, std::uint64_t& ticks);
std::uint64_t GetSystemTicks();

// The game's command line. It holds the login token: do not log it.
std::wstring GetCommandLineText();
std::vector<std::wstring> GetCommandLineArguments();

// Where problems go while no log file is open. macOS: stderr.
void WriteDebugOutput(const std::string& text);

} // namespace platform
