#pragma once

#include "platform/imgui_input.h"

#include <Windows.h>

// Enqueue relevant Win32 messages for ImGui.
void ImGuiInputQueue_EnqueueWin32Message(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

// Records a key or mouse button for the "press a key" popups of the settings.
void RegisterBindingInputEvent(UINT uMsg, WPARAM wParam, LPARAM lParam);
