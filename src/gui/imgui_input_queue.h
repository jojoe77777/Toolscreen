#pragma once

// Thread-safe input queue for Dear ImGui.
// Producer: the thread that handles the window's input (on Windows SubclassedWndProc / input_window_proc.cpp)
// Consumer: the render path thread where the ImGui context lives.
// Goal: avoid *any* ImGui calls from non-render threads.

#include "platform/input_event.h"

#include "imgui.h"

#include <atomic>

// Published by the render thread once per frame (after building the UI).
// Safe to read from any thread.
extern std::atomic<bool> g_imguiWantCaptureMouse;
extern std::atomic<bool> g_imguiWantCaptureKeyboard;
extern std::atomic<bool> g_imguiAnyItemActive;
extern std::atomic<bool> g_imguiWantTextInput;

// Mouse positions are pixels of the window's client area.
void ImGuiInputQueue_EnqueueMousePos(InputModifiers modifiers, float x, float y);
void ImGuiInputQueue_EnqueueMouseButton(InputModifiers modifiers, int button, bool down);
void ImGuiInputQueue_EnqueueMouseWheel(InputModifiers modifiers, float x, float y);
void ImGuiInputQueue_EnqueueKey(InputModifiers modifiers, ImGuiKey key, bool down, int nativeKey, int nativeScanCode);
// A code point or one UTF-16 unit.
void ImGuiInputQueue_EnqueueText(char32_t text);

void ImGuiInputQueue_EnqueueFocus(bool focused);

void ImGuiInputQueue_Clear();

// Makes the next drain forget every key and button ImGui still holds, whose release it will not get once the GUI is closed.
// Also clears the published capture state. Safe to call from any thread.
void ImGuiInputQueue_RequestReset();

// Must be called on the thread that owns the ImGui context, before ImGui::NewFrame().
void ImGuiInputQueue_DrainToImGui();

// Publish capture state atomics from the current ImGui context.
// Must be called on the thread that owns the ImGui context.
void ImGuiInputQueue_PublishCaptureState();


