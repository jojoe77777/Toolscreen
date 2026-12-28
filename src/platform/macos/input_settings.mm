#include "platform/macos/cocoa.h"

#include "platform/input_settings.h"

#include "platform/macos/main_thread.h"

#include <atomic>
#include <cmath>

namespace platform {
namespace {

// The defaults of macOS, until the main thread has asked for the player's.
constinit std::atomic<int> g_startDelayMs{ 500 };
constinit std::atomic<int> g_repeatDelayMs{ 83 };
constinit std::atomic<bool> g_isRequested{ false };

int ToMilliseconds(NSTimeInterval seconds) {
    // Several days when the player turned the repeats off
    constexpr double kNever = 24.0 * 60.0 * 60.0 * 1000.0;
    return static_cast<int>(std::lround(std::fmin(seconds * 1000.0, kNever)));
}

void ReadKeyRepeat() {
    g_startDelayMs = ToMilliseconds(NSEvent.keyRepeatDelay);
    g_repeatDelayMs = ToMilliseconds(NSEvent.keyRepeatInterval);
}

} // namespace

void ApplyPointerSpeed() {}

void RestorePointerSpeed() {}

void GetSystemKeyRepeat(int& startDelayMs, int& repeatDelayMs) {
    if (macos::IsMainThread()) {
        ReadKeyRepeat();
    } else if (!g_isRequested.exchange(true)) { // LWJGL 2: the settings ask on the render thread, in every frame.
        macos::RunOnMainThread([] { ReadKeyRepeat(); });
    }
    startDelayMs = g_startDelayMs;
    repeatDelayMs = g_repeatDelayMs;
}

bool AreMouseButtonsSwapped() { return false; }

} // namespace platform
