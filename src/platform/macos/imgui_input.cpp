#include "platform/imgui_input.h"

#include "gui/gui.h"
#include "gui/imgui_input_queue.h"

#include "imgui.h"

namespace platform::macos {
bool IsInputMethodComposing(); // imgui_platform.mm
}

namespace {

constexpr ScanCode kNumpadEnterScanCode = 0xE01C;

int ToImGuiMouseButton(KeyCode key) {
    switch (key) {
    case Key::MouseLeft:
        return 0;
    case Key::MouseRight:
        return 1;
    case Key::MouseMiddle:
        return 2;
    case Key::MouseX1:
        return 3;
    case Key::MouseX2:
        return 4;
    default:
        return -1;
    }
}

ImGuiKey ToImGuiKey(const InputEvent& event) {
    switch (event.key) {
    case Key::Enter:
        return event.scanCode == kNumpadEnterScanCode ? ImGuiKey_KeypadEnter : ImGuiKey_Enter;
    case Key::Shift:
        return ImGuiKey_LeftShift;
    case Key::Control:
        return ImGuiKey_LeftCtrl;
    case Key::Alt:
        return ImGuiKey_LeftAlt;
    case Key::NumpadEqual:
        return ImGuiKey_KeypadEqual;
    case Key::IsoExtra:
        return ImGuiKey_Oem102;
    default:
        break;
    }
    if (event.key >= Key::F13 && event.key <= Key::F24) { return static_cast<ImGuiKey>(ImGuiKey_F13 + static_cast<int>(event.key - Key::F13)); }
    return VkToImGuiKey(static_cast<int>(event.key));
}

void QueuePosition(const InputEvent& event) {
    ImGuiInputQueue_EnqueueMousePos(event.modifiers, static_cast<float>(event.position.x), static_cast<float>(event.position.y));
}

} // namespace

namespace platform::imgui {

void QueueInput(const InputEvent& event) {
    // The modifiers are the real ones: ImGui itself swaps Command and Control on macOS.
    switch (event.type) {
    case InputEventType::KeyDown:
        // Enter, Backspace and arrows edit the unfinished text then. Windows reports them as Key::ImeProcess.
        if (platform::macos::IsInputMethodComposing()) { break; }
        [[fallthrough]];
    case InputEventType::KeyUp:
        if (const ImGuiKey key = ToImGuiKey(event); key != ImGuiKey_None) {
            ImGuiInputQueue_EnqueueKey(event.modifiers, key, event.type == InputEventType::KeyDown, static_cast<int>(event.key),
                                       static_cast<int>(event.scanCode));
        }
        break;
    case InputEventType::Text:
        // GLFW also reports the letter of a shortcut such as Command+V.
        if (event.text != 0 && !event.deadKey && !event.modifiers.super && !event.modifiers.control) { ImGuiInputQueue_EnqueueText(event.text); }
        break;
    case InputEventType::MouseDown:
    case InputEventType::MouseUp:
        if (const int button = ToImGuiMouseButton(event.key); button >= 0) {
            QueuePosition(event);
            ImGuiInputQueue_EnqueueMouseButton(event.modifiers, button, event.type == InputEventType::MouseDown);
        }
        break;
    case InputEventType::MouseMove:
        QueuePosition(event);
        break;
    case InputEventType::Scroll:
        QueuePosition(event);
        // ImGui counts to the left.
        ImGuiInputQueue_EnqueueMouseWheel(event.modifiers, -event.scrollX, event.scrollY);
        break;
    case InputEventType::FocusGained:
    case InputEventType::FocusLost:
        break; // OnGameFocusChanged tells ImGui.
    }
}

// AppKit sends the events of a drag to the window where it began, so there is nothing to release.
void ReleaseMouseCapture(WindowHandle) {}

} // namespace platform::imgui
