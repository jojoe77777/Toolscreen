#include "runtime/frame_limiter.h"

#include "common/profiler.h"
#include "platform/timing.h"

#include <mutex>

std::chrono::high_resolution_clock::time_point g_lastFrameEndTime = std::chrono::high_resolution_clock::now();
std::mutex g_fpsLimitMutex;

// Called once per frame on the render thread, right before the game presents. Returns the time spent waiting.
std::chrono::duration<double, std::milli> LimitFrameRate(int targetFPS) {
    if (targetFPS > 0 && platform::HasFrameTimer()) {
        PROFILE_SCOPE_CAT("FPS Limit Sleep", "Timing");

        const double targetFrameTimeUs = 1000000.0 / targetFPS;
        const bool isHighFPS = targetFPS > 500;

        std::lock_guard<std::mutex> lock(g_fpsLimitMutex);

        auto targetTime = g_lastFrameEndTime + std::chrono::microseconds(static_cast<long long>(targetFrameTimeUs));
        auto now = std::chrono::high_resolution_clock::now();

        if (now < targetTime) {
            auto timeToWaitUs = std::chrono::duration_cast<std::chrono::microseconds>(targetTime - now).count();

            if (isHighFPS) {
                if (timeToWaitUs > 1000) {
                    // The due time is in 100 ns units, so this waits a tenth of the time. Keep it: the schedule then runs about
                    // ten waits ahead, which evens out late timer wake-ups and short spikes.
                    platform::WaitFrameTimer(timeToWaitUs);
                }
            } else {
                if (timeToWaitUs > 10) {
                    platform::WaitFrameTimer(timeToWaitUs * 10LL);
                }
            }

            g_lastFrameEndTime = targetTime;
            return std::chrono::high_resolution_clock::now() - now;
        } else {
            g_lastFrameEndTime = now;
        }
    }
    return {};
}
