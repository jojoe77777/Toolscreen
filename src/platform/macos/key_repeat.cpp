#include "platform/macos/key_repeat.h"

#include "gui/gui.h"
#include "input/key_repeat_timing.h"
#include "platform/input_settings.h"
#include "platform/macos/input_dispatch.h"

#include <algorithm>
#include <atomic>
#include <chrono>

namespace platform::macos::key_repeat {
namespace {

constexpr std::uint64_t kNsPerMs = 1'000'000;
constexpr int kMostPerPump = 8; // After a long frame

constinit std::atomic<bool> g_isCustom{ false };
constinit std::atomic<int> g_startDelayMs{ 0 };
constinit std::atomic<int> g_repeatDelayMs{ 0 };

struct HeldKey {
    InputEvent event;
    NativeInput native;
    std::u32string text;
    std::uint64_t next = 0; // 0: no key
};
HeldKey g_held;

std::uint64_t Now() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

bool IsModifier(KeyCode key) {
    return (key >= Key::LeftShift && key <= Key::RightAlt) || key == Key::LeftSuper || key == Key::RightSuper || key == Key::CapsLock;
}

} // namespace

bool IsCustom() { return g_isCustom; }

void OnKeyDown(const InputEvent& event, const NativeInput& native, std::u32string_view text) {
    if (IsModifier(event.key)) return; // The key before it goes on repeating.
    Stop();
    if (!IsCustom()) return;
    g_held = { event, native, std::u32string(text), Now() + static_cast<std::uint64_t>(g_startDelayMs) * kNsPerMs };
    g_held.event.repeat = true;
    g_held.native.event = nullptr;
    g_held.native.forwarded = false;
}

void OnText(char32_t text) {
    if (g_held.next != 0) g_held.text += text;
}

void OnKeyUp(KeyCode key) {
    if (g_held.next != 0 && g_held.event.key == key) Stop();
}

void Stop() { g_held.next = 0; }

void Run(std::uint64_t nowNs) {
    if (g_held.next == 0 || nowNs < g_held.next) return;
    if (!IsCustom()) return Stop(); // Back to "Auto" while the key is down. The system's own repeats take over.
    const std::uint64_t interval = static_cast<std::uint64_t>((std::max)(g_repeatDelayMs.load(), 1)) * kNsPerMs;
    for (int i = 0; i < kMostPerPump && g_held.next != 0 && nowNs >= g_held.next; ++i) {
        g_held.next += interval;
        // A copy: what the repeat triggers can end or replace the held key.
        const HeldKey held = g_held;
        InputEvent event = MakeInputEvent(InputEventType::KeyDown, held.native);
        event.key = event.rawKey = held.event.key;
        event.scanCode = held.event.scanCode;
        event.repeat = true;
        DispatchKeyPress(event, held.native, held.text, held.text);
    }
    if (g_held.next != 0 && nowNs >= g_held.next) g_held.next = nowNs + interval;
}

std::uint64_t GetNextRepeatNs() { return g_held.next; }

} // namespace platform::macos::key_repeat

namespace platform {

void ApplyKeyRepeat() {
    using namespace macos::key_repeat;
    int startDelayMs = 0, repeatDelayMs = 0;
    const bool isCustom = (g_config.keyRepeatStartDelay >= 0 || g_config.keyRepeatDelay >= 0) &&
                          GetEffectiveKeyRepeatTimings(startDelayMs, repeatDelayMs); // Reads g_config as well
    g_startDelayMs = startDelayMs;
    g_repeatDelayMs = repeatDelayMs;
    g_isCustom = isCustom;
}

void RestoreKeyRepeat() { macos::key_repeat::g_isCustom = false; }

} // namespace platform
