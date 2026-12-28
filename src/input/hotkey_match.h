#pragma once

#include "platform/key_codes.h"

#include <cstddef>
#include <string>
#include <vector>

bool MatchesConfiguredInputKeyEvent(KeyCode incomingVk, KeyCode incomingRawVk, KeyCode configuredKey);
bool IsConfiguredInputKeyDown(KeyCode key);

bool CheckHotkeyMatch(const std::vector<KeyCode>& keys, KeyCode wParam, const std::vector<KeyCode>& exclusionKeys = {},
                      bool skipLiveKeyStateChecks = false, size_t minKeyCount = 0, KeyCode rawWParam = 0,
                      bool hasIncomingKeyState = false, bool incomingIsKeyDown = false, bool skipExclusionChecks = false,
                      bool isReleaseHotkey = false);

// Translated description of the hotkey that already uses these keys, or an empty string. excludeLabel is one of the fixed names in here.
std::string FindHotkeyConflict(const std::vector<KeyCode>& newKeys, const std::string& excludeLabel);

bool IsMouseButtonVk(KeyCode vk);
// Turns the left mouse button into the right one and back. Leaves every other key as it is.
KeyCode SwapLeftRightMouseButton(KeyCode vk);
bool IsPrimaryMouseButtonDown();
