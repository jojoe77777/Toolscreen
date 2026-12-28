#pragma once

#include "input/input_pipeline.h"

#include <Windows.h>

#include <string>

// Custom message: treat payload as WM_CHAR/WM_SYSCHAR without running HandleCharRebinding.
inline constexpr UINT WM_TOOLSCREEN_CHAR_NO_REBIND = WM_APP + 0x2A1;
// Custom messages: treat payload as WM_KEYDOWN/WM_KEYUP without running HandleKeyRebinding.
inline constexpr UINT WM_TOOLSCREEN_KEYDOWN_NO_REBIND = WM_APP + 0x2A2;
inline constexpr UINT WM_TOOLSCREEN_KEYUP_NO_REBIND = WM_APP + 0x2A3;
inline constexpr UINT WM_TOOLSCREEN_APPLY_FOCUS_REGAIN_SIZE = WM_APP + 0x2A4;
inline constexpr UINT WM_TOOLSCREEN_LOCAL_KEY_REPEAT = WM_APP + 0x2A5;
inline constexpr UINT WM_TOOLSCREEN_INVOKE_GLFW_RESIZE_CALLBACKS = WM_APP + 0x2A6;
// Posted by the low-level keyboard hook on Vulkan: process the queued early copies of key events.
inline constexpr UINT WM_TOOLSCREEN_VULKAN_FAST_PATH_KEY = WM_APP + 0x2A7;
// Posted on WM_DISPLAYCHANGE: sends an SDL3 game the mode size again.
inline constexpr UINT WM_TOOLSCREEN_SDL_DISPLAY_CHANGED = WM_APP + 0x2A8;

// The shared handlers for a single message.
InputHandlerResult HandleGuiToggle(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
InputHandlerResult HandleKeyRebindsToggle(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
InputHandlerResult HandleWindowOverlayMouse(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
InputHandlerResult HandleKeyRebinding(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
InputHandlerResult HandleCharRebinding(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

InputHandlerResult HandleMouseMoveViewportOffset(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM& lParam);

InputHandlerResult HandleShutdownCheck(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

InputHandlerResult HandleWindowValidation(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

// Registered window message that Toolscreen's window procedure answers with 1.
UINT GetToolscreenIsInstalledMessageId();
InputHandlerResult HandleToolscreenQueryMessages(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

InputHandlerResult HandleNonFullscreenCheck(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

void HandleCharLogging(UINT uMsg, WPARAM wParam, LPARAM lParam);

InputHandlerResult HandleAltF4(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

InputHandlerResult HandleConfigLoadFailure(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

// In cursor.cpp.
InputHandlerResult HandleSetCursor(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam, const std::string& gameState);

InputHandlerResult HandleDestroy(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

InputHandlerResult HandleActivate(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

// Whether this message moved or resized the client area that Confine Cursor keeps the cursor in. Call it once per message.
bool IsConfinedCursorAreaChange(HWND hWnd, UINT uMsg, LPARAM lParam);

InputHandlerResult HandleMouseCoordinateTranslationPhase(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM& lParam);

InputHandlerResult HandleCustomKeyNoRebind(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

InputHandlerResult HandleCustomCharNoRebind(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
void ResetExactKeyboardMessageStateForTest();
void ResetHotkeyRuntimeStateForTest();
DWORD ResolveTrackedKeyboardVkFromMessageForTest(UINT uMsg, WPARAM wParam, LPARAM lParam);
#endif

LRESULT CALLBACK SubclassedWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
