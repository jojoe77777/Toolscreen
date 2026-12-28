#pragma once

#include "config/config_types.h"
#include "input/input_pipeline.h"
#include "platform/key_codes.h"
#include "platform/platform_types.h"

#include <cstddef>
#include <cstdint>
#include <optional>

InputHandlerResult HandleKeyRebinding(const InputEvent& event);
InputHandlerResult HandleCharRebinding(const InputEvent& event);

// Releases everything the rebinds hold in the game. The source keys still count as held (and hidden, if the low-level
// hook hides them), so their repeats and key-ups do not look like new presses.
void ReleaseRebindOutputs(platform::WindowHandle window);
void ReleaseHeldPassthroughRebindSources(platform::WindowHandle window);

// This press belongs to the game, and no rebind gets its release.
void MarkKeyPassedThrough(KeyCode key);
// For when the key-ups may not arrive (focus loss). The first one forgets the source keys of rebinds.
void ForgetHeldRebinds();
void ForgetPassedThroughKeys();

// The rebind each held source was pressed with. Its repeats and key-up use this one, even if the cursor state picks
// another rebind (or none) by then.
struct HeldKeyRebind {
    KeyRebind rebind;
    bool outputReleased = false; // ReleaseRebindOutputs ran during the hold.
};
std::uint64_t BuildSyntheticRebindOutputSourceId(KeyCode rawVkCode, ScanCode scanCodeWithFlags, bool isMouseButton);
std::optional<HeldKeyRebind> FindHeldKeyRebind(std::uint64_t sourceId, bool take);

bool IsKeyHeldOnlyByRebind(KeyCode key);
bool IsMouseButtonKeptFromGame(KeyCode buttonVk);
// Not for a press that took a route of its own (game_input::GetMouseRoute).
bool IsMouseButtonHeldByRebind(KeyCode buttonVk);
bool IsPhysicalShiftKeyDown(KeyCode vk);
bool IsAltCurrentlyDown();

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
size_t GetActiveSyntheticRebindOutputCountForTest();
size_t GetUnreboundKeyDownCountForTest();
void SetPhysicalModifierDownForTest(KeyCode vk, bool isDown);
void ResetPhysicalModifierStateForTest();
std::optional<bool> GetPhysicalModifierOverrideForTest(KeyCode vk);
#endif
