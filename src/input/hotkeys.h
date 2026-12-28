#pragma once

#include "input/input_pipeline.h"
#include "platform/key_codes.h"

#include <cstdint>
#include <memory>
#include <string>

struct Config;

// What the first key-down of each held key or mouse button did. Its auto-repeats and its key-up follow this record, so
// the game never gets half of a press when modifiers, the game state or the config change in between.
enum class HotkeyKeyDownDisposition : uint8_t {
    None = 0,  // No hotkey took it: the rebinds and the game get it as usual.
    Forwarded, // A hotkey took it and the game got the raw key.
    Blocked,   // A hotkey or a window overlay took it and the game did not see it.
};
HotkeyKeyDownDisposition GetHotkeyPressDisposition(KeyCode vk);
void SetHotkeyPressDisposition(KeyCode vk, HotkeyKeyDownDisposition disposition);
void MarkHotkeyPressBlocked(KeyCode vk);
void ResetHotkeyPressRecords();

// The published config. An atomic load of it on every key repeat would cost too much.
std::shared_ptr<const Config> GetInputConfigSnapshotCachedForThread();

// Whether a hotkey or a rebind can use a repeat of this key.
bool IsToolscreenRoutingKey(KeyCode vk);

// Whether the player holds a key that a hotkey needs. Unlike GetKeyState this includes keys the low-level hook hides
// from Windows, except those whose rebind presses another modifier instead. releasedVk is a key the current event
// releases (0 for none); it counts as up.
bool IsHotkeyKeyHeld(KeyCode key, KeyCode releasedVk = 0);
// The same for a key pressed before the hotkey's main key. A key hidden by a rebind that has sourceCountsForHotkeys off
// only counts for release hotkeys.
bool IsHotkeyPrefixKeyHeld(KeyCode key, bool isReleaseHotkey);
// Whether another hotkey with the GUI hotkey's main key and more keys is held. The longer one takes the press.
bool IsLongerHotkeyThanGuiHotkeyHeld(const Config& cfg);
void ReleaseBrokenHoldHotkey(KeyCode releasedVk, const Config& cfg, bool enableHotkeyDebug);
void ReleaseHoldHotkeyLetGoInBackground(const Config& cfg);

// The handlers in the order they run. The first one finds out how many keys the longest matching hotkey has.
void ResolveHotkeyPriority(const InputEvent& event);
void ClearHotkeyPriority(); // For a window message that is no input
InputHandlerResult HandleBorderlessToggle(const InputEvent& event);
InputHandlerResult HandleImageOverlaysToggle(const InputEvent& event);
InputHandlerResult HandleWindowOverlaysToggle(const InputEvent& event);
InputHandlerResult HandleNinjabrainOverlayToggle(const InputEvent& event);
InputHandlerResult HandleKeyRebindsToggle(const InputEvent& event);
InputHandlerResult HandleGuiToggle(const InputEvent& event);
InputHandlerResult HandleHotkeys(const InputEvent& event, const std::string& currentModeId, const std::string& gameState);

// At the start of a frame, on the thread that draws it: what a hotkey asked for on the thread of the input, see
// platform::game_input::IsInputOnOtherThread.
void RunRequestedInputActions(platform::WindowHandle window);

// For the Vulkan renderer's own check of the GUI hotkey.
void ToggleSettingsGuiFromRenderer(platform::WindowHandle window);
void NoteVulkanGuiHotkeyPress();
bool ConsumeVulkanGuiHotkeyPress();
// True once after the window procedure handled a press of the GUI hotkey, which the renderer's poll must then ignore.
bool ConsumeGuiHotkeyHandledByWindow();

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
void ResetHotkeyStateForTest();
#endif
