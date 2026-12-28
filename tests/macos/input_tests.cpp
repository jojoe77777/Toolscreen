// The parts of the macOS input code that need no Cocoa: key table, key state, output to the game, dispatch and key repeats. The shared
// input code and the game are the stand-ins below. Each case is a process of its own, because the files keep their state.
#include "common/utils.h"
#include "gui/gui.h"
#include "gui/imgui_input_queue.h"
#include "input/input_pipeline.h"
#include "input/key_rules.h"
#include "input/mouse_mapping.h"
#include "input/rebinds.h"
#include "platform/cursor.h"
#include "platform/game_input.h"
#include "platform/imgui_input.h"
#include "platform/input_settings.h"
#include "platform/keyboard.h"
#include "platform/macos/cursor_control.h"
#include "platform/macos/game_output.h"
#include "platform/macos/input_callbacks.h"
#include "platform/macos/input_dispatch.h"
#include "platform/macos/input_state.h"
#include "platform/macos/key_repeat.h"
#include "platform/macos/key_table.h"
#include "platform/macos/keyboard_layout.h"
#include "platform/macos/pointer_speed.h"
#include "platform/macos/present_scope.h"
#include "render/render.h"
#include "runtime/app_state.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <iostream>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace platform::macos;

namespace {

int g_failures = 0;
std::vector<std::string> g_events; // What the game got, and what the stand-ins note
WindowMetrics g_metrics;
ToldSize g_told;
TrackedWindow g_tracked;
bool g_capsLock = false;
bool g_binding = false;
bool g_inputMethod = false;
bool g_isRepeatCustom = false;
std::shared_ptr<Config> g_snapshot = std::make_shared<Config>();

// What the shared code does with an event. Returns whether it takes it.
std::function<bool(const InputEvent&)> g_hotkeys;
std::function<bool(const InputEvent&)> g_rebinds;

void Check(bool condition, const std::string& label) {
    if (condition) return;
    std::cerr << "  ASSERT FAILED: " << label << '\n';
    ++g_failures;
}

void Note(const std::string& event) { g_events.push_back(event); }

void CheckEvents(const std::vector<std::string>& expected, const std::string& label) {
    Check(g_events == expected, label);
    if (g_events != expected) {
        for (const std::string& event : g_events) std::cerr << "    got: " << event << '\n';
    }
    g_events.clear();
}

std::string Number(double value) {
    std::string text = std::to_string(value);
    while (text.back() == '0') text.pop_back();
    if (text.back() == '.') text.pop_back();
    return text;
}

class FakeOutput final : public GameOutput {
  public:
    int GetLibraryKey(const KeyEntry& entry) const override { return entry.glfwKey; }
    void SendKey(const GameKey& key, KeyAction action, const NativeInput* native) override {
        const char* const name = action == KeyAction::Release ? "up " : action == KeyAction::Press ? "down " : "repeat ";
        Note(name + std::to_string(key.libraryKey) + (native ? "" : " made"));
    }
    void SendText(char32_t text, const NativeInput*) override { Note("text " + std::to_string(static_cast<unsigned>(text))); }
    void BeginKeyPress(const NativeInput&, std::u32string_view text) override { nativeText = text; }
    std::u32string nativeText;
    void SendMouseButton(KeyCode button, bool down, const NativeInput*) override { Note((down ? "press " : "let go ") + std::to_string(button)); }
    void SendMousePosition(double x, double y, const NativeInput*) override { Note("move " + Number(x) + " " + Number(y)); }
    void SendScroll(double x, double y, const NativeInput* native) override {
        Note("scroll " + Number(x) + " " + Number(y) + (native && native->event ? "" : " made"));
    }
};
FakeOutput g_output;

constexpr int kA = 0x00, kS = 0x01, kEnter = 0x24, kLeftShift = 0x38, kLeftControl = 0x3B, kLeftCommand = 0x37, kCaps = 0x39;

NativeInput Native(int macKeyCode) {
    static int s_event = 0;
    NativeInput native;
    native.macKeyCode = macKeyCode;
    native.libraryKey = FindKeyByMacKeyCode(macKeyCode)->glfwKey;
    native.event = &s_event;
    return native;
}
void Down(int macKeyCode, bool repeat = false, std::u32string_view text = {}) {
    HandleKeyPress(FindKeyByMacKeyCode(macKeyCode), repeat, Native(macKeyCode), text);
}
void Up(int macKeyCode) { HandleKeyRelease(FindKeyByMacKeyCode(macKeyCode), Native(macKeyCode)); }

void Scroll(double y, const ScrollSource& source = {}) {
    NativeInput native = Native(kA);
    native.scrollY = y;
    HandleScroll(native, source);
}

void StartGame() {
    g_tracked.library = WindowLibrary::Glfw;
    g_tracked.libraryWindow = g_tracked.window = &g_tracked;
    g_metrics.framebufferWidth = 2000;
    g_metrics.framebufferHeight = 1000;
    g_metrics.pointsWidth = 1000.0;
    g_metrics.pointsHeight = 500.0;
    g_metrics.focused = true;
    g_told = { 2000, 1000, 1000, 500 };
    g_gameWindowHooksReady = true;
    OnTrackedWindowChanged(g_tracked);
    g_events.clear();
}

} // namespace

// --- Shared code ---

std::atomic<bool> g_isShuttingDown{ false };
std::atomic<bool> g_gameWindowHooksReady{ false };
std::atomic<bool> g_showGui{ false };
std::atomic<bool> g_configLoadFailed{ false };
std::atomic<bool> g_isGameFocused{ false };
std::atomic<bool> g_gameWindowActive{ false };
int GetConfigVersion() { return 1; }
const std::string& platform::GetDefaultFontPath() {
    static const std::string path;
    return path;
}
Config g_config;

void Log(const std::string& message) { std::cerr << "    log: " << message << '\n'; }
std::shared_ptr<const Config> GetConfigSnapshot() { return g_snapshot; }
bool IsGameCursorFree() { return GetGameCursor().mode != GameCursorMode::Grabbed; }
bool IsHotkeyBindingActive() { return g_binding; }
bool IsRebindBindingActive() { return false; }

bool CanSkipInput(const InputEvent&) { return false; }
PressInfo BeginInputEvent(const InputEvent&) { return {}; }
InputHandlerResult RunInputToggles(const InputEvent&) { return { false, 0 }; }
InputHandlerResult RunGuiAndOverlayInput(const InputEvent& event, PressInfo) {
    if (!g_showGui || event.type == InputEventType::KeyUp || event.type == InputEventType::MouseUp) return { false, 0 };
    return { true, 0 };
}
InputHandlerResult RunHotkeyInput(const InputEvent& event) { return { g_hotkeys && g_hotkeys(event), 0 }; }
InputHandlerResult RunRebindInput(const InputEvent& event) { return { g_rebinds && g_rebinds(event), 0 }; }
void OnGameFocusChanged(platform::WindowHandle, bool focused) { Note(focused ? "focus" : "no focus"); }
void RecordBindingInput(KeyCode key, ScanCode, bool) { Note("bind " + std::to_string(key)); }
void ReleaseRebindOutputs(platform::WindowHandle) { (void)platform::game_input::SendKey(nullptr, { 'S', 0, false }, false, nullptr); }
void ForgetHeldRebinds() {}
void ForgetPassedThroughKeys() {}

const KeyRebind* FindRebindHidingModifierKey(const Config& config, KeyCode key) {
    const bool isModifier = (key >= Key::LeftShift && key <= Key::RightAlt) || key == Key::LeftSuper || key == Key::RightSuper;
    for (const KeyRebind& rebind : config.keyRebinds.rebinds) {
        if (config.keyRebinds.enabled && rebind.enabled && rebind.fromKey == key && isModifier) return &rebind;
    }
    return nullptr;
}
// The game is 400 pixels wide and stands in the middle of the window.
static bool g_isNarrow = false;
bool MapWindowPointToGame(platform::WindowHandle, int& x, int&) {
    if (g_isNarrow) x -= 800;
    return true;
}
bool MapGamePointToWindow(platform::WindowHandle, int& x, int&) {
    if (g_isNarrow) x += 800;
    return true;
}
void ImGuiInputQueue_EnqueueText(char32_t text) { Note("settings text " + std::to_string(static_cast<unsigned>(text))); }

namespace platform {
void ApplyPointerSpeed() {}
void RestorePointerSpeed() {}
void macos::UpdatePointerSpeed() {}
void ApplyKeyRepeat() {}
void RestoreKeyRepeat() {}
bool macos::key_repeat::IsCustom() { return g_isRepeatCustom; }
bool ApplyCursorConfinement() { return false; }
void ReleaseCursorConfinement() {}
char32_t GetRebindText(const RebindTextRequest& request) {
    if (request.key < 'A' || request.key > 'Z') return 0;
    if (IsKeyDown(Key::Control)) return request.key - 'A' + 1;
    return IsKeyDown(Key::Shift) ? request.key : request.key + 0x20;
}
namespace imgui {
void QueueInput(const InputEvent&) {}
} // namespace imgui

namespace macos {
TrackedWindow GetTrackedWindow() { return g_tracked; }
WindowMetrics GetWindowMetrics() { return g_metrics; }
ToldSize GetToldSize() { return g_told; }
void InstallGlfwInput(const TrackedWindow&) {}
void InstallSdlInput(const TrackedWindow&) {}
void InstallLwjgl2Input(const TrackedWindow&) {}
void TrackGlfwInput(const TrackedWindow&) { SetGameOutput(&g_output); }
void TrackSdlInput(const TrackedWindow&) {}
void TrackLwjgl2Input(const TrackedWindow&) {}
void InstallCursorReplacement() {}
void RefreshCursor() {}
void PublishCursorPosition(platform::WindowHandle, double, double) {}
bool ReadCapsLock() { return g_capsLock; }
bool IsIsoKeyboard() { return false; }
bool IsInputMethodActive() { return g_inputMethod; }
} // namespace macos
} // namespace platform

namespace {

// --- Key table ---

void key_table_is_consistent() {
    std::set<int> macKeyCodes, scanCodes, sdlScancodes;
    for (const KeyEntry& entry : GetKeyTable()) {
        const std::string label = "scan code " + std::to_string(entry.scanCode);
        if (entry.macKeyCode != kNoMacKeyCode) {
            Check(macKeyCodes.insert(entry.macKeyCode).second, label + ": key code used once");
            Check(FindKeyByMacKeyCode(entry.macKeyCode) == &entry, label + ": found by key code");
        }
        Check(scanCodes.insert(entry.scanCode).second, label + ": scan code used once");
        Check(FindKeyByScanCode(entry.scanCode) == &entry, label + ": found by scan code");
        if (entry.sdlScancodeOnMac != 0) {
            Check(sdlScancodes.insert(entry.sdlScancodeOnMac).second, label + ": SDL scancode used once");
            Check(FindKeyBySdlScancode(entry.sdlScancodeOnMac) == &entry, label + ": found by SDL scancode");
        }
        Check(platform::ScanCodeToKey(entry.scanCode) == entry.usKey, label + ": gives its key");
        const KeyEntry* const byKey = FindKeyByKey(entry.usKey);
        Check(byKey && byKey->usKey == entry.usKey, label + ": found by key");
    }
    Check(platform::KeyToScanCode('W') == 0x11, "W");
    Check(platform::KeyToScanCode(Key::Enter) == 0x1C, "Enter is the one of the main block");
    Check(platform::KeyToScanCode(Key::Backslash) == 0x2B, "Backslash and not Yen");
    Check(platform::KeyToScanCode(Key::Shift) == 0x2A && platform::KeyToScanCode(Key::Alt) == 0x38, "a family means its left key");
    Check(platform::KeyToScanCode(Key::RightControl) == 0xE01D, "right Ctrl");
    Check(platform::ScanCodeToKey(kLegacyPauseScanCode) == Key::Pause, "the old Pause code is no modifier");
    Check(FindKeyByScanCode(kLegacyPauseScanCode)->glfwKey == 345, "the game reads the old Pause code as right Ctrl");
    Check(FindKeyByMacKeyCode(0x3F) == nullptr && FindKeyByMacKeyCode(-1) == nullptr && FindKeyByMacKeyCode(kNoMacKeyCode) == nullptr,
          "Fn and unknown key codes");
    Check(FindKeyByScanCode(0) == nullptr && FindKeyByScanCode(0xE07F) == nullptr && FindKeyByKey(Key::None) == nullptr, "unknown keys");
    Check(FindKeyBySdlScancode(0) == nullptr, "SDL's unknown scancode");
}

void iso_keyboards_swap_two_keys() {
    Check(CorrectIsoKeyCode(0x0A, true) == 0x32 && CorrectIsoKeyCode(0x32, true) == 0x0A, "swapped");
    Check(CorrectIsoKeyCode(0x0A, false) == 0x0A && CorrectIsoKeyCode(0x00, true) == 0x00, "left alone");
}

LayoutCharacters UsLayout() {
    LayoutCharacters characters{};
    for (const KeyEntry& entry : GetKeyTable()) {
        if (entry.macKeyCode >= kMacKeyCodeCount) continue;
        if (entry.usKey >= 'A' && entry.usKey <= 'Z') characters[entry.macKeyCode] = entry.usKey + 0x20u;
        if (entry.usKey >= '0' && entry.usKey <= '9') characters[entry.macKeyCode] = entry.usKey;
    }
    const std::pair<int, char32_t> punctuation[] = { { 0x18, '=' }, { 0x1B, '-' }, { 0x1E, ']' }, { 0x21, '[' }, { 0x27, '\'' }, { 0x29, ';' },
                                                     { 0x2A, '\\' }, { 0x2B, ',' }, { 0x2C, '/' }, { 0x2F, '.' }, { 0x32, '`' }, { 0x0A, 0xA7 } };
    for (const auto& [code, character] : punctuation) characters[code] = character;
    return characters;
}

KeyCode KeyAt(int macKeyCode) { return GetKeyOf(*FindKeyByMacKeyCode(macKeyCode)); }

void CheckKeysUnique(const std::string& layout) {
    std::set<KeyCode> keys;
    for (const KeyEntry& entry : GetKeyTable()) {
        if (entry.name || entry.macKeyCode >= 0x5D) continue;
        Check(GetKeyOf(entry) != Key::None && keys.insert(GetKeyOf(entry)).second, layout + ": each position has a key of its own");
    }
}

void letters_follow_the_layout() {
    SetLayoutCharacters(UsLayout());
    for (const KeyEntry& entry : GetKeyTable()) Check(GetKeyOf(entry) == entry.usKey, "the US layout changes nothing");

    LayoutCharacters german = UsLayout();
    german[0x10] = 'z', german[0x06] = 'y', german[0x1B] = 0xDF, german[0x18] = 0xB4, german[0x21] = 0xFC, german[0x1E] = '+', german[0x29] = 0xF6;
    german[0x27] = 0xE4, german[0x2A] = '#', german[0x2C] = '-', german[0x32] = '^', german[0x0A] = '<';
    SetLayoutCharacters(german);
    CheckKeysUnique("German");
    Check(KeyAt(0x10) == 'Z' && KeyAt(0x06) == 'Y', "German: Y and Z");
    Check(KeyAt(0x2C) == Key::Minus && KeyAt(0x1E) == Key::Equal, "German: minus and plus");
    Check(platform::KeyToScanCode('Z') == 0x15 && platform::ScanCodeToKey(0x2C) == 'Y', "German: scan codes keep their place");

    LayoutCharacters french = UsLayout();
    french[0x00] = 'q', french[0x0C] = 'a', french[0x06] = 'w', french[0x0D] = 'z', french[0x29] = 'm', french[0x2E] = ',', french[0x2B] = ';';
    french[0x2F] = ':', french[0x2C] = '=', french[0x12] = '&', french[0x1B] = ')', french[0x18] = '-';
    SetLayoutCharacters(french);
    CheckKeysUnique("French");
    Check(KeyAt(0x00) == 'Q' && KeyAt(0x0C) == 'A' && KeyAt(0x29) == 'M' && KeyAt(0x2E) == Key::Comma, "French: letters and comma");
    Check(KeyAt(0x12) == '1', "French: digits keep their place");

    SetLayoutCharacters({});
    for (const KeyEntry& entry : GetKeyTable()) Check(GetKeyOf(entry) == entry.usKey, "an unknown layout counts as US");
}

// --- Key state ---

void key_state_combines_player_and_rebinds() {
    SetPlayerKey(Key::RightShift, true);
    Check(platform::IsKeyDown(Key::Shift) && platform::IsKeyDown(Key::RightShift) && !platform::IsKeyDown(Key::LeftShift), "sides");
    Check(GetPlayerModifiers().shift && !GetPlayerModifiers().control, "modifiers");
    HideKey(Key::RightShift, true);
    Check(!platform::IsKeyDown(Key::Shift) && IsPlayerKeyDown(Key::Shift), "a hidden key is up, but the player holds it");
    Check(platform::IsKeyHidden(Key::RightShift) && platform::IsHiddenKeyIgnoredByHotkeys(Key::RightShift), "how it is hidden");
    Check(platform::IsModifierPhysicallyDown(Key::Shift), "held physically");
    Check(!platform::HiddenKeyOutputsModifier(Key::RightShift), "no modifier output yet");
    platform::MarkHiddenKeyOutputsModifier(Key::RightShift);
    Check(platform::HiddenKeyOutputsModifier(Key::RightShift), "modifier output");
    SetRebindModifier(Key::LeftControl, true);
    Check(platform::IsKeyDown(Key::Control) && !IsPlayerKeyDown(Key::Control), "a rebind presses Ctrl");
    ShowKey(Key::RightShift);
    Check(platform::IsKeyDown(Key::Shift) && !platform::IsKeyHidden(Key::RightShift), "shown again");
    platform::MarkHiddenKeyOutputsModifier(Key::RightShift);
    Check(!platform::IsKeyHidden(Key::RightShift), "marking does not hide");
    SetPlayerKey(Key::LeftSuper, true);
    Check(!platform::IsWindowSwitcherHeld(), "Cmd alone");
    SetPlayerKey(Key::Tab, true);
    Check(platform::IsWindowSwitcherHeld(), "Cmd and Tab");
    Check(!SetGameKey(65, true) && SetGameKey(65, true) && IsGameKeyDown(65) && GetGameKeys()[65], "the game's keys");
    Check(!SetGameKey(-1, true) && !IsGameKeyDown(-1) && !IsGameKeyDown(kGameKeyCount), "numbers outside the table");
    ResetInputState();
    Check(!platform::IsKeyDown(Key::Shift) && !platform::IsKeyDown(Key::Control) && !IsGameKeyDown(65), "reset");
}

// --- Dispatch ---

void keys_reach_the_game() {
    StartGame();
    Down(kA);
    Down(kA, true);
    Up(kA);
    CheckEvents({ "down 65", "repeat 65", "up 65" }, "press, repeat, release");
    Up(kA);
    CheckEvents({}, "a release without a press");
    Down(kEnter);
    CheckEvents({ "down 257", "text 13" }, "Enter types a character for rebinds");
    HandleText('x', Native(kA));
    CheckEvents({ "text 120" }, "text");
    HandleKeyPress(nullptr, false, Native(kA));
    CheckEvents({ "down 65" }, "a key that is not in the table");
    g_showGui = true;
    HandleKeyPress(nullptr, false, Native(kS));
    CheckEvents({}, "not while the settings are open");
}

void hotkeys_can_take_a_key() {
    StartGame();
    g_hotkeys = [](const InputEvent& event) { return event.type == InputEventType::KeyDown && event.key == 'A'; };
    Down(kA);
    Up(kA);
    CheckEvents({}, "neither the press nor the release");
    g_hotkeys = [](const InputEvent&) -> bool { throw std::runtime_error("test"); };
    Down(kS);
    CheckEvents({ "down 83" }, "an error in shared code loses no input");
    g_hotkeys = nullptr;
    g_gameWindowHooksReady = false;
    g_rebinds = [](const InputEvent&) { return true; };
    Down(kA);
    CheckEvents({ "down 65" }, "nothing runs before the start");
}

void rebinds_send_other_keys() {
    StartGame();
    g_rebinds = [](const InputEvent& event) {
        if (event.key != 'A') return false;
        platform::game_input::SendKey(event.window, { 'S', 0, false }, event.type == InputEventType::KeyDown, &event);
        return true;
    };
    Down(kA);
    Check(IsGameKeyDown(83) && !IsGameKeyDown(65), "the game's keys");
    Down(kA, true);
    Up(kA);
    CheckEvents({ "down 83 made", "repeat 83 made", "up 83 made" }, "A gives S");
    platform::game_input::SendKey(nullptr, { Key::None, 0xE07F, false }, true, nullptr);
    CheckEvents({ "down -1 made" }, "a scan code without a key");
    platform::game_input::SendMouseButton(nullptr, Key::MouseRight, true, 0, nullptr);
    platform::game_input::SendMouseButton(nullptr, Key::MouseRight, true, 0, nullptr);
    platform::game_input::SendMouseButton(nullptr, Key::MouseRight, false, 0, nullptr);
    CheckEvents({ "press 2", "let go 2" }, "a held rebind clicks once");
    platform::game_input::SendScroll(nullptr, -1, 0, nullptr);
    platform::game_input::SendText(nullptr, 0xE4, {}, nullptr);
    CheckEvents({ "scroll 0 -1 made", "text 228" }, "wheel and text");
    g_showGui = true;
    platform::game_input::SendText(nullptr, 0xE4, {}, nullptr);
    CheckEvents({ "settings text 228" }, "text for the settings");
}

void rebound_modifiers_are_hidden() {
    StartGame();
    g_snapshot->keyRebinds.enabled = true;
    KeyRebind rebind;
    rebind.enabled = true;
    rebind.fromKey = Key::LeftShift;
    rebind.sourceCountsForHotkeys = false;
    g_snapshot->keyRebinds.rebinds.push_back(rebind);
    bool wasHidden = false;
    g_hotkeys = [&](const InputEvent& event) {
        if (event.type == InputEventType::KeyDown) wasHidden = platform::IsKeyHidden(Key::LeftShift) && event.modifiers.shift;
        return false;
    };
    Down(kLeftShift);
    Check(wasHidden, "hidden before the shared code runs, and still held by the player");
    Check(!platform::IsKeyDown(Key::Shift) && platform::IsHiddenKeyIgnoredByHotkeys(Key::LeftShift), "up for everyone else");
    GameModifiers shift = GetGameModifiers(Key::Shift);
    Check(shift.isChanged && !shift.Either(), "the game sees no Shift");
    Up(kLeftShift);
    Check(!platform::IsKeyHidden(Key::LeftShift), "shown after the release");
    Check(!GetGameModifiers(Key::Shift).isChanged, "the library's own state counts again");

    g_events.clear();
    Check(platform::game_input::SendModifier(0x1D, true), "Ctrl by a rebind");
    const GameModifiers control = GetGameModifiers(Key::Control);
    Check(control.isChanged && control.left && !control.right && platform::IsKeyDown(Key::Control), "the game sees Ctrl");
    platform::game_input::SendModifier(0x1D, false);
    CheckEvents({ "down 341 made", "up 341 made" }, "Ctrl reaches the game");

    g_binding = true;
    Down(kLeftShift);
    Check(!platform::IsKeyHidden(Key::LeftShift), "not while the settings wait for a key");
    CheckEvents({ "bind 160", "down 340" }, "the popup gets the key");
}

void rebound_modifiers_change_the_text() {
    StartGame();
    g_snapshot->keyRebinds.enabled = true;
    for (const KeyCode key : { Key::LeftShift, Key::LeftControl, Key::LeftSuper }) {
        KeyRebind& rebind = g_snapshot->keyRebinds.rebinds.emplace_back();
        rebind.enabled = true;
        rebind.fromKey = key;
    }
    const auto sendOther = [](int macKeyCode, bool down) { platform::game_input::SendModifier(macKeyCode == kLeftShift ? 0x1D : 0x2A, down); };

    Down(kLeftControl);
    sendOther(kLeftControl, true);
    g_events.clear();
    Down(kA); // The system types nothing while Ctrl is held.
    Down(kA, true);
    Up(kA);
    CheckEvents({ "down 65", "text 65", "repeat 65", "text 65", "up 65" }, "Ctrl acts as Shift");
    Down(kEnter);
    CheckEvents({ "down 257" }, "Ctrl and Enter");
    Up(kLeftControl);
    sendOther(kLeftControl, false);

    Down(kLeftShift);
    sendOther(kLeftShift, true);
    g_events.clear();
    Down(kA);
    HandleText('A', Native(kA));
    Up(kA);
    CheckEvents({ "down 65", "up 65" }, "Shift acts as Ctrl, which types nothing");
    Up(kLeftShift);
    sendOther(kLeftShift, false);
    g_events.clear();
    Down(kA);
    HandleText('a', Native(kA));
    Up(kA);
    CheckEvents({ "down 65", "text 97", "up 65" }, "the text of the system again");

    Down(kLeftCommand);
    g_events.clear();
    Down(kA); // The system types nothing while Cmd is held.
    Up(kA);
    CheckEvents({ "down 65", "text 97", "up 65" }, "Cmd acts as another key");
    Up(kLeftCommand);

    platform::game_input::SendModifier(0x2A, true); // From a rebound letter
    g_events.clear();
    Down(kS, false, U"s");
    HandleText('s', Native(kS));
    Up(kS);
    CheckEvents({ "down 83", "text 83", "up 83" }, "a letter acts as Shift");
    Check(g_output.nativeText == U"s", "LWJGL 2 learns that its event types something else");
    g_inputMethod = true;
    Down(kS);
    HandleText('s', Native(kS));
    Up(kS);
    CheckEvents({ "down 83", "text 115", "up 83" }, "an input method keeps its text");
}

void exit_waits_for_a_frame() {
    std::atomic<bool> isDrawing{ false }, mayEnd{ false };
    std::thread game([&] {
        const PresentScope outer;
        const PresentScope inner;
        Check(outer.IsOutermost() == inner.IsOutermost() && !inner.IsOutermost(), "nested");
        isDrawing = true;
        while (!mayEnd) std::this_thread::yield();
    });
    while (!isDrawing) std::this_thread::yield();
    PresentScope::Enter();
    Check(!PresentScope::WaitForOtherPresents(std::chrono::milliseconds(20)), "another thread draws");
    mayEnd = true;
    Check(PresentScope::WaitForOtherPresents(std::chrono::seconds(10)), "its own frame does not count");
    PresentScope::Leave();
    game.join();
}

void caps_lock_is_a_full_press() {
    StartGame();
    HandleCapsLock(true, Native(kCaps));
    Check(platform::IsCapsLockOn(), "on");
    HandleCapsLock(true, Native(kCaps));
    HandleCapsLock(false, Native(kCaps));
    Check(!platform::IsCapsLockOn(), "off");
    CheckEvents({ "down 280", "up 280", "down 280", "up 280" }, "one press for each change");

    g_capsLock = true;
    OnEventPumpEnd();
    OnEventPumpEnd();
    CheckEvents({ "down 280", "up 280" }, "a change without an event");
}

void wheel_turns_into_notches() {
    StartGame();
    std::vector<KeyCode> keys;
    g_hotkeys = [&](const InputEvent& event) {
        keys.push_back(event.key);
        return false;
    };
    const ScrollSource trackpad{ .isPrecise = true };
    Scroll(0.1);
    Scroll(-3.0);
    Check(keys == std::vector<KeyCode>{ Key::ScrollUp, Key::ScrollDown }, "each event of a wheel is a notch");
    CheckEvents({ "scroll 0 0.1", "scroll 0 -3" }, "the game gets what the system said");
    keys.clear();
    for (int i = 0; i < 4; ++i) Scroll(0.25, trackpad);
    Check(keys == std::vector<KeyCode>{ Key::None, Key::None, Key::None, Key::ScrollUp }, "a trackpad adds up");
    keys.clear();
    Scroll(0.75, trackpad);
    Scroll(-0.5, trackpad);
    Scroll(-0.5, trackpad);
    Check(keys == std::vector<KeyCode>{ Key::None, Key::None, Key::ScrollDown }, "turning round starts again");
    keys.clear();
    Scroll(5.0, { .isPrecise = true, .isMomentum = true });
    Check(keys == std::vector<KeyCode>{ Key::None }, "rolling out is no notch");
    keys.clear();
    Scroll(0.0, { .turnedByShift = 1.0 });
    Check(keys == std::vector<KeyCode>{ Key::ScrollUp }, "Shift turns the wheel sideways");
    g_events.clear();

    float right = 0.0f;
    g_hotkeys = [&](const InputEvent& event) {
        right = event.scrollX;
        return false;
    };
    for (const WindowLibrary library : { WindowLibrary::Glfw, WindowLibrary::Sdl3 }) {
        g_tracked.library = library;
        NativeInput native = Native(kA);
        native.scrollX = library == WindowLibrary::Sdl3 ? 2.0 : -2.0; // GLFW counts to the left
        HandleScroll(native, trackpad);
        Check(right == 2.0f, "shared code gets the direction of Windows");
    }
    CheckEvents({ "scroll -2 0", "scroll 2 0" }, "the game gets the library's own");
    g_tracked.library = WindowLibrary::Glfw;
    g_hotkeys = [&](const InputEvent& event) {
        keys.push_back(event.key);
        return false;
    };

    g_snapshot->keyRebinds.enabled = true;
    KeyRebind rebind;
    rebind.enabled = true;
    rebind.fromKey = Key::ScrollUp;
    g_snapshot->keyRebinds.rebinds.push_back(rebind);
    keys.clear();
    Scroll(0.5, trackpad);
    Check(keys.empty(), "a rebound trackpad waits for a whole notch");
    Scroll(1.5, trackpad);
    Check(keys == std::vector<KeyCode>{ Key::ScrollUp, Key::ScrollUp }, "then sends each one");
    CheckEvents({ "scroll 0 1 made", "scroll 0 1 made" }, "without fractions");
}

void mouse_positions_are_converted() {
    StartGame();
    NativeInput native = Native(kA);
    native.x = 100.25;
    native.y = 50.5;
    SetPixelPosition(native);
    Check(native.pixel.x == 200 && native.pixel.y == 101, "points to pixels");
    HandleMouseMove(native);
    CheckEvents({ "move 100.25 50.5" }, "unchanged positions keep their fraction");

    g_isNarrow = true;
    g_told = { 400, 1000, 200, 500 };
    native.x = 450.0;
    SetPixelPosition(native);
    HandleMouseMove(native);
    CheckEvents({ "move 50 50.5" }, "a narrow mode");
    Check(GetGameCursor().x == 50.0, "the game's position");
    double x = 50.0, y = 50.0;
    MapGameUnitsToWindowPoint(x, y);
    Check(x == 450.0 && y == 50.0, "the game places the mouse");
    MapWindowPointToGameUnits(x, y);
    Check(x == 50.0 && y == 50.0, "and reads it");

    SetGameCursor({ GameCursorMode::Grabbed, 7.0, 8.0 });
    HandleMouseButton(Key::MouseLeft, true, native);
    HandleMouseButton(Key::MouseLeft, false, native);
    HandleMouseButton(Key::MouseLeft, false, native);
    CheckEvents({ "press 1", "let go 1" }, "buttons");
}

void lost_focus_releases_everything() {
    StartGame();
    bool ranHotkey = false;
    Down(kA);
    Down(kLeftControl);
    HandleMouseButton(Key::MouseLeft, true, Native(kA));
    g_hotkeys = [&](const InputEvent&) { return ranHotkey = true; };
    g_events.clear();
    HandleFocusChange(false);
    g_metrics.focused = false;
    Up(kA); // GLFW sends these itself.
    CheckEvents({ "no focus", "up 65" }, "a release of the library");
    Check(!ranHotkey, "no hotkey runs on it");
    Check(!g_isGameFocused && !g_gameWindowActive, "shared code knows");
    OnEventPumpEnd();
    CheckEvents({ "up 341 made", "let go 1" }, "the rest");
    Check(!platform::IsKeyDown(Key::Control), "the player's keys");
    OnEventPumpEnd();
    CheckEvents({}, "only once");
    g_metrics.focused = true;
    OnEventPumpEnd();
    CheckEvents({ "focus" }, "the focus comes back");

    g_hotkeys = nullptr;
    Down(kA);
    HandleFocusChange(false); // A dialog of the game's window: the metrics still say focused.
    g_events.clear();
    OnEventPumpEnd();
    CheckEvents({ "up 65 made", "focus" }, "a dialog releases the keys as well");

    Down(kA);
    g_events.clear();
    HandleFocusChange(false); // Both while a frame is drawn, without a pump.
    HandleFocusChange(true);
    CheckEvents({ "no focus", "up 65 made", "focus" }, "a file dialog too");
    Check(!platform::IsKeyDown('A'), "the player's keys after it");
}

void new_window_gets_nothing_old() {
    StartGame();
    Down(kA);
    platform::game_input::SendKey(nullptr, { 'S', 0, false }, true, nullptr);
    g_events.clear();
    ++g_tracked.generation;
    OnTrackedWindowChanged(g_tracked);
    CheckEvents({ "no focus", "focus" }, "no release goes to a window that never got the press");
    Check(!IsGameKeyDown(65) && !IsGameKeyDown(83) && !platform::IsKeyDown('A'), "nothing is held");
}

// Each repeat comes from the system, as GLFW reports it. Toolscreen may only take some away.
void repeats_stay_within_windows() {
    StartGame();
    g_isRepeatCustom = true;
    OnEventPumpStart();
    Down(kA);
    HandleText('a', Native(kA));
    CheckEvents({ "down 65", "text 97" }, "the press");
    Down(kA, true);
    HandleText('a', Native(kA));
    CheckEvents({}, "Windows adds a repeat to a press that the game has not read yet");
    OnEventPumpEnd();
    CheckEvents({}, "Toolscreen makes no repeat");

    OnEventPumpStart();
    for (int i = 0; i < 5; ++i) {
        Down(kA, true);
        HandleText('a', Native(kA));
    }
    CheckEvents({ "repeat 65", "text 97" }, "the game was slow: one repeat, one letter");
    OnEventPumpStart();
    Down(kA, true);
    CheckEvents({ "repeat 65" }, "the next one");

    OnEventPumpStart();
    Down(kLeftShift);
    g_events.clear();
    OnEventPumpStart();
    Down(kA, true);
    CheckEvents({}, "Shift ends the repeats");
    Up(kLeftShift);
    g_events.clear();
    OnEventPumpStart();
    Down(kA, true);
    CheckEvents({}, "and its release does not bring them back");
    OnEventPumpStart();
    Up(kA);
    Down(kA);
    g_events.clear();
    OnEventPumpStart();
    Down(kA, true);
    CheckEvents({ "repeat 65" }, "a new press does");
}

void repeats_after_a_lost_focus() {
    StartGame();
    g_isRepeatCustom = true;
    const auto leaveAndReturn = [] {
        HandleFocusChange(false);
        Up(kA); // From the library, not from the player
        HandleFocusChange(true);
        g_events.clear();
        OnEventPumpStart();
    };
    OnEventPumpStart();
    Down(kA);
    leaveAndReturn();
    Down(kA, true);
    CheckEvents({ "down 65" }, "a held key is down again");
    OnEventPumpStart();
    Down(kLeftShift);
    Up(kLeftShift);
    leaveAndReturn();
    Down(kA, true);
    CheckEvents({}, "Shift ended its repeats, and another window does not bring them back");
    Down(kS, true);
    CheckEvents({ "down 83" }, "a key that went down in another program");
    OnEventPumpStart();
    Down(kS, true);
    CheckEvents({ "repeat 83" }, "and repeats");
}

void window_behind_others_has_no_focus() {
    StartGame();
    g_metrics.focused = false;
    HandleFocusChange(false);
    g_isGameFocused = g_gameWindowActive = true; // How the shared code starts
    OnTrackedWindowChanged(g_tracked);
    Check(!g_isGameFocused && !g_gameWindowActive, "the settings of the Mac stay as they are");
}

void repeats_wait_for_a_frame_of_lwjgl2() {
    StartGame();
    g_isRepeatCustom = true;
    g_tracked.library = WindowLibrary::Lwjgl2;
    const auto send = [](bool repeat) { // Each event has a pump of its own there.
        OnEventPumpStart();
        Down(kA, repeat);
    };
    { const PresentScope frame; }
    send(false);
    g_events.clear();
    send(true);
    CheckEvents({}, "no frame since the press");
    { const PresentScope frame; }
    send(true);
    send(true);
    CheckEvents({ "repeat 65" }, "one repeat in a frame");
}

void system_repeats_stay_without_a_timing() {
    StartGame();
    OnEventPumpStart();
    Down(kA);
    Down(kA, true);
    Down(kLeftShift);
    g_events.clear();
    Down(kA, true);
    Down(kA, true);
    CheckEvents({ "repeat 65", "repeat 65" }, "both on Auto: Toolscreen changes nothing");
}

struct TestCase {
    const char* name;
    void (*run)();
};
constexpr TestCase kCases[] = {
#define TEST_CASE(name) { #name, name }
    TEST_CASE(key_table_is_consistent),
    TEST_CASE(iso_keyboards_swap_two_keys),
    TEST_CASE(letters_follow_the_layout),
    TEST_CASE(key_state_combines_player_and_rebinds),
    TEST_CASE(keys_reach_the_game),
    TEST_CASE(hotkeys_can_take_a_key),
    TEST_CASE(rebinds_send_other_keys),
    TEST_CASE(rebound_modifiers_are_hidden),
    TEST_CASE(rebound_modifiers_change_the_text),
    TEST_CASE(exit_waits_for_a_frame),
    TEST_CASE(caps_lock_is_a_full_press),
    TEST_CASE(wheel_turns_into_notches),
    TEST_CASE(mouse_positions_are_converted),
    TEST_CASE(lost_focus_releases_everything),
    TEST_CASE(new_window_gets_nothing_old),
    TEST_CASE(repeats_stay_within_windows),
    TEST_CASE(repeats_after_a_lost_focus),
    TEST_CASE(window_behind_others_has_no_focus),
    TEST_CASE(repeats_wait_for_a_frame_of_lwjgl2),
    TEST_CASE(system_repeats_stay_without_a_timing),
#undef TEST_CASE
};

} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string(argv[1]) == "--list") {
        for (const TestCase& test : kCases) std::cout << test.name << '\n';
        return 0;
    }
    if (argc != 3 || std::string(argv[1]) != "--run") {
        std::cerr << "Usage: " << argv[0] << " --list | --run <case>\n";
        return 2;
    }
    for (const TestCase& test : kCases) {
        if (std::string(argv[2]) != test.name) continue;
        test.run();
        return g_failures == 0 ? 0 : 1;
    }
    std::cerr << "Unknown case: " << argv[2] << '\n';
    return 2;
}
