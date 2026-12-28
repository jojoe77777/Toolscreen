#include "platform/timing.h"

#include <Windows.h>

static HANDLE g_highResTimer = NULL;

namespace platform {

std::uint64_t GetTickMs() { return GetTickCount64(); }

bool ToLocalTime(std::time_t time, std::tm& local) { return localtime_s(&local, &time) == 0; }

void GetLocalClock(std::tm& local) {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    local = {};
    local.tm_year = now.wYear - 1900;
    local.tm_mon = now.wMonth - 1;
    local.tm_mday = now.wDay;
    local.tm_hour = now.wHour;
    local.tm_min = now.wMinute;
    local.tm_sec = now.wSecond;
}

bool CreateFrameTimer() {
    // Create high-resolution waitable timer for FPS limiting (Windows 10 1803+)
    g_highResTimer = CreateWaitableTimerExW(NULL,
                                            NULL,
                                            CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                            TIMER_ALL_ACCESS
    );
    return g_highResTimer != NULL;
}

void CloseFrameTimer() {
    if (g_highResTimer) {
        CloseHandle(g_highResTimer);
        g_highResTimer = NULL;
    }
}

bool HasFrameTimer() { return g_highResTimer != NULL; }

void WaitFrameTimer(std::int64_t hundredNanoseconds) {
    LARGE_INTEGER dueTime;
    dueTime.QuadPart = -static_cast<LONGLONG>(hundredNanoseconds);

    if (SetWaitableTimer(g_highResTimer, &dueTime, 0, NULL, NULL, FALSE)) { WaitForSingleObject(g_highResTimer, 1000); }
}

} // namespace platform
