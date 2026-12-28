#include "platform/game_input.h"

#include "gui/gui.h"
#include "gui/imgui_input_queue.h"
#include "platform/keyboard.h"
#include "platform/macos/game_output.h"
#include "platform/macos/input_state.h"
#include "platform/macos/tracked_window.h"

#include <atomic>

namespace platform::macos {
namespace {

constinit std::atomic<GameOutput*> g_output{ nullptr };

struct Scale {
    double x = 1.0;
    double y = 1.0;
};

Scale GetUnitsPerPixel() {
    const ToldSize told = GetToldSize();
    if (told.framebufferWidth > 0 && told.framebufferHeight > 0 && told.windowWidth > 0 && told.windowHeight > 0) {
        return { static_cast<double>(told.windowWidth) / told.framebufferWidth, static_cast<double>(told.windowHeight) / told.framebufferHeight };
    }
    const double scale = 1.0 / GetWindowMetrics().PixelsPerPoint();
    return { scale, scale };
}

const NativeInput* GetNative(const InputEvent& event) { return static_cast<const NativeInput*>(event.native); }

void DeliverKey(GameOutput& output, const GameKey& key, bool down, const NativeInput* native) {
    const bool isKnown = key.libraryKey > 0 && key.libraryKey < kGameKeyCount;
    const bool wasDown = isKnown && SetGameKey(key.libraryKey, down);
    // As in GLFW and SDL. The game never got the press, or a rebind let go already.
    if (isKnown && !down && !wasDown) return;
    output.SendKey(key, !down ? KeyAction::Release : wasDown ? KeyAction::Repeat : KeyAction::Press, native);
}

GameKey FindGameKey(const GameOutput& output, ScanCode scanCode) {
    if (const KeyEntry* const entry = FindKeyByScanCode(scanCode)) {
        return { output.GetLibraryKey(*entry), entry->macKeyCode == kNoMacKeyCode ? 0 : entry->macKeyCode };
    }
    return { -1, static_cast<int>(scanCode) };
}

void ForwardMousePosition(GameOutput& output, const InputEvent& event, const NativeInput* native) {
    double x, y;
    const bool isMapped = !native || event.position.x != native->pixel.x || event.position.y != native->pixel.y;
    if (isMapped) {
        GamePixelsToUnits(event.position.x, event.position.y, x, y);
    } else { // Keeps the fraction
        x = native->x;
        y = native->y;
    }
    SetGameCursor({ GetGameCursor().mode, x, y });
    output.SendMousePosition(x, y, native);
}

} // namespace

void SetGameOutput(GameOutput* output) { g_output = output; }

GameOutput* GetGameOutput() { return g_output; }

GameModifiers GetGameModifiers(KeyCode family) {
    KeyCode left = Key::LeftShift, right = Key::RightShift;
    switch (family) {
    case Key::Control: left = Key::LeftControl, right = Key::RightControl; break;
    case Key::Alt: left = Key::LeftAlt, right = Key::RightAlt; break;
    case Key::LeftSuper: left = Key::LeftSuper, right = Key::RightSuper; break;
    default: break;
    }
    GameModifiers modifiers{ false, platform::IsKeyDown(left), platform::IsKeyDown(right) };
    modifiers.isChanged = modifiers.left != IsPlayerKeyDown(left) || modifiers.right != IsPlayerKeyDown(right);
    return modifiers;
}

void GamePixelsToUnits(double pixelX, double pixelY, double& x, double& y) {
    const Scale scale = GetUnitsPerPixel();
    x = pixelX * scale.x;
    y = pixelY * scale.y;
}

void GameUnitsToPixels(double x, double y, double& pixelX, double& pixelY) {
    const Scale scale = GetUnitsPerPixel();
    pixelX = x / scale.x;
    pixelY = y / scale.y;
}

void ReleaseGameKeys() {
    GameOutput* const output = g_output;
    if (output) {
        for (const KeyEntry& entry : GetKeyTable()) {
            const GameKey key{ output->GetLibraryKey(entry), entry.macKeyCode == kNoMacKeyCode ? 0 : entry.macKeyCode };
            if (IsGameKeyDown(key.libraryKey)) DeliverKey(*output, key, false, nullptr);
        }
        // Keys that the library names differently on a Mac, such as GLFW_KEY_WORLD_1.
        for (int key = 1; key < kGameKeyCount; ++key) {
            if (IsGameKeyDown(key)) DeliverKey(*output, { key, 0 }, false, nullptr);
        }
        for (const KeyCode button : { Key::MouseLeft, Key::MouseRight, Key::MouseMiddle, Key::MouseX1, Key::MouseX2 }) {
            if (SetGameMouseButton(button, false)) output->SendMouseButton(button, false, nullptr);
        }
    }
    ForgetGameKeys();
}

} // namespace platform::macos

namespace platform::game_input {

using namespace platform::macos;

bool IsInputOnOtherThread() { return GetTrackedWindow().library == WindowLibrary::Lwjgl2; }

std::intptr_t Forward(const InputEvent& event) {
    GameOutput* const output = GetGameOutput();
    if (!output) return 0;
    const NativeInput* const native = GetNative(event);
    switch (event.type) {
    case InputEventType::KeyDown:
    case InputEventType::KeyUp:
        DeliverKey(*output, native ? GameKey{ native->libraryKey, native->macKeyCode } : FindGameKey(*output, event.scanCode),
                   event.type == InputEventType::KeyDown, native);
        break;
    case InputEventType::Text:
        output->SendText(event.text, native);
        break;
    case InputEventType::MouseDown:
        SetGameMouseButton(event.key, true);
        output->SendMouseButton(event.key, true, native);
        break;
    case InputEventType::MouseUp:
        if (SetGameMouseButton(event.key, false)) output->SendMouseButton(event.key, false, native);
        break;
    case InputEventType::MouseMove:
        ForwardMousePosition(*output, event, native);
        break;
    case InputEventType::Scroll:
        output->SendScroll(native ? native->scrollX : event.scrollX, native ? native->scrollY : event.scrollY, native);
        break;
    case InputEventType::FocusGained:
    case InputEventType::FocusLost:
        break; // The library tells the game itself.
    }
    return 0;
}

std::intptr_t ForwardButtonRelease(const InputEvent& event) { return Forward(event); }

std::intptr_t SendKey(WindowHandle, const KeyOutput& key, bool down, const InputEvent*) {
    GameOutput* const output = GetGameOutput();
    const ScanCode scanCode = key.scanCode != 0 ? key.scanCode : KeyToScanCode(key.key);
    if (output && scanCode != 0) DeliverKey(*output, FindGameKey(*output, scanCode), down, nullptr);
    return 0;
}

bool SendModifier(ScanCode scanCode, bool down) {
    SetRebindModifier(ScanCodeToKey(scanCode), down);
    GameOutput* const output = GetGameOutput();
    if (!output) return false;
    DeliverKey(*output, FindGameKey(*output, scanCode), down, nullptr);
    return true;
}

std::uint32_t GetMouseRoute() { return 0; }

std::intptr_t SendMouseButton(WindowHandle, KeyCode button, bool down, std::uint32_t, const InputEvent*) {
    GameOutput* const output = GetGameOutput();
    // The key repeat of a rebind's source must not click again.
    if (output && SetGameMouseButton(button, down) != down) output->SendMouseButton(button, down, nullptr);
    return 0;
}

std::intptr_t SendScroll(WindowHandle, int notches, std::uint32_t, const InputEvent*) {
    if (GameOutput* const output = GetGameOutput()) output->SendScroll(0.0, notches, nullptr);
    return 0;
}

void HideMousePress(KeyCode) {}

std::intptr_t SendText(WindowHandle, char32_t codePoint, const KeyOutput&, const InputEvent*) {
    if (g_showGui.load(std::memory_order_acquire)) {
        ImGuiInputQueue_EnqueueText(codePoint);
    } else if (GameOutput* const output = GetGameOutput()) {
        output->SendText(codePoint, nullptr);
    }
    return 0;
}

} // namespace platform::game_input
