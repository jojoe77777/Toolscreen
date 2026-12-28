#pragma once

#include <cstdint>
#include <ctime>

namespace platform {

// Milliseconds since the system started. Any thread.
std::uint64_t GetTickMs();
bool ToLocalTime(std::time_t time, std::tm& local);
// Date and time of day only. On Windows this ignores a TZ variable, which ToLocalTime follows.
void GetLocalClock(std::tm& local);

// The precise timer of the FPS limit. Create and close it at startup and exit, wait on the render thread.
bool CreateFrameTimer();
void CloseFrameTimer();
bool HasFrameTimer();
void WaitFrameTimer(std::int64_t hundredNanoseconds);

} // namespace platform
