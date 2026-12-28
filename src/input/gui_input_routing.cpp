#include "input/gui_input_routing.h"

#include "common/profiler.h"
#include "common/utils.h"
#include "features/window_overlay.h"
#include "gui/gui.h"
#include "gui/imgui_input_queue.h"
#include "input/hotkeys.h"
#include "input/key_rules.h"
#include "input/rebinds.h"
#include "platform/game_input.h"
#include "platform/imgui_input.h"
#include "runtime/logic_thread.h"

#include <cstdint>
#include <string>
#include <utility>

InputHandlerResult HandleImGuiInput(const InputEvent& event) {
    PROFILE_SCOPE("HandleImGuiInput");

    if (!g_showGui.load()) { return { false, 0 }; }

    // Never call ImGui from this thread.
    // Instead, enqueue the event for the render thread (which owns the ImGui context).
    platform::imgui::QueueInput(event);
    return { false, 0 };
}

// The release of a key or button pressed before a window overlay took the input. Ends its hold hotkey and its rebind.
// Returns true if the rebind took the release, so the game must not get it.
static bool ReleaseInputHeldBeforeOverlayFocus(const InputEvent& event, KeyCode vkCode, std::uint64_t sourceId) {
    if (const auto cfg = GetInputConfigSnapshotCachedForThread()) { ReleaseBrokenHoldHotkey(vkCode, *cfg, false); }
    return FindHeldKeyRebind(sourceId, false) && HandleKeyRebinding(event).consumed;
}

InputHandlerResult HandleWindowOverlayKeyboard(const InputEvent& event) {
    const bool isChar = event.type == InputEventType::Text;
    const bool isKeyUp = event.type == InputEventType::KeyUp;
    if (event.type != InputEventType::KeyDown && !isKeyUp && !isChar) { return { false, 0 }; }
    PROFILE_SCOPE("HandleWindowOverlayKeyboard");

    if (!g_windowOverlaysVisible.load(std::memory_order_acquire)) { return { false, 0 }; }

    bool isOverlayInteractionActive = IsWindowOverlayFocused();

    if (!isOverlayInteractionActive) { return { false, 0 }; }

    // Never query ImGui from this thread. Use state published by render thread.
    bool imguiWantsKeyboard = g_showGui.load() && g_imguiWantCaptureKeyboard.load(std::memory_order_acquire);

    if (!imguiWantsKeyboard) {
        // The overlay's own window makes the characters out of the forwarded keys.
        if (isChar) { return { true, 1 }; }
        if (ForwardKeyboardToWindowOverlay(event)) {
            // Also release the key in the game so a key held before the overlay took focus does not stick.
            if (isKeyUp) {
                const std::uint64_t sourceId = BuildSyntheticRebindOutputSourceId(event.rawKey, event.scanCode, false);
                if (!ReleaseInputHeldBeforeOverlayFocus(event, event.key, sourceId)) {
                    platform::game_input::Forward(event);
                }
            }
            return { true, 1 };
        }
    }
    return { false, 0 };
}

// Mouse buttons whose press was not blocked by the GUI (L, R, M, X1, X2). Only these get their release
// forwarded to the game while the GUI is open, so clicks made inside the GUI never reach the game unpaired.
static bool s_mouseButtonDownReachedGame[5] = {};

static int GuiBlockingMouseButtonIndex(const InputEvent& event) {
    if (event.type != InputEventType::MouseDown && event.type != InputEventType::MouseUp) { return -1; }
    switch (event.key) {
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

InputHandlerResult HandleWindowOverlayMouse(const InputEvent& event) {
    const bool isButtonUp = event.type == InputEventType::MouseUp;
    if (event.type != InputEventType::MouseDown && !isButtonUp && event.type != InputEventType::MouseMove && event.type != InputEventType::Scroll) {
        return { false, 0 };
    }
    PROFILE_SCOPE("HandleWindowOverlayMouse");

    if (!g_windowOverlaysVisible.load(std::memory_order_acquire)) { return { false, 0 }; }

    const int buttonIndex = GuiBlockingMouseButtonIndex(event);
    // The settings are drawn over the overlays, so the mouse is theirs there. Releases still go to the focused overlay.
    if (!isButtonUp && g_showGui.load() && g_imguiWantCaptureMouse.load(std::memory_order_acquire)) {
        if (buttonIndex >= 0 && IsWindowOverlayFocused()) { UnfocusWindowOverlay(); }
        return { false, 0 };
    }

    const int mouseX = event.position.x;
    const int mouseY = event.position.y;
    const bool isFocusingPress =
        IsPress(event) && (event.key == Key::MouseLeft || event.key == Key::MouseRight || event.key == Key::MouseMiddle);

    const int screenW = GetCachedWindowWidth();
    const int screenH = GetCachedWindowHeight();

    bool isOverlayInteractionActive = IsWindowOverlayFocused();

    if (isOverlayInteractionActive) {
        if (isFocusingPress) {
            std::string focusedName = GetFocusedWindowOverlayName();
            std::string overlayAtPoint = GetWindowOverlayAtPoint(mouseX, mouseY, screenW, screenH);

            if (overlayAtPoint.empty() || overlayAtPoint != focusedName) {
                UnfocusWindowOverlay();
                if (!overlayAtPoint.empty()) {
                    FocusWindowOverlay(overlayAtPoint);
                    ForwardMouseToWindowOverlay(event, mouseX, mouseY, screenW, screenH);
                    return { true, 1 };
                }
            } else {
                ForwardMouseToWindowOverlay(event, mouseX, mouseY, screenW, screenH);
                return { true, 1 };
            }
        } else {
            ForwardMouseToWindowOverlay(event, mouseX, mouseY, screenW, screenH);
            if (isButtonUp) {
                // A button held since before the overlay took focus must not stay held in the game.
                const bool downReachedGame = std::exchange(s_mouseButtonDownReachedGame[buttonIndex], false);
                const KeyCode vkCode = event.key;
                SetHotkeyPressDisposition(vkCode, HotkeyKeyDownDisposition::None);
                const std::uint64_t sourceId = BuildSyntheticRebindOutputSourceId(vkCode, 0, true);
                if (!ReleaseInputHeldBeforeOverlayFocus(event, vkCode, sourceId) && downReachedGame) {
                    platform::game_input::ForwardButtonRelease(event);
                }
            }
            return { true, 1 };
        }
    } else if (isFocusingPress) {
        const bool cursorVisible = IsGameCursorFree();
        if (!(g_showGui.load() || cursorVisible)) {
            return { false, 0 };
        }
        std::string overlayAtPoint = GetWindowOverlayAtPoint(mouseX, mouseY, screenW, screenH);
        if (!overlayAtPoint.empty()) {
            FocusWindowOverlay(overlayAtPoint);
            ForwardMouseToWindowOverlay(event, mouseX, mouseY, screenW, screenH);
            return { true, 1 };
        }
    }
    return { false, 0 };
}

InputHandlerResult HandleGuiInputBlocking(const InputEvent& event) {
    const bool isButtonUp = event.type == InputEventType::MouseUp;
    const int buttonIndex = GuiBlockingMouseButtonIndex(event);
    switch (event.type) {
    case InputEventType::MouseUp:
    case InputEventType::KeyDown:
    case InputEventType::MouseMove:
    case InputEventType::MouseDown:
    case InputEventType::Scroll:
        break;
    case InputEventType::Text:
        if (event.altContext || event.deadKey) { return { false, 0 }; }
        break;
    default:
        return { false, 0 };
    }

    PROFILE_SCOPE("HandleGuiInputBlocking");

    const bool guiOpen = g_showGui.load();
    if (buttonIndex >= 0) {
        const bool downReachedGame = s_mouseButtonDownReachedGame[buttonIndex];
        s_mouseButtonDownReachedGame[buttonIndex] = !isButtonUp && !guiOpen;
        // A button held before the GUI opened gets its release forwarded (ImGui already queued it) so it does
        // not stay held in the game. Skipping hotkeys and rebinds keeps GUI clicks from firing release hotkeys.
        if (guiOpen && isButtonUp && downReachedGame) {
            return { true, platform::game_input::ForwardButtonRelease(event) };
        }
        // The game never sees this press, so messages it gets during the hold must not report the button, even once the
        // settings are closed. SDL3 would take that for a press.
        if (guiOpen) {
            SetHotkeyPressDisposition(event.key,
                                      isButtonUp ? HotkeyKeyDownDisposition::None : HotkeyKeyDownDisposition::Blocked);
        }
    }

    if (!guiOpen) { return { false, 0 }; }

    return { true, 1 };
}
