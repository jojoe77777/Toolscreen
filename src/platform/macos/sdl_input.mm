#include "platform/macos/cocoa.h"

#include "common/utils.h"
#include "gui/gui.h"
#include "platform/macos/cursor_control.h"
#include "platform/macos/game_output.h"
#include "platform/macos/guard.h"
#include "platform/macos/input_dispatch.h"
#include "platform/macos/input_state.h"
#include "platform/macos/keyboard_layout.h"
#include "platform/macos/main_thread.h"
#include "platform/macos/native_event.h"
#include "platform/macos/sdl_types.h"
#include "platform/macos/symbol_hooks.h"
#include "platform/macos/tracked_window.h"
#include "platform/text.h"
#include "runtime/app_state.h"
#include "window/sdl_game_window.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

// Minecraft 26.3 and newer. Toolscreen's filter sees each event before SDL queues it: it lets the event through, changes it,
// drops it or pushes others. Main thread, except for events that mods push.
namespace platform::macos {
namespace {

template <typename Pointer> using Function = std::remove_pointer_t<Pointer>;
using FilterEventsFn = void (*)(SDL_EventFilter filter, void* userdata);

Function<sdl3::SetEventFilterFn>* s_setEventFilter;
Function<sdl3::GetEventFilterFn>* s_getEventFilter;
Function<FilterEventsFn>* s_filterEvents;
Function<sdl3::GetKeyboardStateFn>* s_getKeyboardState;
Function<sdl3::GetModStateFn>* s_getModState;
Function<sdl3::GetMouseStateFn>* s_getMouseState;
Function<sdl3::GetRelativeMouseStateFn>* s_getRelativeMouseState;
Function<sdl3::ShowCursorFn>* s_showCursor;
Function<sdl3::HideCursorFn>* s_hideCursor;
Function<sdl3::CursorVisibleFn>* s_cursorVisible;
Function<sdl3::GetKeyFromScancodeFn>* s_getKeyFromScancode;
Function<sdl3::TextInputActiveFn>* s_textInputActive;
Function<sdl3::GetWindowRelativeMouseModeFn>* s_getWindowRelativeMouseMode;
Function<sdl3::SetWindowMouseRectFn>* s_setWindowMouseRect;

struct GameFilter {
    SDL_EventFilter callback = nullptr;
    void* userdata = nullptr;
};
GameFilter s_gameFilter;
bool s_isFilterInstalled = false;
thread_local bool t_isInstalling = false;
thread_local bool t_isPushing = false;

struct Mouse {
    double x = 0.0; // Points in the window
    double y = 0.0;
    float movedX = 0.0f; // What the game got since it last asked
    float movedY = 0.0f;
    bool wasGrabbedBeforeGui = false;
    float grabX = 0.0f; // Where SDL has the mouse when the settings close
    float grabY = 0.0f;
    bool dropsMotion = false; // Toolscreen moves the cursor
};
Mouse s_mouse;
constinit std::atomic<bool> s_gameShowsCursor{ true };

SDL_Window* GetWindow() {
    const TrackedWindow tracked = GetTrackedWindow();
    return tracked.library == WindowLibrary::Sdl3 ? static_cast<SDL_Window*>(tracked.libraryWindow) : nullptr;
}

// SDL itself, not what the game asked for
bool IsReallyGrabbed() {
    SDL_Window* const window = GetWindow();
    return window && s_getWindowRelativeMouseMode && s_getWindowRelativeMouseMode(window);
}

// --- To the game ---

SDL_Keymod ToGameModifiers(SDL_Keymod modifiers) {
    struct Family {
        KeyCode key;
        SDL_Keymod left, right;
    };
    constexpr Family kFamilies[] = { { Key::Shift, SDL_KMOD_LSHIFT, SDL_KMOD_RSHIFT },
                                     { Key::Control, SDL_KMOD_LCTRL, SDL_KMOD_RCTRL },
                                     { Key::Alt, SDL_KMOD_LALT, SDL_KMOD_RALT },
                                     { Key::LeftSuper, SDL_KMOD_LGUI, SDL_KMOD_RGUI } };
    unsigned bits = modifiers;
    for (const Family& family : kFamilies) {
        const GameModifiers game = GetGameModifiers(family.key);
        if (!game.isChanged) continue;
        bits &= ~static_cast<unsigned>(family.left | family.right);
        if (game.left) bits |= family.left;
        if (game.right) bits |= family.right;
    }
    return static_cast<SDL_Keymod>(bits);
}

struct ButtonName {
    KeyCode key;
    std::uint8_t sdlButton;
};
constexpr ButtonName kButtons[] = { { Key::MouseLeft, SDL_BUTTON_LEFT },
                                    { Key::MouseRight, SDL_BUTTON_RIGHT },
                                    { Key::MouseMiddle, SDL_BUTTON_MIDDLE },
                                    { Key::MouseX1, SDL_BUTTON_X1 },
                                    { Key::MouseX2, SDL_BUTTON_X2 } };

std::uint8_t ToSdlButton(KeyCode key) {
    for (const ButtonName& button : kButtons) {
        if (button.key == key) return button.sdlButton;
    }
    return 0;
}

KeyCode FromSdlButton(int sdlButton) {
    for (const ButtonName& button : kButtons) {
        if (button.sdlButton == sdlButton) return button.key;
    }
    return Key::None;
}

SDL_MouseButtonFlags GetGameButtons(SDL_MouseButtonFlags real) {
    SDL_MouseButtonFlags buttons = real;
    for (const ButtonName& button : kButtons) {
        const SDL_MouseButtonFlags mask = SDL_BUTTON_MASK(button.sdlButton);
        buttons = IsGameMouseButtonDown(button.key) ? buttons | mask : buttons & ~mask;
    }
    return buttons;
}

// Where the game should believe a click or a turn of the wheel to be
void ToGamePoint(float& x, float& y) {
    if (IsReallyGrabbed()) return;
    double pointX = x, pointY = y;
    MapWindowPointToGameUnits(pointX, pointY);
    x = static_cast<float>(pointX);
    y = static_cast<float>(pointY);
}

void Push(SDL_Event& event) {
    if (!g_sdlApi.pushEvent) return;
    const bool wasPushing = std::exchange(t_isPushing, true);
    (void)g_sdlApi.pushEvent(&event);
    t_isPushing = wasPushing;
}

SDL_Event* GetSdlEvent(const NativeInput* native) { return native ? static_cast<SDL_Event*>(native->event) : nullptr; }

class SdlOutput final : public GameOutput {
  public:
    int GetLibraryKey(const KeyEntry& entry) const override { return entry.sdlScancode; }

    void SendKey(const GameKey& key, KeyAction action, const NativeInput* native) override {
        SDL_Event made{};
        SDL_Event* event = GetSdlEvent(native);
        if (!event) {
            event = &made;
            const SDL_Keymod base = native ? static_cast<SDL_Keymod>(native->modifiers) : s_getModState ? s_getModState() : SDL_KMOD_NONE;
            event->key.windowID = GetTrackedWindow().sdlWindowId;
            event->key.scancode = key.libraryKey > 0 ? static_cast<SDL_Scancode>(key.libraryKey) : SDL_SCANCODE_UNKNOWN;
            event->key.mod = base;
            event->key.raw = static_cast<std::uint16_t>(key.macKeyCode);
        }
        event->key.type = action == KeyAction::Release ? SDL_EVENT_KEY_UP : SDL_EVENT_KEY_DOWN;
        event->key.down = action != KeyAction::Release;
        event->key.repeat = action == KeyAction::Repeat;
        event->key.mod = ToGameModifiers(event->key.mod);
        if (event != &made) {
            native->forwarded = true;
            return;
        }
        if (s_getKeyFromScancode) event->key.key = s_getKeyFromScancode(event->key.scancode, event->key.mod, true);
        Push(*event);
    }

    void SendText(char32_t text, const NativeInput* native) override {
        // A key event comes here too, with the control character of Enter or Escape. It must not go on because of that.
        if (const SDL_Event* const event = GetSdlEvent(native); event && event->type == SDL_EVENT_TEXT_INPUT) {
            native->forwarded = true;
            return;
        }
        // As in SDL: no control characters, and only while the game waits for text.
        SDL_Window* const window = GetWindow();
        if (text < 0x20 || text == 0x7F || !s_textInputActive || !s_textInputActive(window)) return;
        // SDL queues the key only after the filter, and the text comes after its key.
        if (m_press && m_press->forwarded) {
            SDL_Event key = *GetSdlEvent(m_press);
            m_press->forwarded = false;
            Push(key);
        }
        // SDL keeps the pointer until the game has read the event.
        static std::array<std::array<char, 8>, 256> s_texts;
        static std::size_t s_next = 0;
        const std::string utf8 = WideToUtf8(std::wstring(1, static_cast<wchar_t>(text)));
        std::array<char, 8>& buffer = s_texts[s_next++ % s_texts.size()];
        if (utf8.empty() || utf8.size() >= buffer.size()) return;
        std::memcpy(buffer.data(), utf8.c_str(), utf8.size() + 1);

        SDL_Event event{};
        event.text.type = SDL_EVENT_TEXT_INPUT;
        event.text.windowID = GetTrackedWindow().sdlWindowId;
        event.text.text = buffer.data();
        Push(event);
    }

    void SendMouseButton(KeyCode button, bool down, const NativeInput* native) override {
        SDL_Event made{};
        SDL_Event* event = GetSdlEvent(native);
        if (!event) {
            event = &made;
            event->button.windowID = GetTrackedWindow().sdlWindowId;
            event->button.button = ToSdlButton(button);
            event->button.clicks = 1;
            event->button.x = static_cast<float>(s_mouse.x);
            event->button.y = static_cast<float>(s_mouse.y);
        }
        event->button.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
        event->button.down = down;
        ToGamePoint(event->button.x, event->button.y);
        if (event == &made) {
            Push(*event);
        } else {
            native->forwarded = true;
        }
    }

    void SendMousePosition(double x, double y, const NativeInput* native) override {
        SDL_Event* const event = GetSdlEvent(native);
        if (!event) return; // Only the player moves the mouse.
        SDL_MouseMotionEvent& motion = event->motion;
        // A mode that is smaller than its picture makes the way shorter too.
        if (x != native->x || y != native->y) {
            motion.xrel = static_cast<float>(x - m_lastX);
            motion.yrel = static_cast<float>(y - m_lastY);
        }
        SetLastPosition(x, y);
        motion.x = static_cast<float>(x);
        motion.y = static_cast<float>(y);
        motion.state = GetGameButtons(motion.state);
        s_mouse.movedX += motion.xrel;
        s_mouse.movedY += motion.yrel;
        native->forwarded = true;
    }

    void SendScroll(double x, double y, const NativeInput* native) override {
        SDL_Event made{};
        SDL_Event* event = GetSdlEvent(native);
        if (!event) {
            event = &made;
            event->wheel.type = SDL_EVENT_MOUSE_WHEEL;
            event->wheel.windowID = GetTrackedWindow().sdlWindowId;
            event->wheel.x = static_cast<float>(x);
            event->wheel.y = static_cast<float>(y);
            event->wheel.integer_x = static_cast<std::int32_t>(x);
            event->wheel.integer_y = static_cast<std::int32_t>(y);
            event->wheel.direction = SDL_MOUSEWHEEL_NORMAL;
            event->wheel.mouse_x = static_cast<float>(s_mouse.x);
            event->wheel.mouse_y = static_cast<float>(s_mouse.y);
        }
        ToGamePoint(event->wheel.mouse_x, event->wheel.mouse_y);
        if (event == &made) {
            Push(*event);
        } else {
            native->forwarded = true;
        }
    }

    void BeginKeyPress(const NativeInput& native, std::u32string_view) override { m_press = &native; }
    void EndKeyPress() override { m_press = nullptr; }

    void SetLastPosition(double x, double y) {
        m_lastX = x;
        m_lastY = y;
    }

  private:
    double m_lastX = 0.0;
    double m_lastY = 0.0;
    const NativeInput* m_press = nullptr;
};
constinit SdlOutput s_output;

// --- From SDL ---

NativeInput MakeNative(SDL_Event& event) {
    NativeInput native;
    native.x = s_mouse.x;
    native.y = s_mouse.y;
    SetPixelPosition(native);
    native.event = &event;
    return native;
}

bool HandleKey(SDL_Event& event) {
    const SDL_KeyboardEvent& key = event.key;
    // SDL lets go of all keys first and reports the lost focus after that.
    if (!key.down && !ToNSWindow(GetTrackedWindow().window).keyWindow) HandleFocusChange(false);

    NativeInput native = MakeNative(event);
    native.libraryKey = key.scancode;
    native.macKeyCode = key.raw;
    native.modifiers = key.mod;
    if (key.scancode == SDL_SCANCODE_CAPSLOCK) SetCapsLockOn((key.mod & SDL_KMOD_CAPS) != 0);
    if (key.down && !key.repeat) RefreshKeyboardLayout();
    const KeyEntry* const entry = FindKeyBySdlScancode(key.scancode);
    if (key.down) {
        HandleKeyPress(entry, key.repeat || IsSystemRepeat(), native);
    } else {
        HandleKeyRelease(entry, native);
    }
    return native.forwarded;
}

bool HandleTextInput(SDL_Event& event) {
    const std::wstring text = Utf8ToWide(event.text.text ? event.text.text : "");
    NativeInput native = MakeNative(event);
    native.modifiers = s_getModState ? s_getModState() : SDL_KMOD_NONE;
    // An input method types several characters at once. A rebind or the settings can take some of them.
    if (text.size() != 1) native.event = nullptr;
    for (const wchar_t character : text) HandleText(static_cast<char32_t>(character), native);
    return native.forwarded;
}

bool HandleMotion(SDL_Event& event) {
    float x, y;
    if (TryGetSdlTranslatedMousePoint(x, y)) { // The game placed the mouse, and Toolscreen put it elsewhere.
        s_mouse.x = event.motion.x;
        s_mouse.y = event.motion.y;
        ApplyTranslatedSdlMousePoint(&event);
        s_output.SetLastPosition(event.motion.x, event.motion.y);
        SetGameCursor({ GetGameCursor().mode, event.motion.x, event.motion.y });
        return !g_showGui.load(std::memory_order_acquire);
    }
    if (s_mouse.dropsMotion) {
        s_mouse.x = event.motion.x;
        s_mouse.y = event.motion.y;
        return false;
    }
    if (IsReallyGrabbed()) {
        if (g_showGui.load(std::memory_order_acquire)) return false;
        if (AreInputFeaturesReady()) ApplySensitivityToSdlMotion(&event);
        event.motion.state = GetGameButtons(event.motion.state);
        s_mouse.movedX += event.motion.xrel;
        s_mouse.movedY += event.motion.yrel;
        return true;
    }
    s_mouse.x = event.motion.x;
    s_mouse.y = event.motion.y;
    const NativeInput native = MakeNative(event);
    HandleMouseMove(native);
    return native.forwarded;
}

bool HandleButton(SDL_Event& event) {
    const KeyCode button = FromSdlButton(event.button.button);
    if (button == Key::None) return !event.button.down || !g_showGui.load(std::memory_order_acquire);
    if (!IsReallyGrabbed()) {
        s_mouse.x = event.button.x;
        s_mouse.y = event.button.y;
    }
    const NativeInput native = MakeNative(event);
    HandleMouseButton(button, event.button.down, native);
    return native.forwarded;
}

bool HandleWheel(SDL_Event& event) {
    NativeInput native = MakeNative(event);
    native.scrollX = event.wheel.x;
    native.scrollY = event.wheel.y;
    HandleScroll(native, GetScrollSource(NSApp.currentEvent));
    return native.forwarded;
}

bool HandleFocus(const SDL_WindowEvent& event, const TrackedWindow& tracked) {
    const bool focused = event.type == SDL_EVENT_WINDOW_FOCUS_GAINED;
    if (event.windowID != tracked.sdlWindowId) return true; // The next pump reads it.
    PublishWindowFocus(tracked.libraryWindow, focused);
    HandleFocusChange(focused);
    return true;
}

// The game's window, or a key while no window has the focus
bool IsGameEvent(const SDL_Event& event, const TrackedWindow& tracked) {
    static_assert(offsetof(SDL_KeyboardEvent, windowID) == offsetof(SDL_MouseMotionEvent, windowID) &&
                  offsetof(SDL_KeyboardEvent, windowID) == offsetof(SDL_TextInputEvent, windowID) &&
                  offsetof(SDL_KeyboardEvent, windowID) == offsetof(SDL_MouseWheelEvent, windowID));
    if (tracked.library != WindowLibrary::Sdl3 || tracked.sdlWindowId == 0) return false;
    const SDL_WindowID window = event.key.windowID;
    return window == tracked.sdlWindowId || (window == 0 && event.type == SDL_EVENT_KEY_UP);
}

// Returns whether the event, as it is now, goes into SDL's queue.
bool HandleSdlEvent(SDL_Event& event) {
    const TrackedWindow tracked = GetTrackedWindow();
    if (event.type >= SDL_EVENT_DISPLAY_ORIENTATION && event.type <= SDL_EVENT_WINDOW_HDR_STATE_CHANGED) {
        if (event.type == SDL_EVENT_WINDOW_FOCUS_GAINED || event.type == SDL_EVENT_WINDOW_FOCUS_LOST) return HandleFocus(event.window, tracked);
        if (!IsPushingSdlGameWindowResize()) HandleSdlWindowEvent(event);
        return true;
    }
    if (event.type < SDL_EVENT_KEY_DOWN || event.type > SDL_EVENT_MOUSE_WHEEL || !IsGameEvent(event, tracked)) return true;
    switch (event.type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP: return HandleKey(event);
    case SDL_EVENT_TEXT_INPUT: return HandleTextInput(event);
    case SDL_EVENT_MOUSE_MOTION: return HandleMotion(event);
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP: return HandleButton(event);
    case SDL_EVENT_MOUSE_WHEEL: return HandleWheel(event);
    default: return !g_showGui.load(std::memory_order_acquire) || !ShouldBlockSdlEventWhileGuiOpen(event.type);
    }
}

bool EventFilter(void*, SDL_Event* event) {
    if (!event || t_isInstalling) return true;
    bool isAccepted = true;
    // Mods can push events on any thread. Those and Toolscreen's own go through as they are.
    if (!t_isPushing) {
        @autoreleasepool {
            if (IsMainThread()) {
                RunNoThrowObjC("the event filter", [&] { isAccepted = HandleSdlEvent(*event); });
            } else if (event->type < SDL_EVENT_KEY_DOWN && !IsPushingSdlGameWindowResize()) {
                HandleSdlWindowEvent(*event);
            }
        }
    }
    if (!isAccepted) return false;
    const GameFilter game = s_gameFilter;
    return !game.callback || game.callback(game.userdata, event);
}

// --- Functions that the game calls ---

// SDL forgets the filter when the game shuts it down.
bool IsFilterInstalled() {
    SDL_EventFilter current = nullptr;
    void* userdata = nullptr;
    return s_isFilterInstalled && s_getEventFilter(&current, &userdata) && current == &EventFilter;
}

void SetEventFilterWrapper(SDL_EventFilter filter, void* userdata) {
    if (!IsFilterInstalled()) return s_setEventFilter(filter, userdata);
    s_gameFilter = { filter, userdata };
    if (filter && s_filterEvents) s_filterEvents(filter, userdata); // SDL does this for a new filter too.
}

bool GetEventFilterWrapper(SDL_EventFilter* filter, void** userdata) {
    if (!IsFilterInstalled()) return s_getEventFilter(filter, userdata);
    if (filter) *filter = s_gameFilter.callback;
    if (userdata) *userdata = s_gameFilter.userdata;
    return s_gameFilter.callback != nullptr;
}

// The game can keep the pointer from before its window, so it gets this one from the start.
const bool* GetKeyboardStateWrapper(int* count) {
    if (!s_setEventFilter || !s_getEventFilter) return s_getKeyboardState(count);
    if (count) *count = kGameKeyCount;
    return GetGameKeys();
}

SDL_Keymod GetModStateWrapper() {
    const SDL_Keymod modifiers = s_getModState();
    return GetWindow() ? ToGameModifiers(modifiers) : modifiers;
}

SDL_MouseButtonFlags GetMouseStateWrapper(float* x, float* y) {
    float realX = 0.0f, realY = 0.0f;
    SDL_MouseButtonFlags buttons = s_getMouseState(&realX, &realY);
    if (s_isFilterInstalled && GetWindow()) {
        buttons = GetGameButtons(buttons);
        if (g_showGui.load(std::memory_order_acquire)) {
            const GameCursor cursor = GetGameCursor();
            realX = static_cast<float>(cursor.x);
            realY = static_cast<float>(cursor.y);
        } else if (!TryGetSdlTranslatedMousePoint(realX, realY)) {
            ToGamePoint(realX, realY);
        }
    }
    if (x) *x = realX;
    if (y) *y = realY;
    return buttons;
}

SDL_MouseButtonFlags GetRelativeMouseStateWrapper(float* x, float* y) {
    const SDL_MouseButtonFlags buttons = s_getRelativeMouseState(x, y);
    if (!s_isFilterInstalled) return buttons;
    const float movedX = std::exchange(s_mouse.movedX, 0.0f);
    const float movedY = std::exchange(s_mouse.movedY, 0.0f);
    if (x) *x = movedX;
    if (y) *y = movedY;
    return GetGameButtons(buttons);
}

// Minecraft 26.4 hides the cursor in some of its screens. The settings need it.
bool ShowCursorWrapper() {
    s_gameShowsCursor = true;
    return g_showGui.load(std::memory_order_acquire) || s_showCursor();
}

bool HideCursorWrapper() {
    s_gameShowsCursor = false;
    return g_showGui.load(std::memory_order_acquire) || s_hideCursor();
}

bool CursorVisibleWrapper() { return g_showGui.load(std::memory_order_acquire) ? s_gameShowsCursor.load() : s_cursorVisible(); }

const SymbolHook kHooks[] = {
    WrapSymbol("SDL_SetEventFilter", SetEventFilterWrapper, s_setEventFilter),
    WrapSymbol("SDL_GetEventFilter", GetEventFilterWrapper, s_getEventFilter),
    WrapSymbol("SDL_GetKeyboardState", GetKeyboardStateWrapper, s_getKeyboardState),
    WrapSymbol("SDL_GetModState", GetModStateWrapper, s_getModState),
    WrapSymbol("SDL_GetMouseState", GetMouseStateWrapper, s_getMouseState),
    WrapSymbol("SDL_GetRelativeMouseState", GetRelativeMouseStateWrapper, s_getRelativeMouseState),
    WrapSymbol("SDL_ShowCursor", ShowCursorWrapper, s_showCursor),
    WrapSymbol("SDL_HideCursor", HideCursorWrapper, s_hideCursor),
    WrapSymbol("SDL_CursorVisible", CursorVisibleWrapper, s_cursorVisible),
    ImportSymbol("SDL_FilterEvents", s_filterEvents),
    ImportSymbol("SDL_GetKeyFromScancode", s_getKeyFromScancode),
    ImportSymbol("SDL_TextInputActive", s_textInputActive),
    ImportSymbol("SDL_GetWindowRelativeMouseMode", s_getWindowRelativeMouseMode),
    ImportSymbol("SDL_SetWindowMouseRect", s_setWindowMouseRect),
};
const SymbolHookGroup kHookGroup(HookLibrary::Sdl3, kHooks);

class DropMotionScope {
  public:
    DropMotionScope() { s_mouse.dropsMotion = true; }
    ~DropMotionScope() { s_mouse.dropsMotion = false; }
    DropMotionScope(const DropMotionScope&) = delete;
    DropMotionScope& operator=(const DropMotionScope&) = delete;
};

} // namespace

void InstallSdlInput(const TrackedWindow&) {
    if (!s_setEventFilter || !s_getEventFilter) {
        Log("[INPUT] ERROR: SDL has no event filter. Hotkeys and rebinds do not work.");
        return;
    }
    GameFilter current;
    (void)s_getEventFilter(&current.callback, &current.userdata);
    if (current.callback == &EventFilter) return;
    s_gameFilter = current;
    t_isInstalling = true; // SDL shows the filter everything that is queued already.
    s_setEventFilter(&EventFilter, nullptr);
    t_isInstalling = false;
    s_isFilterInstalled = true;
    RefreshKeyboardLayout();
}

void TrackSdlInput(const TrackedWindow&) {
    SetGameOutput(&s_output);
    s_mouse = {};
    if (s_getMouseState) {
        float x = 0.0f, y = 0.0f;
        (void)s_getMouseState(&x, &y);
        s_mouse.x = x;
        s_mouse.y = y;
    }
    s_output.SetLastPosition(s_mouse.x, s_mouse.y);
    s_gameShowsCursor = !s_cursorVisible || s_cursorVisible();
    const GameCursorMode mode = IsReallyGrabbed()         ? GameCursorMode::Grabbed
                                : s_gameShowsCursor.load() ? GameCursorMode::Normal
                                                          : GameCursorMode::Hidden;
    SetGameCursor({ mode, s_mouse.x, s_mouse.y });
}

bool IsSdlCursorShown() { return !g_nativeCursorGrabbed.load(std::memory_order_acquire) && s_gameShowsCursor; }

void SetSdlCursorConfined(void* libraryWindow, bool confined) {
    if (!s_setWindowMouseRect) return;
    int width = 0, height = 0;
    if (g_sdlApi.getWindowSize) (void)g_sdlApi.getWindowSize(libraryWindow, &width, &height);
    const SDL_Rect rect{ 0, 0, width, height };
    (void)s_setWindowMouseRect(static_cast<SDL_Window*>(libraryWindow), confined && width > 0 && height > 0 ? &rect : nullptr);
}

void ShowSdlCursorForGui() {
    SDL_Window* const window = GetWindow();
    if (!window) return;
    const DropMotionScope scope;
    const bool isGrabbed = IsReallyGrabbed();
    s_mouse.wasGrabbedBeforeGui = false;
    if (isGrabbed && g_sdlApi.setWindowRelativeMouseMode) {
        if (s_getMouseState) (void)s_getMouseState(&s_mouse.grabX, &s_mouse.grabY);
        (void)g_sdlApi.setWindowRelativeMouseMode(window, false);
        // SDL shows the cursor where its own count of the camera movement ended, often in a corner.
        double x, y;
        if (g_sdlApi.warpMouseInWindow && GetGameCenter(x, y)) {
            g_sdlApi.warpMouseInWindow(window, static_cast<float>(x), static_cast<float>(y));
        }
    }
    s_mouse.wasGrabbedBeforeGui = isGrabbed; // From here on KeepSdlWarpForGrab takes every warp.
    if (s_cursorVisible && s_showCursor && !s_cursorVisible()) (void)s_showCursor();
}

bool KeepSdlWarpForGrab(void* libraryWindow, float x, float y) {
    // The game can also ask for the grab while they are open, for example when its world is ready.
    const bool isGrabAsked = g_showGui.load(std::memory_order_acquire) && g_deferredGuiSdlRelativeMouseMode.load(std::memory_order_acquire) == 1;
    if ((!s_mouse.wasGrabbedBeforeGui && !isGrabAsked) || libraryWindow != GetWindow()) return false;
    s_mouse.grabX = x;
    s_mouse.grabY = y;
    float gameX, gameY;
    if (TryGetSdlTranslatedMousePoint(gameX, gameY)) SetGameCursor({ GetGameCursor().mode, gameX, gameY });
    return true;
}

void RestoreSdlCursorAfterGui() {
    SDL_Window* const window = GetWindow();
    if (!window) return;
    if (!s_gameShowsCursor && s_hideCursor) (void)s_hideCursor();

    const int asked = g_deferredGuiSdlRelativeMouseMode.load(std::memory_order_acquire);
    const bool wasGrabbed = std::exchange(s_mouse.wasGrabbedBeforeGui, false);
    if (!wasGrabbed || asked == 0) return ApplyDeferredSdlRelativeMouseMode();
    // The game never noticed. SDL counts from where the cursor is, so it goes back first.
    const DropMotionScope scope;
    if (g_sdlApi.warpMouseInWindow) g_sdlApi.warpMouseInWindow(window, s_mouse.grabX, s_mouse.grabY);
    if (asked != kDeferredGuiSdlRelativeMouseModeNone) return ApplyDeferredSdlRelativeMouseMode();
    if (g_sdlApi.setWindowRelativeMouseMode) (void)g_sdlApi.setWindowRelativeMouseMode(window, true);
}

} // namespace platform::macos
