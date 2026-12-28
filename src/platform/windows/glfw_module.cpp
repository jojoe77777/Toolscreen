#include "platform/windows/glfw_module.h"

namespace GlfwModule {

HMODULE FindForWindow(HWND window) {
    // GLFW registers its window class with a procedure from its own module. Subclassing a window leaves that alone.
    const ULONG_PTR classProc = window ? GetClassLongPtrW(window, GCLP_WNDPROC) : 0;
    HMODULE owner = nullptr;
    if (classProc &&
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(classProc), &owner) &&
        GetProcAddress(owner, "glfwCreateWindow") && GetProcAddress(owner, "glfwGetWin32Window")) {
        return owner;
    }
    return GetModuleHandleW(L"glfw.dll");
}

}
