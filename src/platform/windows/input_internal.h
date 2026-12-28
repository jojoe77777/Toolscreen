#pragma once

// What the input files of this folder share. Each variable has its one definition in a .cpp
// file. A static or inline one here would give every file its own copy.

#include "input/input_pipeline.h"
#include "platform/windows/input_delivery.h"
#include "platform/windows/input_local_repeat.h"
#include "platform/windows/input_low_level_hook.h"
#include "platform/windows/input_sdl_mouse.h"
#include "platform/windows/input_window_proc.h"

#include <Windows.h>

#include <cstdint>
#include <string>
#include <unordered_set>

// input_window_proc.cpp
extern std::unordered_set<DWORD> s_exactKeyboardKeysDown;
LRESULT CallGameWindowProc(WNDPROC gameProc, HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
UINT GetScanCodeWithExtendedFlagFromLParam(LPARAM lParam);
DWORD NormalizeModifierVkFromKeyMessage(DWORD rawVk, LPARAM lParam);
LPARAM BuildKeyboardMessageLParam(UINT scanCodeWithFlags, bool isKeyDown, bool isSystemKey, UINT repeatCount, bool previousKeyState,
                                  bool transitionState);

// input_low_level_hook.cpp
void ResetLowLevelExactModifierState();
DWORD ResolveTrackedModifierKeyupFromLowLevelState(DWORD trackedVk);
bool DoesSubclassedWindowOwnForegroundInput();
DWORD GetInputEventTime();
bool ConsumeAltGrControlPress(DWORD time);
void DispatchQueuedVulkanFastPathKeyCopy(HWND hWnd);
bool ConsumeNativeVulkanFastPathDuplicate(UINT uMsg, WPARAM wParam, LPARAM lParam);
void UpdateLowLevelKeyboardHookInstalledState();
void ReleaseSuppressedLowLevelRebindKeys(HWND hWnd);

// input_local_repeat.cpp
bool HasLocalKeyRepeatTag(UINT uMsg, LPARAM lParam);
LPARAM StripLocalKeyRepeatTag(LPARAM lParam);
InputHandlerResult HandleLocalKeyRepeat(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam, bool isLocalRepeatTagged);

// input_delivery.cpp
WPARAM ApplyGameMouseKeyFlags(UINT uMsg, WPARAM wParam);

// input_sdl_mouse.cpp
uint32_t GetRelativeMouseSdlWindowId();
void PushSdlMouseButton(uint32_t windowId, DWORD buttonVk, bool down);
void PushSdlMouseWheel(uint32_t windowId, int wheelDelta);
void ForgetHiddenSdlMousePresses();

// cursor.cpp
void EnsureSystemCursorVisible();
void EnsureSystemCursorHidden();
HCURSOR ResolveForcedVisibleGuiCursor(const std::string& gameState);
std::string CurrentGameStateForCursor();

