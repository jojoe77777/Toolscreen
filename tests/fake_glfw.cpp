// A stand-in GLFW for the startup tests, loaded under different file names. Like the real one, it exports its API by
// name and creates its windows from a class whose procedure is in this module.

#include <windows.h>

static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    return DefWindowProcW(window, message, wParam, lParam);
}

extern "C" {

__declspec(dllexport) void* glfwCreateWindow(int width, int height, const char*, void*, void*) {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&WindowProc), &self);
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = WindowProc;
    windowClass.hInstance = self;
    windowClass.lpszClassName = L"GLFW30";
    RegisterClassExW(&windowClass);
    HWND window = CreateWindowExW(0, L"GLFW30", L"", WS_OVERLAPPEDWINDOW, 0, 0, width, height, nullptr, nullptr, self, nullptr);
    if (window) SetPropW(window, L"GLFW", window);
    return window;
}

__declspec(dllexport) HWND glfwGetWin32Window(void* window) { return static_cast<HWND>(window); }

}
