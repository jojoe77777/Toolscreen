#pragma once

// Framebuffer pixels from the top left corner. right and bottom are exclusive.
struct ScreenPoint {
    int x = 0;
    int y = 0;
};

struct ScreenRect {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
};

inline bool IsInside(ScreenPoint point, const ScreenRect& rect) {
    return point.x >= rect.left && point.x < rect.right && point.y >= rect.top && point.y < rect.bottom;
}

namespace platform {

// HWND on Windows, NSWindow* (not retained) on macOS. Shared code compares it and passes it on, nothing else.
using WindowHandle = void*;

} // namespace platform
