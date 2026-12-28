#pragma once

#include "platform/game_window.h"

#include <Windows.h>

#include <atomic>

extern std::atomic<HWND> g_minecraftHwnd;

bool GetMonitorRectForWindow(HWND hwnd, RECT& outRect);
bool GetWindowClientRectInScreen(HWND hwnd, RECT& outRect);
bool IsWindowInForegroundTree(HWND hwnd);

UINT GetToolscreenBorderlessToggleMessageId();
bool RequestWindowClientResize(HWND hwnd, int width, int height, const char* source = nullptr);
bool CenterWindowedRestoreOnCurrentMonitor(HWND hwnd, const char* source = nullptr);
void ToggleBorderlessWindowedFullscreen(HWND hwnd);
