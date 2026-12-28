#pragma once

#include "platform/sdl_window.h"

#include <Windows.h>

#include <atomic>
#include <cstdint>

using SDLGLGETCURRENTWINDOW = void* (*)();
extern std::atomic<SDLGLGETCURRENTWINDOW> sdlGlGetCurrentWindowProc;
extern std::atomic<bool> g_sdlMotionScalingInstalled;

bool TryInstallSdlHooks(HMODULE sdl);
void AdoptExistingSdlWindow(HMODULE sdl, HWND hwnd);

HWND ResolveSdlWindowHwnd(void* window);
bool GetTrackedSdlWindow(void*& window, HWND& hwnd, uint64_t& generation, bool& noApi);
bool IsTrackedSdlNoApiWindow();
bool TrackSdlWindow(void* window, HWND hwnd, bool noApi, DWORD ownerThreadId);
bool ReplaceHiddenSdlHelperWindow(HWND trackedHwnd, HWND swapHwnd);
void ClearCapturedSdlWindow(HWND destroyedHwnd = NULL);
