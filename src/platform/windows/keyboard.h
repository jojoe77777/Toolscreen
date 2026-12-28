#pragma once

#include "platform/keyboard.h"

#include <Windows.h>

#include <set>

inline constexpr DWORD VK_TOOLSCREEN_SCROLL_UP = Key::ScrollUp;
inline constexpr DWORD VK_TOOLSCREEN_SCROLL_DOWN = Key::ScrollDown;

// GetAsyncKeyState reads the physical mouse buttons, but window messages and hotkeys name them after the Windows setting that
// swaps them. This takes such a name.
SHORT GetLogicalAsyncKeyState(DWORD vk);

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
// IsKeyDownNow answers from these keys, and the game window counts as focused. Null: the real keyboard.
void SetHeldKeysForTest(const std::set<KeyCode>* keys);
bool AreHeldKeysSetForTest();
#endif
