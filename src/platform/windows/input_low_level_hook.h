#pragma once

#include <Windows.h>

#include <cstddef>
#include <vector>

// Stops the thread that owns the low-level keyboard hook (removing the hook). Called on DLL detach.
void StopLowLevelKeyboardHookThread();
// Reports whether the low-level keyboard hook is installed and which thread owns it.
bool GetLowLevelKeyboardHookState(DWORD& outHookThreadId);

bool IsKeyCurrentlyLowLevelSuppressed(DWORD vk);
void MarkHiddenKeyOutputsModifier(DWORD vk);
bool IsHiddenKeyIgnoredByHotkeys(DWORD vk);
bool DoesHiddenKeyOutputModifier(DWORD vk);
bool IsLowLevelHotkeyKeyDown(DWORD key);
// Whether an early Vulkan copy of a key event is being handled and the key was pressed before it. GetKeyState may not know
// about the key yet.
bool IsKeyDownForVulkanFastPathCopy(DWORD key);
bool IsKeyHeldForVulkanFastPathCopy(DWORD key);
bool WasGuiHotkeyPhysicallyPressedAt(DWORD time);
// GetAsyncKeyState as if no rebind existed: a key that only a rebind presses is up, a key a rebind hides is down.
SHORT GetPhysicalAsyncKeyState(DWORD key);

// Also forgets the source keys, for when their key-ups may not arrive (focus loss).
void ReleaseActiveLowLevelRebindKeys(HWND hWnd);

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
void SetDispatchingVulkanFastPathKeyCopyForTest(bool dispatching);
size_t CountVulkanFastPathCopiesOfResentKeyForTest(HWND hWnd, DWORD vk, bool resend);
bool IsVulkanFastPathCopyQueuedWithoutFocusForTest(HWND hWnd, DWORD vk);
size_t CountModifierReleaseRecordsAfterSwallowForTest(HWND hWnd, DWORD vk);
void QueueLateVulkanFastPathCopyForTest(DWORD vk, UINT scanCodeWithFlags, DWORD time);
void NoteAltGrControlPressForTest(DWORD time);
void SetGuiHotkeyPhysicalPressTimeForTest(DWORD time);
void ClearLowLevelSuppressedKeysForTest();
// Installs then removes the low-level keyboard hook through its owning thread.
bool CycleLowLevelKeyboardHookForTest(DWORD& outHookThreadId, bool& outInstalled, bool& outRemoved);
void ResetLowLevelExactModifierStateForTest();
void SetLowLevelExactModifierDownForTest(DWORD vk, bool isDown);
bool DoesLowLevelHotkeyChordMatchForTest(const std::vector<DWORD>& keys, DWORD incomingVk);
void QueueSuppressedLowLevelKeyForTest(DWORD vk, UINT scanCodeWithFlags, bool isSystemKey);
void QueueLowLevelExactModifierKeydownForTest(DWORD vk);
void QueueLowLevelExactModifierKeyupForTest(DWORD vk);
#endif
