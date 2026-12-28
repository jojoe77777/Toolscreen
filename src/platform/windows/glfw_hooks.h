#pragma once

#include <Windows.h>

#include <atomic>
#include <cstdint>

typedef HWND (*GLFWGETWIN32WINDOW)(void* window);
extern GLFWGETWIN32WINDOW glfwGetWin32WindowProc;
typedef void* (*GLFWGETCURRENTCONTEXTPROC)();
extern std::atomic<GLFWGETCURRENTCONTEXTPROC> glfwGetCurrentContextProc;

bool TryInstallGlfwHooks(HMODULE glfw);
void AdoptExistingGlfwWindow(HMODULE glfw, HWND hwnd);

bool GetTrackedGlfwWindow(void*& window, HWND& hwnd, uint64_t& generation, bool& noApi);
bool IsTrackedGlfwNoApiWindow();
bool ClearGlfwNoApiIfWindowReportsClientApi();
void TrackGlfwWindow(void* window, HWND hwnd, bool noApi, DWORD ownerThreadId);
void ClearTrackedGlfwWindow(void* window, HWND hwnd = NULL);

// These two are for GLFW and SDL3 windows alike.
bool IsRenderedGameWindow(HWND hwnd);
void AdoptRemainingGameWindow();

void ReplayPendingGlfwResizeCallbacksOnWindowThread(HWND hwnd);
void InvokeCapturedGlfwResizeCallbacks(HWND destinationHwnd, int width, int height);
void ClearCapturedGlfwResizeCallbacks(HWND destroyedHwnd = NULL);

void ApplyDeferredGuiCursorModeAfterClose();
