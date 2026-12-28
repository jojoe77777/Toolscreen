#include "platform/macos/key_repeat.h"

#include "common/utils.h"
#include "gui/gui.h"
#include "input/key_repeat_timing.h"
#include "platform/input_settings.h"
#include "platform/macos/system_setting.h"
#include "render/render.h"
#include "runtime/app_state.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <optional>
#include <utility>

namespace platform::macos::key_repeat {
namespace {

constexpr int kShortestRepeatDelayMs = 16; // The limit of macOS
constexpr std::int64_t kNsPerMs = 1'000'000;

SystemSettingOverride& GetOverride() {
    static SystemSettingOverride timing(GetHidProperties({ CFSTR("HIDInitialKeyRepeat"), CFSTR("HIDKeyRepeat") }), GetSettingRecordPath("key-repeat"));
    return timing;
}

// In milliseconds. Without a value: what the player has in System Settings
struct Timing {
    std::optional<int> startDelay;
    std::optional<int> repeatDelay;

    bool IsCustom() const { return startDelay || repeatDelay; }
    bool operator==(const Timing&) const = default;
};

std::mutex g_mutex; // Keeps the queue in the order of the decisions
Timing g_applied;
std::atomic<bool> g_isCustom{ false };

Timing ReadConfig() {
    Timing timing;
    const int startDelay = ClampKeyRepeatStartDelay(g_config.keyRepeatStartDelay, true);
    const int repeatDelay = ClampKeyRepeatDelay(g_config.keyRepeatDelay, true);
    if (startDelay >= 0) timing.startDelay = startDelay;
    if (repeatDelay >= 0) timing.repeatDelay = std::max(repeatDelay, kShortestRepeatDelayMs);
    return timing;
}

std::optional<std::int64_t> ToSystemValue(std::optional<int> milliseconds) {
    return milliseconds ? std::optional(*milliseconds * kNsPerMs) : std::nullopt;
}

// With g_mutex locked
void Use(const Timing& timing) {
    if (g_applied == timing) return;
    g_applied = timing;
    g_isCustom = timing.IsCustom();
    RunOnSettingQueue("the key repeat", [timing] {
        if (!timing.IsCustom()) return GetOverride().Restore();
        static bool isLogged = false;
        if (!GetOverride().Apply({ ToSystemValue(timing.startDelay), ToSystemValue(timing.repeatDelay) }) && !std::exchange(isLogged, true)) {
            Log("[MACOS] The system does not let Toolscreen change the key repeat.");
        }
    });
}

} // namespace

bool IsCustom() { return g_isCustom; }

} // namespace platform::macos::key_repeat

namespace platform {

using namespace macos;

void ApplyKeyRepeat() {
    // The focus can leave on another thread meanwhile, and its Restore has to come last.
    const std::lock_guard lock(key_repeat::g_mutex);
    RunOnSettingQueue("the key repeat", [] {
        if (key_repeat::GetOverride().RestoreAbandoned()) Log("Restored the key repeat left behind by a game that did not exit normally.");
    });
    const bool applies = g_isGameFocused.load(std::memory_order_acquire) && !g_isShuttingDown.load(std::memory_order_acquire);
    key_repeat::Use(applies ? key_repeat::ReadConfig() : key_repeat::Timing());
}

void RestoreKeyRepeat() {
    {
        const std::lock_guard lock(key_repeat::g_mutex);
        key_repeat::Use({});
    }
    if (g_isShuttingDown.load(std::memory_order_acquire)) FinishSettingQueue();
}

} // namespace platform
