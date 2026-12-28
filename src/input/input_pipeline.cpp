#include "input/input_pipeline.h"

#include "features/window_overlay.h"
#include "gui/gui.h"
#include "gui/imgui_input_queue.h"
#include "input/gui_input_routing.h"
#include "input/hotkey_match.h"
#include "input/hotkeys.h"
#include "input/key_rules.h"
#include "input/rebinds.h"

bool CanSkipInput(const InputEvent& event) {
    return event.type == InputEventType::KeyDown && event.repeat && !g_showGui.load(std::memory_order_acquire) && !IsWindowOverlayFocused() &&
           !IsToolscreenRoutingKey(event.rawKey);
}

PressInfo BeginInputEvent(const InputEvent& event) {
    PressInfo press;
    if (!IsPress(event) || event.key == Key::None) { return press; }

    if (event.repeat) {
        press.repeatOfBlockedPress = GetHotkeyPressDisposition(event.key) == HotkeyKeyDownDisposition::Blocked;
    } else {
        SetHotkeyPressDisposition(event.key, HotkeyKeyDownDisposition::None);
        // The settings can take the release of a rebound mouse button, which leaves its record behind.
        if (IsMouseButtonVk(event.key)) { (void)FindHeldKeyRebind(BuildSyntheticRebindOutputSourceId(event.key, 0, true), true); }
    }
    return press;
}

InputHandlerResult RunInputToggles(const InputEvent& event) {
    ResolveHotkeyPriority(event);

    InputHandlerResult result = HandleBorderlessToggle(event);
    if (result.consumed) return result;
    result = HandleImageOverlaysToggle(event);
    if (result.consumed) return result;
    result = HandleWindowOverlaysToggle(event);
    if (result.consumed) return result;
    result = HandleNinjabrainOverlayToggle(event);
    if (result.consumed) return result;
    return HandleKeyRebindsToggle(event);
}

InputHandlerResult RunGuiAndOverlayInput(const InputEvent& event, PressInfo press) {
    InputHandlerResult result{ false, 0 };
    if (!press.repeatOfBlockedPress) {
        result = HandleImGuiInput(event);
        if (result.consumed) return result;
    }

    result = HandleGuiToggle(event);
    if (result.consumed) return result;

    if (press.repeatOfBlockedPress && IsWindowOverlayFocused()) return { true, 0 };

    result = HandleWindowOverlayKeyboard(event);
    if (result.consumed) return result;

    result = HandleWindowOverlayMouse(event);
    if (result.consumed) {
        // The game did not see this press, so messages it gets during the hold must not report the button.
        if (IsPress(event) && event.key != Key::None) { MarkHotkeyPressBlocked(event.key); }
        return result;
    }

    return HandleGuiInputBlocking(event);
}

InputHandlerResult RunHotkeyInput(const InputEvent& event) {
    if (!IsPress(event) && !IsRelease(event)) { return { false, 0 }; }
    return HandleHotkeys(event, GetPublishedCurrentModeId(), GetPublishedGameState());
}

InputHandlerResult RunRebindInput(const InputEvent& event) {
    const InputHandlerResult result = HandleKeyRebinding(event);
    if (result.consumed) return result;
    return HandleCharRebinding(event);
}

void OnGameFocusChanged(platform::WindowHandle window, bool focused) {
    ImGuiInputQueue_EnqueueFocus(focused);
    if (focused) {
        if (const auto cfg = GetConfigSnapshot()) { ReleaseHoldHotkeyLetGoInBackground(*cfg); }
        return;
    }

    ForgetPassedThroughKeys();
    ReleaseRebindOutputs(window);
    ForgetHeldRebinds();
    ResetHotkeyPressRecords();
}
