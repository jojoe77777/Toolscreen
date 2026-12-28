#include "platform/timing.h"

#include <mach/mach_time.h>
#include <sys/event.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>

namespace {

constexpr std::int64_t kLongestWaitNs = 1'000'000'000;
constexpr std::uint64_t kNsPerMs = 1'000'000;

int g_timerQueue = -1;
std::atomic<bool> g_timerReady{ false };

std::uint64_t NowNs() { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }

bool WaitOnQueue(std::int64_t ns) {
    // mach_wait_until lets the system move the wake-up later to bundle it with other timers. NOTE_CRITICAL does not.
    struct kevent change {};
    change.ident = 1;
    change.filter = EVFILT_TIMER;
    change.flags = EV_ADD | EV_ONESHOT;
    change.fflags = NOTE_NSECONDS | NOTE_CRITICAL;
    change.data = static_cast<intptr_t>(ns);
    struct kevent event {};
    const timespec limit{ 1, 0 };
    return kevent(g_timerQueue, &change, 1, &event, 1, &limit) >= 0 && (event.flags & EV_ERROR) == 0;
}

void WaitWithoutQueue(std::int64_t ns) {
    mach_timebase_info_data_t base{};
    if (mach_timebase_info(&base) != KERN_SUCCESS || base.numer == 0) { return; }
    mach_wait_until(mach_absolute_time() + static_cast<std::uint64_t>(ns) * base.denom / base.numer);
}

} // namespace

namespace platform {

std::uint64_t GetTickMs() { return NowNs() / kNsPerMs; }

bool ToLocalTime(std::time_t time, std::tm& local) { return localtime_r(&time, &local) != nullptr; }

void GetLocalClock(std::tm& local) {
    local = {};
    (void)ToLocalTime(std::time(nullptr), local);
}

bool CreateFrameTimer() {
    if (g_timerQueue < 0) { g_timerQueue = kqueue(); }
    g_timerReady.store(true, std::memory_order_release);
    return true;
}

void CloseFrameTimer() {
    // The render thread can still wait on the queue at exit, so it stays open.
    g_timerReady.store(false, std::memory_order_release);
}

bool HasFrameTimer() { return g_timerReady.load(std::memory_order_acquire); }

void WaitFrameTimer(std::int64_t hundredNanoseconds) {
    if (hundredNanoseconds <= 0) { return; }
    const std::int64_t wait = std::min(hundredNanoseconds, kLongestWaitNs / 100) * 100;
    const std::uint64_t end = NowNs() + static_cast<std::uint64_t>(wait);
    // A signal can end a wait early. The JVM uses signals.
    for (std::uint64_t now = NowNs(); now < end; now = NowNs()) {
        const auto left = static_cast<std::int64_t>(end - now);
        if (g_timerQueue < 0 || !WaitOnQueue(left)) { WaitWithoutQueue(left); }
    }
}

} // namespace platform
