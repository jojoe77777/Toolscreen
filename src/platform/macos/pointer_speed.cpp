#include "platform/macos/pointer_speed.h"

#include "common/utils.h"
#include "gui/gui.h"
#include "platform/input_settings.h"
#include "platform/macos/input_dispatch.h"
#include "platform/macos/system_setting.h"
#include "render/render.h"
#include "runtime/app_state.h"

#include <algorithm>
#include <atomic>
#include <iterator>
#include <mutex>
#include <utility>

namespace platform::macos {
namespace {

// What the slider in System Settings offers, from slow to fast. The fourth is the default.
constexpr double kTrackingSpeeds[] = { 0.0, 0.125, 0.5, 0.6875, 0.875, 1.0, 1.5, 2.0, 2.5, 3.0 };

SystemSettingOverride& GetOverride() {
    static SystemSettingOverride speed(GetHidProperties({ CFSTR("HIDMouseAcceleration") }), GetSettingRecordPath("pointer-speed"));
    return speed;
}

std::mutex g_mutex; // Keeps the queue in the order of the decisions
std::atomic<int> g_configuredStep{ 0 };
std::atomic<int> g_appliedStep{ 0 }; // 0: the player's own speed

void ApplyStep(int step) {
    if (g_appliedStep.load(std::memory_order_acquire) == step) return;
    const std::lock_guard lock(g_mutex);
    if (g_appliedStep.exchange(step) == step) return;
    RunOnSettingQueue("the tracking speed", [step] {
        if (step == 0) return GetOverride().Restore();
        static bool isLogged = false;
        const auto speed = static_cast<std::int64_t>(kTrackingSpeeds[step - 1] * 65536.0);
        if (!GetOverride().Apply({ speed }) && !std::exchange(isLogged, true)) {
            Log("[MACOS] The system does not let Toolscreen change the tracking speed.");
        }
    });
}

} // namespace

void UpdatePointerSpeed() {
    // While the game holds the cursor, the speed would change how fast the player turns.
    const bool isCursorFree = g_showGui.load(std::memory_order_acquire) || !g_nativeCursorGrabbed.load(std::memory_order_acquire);
    const bool applies = isCursorFree && g_isGameFocused.load(std::memory_order_acquire) && AreInputFeaturesReady();
    ApplyStep(applies ? g_configuredStep.load(std::memory_order_acquire) : 0);
}

} // namespace platform::macos

namespace platform {

using namespace macos;

void ApplyPointerSpeed() {
    RunOnSettingQueue("the tracking speed", [] {
        if (GetOverride().RestoreAbandoned()) Log("Restored the tracking speed left behind by a game that did not exit normally.");
    });
    const auto config = GetConfigSnapshot();
    g_configuredStep = config ? std::clamp(config->trackingSpeed, 0, static_cast<int>(std::size(kTrackingSpeeds))) : 0;
    UpdatePointerSpeed();
}

void RestorePointerSpeed() {
    ApplyStep(0);
    if (g_isShuttingDown.load(std::memory_order_acquire)) FinishSettingQueue();
}

} // namespace platform
