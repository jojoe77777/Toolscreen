#pragma once

#include "platform/platform_types.h"

namespace platform {

// Any thread can call the functions of this first group. All sizes are framebuffer pixels.

// The window that the game renders in. Null until the first frame.
WindowHandle GetGameWindow();
void SetGameWindow(WindowHandle window); // Render thread only. macOS keeps this window until it is destroyed.

// False for null and once the window is gone.
bool IsWindowUsable(WindowHandle window);
bool IsWindowOfThisProcess(WindowHandle window);
// True on the thread that handles the window's events. macOS: the main thread.
bool IsWindowThread(WindowHandle window);
// Has a title bar. False for a borderless window.
bool HasWindowFrame(WindowHandle window);
// Also true while a dialog of this window has the focus.
bool IsWindowFocused(WindowHandle window);
// The real size, whatever size the game was told. 0 x 0 while minimised. False when the window is gone.
bool GetClientSize(WindowHandle window, int& width, int& height);
// Screen positions start at the top left corner of the main display. macOS: points times the pixel density of the window.
bool GetClientRectOnScreen(WindowHandle window, ScreenRect& rect);
bool GetDisplayRect(WindowHandle window, ScreenRect& rect);
void GetMainDisplaySize(int& width, int& height);

// Tells the game that its window has this size. The real window stays as it is. The game gets the message on its window
// thread, later. Drops a repeated request. source is for the log.
bool RequestGameResize(WindowHandle window, int width, int height, const char* source);
void ToggleBorderless(WindowHandle window);
// For other threads. False when the window cannot take the request yet, so try again later.
bool QueueBorderlessToggle(WindowHandle window);

// The renderers call the rest once per frame, on the render thread.

// Before anything else is drawn: delivers a resize that is still waiting and notes a new window.
void BeginGameFrame(WindowHandle window);
// Makes sure that the window's input reaches Toolscreen.
bool AttachToGameWindow(WindowHandle window);
// The same for OpenGL frames. Cheap: it attaches only when something is missing.
void CheckGameWindowAttachment(WindowHandle window);
// Applies cursor confinement and input settings that had to wait until the game got the focus.
void ApplyPendingInputState(WindowHandle window);

} // namespace platform
