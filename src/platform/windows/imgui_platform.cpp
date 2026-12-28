#include "platform/imgui_platform.h"

#include <Windows.h>

#include "imgui_impl_win32.h"

namespace platform::imgui {

bool Init(WindowHandle window) { return ImGui_ImplWin32_Init(window); }

void Shutdown() { ImGui_ImplWin32_Shutdown(); }

void NewFrame() { ImGui_ImplWin32_NewFrame(); }

bool IsErrorScreenInputQueued() { return false; }

float GetMinimumGuiScale() { return 1.0f; }

int GetDefaultCursorSize() {
    HDC hdc = GetDC(NULL);
    int dpi = GetDeviceCaps(hdc, LOGPIXELSY);
    ReleaseDC(NULL, hdc);

    return GetSystemMetricsForDpi(SM_CYCURSOR, dpi);
}

} // namespace platform::imgui
