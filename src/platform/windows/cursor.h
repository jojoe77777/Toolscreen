#pragma once

#include "platform/cursor.h"

#include <Windows.h>

#include <atomic>

// The transparent cursor that LWJGL 2 sets while the game grabs the mouse.
extern std::atomic<HCURSOR> g_specialCursorHandle;

// Past Toolscreen's own hook.
BOOL ClipCursorDirect(const RECT* lpRect);

void FinalizeGuiCursorStateAfterClose();
