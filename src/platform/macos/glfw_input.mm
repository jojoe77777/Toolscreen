#include "platform/macos/cocoa.h"

#include "gui/gui.h"
#include "input/mouse_sensitivity.h"
#include "platform/macos/cursor_control.h"
#include "platform/macos/game_output.h"
#include "platform/macos/glfw_types.h"
#include "platform/macos/guard.h"
#include "platform/macos/input_dispatch.h"
#include "platform/macos/input_state.h"
#include "platform/macos/keyboard_layout.h"
#include "platform/macos/native_event.h"
#include "platform/macos/symbol_hooks.h"
#include "platform/macos/tracked_window.h"
#include "runtime/app_state.h"

#include <cmath>
#include <utility>

// Minecraft 1.13 to 26.2. GLFW has Toolscreen's callbacks, and the game's own ones are in GlfwGameCallbacks. Main thread.
namespace platform::macos {
namespace {

glfw::SetKeyCallbackFn s_setKeyCallback;
glfw::SetCharCallbackFn s_setCharCallback;
glfw::SetCharModsCallbackFn s_setCharModsCallback;
glfw::SetMouseButtonCallbackFn s_setMouseButtonCallback;
glfw::SetCursorPosCallbackFn s_setCursorPosCallback;
glfw::SetScrollCallbackFn s_setScrollCallback;
glfw::SetWindowFocusCallbackFn s_setWindowFocusCallback;
glfw::GetInputModeFn s_getInputMode;
glfw::SetInputModeFn s_setInputMode;
glfw::GetKeyFn s_getKey;
glfw::GetMouseButtonFn s_getMouseButton;
glfw::GetCursorPosFn s_getCursorPos;
glfw::SetCursorPosFn s_setCursorPos;

constexpr int kCapsLockKeyCode = 0x39;

struct Mouse {
    double x = 0.0; // The last position that GLFW reported. While it holds the cursor this has no limits.
    double y = 0.0;
    bool isGrabbed = false; // GLFW itself, not what the game asked for
    bool wasGrabbedBeforeGui = false;
};
Mouse s_mouse;
int s_lastModifiers = 0;

GLFWwindow* GetWindow() {
    const TrackedWindow tracked = GetTrackedWindow();
    return tracked.library == WindowLibrary::Glfw ? static_cast<GLFWwindow*>(tracked.libraryWindow) : nullptr;
}

// The callback of the game, copied, since the game can destroy the window while it runs.
template <typename Function> Function GetGameCallback(GLFWwindow* window, Function GlfwGameCallbacks::*member) {
    const GlfwGameCallbacks* const callbacks = FindGlfwGameCallbacks(window);
    return callbacks ? callbacks->*member : nullptr;
}

template <typename Function, typename... Arguments>
void CallGame(GLFWwindow* window, Function GlfwGameCallbacks::*member, Arguments... arguments) {
    if (const Function callback = GetGameCallback(window, member)) callback(window, arguments...);
}

// --- To the game ---

int GetGameModifierBits(const NativeInput* native) {
    int bits = native ? static_cast<int>(native->modifiers) : s_lastModifiers;
    constexpr std::pair<KeyCode, int> kFamilies[] = {
        { Key::Shift, GLFW_MOD_SHIFT }, { Key::Control, GLFW_MOD_CONTROL }, { Key::Alt, GLFW_MOD_ALT }, { Key::LeftSuper, GLFW_MOD_SUPER }
    };
    for (const auto& [family, bit] : kFamilies) {
        const GameModifiers modifiers = GetGameModifiers(family);
        if (modifiers.isChanged) bits = modifiers.Either() ? bits | bit : bits & ~bit;
    }
    return bits;
}

int ToGlfwButton(KeyCode button) {
    switch (button) {
    case Key::MouseLeft: return GLFW_MOUSE_BUTTON_LEFT;
    case Key::MouseRight: return GLFW_MOUSE_BUTTON_RIGHT;
    case Key::MouseMiddle: return GLFW_MOUSE_BUTTON_MIDDLE;
    case Key::MouseX1: return GLFW_MOUSE_BUTTON_4;
    case Key::MouseX2: return GLFW_MOUSE_BUTTON_5;
    default: return -1;
    }
}

KeyCode FromGlfwButton(int button) {
    constexpr KeyCode kButtons[] = { Key::MouseLeft, Key::MouseRight, Key::MouseMiddle, Key::MouseX1, Key::MouseX2 };
    return button >= 0 && button < static_cast<int>(std::size(kButtons)) ? kButtons[button] : Key::None;
}

class GlfwOutput final : public GameOutput {
  public:
    int GetLibraryKey(const KeyEntry& entry) const override { return entry.glfwKey; }

    void SendKey(const GameKey& key, KeyAction action, const NativeInput* native) override {
        const int glfwAction = action == KeyAction::Release ? GLFW_RELEASE : action == KeyAction::Press ? GLFW_PRESS : GLFW_REPEAT;
        CallGame(GetWindow(), &GlfwGameCallbacks::key, key.libraryKey, key.macKeyCode, glfwAction, GetGameModifierBits(native));
    }

    void SendText(char32_t text, const NativeInput* native) override {
        if (text < 32 || (text > 126 && text < 160)) return; // As in GLFW
        GLFWwindow* const window = GetWindow();
        const int modifiers = GetGameModifierBits(native);
        CallGame(window, &GlfwGameCallbacks::charMods, static_cast<unsigned int>(text), modifiers);
        if ((modifiers & GLFW_MOD_SUPER) == 0) CallGame(window, &GlfwGameCallbacks::character, static_cast<unsigned int>(text));
    }

    void SendMouseButton(KeyCode button, bool down, const NativeInput* native) override {
        CallGame(GetWindow(), &GlfwGameCallbacks::mouseButton, ToGlfwButton(button), down ? GLFW_PRESS : GLFW_RELEASE, GetGameModifierBits(native));
    }

    void SendMousePosition(double x, double y, const NativeInput*) override { CallGame(GetWindow(), &GlfwGameCallbacks::cursorPos, x, y); }

    void SendScroll(double x, double y, const NativeInput*) override { CallGame(GetWindow(), &GlfwGameCallbacks::scroll, x, y); }
};
constinit GlfwOutput s_output;

// --- From GLFW ---

NativeInput MakeNative(int modifiers) {
    s_lastModifiers = modifiers;
    NativeInput native;
    native.modifiers = static_cast<std::uint32_t>(modifiers);
    if (s_mouse.isGrabbed) {
        (void)GetGameCenter(native.x, native.y);
    } else {
        native.x = s_mouse.x;
        native.y = s_mouse.y;
    }
    SetPixelPosition(native);
    return native;
}

void OnKey(GLFWwindow* window, int key, int macKeyCode, int action, int modifiers) {
    if (!IsTrackedWindow(window)) return CallGame(window, &GlfwGameCallbacks::key, key, macKeyCode, action, modifiers);
    RunNoThrowObjC("the key callback", [&] {
        NativeInput native = MakeNative(modifiers);
        native.libraryKey = key;
        native.macKeyCode = macKeyCode;
        if (key == GLFW_KEY_CAPS_LOCK || macKeyCode == kNoMacKeyCode) {
            // GLFW reports the light: a press when it goes on and a release when it goes off, without a key on recent systems.
            NSEvent* const event = NSApp.currentEvent;
            const bool isOn = event.type == NSEventTypeFlagsChanged ? (event.modifierFlags & NSEventModifierFlagCapsLock) != 0 : ReadCapsLock();
            native.libraryKey = GLFW_KEY_CAPS_LOCK;
            native.macKeyCode = kCapsLockKeyCode;
            return HandleCapsLock(isOn, native);
        }
        if (action == GLFW_PRESS) RefreshKeyboardLayout();
        const KeyEntry* const entry = FindKeyByMacKeyCode(CorrectIsoKeyCode(macKeyCode, IsIsoKeyboard()));
        if (action == GLFW_RELEASE) {
            HandleKeyRelease(entry, native);
        } else {
            HandleKeyPress(entry, action == GLFW_REPEAT || IsSystemRepeat(), native);
        }
    });
}

// GLFW calls the other text callback right after this one, for the same character. So this one stands for both.
void OnCharMods(GLFWwindow* window, unsigned int codePoint, int modifiers) {
    if (!IsTrackedWindow(window)) {
        CallGame(window, &GlfwGameCallbacks::charMods, codePoint, modifiers);
        if ((modifiers & GLFW_MOD_SUPER) == 0) CallGame(window, &GlfwGameCallbacks::character, codePoint);
        return;
    }
    RunNoThrowObjC("the text callback", [&] { HandleText(codePoint, MakeNative(modifiers)); });
}

void OnMouseButton(GLFWwindow* window, int button, int action, int modifiers) {
    const KeyCode key = FromGlfwButton(button);
    if (key == Key::None || !IsTrackedWindow(window)) return CallGame(window, &GlfwGameCallbacks::mouseButton, button, action, modifiers);
    RunNoThrowObjC("the mouse button callback", [&] { HandleMouseButton(key, action == GLFW_PRESS, MakeNative(modifiers)); });
}

void OnCursorPos(GLFWwindow* window, double x, double y) {
    if (!IsTrackedWindow(window)) return CallGame(window, &GlfwGameCallbacks::cursorPos, x, y);
    RunNoThrowObjC("the cursor callback", [&] {
        const double lastX = std::exchange(s_mouse.x, x);
        const double lastY = std::exchange(s_mouse.y, y);
        if (!s_mouse.isGrabbed) return HandleMouseMove(MakeNative(s_lastModifiers));

        float sensitivityX = 1.0f, sensitivityY = 1.0f;
        if (AreInputFeaturesReady()) ResolveMouseSensitivity(sensitivityX, sensitivityY);
        GameCursor cursor = GetGameCursor();
        cursor.x += (x - lastX) * sensitivityX;
        cursor.y += (y - lastY) * sensitivityY;
        SetGameCursor(cursor);
        CallGame(window, &GlfwGameCallbacks::cursorPos, cursor.x, cursor.y);
    });
}

void OnScroll(GLFWwindow* window, double x, double y) {
    if (!IsTrackedWindow(window)) return CallGame(window, &GlfwGameCallbacks::scroll, x, y);
    RunNoThrowObjC("the scroll callback", [&] {
        NativeInput native = MakeNative(s_lastModifiers);
        native.scrollX = x;
        native.scrollY = y;
        HandleScroll(native, GetScrollSource(NSApp.currentEvent));
    });
}

void OnWindowFocus(GLFWwindow* window, int focused) {
    PublishWindowFocus(window, focused == GLFW_TRUE);
    // The releases of all held keys follow after this callback.
    if (IsTrackedWindow(window)) HandleFocusChange(focused == GLFW_TRUE);
    CallGame(window, &GlfwGameCallbacks::windowFocus, focused);
}

// --- Callback setters of the game ---

template <typename Function>
Function SetGameCallback(GLFWwindow* window, Function GlfwGameCallbacks::*member, Function callback,
                         Function (*real)(GLFWwindow* window, Function callback)) {
    GlfwGameCallbacks* const callbacks = FindGlfwGameCallbacks(window);
    return callbacks ? std::exchange(callbacks->*member, callback) : real(window, callback);
}

GLFWkeyfun SetKeyCallbackWrapper(GLFWwindow* window, GLFWkeyfun callback) {
    return SetGameCallback(window, &GlfwGameCallbacks::key, callback, s_setKeyCallback);
}
GLFWcharfun SetCharCallbackWrapper(GLFWwindow* window, GLFWcharfun callback) {
    return SetGameCallback(window, &GlfwGameCallbacks::character, callback, s_setCharCallback);
}
GLFWcharmodsfun SetCharModsCallbackWrapper(GLFWwindow* window, GLFWcharmodsfun callback) {
    return SetGameCallback(window, &GlfwGameCallbacks::charMods, callback, s_setCharModsCallback);
}
GLFWmousebuttonfun SetMouseButtonCallbackWrapper(GLFWwindow* window, GLFWmousebuttonfun callback) {
    return SetGameCallback(window, &GlfwGameCallbacks::mouseButton, callback, s_setMouseButtonCallback);
}
GLFWcursorposfun SetCursorPosCallbackWrapper(GLFWwindow* window, GLFWcursorposfun callback) {
    return SetGameCallback(window, &GlfwGameCallbacks::cursorPos, callback, s_setCursorPosCallback);
}
GLFWscrollfun SetScrollCallbackWrapper(GLFWwindow* window, GLFWscrollfun callback) {
    return SetGameCallback(window, &GlfwGameCallbacks::scroll, callback, s_setScrollCallback);
}
GLFWwindowfocusfun SetWindowFocusCallbackWrapper(GLFWwindow* window, GLFWwindowfocusfun callback) {
    return SetGameCallback(window, &GlfwGameCallbacks::windowFocus, callback, s_setWindowFocusCallback);
}

// --- Cursor ---

GameCursorMode ToGameCursorMode(int value) {
    return value == GLFW_CURSOR_DISABLED ? GameCursorMode::Grabbed : value == GLFW_CURSOR_HIDDEN ? GameCursorMode::Hidden : GameCursorMode::Normal;
}

int ToGlfwCursorMode(GameCursorMode mode) {
    return mode == GameCursorMode::Grabbed ? GLFW_CURSOR_DISABLED : mode == GameCursorMode::Hidden ? GLFW_CURSOR_HIDDEN : GLFW_CURSOR_NORMAL;
}

void MoveCursorToGameCenter(GLFWwindow* window) {
    double centerX, centerY, x, y;
    if (!GetGameCenter(centerX, centerY)) return;
    s_getCursorPos(window, &x, &y);
    // The game usually has just put it there. GLFW adds up what each move contributes to the next event.
    if (std::abs(x - centerX) > 1.0 || std::abs(y - centerY) > 1.0) s_setCursorPos(window, centerX, centerY);
}

// GLFW puts the cursor back to where it was at the grab when the game lets go of it. That has to be the centre of the game.
void ApplyCursorMode(GLFWwindow* window, GameCursorMode mode) {
    if (mode == GameCursorMode::Grabbed && !s_mouse.isGrabbed && AreInputFeaturesReady()) MoveCursorToGameCenter(window);
    s_setInputMode(window, GLFW_CURSOR, ToGlfwCursorMode(mode));
    s_mouse.isGrabbed = mode == GameCursorMode::Grabbed;
    s_getCursorPos(window, &s_mouse.x, &s_mouse.y); // Differences count from here, so that the camera does not jump.
}

void SetInputModeWrapper(GLFWwindow* window, int mode, int value) {
    const bool isKnown = value == GLFW_CURSOR_NORMAL || value == GLFW_CURSOR_HIDDEN || value == GLFW_CURSOR_DISABLED;
    if (mode != GLFW_CURSOR || !isKnown || !IsTrackedWindow(window)) return s_setInputMode(window, mode, value);
    RunNoThrowObjC("the cursor mode", [&] {
        GameCursor cursor = GetGameCursor();
        cursor.mode = ToGameCursorMode(value);
        SetGameCursor(cursor);
        g_nativeCursorGrabbed.store(cursor.mode == GameCursorMode::Grabbed, std::memory_order_release);
        if (g_showGui.load(std::memory_order_acquire)) { // RestoreGlfwCursorAfterGui applies it.
            UpdateGuiCursorRestoreState(cursor.mode == GameCursorMode::Normal);
        } else {
            ApplyCursorMode(window, cursor.mode);
        }
    });
}

int GetInputModeWrapper(GLFWwindow* window, int mode) {
    if (mode != GLFW_CURSOR || !IsTrackedWindow(window)) return s_getInputMode(window, mode);
    return ToGlfwCursorMode(GetGameCursor().mode);
}

void GetCursorPosWrapper(GLFWwindow* window, double* x, double* y) {
    if (!IsTrackedWindow(window)) return s_getCursorPos(window, x, y);
    GameCursor cursor = GetGameCursor();
    if (cursor.mode != GameCursorMode::Grabbed && !g_showGui.load(std::memory_order_acquire)) {
        s_getCursorPos(window, &cursor.x, &cursor.y);
        MapWindowPointToGameUnits(cursor.x, cursor.y);
    }
    if (x) *x = cursor.x;
    if (y) *y = cursor.y;
}

void SetCursorPosWrapper(GLFWwindow* window, double x, double y) {
    if (!IsTrackedWindow(window)) return s_setCursorPos(window, x, y);
    GameCursor cursor = GetGameCursor();
    cursor.x = x;
    cursor.y = y;
    SetGameCursor(cursor);
    // The settings need the cursor where the player has it. A grabbed one has no place.
    if (cursor.mode == GameCursorMode::Grabbed || g_showGui.load(std::memory_order_acquire)) return;
    MapGameUnitsToWindowPoint(x, y);
    s_setCursorPos(window, x, y);
}

// --- State getters ---

int GetKeyWrapper(GLFWwindow* window, int key) {
    if (key < GLFW_KEY_SPACE || key > GLFW_KEY_LAST || !IsTrackedWindow(window)) return s_getKey(window, key);
    return IsGameKeyDown(key) ? GLFW_PRESS : GLFW_RELEASE;
}

int GetMouseButtonWrapper(GLFWwindow* window, int button) {
    const KeyCode key = FromGlfwButton(button);
    if (key == Key::None || !IsTrackedWindow(window)) return s_getMouseButton(window, button);
    return IsGameMouseButtonDown(key) ? GLFW_PRESS : GLFW_RELEASE;
}

const SymbolHook kHooks[] = {
    WrapSymbol("glfwSetKeyCallback", SetKeyCallbackWrapper, s_setKeyCallback),
    WrapSymbol("glfwSetCharCallback", SetCharCallbackWrapper, s_setCharCallback),
    WrapSymbol("glfwSetCharModsCallback", SetCharModsCallbackWrapper, s_setCharModsCallback),
    WrapSymbol("glfwSetMouseButtonCallback", SetMouseButtonCallbackWrapper, s_setMouseButtonCallback),
    WrapSymbol("glfwSetCursorPosCallback", SetCursorPosCallbackWrapper, s_setCursorPosCallback),
    WrapSymbol("glfwSetScrollCallback", SetScrollCallbackWrapper, s_setScrollCallback),
    WrapSymbol("glfwSetWindowFocusCallback", SetWindowFocusCallbackWrapper, s_setWindowFocusCallback),
    WrapSymbol("glfwGetInputMode", GetInputModeWrapper, s_getInputMode),
    WrapSymbol("glfwSetInputMode", SetInputModeWrapper, s_setInputMode),
    WrapSymbol("glfwGetKey", GetKeyWrapper, s_getKey),
    WrapSymbol("glfwGetMouseButton", GetMouseButtonWrapper, s_getMouseButton),
    WrapSymbol("glfwGetCursorPos", GetCursorPosWrapper, s_getCursorPos),
    WrapSymbol("glfwSetCursorPos", SetCursorPosWrapper, s_setCursorPos),
};
const SymbolHookGroup kHookGroup(HookLibrary::Glfw, kHooks);

} // namespace

void InstallGlfwInput(const TrackedWindow& window) {
    auto* const glfwWindow = static_cast<GLFWwindow*>(window.libraryWindow);
    s_setKeyCallback(glfwWindow, &OnKey);
    s_setCharModsCallback(glfwWindow, &OnCharMods);
    s_setMouseButtonCallback(glfwWindow, &OnMouseButton);
    s_setCursorPosCallback(glfwWindow, &OnCursorPos);
    s_setScrollCallback(glfwWindow, &OnScroll);
    s_setWindowFocusCallback(glfwWindow, &OnWindowFocus);
    RefreshKeyboardLayout();
}

void TrackGlfwInput(const TrackedWindow& window) {
    auto* const glfwWindow = static_cast<GLFWwindow*>(window.libraryWindow);
    SetGameOutput(&s_output);
    s_lastModifiers = 0;
    s_mouse = {};
    s_getCursorPos(glfwWindow, &s_mouse.x, &s_mouse.y);
    const GameCursorMode mode = ToGameCursorMode(s_getInputMode(glfwWindow, GLFW_CURSOR));
    s_mouse.isGrabbed = mode == GameCursorMode::Grabbed;
    SetGameCursor({ mode, s_mouse.x, s_mouse.y });
    g_nativeCursorGrabbed.store(s_mouse.isGrabbed, std::memory_order_release);
}

void ShowGlfwCursorForGui() {
    GLFWwindow* const window = GetWindow();
    if (!window) return;
    // Cocoa cuts the cursor off from the mouse while GLFW holds it, so drawing one over the game is not enough.
    s_mouse.wasGrabbedBeforeGui = s_mouse.isGrabbed;
    ApplyCursorMode(window, GameCursorMode::Normal);
}

void RestoreGlfwCursorAfterGui() {
    GLFWwindow* const window = GetWindow();
    if (!window) return;
    const GameCursorMode mode = GetGameCursor().mode;
    // The game opened a screen meanwhile and expects the cursor in its centre.
    if (std::exchange(s_mouse.wasGrabbedBeforeGui, false) && mode != GameCursorMode::Grabbed) MoveCursorToGameCenter(window);
    ApplyCursorMode(window, mode);
}

} // namespace platform::macos
