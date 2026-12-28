#pragma once

#include "platform/window_capture.h"

#include <Windows.h>

// False if the window's program is hung. PrintWindow would then block until it answers again.
bool IsWindowResponding(HWND hwnd);

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
// The state after there was not enough memory for a buffer of this size.
std::unique_ptr<platform::WindowCapturer> CreateWindowCapturerWithoutBufferForTest(int width, int height);
#endif
