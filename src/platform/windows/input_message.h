#pragma once

#include "platform/input_event.h"

#include <Windows.h>

// InputEvent::native: the message as the game gets it when Toolscreen passes the event on.
struct Win32Message {
    HWND hWnd = nullptr;
    UINT uMsg = 0;
    WPARAM wParam = 0;
    LPARAM lParam = 0;
};

inline const Win32Message& GetWin32Message(const InputEvent& event) { return *static_cast<const Win32Message*>(event.native); }
