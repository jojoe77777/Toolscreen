#pragma once

#include "platform/game_window.h"

#include <Windows.h>

#include <atomic>

// The render thread can replace the subclass while the window thread forwards
// a message.  A raw function pointer here is a C++ data race.
struct AtomicWndProc {
    std::atomic<WNDPROC> value{ nullptr };
    AtomicWndProc& operator=(WNDPROC proc) {
        value.store(proc, std::memory_order_release);
        return *this;
    }
    operator WNDPROC() const { return value.load(std::memory_order_acquire); }
};

extern AtomicWndProc g_originalWndProc;
extern std::atomic<HWND> g_subclassedHwnd;

extern std::atomic<bool> g_pendingInitialInputStateApply;

bool SubclassGameWindow(HWND hwnd);

// The game's top-level window, a visible one if there is any. For the time before a window is tracked.
HWND FindGameWindow();
bool IsLegacyLwjglWindow(HWND hwnd);

// LWJGL 2 asks for the client size instead of handling WM_SIZE, so it gets the requested one.
typedef BOOL(WINAPI* GETCLIENTRECTPROC)(HWND, LPRECT);
extern GETCLIENTRECTPROC oGetClientRect;
BOOL WINAPI hkGetClientRect(HWND hWnd, LPRECT lpRect);
void SyncLegacyLwjglRequestedResizeOnSwapThread(HWND hwnd);
