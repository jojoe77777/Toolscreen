#include "platform/macos/input_state.h"

#include "platform/keyboard.h"

#include <atomic>
#include <cstddef>

// LWJGL 2 handles events on another thread than its game, so everything here is atomic.
namespace platform::macos {
namespace {

constexpr std::size_t kKeyCount = 256; // Mouse buttons included, Key::Scroll* not

enum HiddenFlags : unsigned char { kHidden = 1, kIgnoredByHotkeys = 2, kOutputsModifier = 4 };

constinit std::atomic<bool> g_playerKeys[kKeyCount]{};
constinit std::atomic<bool> g_capsLockOn{ false };
constinit std::atomic<unsigned char> g_hiddenKeys[kKeyCount]{};
constinit std::atomic<bool> g_rebindModifiers[kKeyCount]{};

// The game reads these through a plain pointer.
constinit bool g_gameKeys[kGameKeyCount]{};
constinit std::atomic<bool> g_gameMouseButtons[Key::MouseX2 + 1]{};
constinit std::atomic<GameCursorMode> g_gameCursorMode{ GameCursorMode::Normal };
constinit std::atomic<double> g_gameCursorX{ 0.0 };
constinit std::atomic<double> g_gameCursorY{ 0.0 };

bool IsGameKeyNumber(int libraryKey) { return libraryKey >= 0 && libraryKey < kGameKeyCount; }

// Calls test for the key, or for both sides when it names none.
template <typename Test> bool AnySide(KeyCode key, Test&& test) {
    switch (key) {
    case Key::Shift: return test(Key::LeftShift) || test(Key::RightShift);
    case Key::Control: return test(Key::LeftControl) || test(Key::RightControl);
    case Key::Alt: return test(Key::LeftAlt) || test(Key::RightAlt);
    default: return key != Key::None && key < kKeyCount && test(key);
    }
}

bool HasHiddenFlag(KeyCode key, unsigned char flag) {
    return AnySide(key, [&](KeyCode side) { return (g_hiddenKeys[side].load() & flag) != 0; });
}

} // namespace

void SetPlayerKey(KeyCode key, bool down) {
    if (key != Key::None && key < kKeyCount) { g_playerKeys[key] = down; }
}

void SetCapsLockOn(bool on) { g_capsLockOn = on; }

bool IsPlayerKeyDown(KeyCode key) {
    return AnySide(key, [](KeyCode side) { return g_playerKeys[side].load(); });
}

InputModifiers GetPlayerModifiers() {
    return { .shift = IsPlayerKeyDown(Key::Shift),
             .control = IsPlayerKeyDown(Key::Control),
             .alt = IsPlayerKeyDown(Key::Alt),
             .super = IsPlayerKeyDown(Key::LeftSuper) || IsPlayerKeyDown(Key::RightSuper),
             .capsLock = g_capsLockOn };
}

void HideKey(KeyCode key, bool ignoredByHotkeys) {
    if (key < kKeyCount) { g_hiddenKeys[key] = static_cast<unsigned char>(ignoredByHotkeys ? kHidden | kIgnoredByHotkeys : kHidden); }
}

void ShowKey(KeyCode key) {
    if (key < kKeyCount) { g_hiddenKeys[key] = 0; }
}

void SetRebindModifier(KeyCode key, bool down) {
    if (key != Key::None && key < kKeyCount) { g_rebindModifiers[key] = down; }
}

bool SetGameKey(int libraryKey, bool down) { return IsGameKeyNumber(libraryKey) && __atomic_exchange_n(&g_gameKeys[libraryKey], down, __ATOMIC_ACQ_REL); }

bool SetGameMouseButton(KeyCode button, bool down) {
    return button >= Key::MouseLeft && button <= Key::MouseX2 && g_gameMouseButtons[button].exchange(down);
}

bool IsGameKeyDown(int libraryKey) { return IsGameKeyNumber(libraryKey) && __atomic_load_n(&g_gameKeys[libraryKey], __ATOMIC_ACQUIRE); }

bool IsGameMouseButtonDown(KeyCode button) { return button <= Key::MouseX2 && g_gameMouseButtons[button]; }

const bool* GetGameKeys() { return g_gameKeys; }

GameCursor GetGameCursor() { return { g_gameCursorMode, g_gameCursorX, g_gameCursorY }; }

void SetGameCursor(const GameCursor& cursor) {
    g_gameCursorX = cursor.x;
    g_gameCursorY = cursor.y;
    g_gameCursorMode = cursor.mode;
}

void ForgetGameKeys() {
    for (int key = 0; key < kGameKeyCount; ++key) SetGameKey(key, false);
    for (auto& button : g_gameMouseButtons) button = false;
}

void ResetInputState() {
    ForgetGameKeys();
    for (std::size_t key = 0; key < kKeyCount; ++key) {
        g_playerKeys[key] = false;
        g_hiddenKeys[key] = 0;
        g_rebindModifiers[key] = false;
    }
    g_capsLockOn = false;
    SetGameCursor({});
}

} // namespace platform::macos

namespace platform {

bool IsKeyDown(KeyCode key) {
    return macos::AnySide(key, [](KeyCode side) {
        return macos::g_rebindModifiers[side].load() || (macos::g_playerKeys[side].load() && macos::g_hiddenKeys[side].load() == 0);
    });
}

bool IsKeyDownNow(KeyCode key) { return IsKeyDown(key); }

bool IsCapsLockOn() { return macos::g_capsLockOn; }

bool IsWindowSwitcherHeld() { return macos::GetPlayerModifiers().super && macos::IsPlayerKeyDown(Key::Tab); }

PhysicalKeyPoll PollPhysicalKey(KeyCode) { return {}; }

bool IsKeyHidden(KeyCode key) { return macos::HasHiddenFlag(key, macos::kHidden); }

bool HiddenKeyOutputsModifier(KeyCode key) { return macos::HasHiddenFlag(key, macos::kOutputsModifier); }

bool IsHiddenKeyIgnoredByHotkeys(KeyCode key) { return macos::HasHiddenFlag(key, macos::kIgnoredByHotkeys); }

void MarkHiddenKeyOutputsModifier(KeyCode key) {
    if (IsKeyHidden(key) && key < macos::kKeyCount) { macos::g_hiddenKeys[key] |= macos::kOutputsModifier; }
}

bool IsKeyDownForEarlyEvent(KeyCode) { return false; }

bool IsKeyHeldForEarlyEvent(KeyCode) { return false; }

bool IsModifierPhysicallyDown(KeyCode key) {
    const bool isModifier = key == Key::Shift || key == Key::Control || key == Key::Alt || (key >= Key::LeftShift && key <= Key::RightAlt);
    return isModifier ? macos::IsPlayerKeyDown(key) : IsKeyDownNow(key);
}

bool WasGuiHotkeyPressedAt(std::uint32_t) { return false; }

void SuppressMenuActivation() {}

} // namespace platform
