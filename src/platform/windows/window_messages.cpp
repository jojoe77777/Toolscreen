#include "platform/windows/window_messages.h"

#include <Windows.h>

const char* DescribeWindowMessage(unsigned message) {
    switch (message) {
    case WM_SIZE: return "WM_SIZE";
    case WM_WINDOWPOSCHANGING: return "WM_WINDOWPOSCHANGING";
    case WM_WINDOWPOSCHANGED: return "WM_WINDOWPOSCHANGED";
    case WM_STYLECHANGED: return "WM_STYLECHANGED";
    case WM_DISPLAYCHANGE: return "WM_DISPLAYCHANGE";
    case WM_NCCALCSIZE: return "WM_NCCALCSIZE";
    case WM_KEYDOWN: return "WM_KEYDOWN";
    case WM_SYSKEYDOWN: return "WM_SYSKEYDOWN";
    }
    return nullptr;
}
