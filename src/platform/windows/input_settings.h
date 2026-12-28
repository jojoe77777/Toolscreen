#pragma once

#include "platform/input_settings.h"

#include <Windows.h>

#include <atomic>

extern FILTERKEYS g_originalFilterKeys;
extern std::atomic<bool> g_originalFilterKeysCaptured;

void RestoreAbandonedInputSettings();
void SaveOriginalWindowsMouseSpeed();
void SaveOriginalKeyRepeatSettings();
