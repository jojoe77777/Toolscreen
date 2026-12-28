#include "platform/macos/input_dispatch.h"

#include "common/utils.h"
#include "gui/gui.h"
#include "input/input_pipeline.h"
#include "input/key_rules.h"
#include "input/mouse_mapping.h"
#include "input/rebinds.h"
#include "platform/cursor.h"
#include "platform/game_input.h"
#include "platform/imgui_input.h"
#include "platform/input_settings.h"
#include "platform/macos/cursor_control.h"
#include "platform/macos/guard.h"
#include "platform/macos/input_callbacks.h"
#include "platform/macos/input_state.h"
#include "platform/macos/key_repeat.h"
#include "platform/macos/keyboard_layout.h"
#include "platform/macos/pointer_speed.h"
#include "platform/macos/present_scope.h"
#include "render/render.h"
#include "runtime/app_state.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <utility>

namespace platform::macos {
namespace {

constexpr int kCapsLockKeyCode = 0x39;

// The key each held position had at its press. The layout can change before the release.
std::array<KeyCode, 160> g_pressedKeys{};
std::array<bool, 160> g_knownPresses{}; // Of keys that the player has not let go of since, also while the focus was elsewhere

KeyCode g_textSourceKey = Key::None;
bool g_isTextRepeated = false;
bool g_isTextDropped = false; // Toolscreen replaces the text of this press, or takes a repeat away with its text.

const KeyEntry* g_lastPress = nullptr;
bool g_hadPress = false; // Since the game last looked, repeats included
int g_lastFrame = 0;

bool g_isFocused = false;
bool g_isReleasePending = false;

double g_scrollRest = 0.0;

std::uint64_t GetSteadyNs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

KeyCode& PressedKey(const KeyEntry& entry) { return g_pressedKeys[&entry - GetKeyTable().data()]; }
bool& IsPressKnown(const KeyEntry& entry) { return g_knownPresses[&entry - GetKeyTable().data()]; }

// Windows sends a character for these keys too, and rebinds can turn it into another one. The game's library drops it.
std::u32string_view GetControlText(KeyCode key) {
    const InputModifiers modifiers = GetPlayerModifiers();
    if (modifiers.control || modifiers.super) return {};
    switch (key) {
    case Key::Enter: return U"\r";
    case Key::Tab: return U"\t";
    case Key::Backspace: return U"\b";
    case Key::Escape: return U"\x1b";
    default: return {};
    }
}

// The system types with the modifiers that the player holds. In the game the text has to follow what rebinds make of them.
bool DoRebindsChangeText() {
    return AreInputFeaturesReady() && !g_showGui.load(std::memory_order_acquire) && !IsInputMethodActive() &&
           std::ranges::any_of(std::array{ Key::Shift, Key::Control, Key::Alt, Key::LeftSuper },
                               [](KeyCode family) { return GetGameModifiers(family).isChanged; });
}

std::u32string GetReboundText(KeyCode key) {
    if (platform::IsKeyDown(Key::Control) || platform::IsKeyDown(Key::LeftSuper) || platform::IsKeyDown(Key::RightSuper)) return {};
    RebindTextRequest request;
    request.key = key;
    const char32_t text = GetRebindText(request);
    return text >= 0x20 ? std::u32string(1, text) : std::u32string();
}

// A rebind that turns a modifier into something else hides it from hotkeys and from the game, before anything looks at it.
void HideReboundModifier(KeyCode key) {
    if (!AreInputFeaturesReady() || IsHotkeyBindingActive() || IsRebindBindingActive()) return;
    const auto config = GetConfigSnapshot();
    const KeyRebind* const rebind = config ? FindRebindHidingModifierKey(*config, key) : nullptr;
    if (rebind) HideKey(key, !rebind->sourceCountsForHotkeys);
}

InputEvent MakeKeyEvent(InputEventType type, const KeyEntry& entry, KeyCode key, const NativeInput& native) {
    InputEvent event = MakeInputEvent(type, native);
    event.key = event.rawKey = key;
    event.scanCode = entry.scanCode;
    return event;
}

InputEvent MakeTextEvent(char32_t text, const NativeInput& native) {
    InputEvent event = MakeInputEvent(InputEventType::Text, native);
    event.text = text;
    event.textSourceKey = g_textSourceKey;
    event.repeat = g_isTextRepeated;
    return event;
}

// For the "press a key" popups. The left button operates them, and only a rebind can have the wheel as its key.
void RecordForPopups(const InputEvent& event) {
    if (event.repeat || (!IsHotkeyBindingActive() && !IsRebindBindingActive())) return;
    switch (event.type) {
    case InputEventType::KeyDown:
        RecordBindingInput(event.key, event.scanCode, false);
        break;
    case InputEventType::MouseDown:
        if (event.key != Key::MouseLeft) RecordBindingInput(event.key, 0, true);
        break;
    case InputEventType::Scroll:
        if (event.key != Key::None && IsRebindBindingActive()) RecordBindingInput(event.key, 0, true);
        break;
    default:
        break;
    }
}

bool IsMouseInput(InputEventType type) {
    return type == InputEventType::MouseDown || type == InputEventType::MouseUp || type == InputEventType::MouseMove || type == InputEventType::Scroll;
}

void MapPixelToGame(ScreenPoint& pixel) {
    const WindowMetrics metrics = GetWindowMetrics();
    if (metrics.framebufferWidth <= 0 || metrics.framebufferHeight <= 0) return;
    // A drag can leave the window.
    int x = std::clamp(pixel.x, 0, metrics.framebufferWidth - 1);
    int y = std::clamp(pixel.y, 0, metrics.framebufferHeight - 1);
    if (MapWindowPointToGame(GetTrackedWindow().window, x, y)) pixel = { x, y };
}

void MapPositionToGame(InputEvent& event) {
    if (!IsMouseInput(event.type) || event.type == InputEventType::Scroll) return;
    if (IsGameCursorFree() || g_showGui.load(std::memory_order_acquire)) MapPixelToGame(event.position);
}

// Returns whether something took the event. The window procedure of Windows has the same order.
bool RunSharedInput(InputEvent& event) {
    if (!AreInputFeaturesReady() || CanSkipInput(event)) return false;
    RecordForPopups(event);
    const PressInfo press = BeginInputEvent(event);
    if (RunInputToggles(event).consumed) return true;
    if (g_configLoadFailed.load(std::memory_order_acquire)) {
        imgui::QueueInput(event);
        if (IsMouseInput(event.type)) return true;
    }
    if (RunGuiAndOverlayInput(event, press).consumed) return true;
    if (RunHotkeyInput(event).consumed || press.repeatOfBlockedPress) return true;
    MapPositionToGame(event);
    return RunRebindInput(event).consumed;
}

void ForwardNoThrow(const InputEvent& event) {
    RunNoThrow("an input of the game", [&] { game_input::Forward(event); });
}

bool IsWheelRebound(KeyCode key) {
    if (!AreInputFeaturesReady() || g_showGui.load(std::memory_order_acquire)) return false;
    const auto config = GetConfigSnapshot();
    if (!config || !config->keyRebinds.enabled) return false;
    return std::ranges::any_of(config->keyRebinds.rebinds, [&](const KeyRebind& rebind) { return rebind.enabled && rebind.fromKey == key; });
}

// macOS repeats more than Windows does. With a timing of Toolscreen the game gets no repeat that it would not get there: a press of any
// other key ends them, modifiers included, and Windows makes one press out of all that the game was too slow for.
bool IsRepeatBeyondWindows(const KeyEntry* entry) {
    if (!key_repeat::IsCustom()) return false;
    // A key that went down in another program is new to the game. Windows sends its repeats too.
    const bool isNew = entry && !IsPressKnown(*entry);
    return g_hadPress || (entry != g_lastPress && !isNew);
}

// GLFW drops the event that turns the light off when it was on before the window got the focus.
void CatchMissedCapsLock() {
    const KeyEntry* const entry = FindKeyByMacKeyCode(kCapsLockKeyCode);
    NativeInput native;
    native.libraryKey = entry->glfwKey;
    native.macKeyCode = kCapsLockKeyCode;
    HandleCapsLock(ReadCapsLock(), native);
}

// Whole notches since the last call. Each event of a wheel is one, however far the system says that it turned.
int TakeScrollNotches(double y, const ScrollSource& source) {
    if (y == 0.0 || source.isMomentum) return 0;
    if (!source.isPrecise) return y > 0.0 ? 1 : -1;
    if (source.begins || (g_scrollRest > 0.0) != (y > 0.0)) g_scrollRest = 0.0;
    g_scrollRest += y;
    const int notches = static_cast<int>(g_scrollRest);
    g_scrollRest -= notches;
    return notches;
}

} // namespace

bool AreInputFeaturesReady() {
    return g_gameWindowHooksReady.load(std::memory_order_acquire) && !g_isShuttingDown.load(std::memory_order_acquire);
}

InputEvent MakeInputEvent(InputEventType type, const NativeInput& native) {
    InputEvent event;
    event.type = type;
    event.window = GetTrackedWindow().window;
    event.position = native.pixel;
    event.modifiers = GetPlayerModifiers();
    event.timeMs = static_cast<std::uint32_t>(GetSteadyNs() / 1'000'000);
    event.native = &native;
    return event;
}

void SetPixelPosition(NativeInput& native) {
    const double scale = GetWindowMetrics().PixelsPerPoint();
    native.pixel = { static_cast<int>(std::floor(native.x * scale)), static_cast<int>(std::floor(native.y * scale)) };
}

void MapWindowPointToGameUnits(double& x, double& y) {
    if (!AreInputFeaturesReady()) return;
    RunNoThrow("a mouse position", [&] {
        NativeInput native;
        native.x = x;
        native.y = y;
        SetPixelPosition(native);
        ScreenPoint pixel = native.pixel;
        MapPixelToGame(pixel);
        if (pixel.x != native.pixel.x || pixel.y != native.pixel.y) GamePixelsToUnits(pixel.x, pixel.y, x, y);
    });
}

void MapGameUnitsToWindowPoint(double& x, double& y) {
    if (!AreInputFeaturesReady()) return;
    RunNoThrow("a mouse position", [&] {
        double pixelX, pixelY;
        GameUnitsToPixels(x, y, pixelX, pixelY);
        const ScreenPoint game{ static_cast<int>(pixelX), static_cast<int>(pixelY) };
        ScreenPoint window = game;
        if (!MapGamePointToWindow(GetTrackedWindow().window, window.x, window.y) || (window.x == game.x && window.y == game.y)) return;
        const double scale = GetWindowMetrics().PixelsPerPoint();
        x = window.x / scale;
        y = window.y / scale;
    });
}

void DispatchGameInput(InputEvent& event) {
    bool isConsumed = false;
    if (!RunNoThrow("the input code", [&] { isConsumed = RunSharedInput(event); })) isConsumed = false;
    if (!isConsumed) ForwardNoThrow(event);
}

void DispatchKeyPress(InputEvent& event, const NativeInput& native, std::u32string_view text, std::u32string_view nativeText) {
    GameOutput* const output = GetGameOutput();
    if (output) output->BeginKeyPress(native, nativeText);
    DispatchGameInput(event);
    for (const char32_t character : text) {
        InputEvent textEvent = MakeTextEvent(character, native);
        textEvent.textSourceKey = event.key;
        textEvent.repeat = event.repeat;
        DispatchGameInput(textEvent);
    }
    if (output) output->EndKeyPress();
}

void HandleKeyPress(const KeyEntry* entry, bool repeat, const NativeInput& native, std::u32string_view text) {
    g_isTextDropped = repeat && IsRepeatBeyondWindows(entry);
    if (g_isTextDropped) return;
    g_lastPress = entry;
    g_hadPress = true;
    g_isTextRepeated = repeat;
    g_textSourceKey = Key::None;
    if (!entry) {
        if (AreInputFeaturesReady() && g_showGui.load(std::memory_order_acquire)) return;
        ForwardNoThrow(MakeInputEvent(InputEventType::KeyDown, native));
        return;
    }

    IsPressKnown(*entry) = true;
    KeyCode& pressedKey = PressedKey(*entry);
    const bool isNewPress = !repeat || pressedKey == Key::None;
    if (isNewPress) pressedKey = GetKeyOf(*entry);
    const KeyCode key = g_textSourceKey = pressedKey;
    if (isNewPress) {
        SetPlayerKey(key, true);
        RunNoThrow("the search for a rebind", [&] { HideReboundModifier(key); });
    }
    const std::u32string_view typedText = text;
    std::u32string reboundText;
    bool isRebound = false;
    RunNoThrow("the text of a key", [&] {
        isRebound = DoRebindsChangeText();
        if (isRebound) reboundText = GetReboundText(key);
    });
    if (isRebound) {
        g_isTextDropped = true;
        text = reboundText;
    }
    if (text.empty()) text = GetControlText(key);
    InputEvent event = MakeKeyEvent(InputEventType::KeyDown, *entry, key, native);
    event.repeat = repeat;
    DispatchKeyPress(event, native, text, isRebound ? typedText : text);
}

void HandleKeyRelease(const KeyEntry* entry, const NativeInput& native) {
    if (!entry) {
        ForwardNoThrow(MakeInputEvent(InputEventType::KeyUp, native));
        return;
    }
    // The libraries let go of all keys when the focus leaves. The player did not.
    if (!g_isReleasePending) IsPressKnown(*entry) = false;
    const KeyCode pressedKey = std::exchange(PressedKey(*entry), Key::None);
    const KeyCode key = pressedKey != Key::None ? pressedKey : GetKeyOf(*entry);
    SetPlayerKey(key, false);
    ShowKey(key);
    if (g_textSourceKey == key) g_textSourceKey = Key::None;
    InputEvent event = MakeKeyEvent(InputEventType::KeyUp, *entry, key, native);
    // The player did not let go when the focus left. No release hotkey may run.
    if (g_isReleasePending) return ForwardNoThrow(event);
    DispatchGameInput(event);
}

void HandleCapsLock(bool on, const NativeInput& native) {
    if (on == platform::IsCapsLockOn()) return;
    SetCapsLockOn(on);
    const KeyEntry* const entry = FindKeyByMacKeyCode(kCapsLockKeyCode);
    HandleKeyPress(entry, false, native);
    HandleKeyRelease(entry, native);
}

void HandleText(char32_t text, const NativeInput& native) {
    if (g_isTextDropped) return;
    InputEvent event = MakeTextEvent(text, native);
    DispatchGameInput(event);
}

void HandleMouseButton(KeyCode button, bool down, const NativeInput& native) {
    SetPlayerKey(button, down);
    InputEvent event = MakeInputEvent(down ? InputEventType::MouseDown : InputEventType::MouseUp, native);
    event.key = event.rawKey = button;
    if (!down && g_isReleasePending) return ForwardNoThrow(event);
    DispatchGameInput(event);
}

void HandleMouseMove(const NativeInput& native) {
    InputEvent event = MakeInputEvent(InputEventType::MouseMove, native);
    PublishCursorPosition(event.window, native.x, native.y);
    DispatchGameInput(event);
}

void HandleScroll(const NativeInput& native, const ScrollSource& source) {
    const double turn = native.scrollY != 0.0 ? native.scrollY : source.turnedByShift;
    const int notches = TakeScrollNotches(turn, source);
    const auto send = [&](const NativeInput& part, KeyCode key) {
        InputEvent event = MakeInputEvent(InputEventType::Scroll, part);
        event.key = event.rawKey = key;
        event.scrollX = static_cast<float>(GetTrackedWindow().library == WindowLibrary::Sdl3 ? part.scrollX : -part.scrollX);
        event.scrollY = static_cast<float>(part.scrollY);
        DispatchGameInput(event);
    };
    const KeyCode direction = turn > 0.0 ? Key::ScrollUp : Key::ScrollDown;
    if (turn == 0.0 || !IsWheelRebound(direction)) return send(native, notches != 0 ? direction : Key::None);
    if (!source.isPrecise) return send(native, direction);

    // The steps in between must not reach the game, or it scrolls on top of what the rebind does.
    NativeInput notch = native;
    notch.scrollX = 0.0;
    notch.scrollY = notches > 0 ? 1.0 : -1.0;
    notch.event = nullptr;
    for (int i = std::abs(notches); i > 0; --i) send(notch, direction);
}

void HandleFocusChange(bool focused) {
    if (focused == g_isFocused) return;
    g_isFocused = focused;
    const bool wasReleasePending = std::exchange(g_isReleasePending, !focused);
    // Lost and back before the end of a pump, or outside of one: a file dialog opens while a frame is drawn.
    if (focused && wasReleasePending) ReleaseHeldInput();
    RunNoThrow("the change of the focus", [&] {
        if (focused) SetCapsLockOn(ReadCapsLock());
        g_isGameFocused.store(focused, std::memory_order_release);
        g_gameWindowActive.store(focused, std::memory_order_release);
        OnGameFocusChanged(GetTrackedWindow().window, focused);
        if (focused) {
            ApplyPointerSpeed();
            ApplyKeyRepeat();
            (void)ApplyCursorConfinement();
        } else {
            ReleaseCursorConfinement();
            RestorePointerSpeed();
            RestoreKeyRepeat();
        }
    });
}

void ReleaseHeldInput() {
    g_pressedKeys.fill(Key::None);
    for (KeyCode key = 1; key < 256; ++key) {
        SetPlayerKey(key, false);
        ShowKey(key);
    }
    RunNoThrow("the release of held keys", [] { ReleaseGameKeys(); });
}

// --- input_callbacks.h ---

void InstallInputCallbacks(const TrackedWindow& window) {
    InstallCursorReplacement();
    switch (window.library) {
    case WindowLibrary::Glfw: return InstallGlfwInput(window);
    case WindowLibrary::Sdl3: return InstallSdlInput(window);
    case WindowLibrary::Lwjgl2: return InstallLwjgl2Input(window);
    case WindowLibrary::None: return;
    }
}

void OnTrackedWindowChanged(const TrackedWindow& window) {
    // The old window can be gone, so nothing may reach its game. The shared code still has to forget what it holds.
    SetGameOutput(nullptr);
    HandleFocusChange(false);
    // They start as true, and a window can open behind the one of another program.
    g_isGameFocused.store(false, std::memory_order_release);
    g_gameWindowActive.store(false, std::memory_order_release);
    RunNoThrow("the change of the game window", [&] {
        ReleaseRebindOutputs(window.window);
        ForgetHeldRebinds();
        ForgetPassedThroughKeys();
    });
    ResetInputState();
    g_pressedKeys.fill(Key::None);
    g_knownPresses.fill(false);
    g_textSourceKey = Key::None;
    g_lastPress = nullptr;
    g_scrollRest = 0.0;
    g_isReleasePending = false;

    switch (window.library) {
    case WindowLibrary::Glfw: TrackGlfwInput(window); break;
    case WindowLibrary::Sdl3: TrackSdlInput(window); break;
    case WindowLibrary::Lwjgl2: TrackLwjgl2Input(window); break;
    case WindowLibrary::None: return;
    }
    // Creating the window already gave it the focus, before the callbacks were there.
    if (GetWindowMetrics().focused) HandleFocusChange(true);
}

void OnEventPumpStart() {
    // Text without a key press in the same pump comes from an input method.
    g_textSourceKey = Key::None;
    g_isTextRepeated = false;
    g_isTextDropped = false;
    // LWJGL 2 hands over each event on its own, and its game looks once in a frame.
    const int frame = PresentScope::GetFrameCount();
    if (GetTrackedWindow().library != WindowLibrary::Lwjgl2 || frame != g_lastFrame) g_hadPress = false;
    g_lastFrame = frame;
}

void OnEventPumpEnd() {
    const WindowLibrary library = GetTrackedWindow().library;
    if (library == WindowLibrary::None) return;
    // The focus can be back already, for a dialog of the game's window counts as the window.
    const auto releaseAll = [] {
        if (std::exchange(g_isReleasePending, false)) ReleaseHeldInput();
    };
    releaseAll();
    HandleFocusChange(GetWindowMetrics().focused);
    releaseAll();
    if (library == WindowLibrary::Glfw && g_isFocused) CatchMissedCapsLock();
    RefreshCursor();
    UpdatePointerSpeed();
}

} // namespace platform::macos
