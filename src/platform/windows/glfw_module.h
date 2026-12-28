#pragma once

#include <Windows.h>

namespace GlfwModule {

// The GLFW that created this window, whatever its file is called, or a loaded glfw.dll when the window is not GLFW's.
// Launchers let players use their own GLFW file, and the official build is named glfw3.dll.
HMODULE FindForWindow(HWND window);

}
