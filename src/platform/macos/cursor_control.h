#pragma once

#include "platform/platform_types.h"

// What cursor.mm and the three input files share. Main thread unless it says otherwise.
namespace platform::macos {

// The settings opened: a cursor shows, whatever the game asked for. They closed: what the game asks for applies. LWJGL 2: any thread.
void ShowGlfwCursorForGui();
void RestoreGlfwCursorAfterGui();
void ShowSdlCursorForGui();
void RestoreSdlCursorAfterGui();
void ShowLwjgl2CursorForGui();
void RestoreLwjgl2CursorAfterGui();

// The settings let go of a mouse that the game had grabbed, or keep it from grabbing one. A warp must not move the player's cursor then: this keeps the point until
// they close and returns true.
bool KeepSdlWarpForGrab(void* libraryWindow, float x, float y);

// SDL keeps "grabbed" and "hidden" apart. Any thread.
bool IsSdlCursorShown();

// SDL_SetWindowMouseRect with the whole window, or without a limit.
void SetSdlCursorConfined(void* libraryWindow, bool confined);

// The centre of the game's picture, in points from the top left corner of the window. False when the window has no size.
bool GetGameCenter(double& x, double& y);

// The mouse moved or was read, in points from the top left corner of the window.
void PublishCursorPosition(platform::WindowHandle window, double x, double y);

// Shows the player's own cursor where the game or the system set another one, and keeps the confinement at the size of the window.
void RefreshCursor();

// On the thread that draws, once per frame. With LWJGL 2 the main thread has no OpenGL context, so it finds only cursors that are loaded.
void LoadOwnCursor();

// Replaces -[NSCursor set], once.
void InstallCursorReplacement();

} // namespace platform::macos
