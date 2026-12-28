// The shared input code between a fake platform and a fake game: hotkeys, rebinds, the settings and the mouse mapping. Runs on every
// system. Each case is a process of its own, because the files keep their state.
#include "common/mode_dimensions.h"
#include "common/utils.h"
#include "features/window_overlay.h"
#include "gui/gui.h"
#include "gui/imgui_cache.h"
#include "gui/imgui_input_queue.h"
#include "input/hotkeys.h"
#include "input/input_pipeline.h"
#include "input/key_repeat_timing.h"
#include "input/key_rules.h"
#include "input/mouse_mapping.h"
#include "input/mouse_sensitivity.h"
#include "input/rebinds.h"
#include "platform/cursor.h"
#include "platform/game_input.h"
#include "platform/game_window.h"
#include "platform/imgui_input.h"
#include "platform/input_settings.h"
#include "platform/keyboard.h"
#include "platform/log_names.h"
#include "platform/paths.h"
#include "platform/timing.h"
#include "render/render.h"
#include "render/render_backend.h"
#include "runtime/app_state.h"
#include "runtime/logic_thread.h"
#include "window/mode_resize.h"

#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace {

int g_failures = 0;
std::vector<std::string> g_events; // What the game got, and what the stand-ins note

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

int g_windowMarker = 0;
const platform::WindowHandle g_window = &g_windowMarker;

// --- What the fake system knows ---

std::set<KeyCode> g_playerKeys;
std::set<KeyCode> g_rebindModifiers;
std::set<KeyCode> g_hiddenKeys;
std::set<KeyCode> g_hiddenModifierSources;
bool g_cursorFree = false;
std::uint32_t g_mouseRoute = 0;
std::string g_modeId = "Fullscreen";
std::string g_gameState = "inworld";
bool g_liveViewport = false;
bool g_inputOnOtherThread = false;

const std::map<KeyCode, ScanCode> kScanCodes = {
    { 'A', 0x1E },       { 'S', 0x1F },       { 'D', 0x20 },          { 'G', 0x22 },           { 'I', 0x17 },
    { Key::F3, 0x3D },   { Key::F6, 0x40 },   { Key::Enter, 0x1C },   { Key::Escape, 0x01 },   { Key::Pause, 0x45 },
    { Key::LeftShift, 0x2A }, { Key::RightShift, 0x36 }, { Key::LeftControl, 0x1D }, { Key::RightControl, 0xE01D },
    { Key::LeftAlt, 0x38 },   { Key::RightAlt, 0xE038 }, { Key::LeftSuper, 0xE05B },
};

// --- What a platform does with an input ---

InputEvent MakeEvent(InputEventType type, KeyCode key = Key::None) {
    InputEvent event;
    event.type = type;
    event.window = g_window;
    event.key = event.rawKey = key;
    event.scanCode = type == InputEventType::KeyDown || type == InputEventType::KeyUp ? platform::KeyToScanCode(key) : 0;
    return event;
}

void Dispatch(const InputEvent& event) {
    const bool consumed = [&] {
        if (CanSkipInput(event)) return false;
        const PressInfo press = BeginInputEvent(event);
        if (RunInputToggles(event).consumed) return true;
        if (RunGuiAndOverlayInput(event, press).consumed) return true;
        if (RunHotkeyInput(event).consumed || press.repeatOfBlockedPress) return true;
        return RunRebindInput(event).consumed;
    }();
    if (!consumed) (void)platform::game_input::Forward(event);
}

void Down(KeyCode key, bool repeat = false) {
    g_playerKeys.insert(key);
    const auto config = GetConfigSnapshot();
    if (!repeat && FindRebindHidingModifierKey(*config, key)) g_hiddenKeys.insert(key);
    InputEvent event = MakeEvent(InputEventType::KeyDown, key);
    event.repeat = repeat;
    Dispatch(event);
}
void Up(KeyCode key) {
    g_playerKeys.erase(key);
    g_hiddenKeys.erase(key);
    g_hiddenModifierSources.erase(key);
    Dispatch(MakeEvent(InputEventType::KeyUp, key));
}
void Press(KeyCode button) {
    g_playerKeys.insert(button);
    Dispatch(MakeEvent(InputEventType::MouseDown, button));
}
void LetGo(KeyCode button) {
    g_playerKeys.erase(button);
    Dispatch(MakeEvent(InputEventType::MouseUp, button));
}
void Scroll(KeyCode direction) {
    InputEvent event = MakeEvent(InputEventType::Scroll, direction);
    event.scrollY = direction == Key::ScrollUp ? 1.0f : -1.0f;
    Dispatch(event);
}
void Type(char32_t text, KeyCode sourceKey) {
    InputEvent event = MakeEvent(InputEventType::Text);
    event.text = text;
    event.textSourceKey = sourceKey;
    Dispatch(event);
}

// --- Config ---

void Publish() { g_configSnapshotVersion.fetch_add(1); }

KeyRebind& AddRebind(KeyCode from, KeyCode to) {
    g_config.keyRebinds.enabled = true;
    KeyRebind& rebind = g_config.keyRebinds.rebinds.emplace_back();
    rebind.fromKey = from;
    rebind.toKey = to;
    return rebind;
}

HotkeyConfig& AddHotkey(std::vector<KeyCode> keys, const std::string& mode) {
    HotkeyConfig& hotkey = g_config.hotkeys.emplace_back();
    hotkey.keys = std::move(keys);
    hotkey.secondaryMode = mode;
    hotkey.debounce = 0;
    return hotkey;
}

} // namespace

// --- Shared code that the input code calls ---

Config g_config;
GameVersion g_gameVersion(1, 21, 0);
std::atomic<uint64_t> g_configSnapshotVersion{ 1 };
std::shared_ptr<const Config> GetConfigSnapshot() {
    static std::shared_ptr<const Config> snapshot;
    static uint64_t version = 0;
    if (version != g_configSnapshotVersion) {
        snapshot = std::make_shared<Config>(g_config);
        version = g_configSnapshotVersion;
    }
    return snapshot;
}
void PublishGuiConfigSnapshot() { Publish(); }
void RequestDeferredConfigSave() { Note("save"); }
int GetConfigVersion() { return 1; }
const std::string& platform::GetDefaultFontPath() {
    static const std::string path;
    return path;
}

std::atomic<bool> g_showGui{ false };
std::atomic<bool> g_configIsDirty{ false };
std::atomic<bool> g_wasCursorVisible{ false };
std::atomic<bool> g_guiNeedsRecenter{ false };
std::atomic<bool> g_configurePromptDismissedThisSession{ false };
std::atomic<bool> g_imageOverlaysVisible{ true };
std::atomic<bool> g_windowOverlaysVisible{ true };
std::atomic<bool> g_ninjabrainOverlayVisible{ true };
std::atomic<bool> g_isStateOutputAvailable{ true };
std::atomic<bool> g_isModernLoadingScreen{ false };
std::atomic<bool> g_imguiWantCaptureMouse{ false };
std::atomic<bool> g_imguiWantCaptureKeyboard{ false };
std::atomic<bool> g_imguiAnyItemActive{ false };
std::atomic<bool> g_imguiWantTextInput{ false };
std::atomic<int64_t> g_lastGuiToggleTimeMs{ 0 };
std::wstring g_toolscreenPath;
std::mutex g_hotkeyMainKeysMutex;
std::unordered_set<KeyCode> g_hotkeyMainKeys;
std::mutex g_hotkeyTimestampsMutex;
std::unordered_map<std::string, std::chrono::steady_clock::time_point> g_hotkeyTimestamps;
TempSensitivityOverride g_tempSensitivityOverride;
std::mutex g_tempSensitivityMutex;
ViewportTransitionSnapshot g_viewportTransitionSnapshots[2];
std::atomic<int> g_viewportTransitionSnapshotIndex{ 0 };
ImGuiDrawDataCache g_imguiCache;
ImGuiDrawDataCache::ImGuiDrawDataCache() = default;
ImGuiDrawDataCache::~ImGuiDrawDataCache() = default;
void ImGuiDrawDataCache::Invalidate() {}

void Log(const std::string& message) { std::cerr << "    log: " << message << '\n'; }
bool EqualsIgnoreCase(const std::string& a, const std::string& b) { return a == b; }
std::string tr(const char* key) { return key; }
std::string VkToString(KeyCode key) { return std::to_string(key); }
bool IsResolutionChangeSupported(const GameVersion&) { return true; }
bool IsGameCursorFree() { return g_cursorFree; }
bool IsRenderBackendReady() { return true; }
bool IsHotkeyBindingActive() { return false; }
bool IsRebindBindingActive() { return false; }
bool IsRebindCaptureActive() { return false; }
bool IsMirrorColorPickerPopupActive() { return false; }
void RebuildHotkeyMainKeys_Internal() {}
void CloseSettingsGuiWindow() {
    g_showGui = false;
    Note("settings close");
}

std::string GetPublishedCurrentModeId() { return g_modeId; }
std::string GetPublishedGameState() { return g_gameState; }
bool SwitchToMode(const std::string& modeId, const std::string&, bool) {
    g_modeId = modeId;
    Note("mode " + modeId);
    return true;
}
std::string GetHotkeySecondaryMode(size_t index) { return g_config.hotkeys[index].secondaryMode; }
void SetHotkeySecondaryMode(size_t, const std::string&) {}
const ModeConfig* GetModeFromSnapshot(const Config& config, const std::string& id) {
    for (const ModeConfig& mode : config.modes) {
        if (mode.id == id) return &mode;
    }
    return nullptr;
}
const ModeConfig* GetModeFromSnapshotOrFallback(const Config& config, const std::string& id, std::string*) {
    return GetModeFromSnapshot(config, id);
}
int ResolveModeDisplayWidth(const ModeConfig&, int width, int) { return width; }
int ResolveModeDisplayHeight(const ModeConfig&, int, int height) { return height; }
bool ResolvePresentedGameViewport(ModeViewportInfo&) { return false; }
bool GetLatestGameViewportSize(int& width, int& height) {
    width = 400;
    height = 1000;
    return g_liveViewport;
}
int GetCachedWindowWidth() { return 1600; }
int GetCachedWindowHeight() { return 1000; }

std::string g_overlay; // Its name while it has the focus
bool IsWindowOverlayFocused() { return !g_overlay.empty(); }
std::string GetFocusedWindowOverlayName() { return g_overlay; }
std::string GetWindowOverlayAtPoint(int x, int, int, int) { return x < 100 ? "overlay" : ""; }
void FocusWindowOverlay(const std::string& name) { g_overlay = name; }
void UnfocusWindowOverlay() { g_overlay.clear(); }
bool ForwardMouseToWindowOverlay(const InputEvent& event, int, int, int, int) {
    Note("overlay mouse " + std::to_string(event.key));
    return true;
}
bool ForwardKeyboardToWindowOverlay(const InputEvent& event) {
    Note("overlay key " + std::to_string(event.key));
    return true;
}

void ImGuiInputQueue_EnqueueFocus(bool focused) { Note(focused ? "settings focus" : "settings no focus"); }

// --- The platform ---

namespace platform {

const LogNames& GetLogNames() {
    static constexpr LogNames kNames{ "library", "window system", "OpenGL", "fonts", "text", "resize" };
    return kNames;
}

bool IsKeyDown(KeyCode key) {
    switch (key) {
    case Key::Shift: return IsKeyDown(Key::LeftShift) || IsKeyDown(Key::RightShift);
    case Key::Control: return IsKeyDown(Key::LeftControl) || IsKeyDown(Key::RightControl);
    case Key::Alt: return IsKeyDown(Key::LeftAlt) || IsKeyDown(Key::RightAlt);
    default: return (g_playerKeys.contains(key) && !g_hiddenKeys.contains(key)) || g_rebindModifiers.contains(key);
    }
}
bool IsKeyDownNow(KeyCode key) { return IsKeyDown(key); }
bool IsCapsLockOn() { return false; }
bool IsKeyHidden(KeyCode key) { return g_hiddenKeys.contains(key); }
bool HiddenKeyOutputsModifier(KeyCode key) { return g_hiddenModifierSources.contains(key); }
bool IsHiddenKeyIgnoredByHotkeys(KeyCode) { return false; }
void MarkHiddenKeyOutputsModifier(KeyCode key) {
    if (g_hiddenKeys.contains(key)) g_hiddenModifierSources.insert(key);
}
bool IsKeyDownForEarlyEvent(KeyCode) { return false; }
bool IsKeyHeldForEarlyEvent(KeyCode) { return false; }
bool IsModifierPhysicallyDown(KeyCode key) { return g_playerKeys.contains(key); }
bool WasGuiHotkeyPressedAt(std::uint32_t) { return false; }
void SuppressMenuActivation() { Note("no menu"); }

ScanCode KeyToScanCode(KeyCode key) {
    const auto found = kScanCodes.find(key);
    return found != kScanCodes.end() ? found->second : 0;
}
KeyCode ScanCodeToKey(ScanCode scanCode) {
    if (scanCode == kLegacyPauseScanCode) return Key::Pause;
    for (const auto& [key, code] : kScanCodes) {
        if (code == scanCode) return key;
    }
    return Key::None;
}
std::uintptr_t GetKeyboardLayoutId() { return 1; }
char32_t GetKeyText(KeyCode key, bool shift) { return key >= 'A' && key <= 'Z' ? static_cast<char32_t>(shift ? key : key + 0x20) : 0; }
char32_t GetRebindText(const RebindTextRequest& request) {
    const bool shift = request.shift.value_or(IsKeyDown(Key::Shift) && !IsShiftVk(request.ignoredModifier));
    return GetKeyText(request.key, shift);
}

void ShowCursorForGui() { Note("cursor for settings"); }
void ToggleBorderless(WindowHandle) { Note("borderless"); }
bool GetClientSize(WindowHandle window, int& width, int& height) {
    width = 1600;
    height = 1000;
    return window != nullptr;
}
std::uint64_t GetTickMs() { return 0; }
std::wstring JoinPath(const std::wstring& directory, const std::wstring& name) { return directory + L"/" + name; }
void GetSystemKeyRepeat(int& startDelayMs, int& repeatDelayMs) {
    startDelayMs = 250;
    repeatDelayMs = 33;
}

namespace imgui {
void QueueInput(const InputEvent& event) { Note("settings " + std::to_string(static_cast<int>(event.type)) + " " + std::to_string(event.key)); }
} // namespace imgui

namespace game_input {

std::string Name(const KeyOutput& output) {
    return std::to_string(output.key) + "/" + std::to_string(output.scanCode) + (output.altContext ? " alt" : "");
}

bool IsInputOnOtherThread() { return g_inputOnOtherThread; }

std::intptr_t Forward(const InputEvent& event) {
    const std::string key = std::to_string(event.key);
    switch (event.type) {
    case InputEventType::KeyDown: Note((event.repeat ? "repeat " : "down ") + key); break;
    case InputEventType::KeyUp: Note("up " + key); break;
    case InputEventType::Text: Note("text " + std::to_string(static_cast<unsigned>(event.text))); break;
    case InputEventType::MouseDown: Note("press " + key); break;
    case InputEventType::MouseUp: Note("let go " + key); break;
    case InputEventType::MouseMove: Note("move"); break;
    case InputEventType::Scroll: Note("scroll " + key); break;
    default: break;
    }
    return 7;
}
std::intptr_t ForwardButtonRelease(const InputEvent& event) { return Forward(event); }
std::intptr_t SendKey(WindowHandle, const KeyOutput& output, bool down, const InputEvent* source) {
    Note((!down ? "made up " : source && source->repeat ? "made repeat " : "made down ") + Name(output));
    return 8;
}
bool SendModifier(ScanCode scanCode, bool down) {
    if (down) {
        g_rebindModifiers.insert(ScanCodeToKey(scanCode));
    } else {
        g_rebindModifiers.erase(ScanCodeToKey(scanCode));
    }
    Note((down ? "modifier down " : "modifier up ") + std::to_string(scanCode));
    return true;
}
std::uint32_t GetMouseRoute() { return g_mouseRoute; }
std::intptr_t SendMouseButton(WindowHandle, KeyCode button, bool down, std::uint32_t route, const InputEvent*) {
    Note((down ? "made press " : "made let go ") + std::to_string(button) + " route " + std::to_string(route));
    return 9;
}
std::intptr_t SendScroll(WindowHandle, int notches, std::uint32_t, const InputEvent*) {
    Note("made scroll " + std::to_string(notches));
    return 10;
}
void HideMousePress(KeyCode button) { Note("hide press " + std::to_string(button)); }
std::intptr_t SendText(WindowHandle, char32_t codePoint, const KeyOutput&, const InputEvent*) {
    Note("made text " + std::to_string(static_cast<unsigned>(codePoint)));
    return 11;
}

} // namespace game_input
} // namespace platform

namespace {

// --- Rebinds ---

void unbound_input_reaches_the_game() {
    Down('A');
    Down('A', true);
    Type('a', 'A');
    Up('A');
    Press(Key::MouseLeft);
    LetGo(Key::MouseLeft);
    Scroll(Key::ScrollUp);
    Scroll(Key::None); // Sideways
    CheckEvents({ "down 65", "repeat 65", "text 97", "up 65", "press 1", "let go 1", "scroll 4096", "scroll 0" }, "nothing is configured");
}

void rebound_key_sends_the_other_key() {
    AddRebind('A', 'S');
    Publish();
    Down('A');
    Down('A', true);
    Up('A');
    CheckEvents({ "made down 83/31", "made repeat 83/31", "made up 83/31" }, "A gives S");
    Down('D');
    Up('D');
    CheckEvents({ "down 68", "up 68" }, "other keys stay");

    InputEvent own = MakeEvent(InputEventType::KeyDown, 'A');
    own.fromToolscreen = true;
    Check(!RunRebindInput(own).consumed, "what Toolscreen presses is not rebound again");
    CheckEvents({}, "nothing sent for it");
    const InputHandlerResult result = RunRebindInput(MakeEvent(InputEventType::KeyDown, 'A'));
    Check(result.consumed && result.result == 8, "the game's answer is passed on");
}

void rebind_output_kinds() {
    g_config.keyRebinds.rebinds.reserve(8);
    AddRebind(Key::F6, 0);
    KeyRebind& custom = AddRebind('D', 'S');
    custom.useCustomOutput = true;
    custom.customOutputScanCode = 0x17;
    AddRebind('G', Key::Pause).legacyPauseScanCode = true;
    AddRebind('I', Key::ScrollDown);
    AddRebind(Key::ScrollUp, 'A');
    AddRebind(Key::MouseX1, Key::LeftAlt);
    Publish();
    Down(Key::F6);
    Up(Key::F6);
    CheckEvents({}, "a rebind to nothing");
    Down('D');
    Up('D');
    CheckEvents({ "made down 83/23", "made up 83/23" }, "a scan code of its own");
    Down('G');
    Up('G');
    CheckEvents({ "made down 19/57629", "made up 19/57629" }, "the old scan code of Pause");
    Down('I');
    Up('I');
    CheckEvents({ "made scroll -1" }, "one notch for each press");
    Scroll(Key::ScrollUp);
    CheckEvents({ "made down 65/30", "made up 65/30" }, "a notch presses the key once");
    Press(Key::MouseX1);
    LetGo(Key::MouseX1);
    CheckEvents({ "hide press 5", "modifier down 56", "modifier up 56" }, "a mouse button can hold a modifier");
}

void modifier_outputs_are_counted() {
    AddRebind(Key::LeftShift, Key::LeftControl);
    AddRebind('A', Key::LeftControl);
    Publish();
    Down(Key::LeftShift);
    Check(platform::IsKeyDown(Key::Control) && !platform::IsKeyDown(Key::Shift), "Shift counts as Ctrl");
    Check(IsHotkeyKeyHeld(Key::Control) && !IsHotkeyKeyHeld(Key::Shift), "for hotkeys as well");
    Check(IsKeyHeldOnlyByRebind(Key::LeftControl), "nobody holds the real Ctrl");
    Down('A');
    Up(Key::LeftShift);
    Check(platform::IsKeyDown(Key::Control), "A still holds it");
    Up('A');
    CheckEvents({ "modifier down 29", "modifier up 29" }, "one press and one release");
}

void mouse_output_keeps_its_route() {
    AddRebind('A', Key::MouseRight);
    Publish();
    g_mouseRoute = 5;
    Down('A');
    Down('A', true);
    g_mouseRoute = 0;
    Up('A');
    CheckEvents({ "made press 2 route 5", "made let go 2 route 5" }, "the release goes where the press went");
    Down('A');
    Check(IsMouseButtonHeldByRebind(Key::MouseRight), "held without a route");
    ReleaseRebindOutputs(g_window);
    Check(!IsMouseButtonHeldByRebind(Key::MouseRight), "released");
    CheckEvents({ "made press 2 route 0", "made let go 2 route 0" }, "a release without the key-up");
    Up('A');
    CheckEvents({}, "the key-up comes too late");

    AddRebind(Key::MouseLeft, 'S');
    Publish();
    Press(Key::MouseLeft);
    Check(IsMouseButtonKeptFromGame(Key::MouseLeft) && !IsMouseButtonKeptFromGame(Key::MouseRight), "the game must not see the source");
    LetGo(Key::MouseLeft);
    Check(!IsMouseButtonKeptFromGame(Key::MouseLeft), "until it is let go");
}

void rebound_text() {
    g_config.keyRebinds.rebinds.reserve(8);
    KeyRebind& custom = AddRebind('A', 'S');
    custom.useCustomOutput = true;
    custom.customOutputVK = 'D';
    KeyRebind& unicode = AddRebind('G', 'G');
    unicode.useCustomOutput = true;
    unicode.customOutputUnicode = 0x1F600;
    AddRebind(Key::F6, 'S');
    AddRebind('I', Key::LeftControl);
    Publish();
    Type('a', 'A');
    CheckEvents({ "made text 100" }, "A types D");
    g_playerKeys.insert(Key::LeftShift);
    Type('A', 'A');
    CheckEvents({ "made text 68" }, "with Shift");
    g_playerKeys.clear();
    Type('a', 'S');
    CheckEvents({ "text 97" }, "another key that types the same character");
    Type('g', 'G');
    CheckEvents({ "made text 128512" }, "a character of its own");
    Type('i', 'I');
    CheckEvents({}, "a key that became a modifier types nothing");
    Down(Key::F6);
    CheckEvents({ "made down 83/31" }, "a key without text of its own types what it is set to");
    InputEvent dead = MakeEvent(InputEventType::Text);
    dead.text = 'a';
    dead.deadKey = true;
    Check(!RunRebindInput(dead).consumed, "dead keys stay");
}

void switching_rebinds_on_releases_held_keys() {
    AddRebind('A', 'S');
    g_config.keyRebinds.enabled = false;
    g_config.keyRebinds.toggleHotkey = { Key::F6 };
    Publish();
    Down('A');
    Down('D');
    CheckEvents({ "down 65", "down 68" }, "rebinds are off");
    Down(Key::F6);
    CheckEvents({ "save", "made up 65/30" }, "the game lets go of A, which gives S from now on");
    Up(Key::F6);
    Down('A', true);
    Up('A');
    Up('D');
    CheckEvents({ "made repeat 83/31", "made up 83/31", "up 68" }, "A is rebound even before its next press, D stays the game's");
}

void marked_keys_pass_through() {
    AddRebind(Key::LeftControl, 'S');
    Publish();
    MarkKeyPassedThrough(Key::LeftControl);
    InputEvent event = MakeEvent(InputEventType::KeyDown, Key::LeftControl);
    event.repeat = true;
    Check(!RunRebindInput(event).consumed, "its repeats");
    Check(!RunRebindInput(MakeEvent(InputEventType::KeyUp, Key::LeftControl)).consumed, "and its release");
    CheckEvents({}, "nothing sent");
    Check(RunRebindInput(MakeEvent(InputEventType::KeyDown, Key::LeftControl)).consumed, "not the next press");
    MarkKeyPassedThrough('A');
    ForgetPassedThroughKeys();
    g_events.clear();
}

void lost_focus_releases_outputs() {
    AddRebind('A', 'S');
    AddRebind(Key::LeftShift, Key::LeftControl);
    AddHotkey({ 'G' }, "Thin").blockKeyFromGame = true;
    Publish();
    Down('A');
    Down(Key::LeftShift);
    Down('G');
    g_events.clear();
    OnGameFocusChanged(g_window, false);
    CheckEvents({ "settings no focus", "modifier up 29", "made up 83/31" }, "outputs");
    Check(!FindHeldKeyRebind(BuildSyntheticRebindOutputSourceId('A', 0x1E, false), false), "sources");
    Check(GetHotkeyPressDisposition('G') == HotkeyKeyDownDisposition::None, "records of presses");
    OnGameFocusChanged(g_window, true);
    CheckEvents({ "settings focus" }, "the focus comes back");
}

// --- Hotkeys ---

void hotkey_press_repeat_and_release_stay_together() {
    AddHotkey({ 'G' }, "Thin").blockKeyFromGame = true;
    AddHotkey({ 'D' }, "Wide").debounce = 100000;
    Publish();
    Down('G');
    CheckEvents({ "mode Thin" }, "the press");
    Up('G');
    CheckEvents({}, "the game never sees the key");
    Down('G');
    CheckEvents({ "mode " + g_config.defaultMode }, "the second press goes back");
    Up('G');
    Down('D');
    Down('D', true);
    Up('D');
    CheckEvents({ "mode Wide", "down 68", "repeat 68", "up 68" }, "a key that the game may see");
    g_gameState = "title";
    g_config.hotkeys[0].conditions.gameState = { "inworld" };
    Publish();
    Down('G');
    CheckEvents({ "down 71" }, "not in this game state");
}

void longest_hotkey_wins() {
    AddHotkey({ 'G' }, "Short");
    AddHotkey({ Key::Control, 'G' }, "Long").blockKeyFromGame = true;
    Publish();
    Down(Key::LeftControl);
    g_events.clear();
    Down('G');
    CheckEvents({ "mode Long" }, "with Ctrl");
    Up('G');
    Up(Key::LeftControl);
    g_events.clear();
    Down('G');
    CheckEvents({ "mode Short", "down 71" }, "without");
}

void release_and_hold_hotkeys() {
    AddHotkey({ 'G' }, "Thin").triggerOnRelease = true;
    AddHotkey({ 'D' }, "Wide").triggerOnHold = true;
    g_config.modes.emplace_back().id = "Wide";
    g_config.defaultMode = "Fullscreen";
    Publish();
    Down('G');
    CheckEvents({ "down 71" }, "waits for the release");
    Up('G');
    CheckEvents({ "mode Thin", "up 71" }, "runs");
    Down('G');
    Down('A');
    Up('G');
    CheckEvents({ "down 71", "down 65", "up 71" }, "another key cancels it");
    Up('A');
    g_events.clear();

    Down('D');
    Down('D', true);
    CheckEvents({ "mode Wide", "down 68", "repeat 68" }, "the hold starts");
    Up('D');
    CheckEvents({ "mode Fullscreen", "up 68" }, "and ends");
    Down('D');
    g_playerKeys.clear(); // Let go in another window
    OnGameFocusChanged(g_window, false);
    g_events.clear();
    OnGameFocusChanged(g_window, true);
    CheckEvents({ "settings focus", "mode Fullscreen" }, "a hold that ended in the background");
}

void hotkey_through_a_rebind() {
    AddRebind('A', 'G');
    g_config.keyRebinds.resolveRebindTargetsForHotkeys = true;
    AddHotkey({ 'G' }, "Thin");
    Publish();
    Down('A');
    Up('A');
    CheckEvents({ "mode Thin" }, "A counts as G, and the game sees neither");
}

void sensitivity_hotkey() {
    SensitivityHotkeyConfig& hotkey = g_config.sensitivityHotkeys.emplace_back();
    hotkey.keys = { 'G' };
    hotkey.sensitivity = 0.5f;
    hotkey.toggle = true;
    hotkey.debounce = 0;
    g_config.mouseSensitivity = 2.0f;
    Publish();
    float x = 0.0f, y = 0.0f;
    ResolveMouseSensitivity(x, y);
    Check(x == 2.0f && y == 2.0f, "the global setting");
    Down('G');
    ResolveMouseSensitivity(x, y);
    Check(x == 0.5f && y == 0.5f, "switched on");
    Up('G');
    Down('G');
    ResolveMouseSensitivity(x, y);
    Check(x == 2.0f, "switched off");
}

void only_used_keys_need_their_repeats() {
    AddHotkey({ Key::Control, 'G' }, "Thin");
    AddRebind(Key::Shift, 'S');
    Publish();
    const auto canSkip = [](KeyCode key, bool repeat = true) {
        InputEvent event = MakeEvent(InputEventType::KeyDown, key);
        event.repeat = repeat;
        return CanSkipInput(event);
    };
    Check(canSkip('A') && canSkip(Key::LeftControl), "keys that nothing waits for");
    Check(!canSkip('A', false), "a press never");
    Check(!canSkip('G') && !canSkip(Key::LeftShift) && !canSkip(Key::Escape), "main keys, sources and Escape");
    g_showGui = true;
    Check(!canSkip('A'), "the settings need all of them");
}

// --- Settings and overlays ---

void settings_take_the_input() {
    g_config.guiHotkey = { Key::Control, 'I' };
    g_windowOverlaysVisible = false;
    AddRebind('A', 'S');
    Publish();
    Down('A');
    Press(Key::MouseRight);
    Down(Key::LeftControl);
    g_events.clear();
    Down('I');
    Check(g_showGui, "open");
    CheckEvents({ "made up 83/31", "cursor for settings" }, "held rebinds are released first");
    Up('I');
    Up(Key::LeftControl);
    g_events.clear();

    Down('D');
    Type('d', 'D');
    Press(Key::MouseLeft);
    LetGo(Key::MouseLeft);
    Scroll(Key::ScrollUp);
    CheckEvents({ "settings 0 68", "settings 2 0", "settings 3 1", "settings 4 1", "settings 6 4096" }, "nothing reaches the game");
    LetGo(Key::MouseRight);
    CheckEvents({ "settings 4 2", "let go 2" }, "but the release of a button from before");
    Up('D');
    CheckEvents({ "settings 1 68", "up 68" }, "and each key-up");

    g_lastGuiToggleTimeMs = 0;
    Down(Key::Escape);
    Check(!g_showGui, "closed");
    CheckEvents({ "settings 0 27", "settings close" }, "Escape");
    Up(Key::Escape);
    g_lastGuiToggleTimeMs = 0;
    Down(Key::Escape);
    Check(!g_showGui, "Escape opens nothing");
}

void drawing_thread_closes_the_settings() {
    g_inputOnOtherThread = true;
    g_config.guiHotkey = { Key::Control, 'I' };
    g_config.keyRebinds.toggleHotkey = { 'G' };
    AddRebind('A', 'S');
    Publish();
    g_showGui = true;
    Down(Key::Escape);
    Check(g_showGui, "the input thread leaves them open");
    CheckEvents({ "settings 0 27" }, "but takes the key");
    RunRequestedInputActions(g_window);
    Check(!g_showGui, "closed at the next frame");
    CheckEvents({ "settings close" }, "by the thread that draws");
    RunRequestedInputActions(g_window);
    CheckEvents({}, "once");

    Up(Key::Escape);
    g_events.clear();
    g_lastGuiToggleTimeMs = 0;
    g_showGui = true;
    Down(Key::Escape);
    g_showGui = false; // The X of their window came first.
    g_events.clear();
    RunRequestedInputActions(g_window);
    CheckEvents({}, "not twice");

    Down('A');
    g_events.clear();
    Down('G');
    Check(g_config.keyRebinds.enabled, "the config stays as it is");
    CheckEvents({}, "until the next frame");
    RunRequestedInputActions(g_window);
    Check(!g_config.keyRebinds.enabled && !GetConfigSnapshot()->keyRebinds.enabled, "off");
    CheckEvents({ "made up 83/31", "save" }, "held rebinds are released");
}

void overlay_toggles() {
    g_config.imageOverlaysHotkey = { 'G' };
    g_config.borderlessHotkey = { Key::LeftSuper, 'D' };
    Publish();
    Down('G');
    Check(!g_imageOverlaysVisible, "hidden");
    Up('G');
    CheckEvents({}, "the game sees nothing");
    Down(Key::LeftSuper);
    g_events.clear();
    Down('D');
    CheckEvents({ "no menu", "borderless" }, "with the Windows key no menu opens");

    g_showGui = g_imguiWantTextInput = true;
    g_events.clear();
    Down('G');
    Check(!g_imageOverlaysVisible, "not while a text field has the focus");
}

void focused_overlay_takes_the_input() {
    g_cursorFree = true;
    Publish();
    Down('A');
    g_events.clear();
    InputEvent event = MakeEvent(InputEventType::MouseDown, Key::MouseLeft);
    event.position = { 50, 50 };
    Dispatch(event);
    Check(IsWindowOverlayFocused(), "a click focuses it");
    Check(IsMouseButtonKeptFromGame(Key::MouseLeft), "the game does not know the button");
    event.type = InputEventType::MouseUp;
    Dispatch(event);
    Down('D');
    Type('d', 'D');
    CheckEvents({ "overlay mouse 1", "overlay mouse 1", "overlay key 68" }, "mouse and keys");
    Up('A');
    CheckEvents({ "overlay key 65", "up 65" }, "a key from before is released in the game too");
    event.type = InputEventType::MouseDown;
    event.position = { 500, 50 };
    Dispatch(event);
    Check(!IsWindowOverlayFocused(), "a click beside it ends that");
    CheckEvents({ "press 1" }, "and reaches the game");
}

// --- Keys and mouse ---

void modifier_sides() {
    Check(NormalizeModifierVkFromKeyEvent(Key::Shift, 0x2A) == Key::LeftShift && NormalizeModifierVkFromKeyEvent(Key::Shift, 0x36) == Key::RightShift,
          "Shift has two scan codes");
    Check(NormalizeModifierVkFromKeyEvent(Key::Shift, 0) == Key::Shift, "unknown without one");
    Check(NormalizeModifierVkFromKeyEvent(Key::Control, 0xE01D) == Key::RightControl && NormalizeModifierVkFromKeyEvent(Key::Alt, 0x38) == Key::LeftAlt,
          "the others differ in the extended bit");
    Check(NormalizeModifierVkFromKeyEvent('A', 0x1E) == 'A', "other keys stay");
    Check(BuildSyntheticRebindOutputSourceId(Key::Shift, 0x36, false) == Key::RightShift, "a source is a side");
    Check(BuildSyntheticRebindOutputSourceId(Key::MouseLeft, 0, true) != Key::MouseLeft, "and a mouse button no key");

    KeyRebindsConfig& rebinds = g_config.keyRebinds;
    AddRebind(Key::LeftAlt, 'S');
    AddRebind(Key::RightShift, Key::RightShift);
    AddRebind('A', 'S');
    Check(FindRebindHidingModifierKey(g_config, Key::LeftAlt) == &rebinds.rebinds[0], "a replaced modifier is hidden");
    Check(!FindRebindHidingModifierKey(g_config, Key::RightShift) && !FindRebindHidingModifierKey(g_config, 'A'), "nothing else");
    rebinds.allowSystemAltTab = true;
    Check(!FindRebindHidingModifierKey(g_config, Key::LeftAlt), "Alt+Tab needs it");
}

void mouse_points_follow_the_mode() {
    ModeConfig& mode = g_config.modes.emplace_back();
    mode.id = "Thin";
    mode.width = 400;
    mode.height = 1000;
    g_modeId = "Thin";
    Publish();
    int x = 0, y = 500;
    Check(MapGamePointToWindow(g_window, x, y) && x == 600 && y == 500, "the picture stands in the middle");
    Check(MapWindowPointToGame(g_window, x, y) && x == 0 && y == 500, "and back");
    x = 100;
    Check(MapWindowPointToGame(g_window, x, y) && x == 0, "beside the picture");
    x = -1;
    Check(!MapWindowPointToGame(g_window, x, y) && x == -1, "outside of the window");
    Check(!MapGamePointToWindow(nullptr, x, y), "no window");

    int width = 0, height = 0;
    Check(GetModeSizeForRealResize("Thin", 1600, 1000, width, height) && width == 400 && height == 1000, "the size after a resize");
    Check(!GetModeSizeForRealResize("Missing", 1600, 1000, width, height), "no mode");
    mode.id = "Fullscreen";
    Publish();
    Check(GetModeSizeForRealResize("Fullscreen", 1600, 1000, width, height) && width == 1600 && height == 1000, "Fullscreen follows the window");
}

void key_repeat_timings() {
    int start = 0, repeat = 0;
    g_config.keyRepeatStartDelay = g_config.keyRepeatDelay = -1;
    Check(GetEffectiveKeyRepeatTimings(start, repeat) && start == 250 && repeat == 33, "the system's own");
    g_config.keyRepeatStartDelay = 50;
    g_config.keyRepeatDelay = 1000;
    Check(GetEffectiveKeyRepeatTimings(start, repeat) && start == 100 && repeat == 300, "within the limits");
}

struct TestCase {
    const char* name;
    void (*run)();
};
constexpr TestCase kCases[] = {
#define TEST_CASE(name) { #name, name }
    TEST_CASE(unbound_input_reaches_the_game),
    TEST_CASE(rebound_key_sends_the_other_key),
    TEST_CASE(rebind_output_kinds),
    TEST_CASE(modifier_outputs_are_counted),
    TEST_CASE(mouse_output_keeps_its_route),
    TEST_CASE(rebound_text),
    TEST_CASE(switching_rebinds_on_releases_held_keys),
    TEST_CASE(marked_keys_pass_through),
    TEST_CASE(lost_focus_releases_outputs),
    TEST_CASE(hotkey_press_repeat_and_release_stay_together),
    TEST_CASE(longest_hotkey_wins),
    TEST_CASE(release_and_hold_hotkeys),
    TEST_CASE(hotkey_through_a_rebind),
    TEST_CASE(sensitivity_hotkey),
    TEST_CASE(only_used_keys_need_their_repeats),
    TEST_CASE(settings_take_the_input),
    TEST_CASE(drawing_thread_closes_the_settings),
    TEST_CASE(overlay_toggles),
    TEST_CASE(focused_overlay_takes_the_input),
    TEST_CASE(modifier_sides),
    TEST_CASE(mouse_points_follow_the_mode),
    TEST_CASE(key_repeat_timings),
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
