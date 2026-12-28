#pragma once

#include <Windows.h>

typedef BOOL(WINAPI* SETCURSORPOSPROC)(int, int);
extern SETCURSORPOSPROC oSetCursorPos;
BOOL WINAPI hkSetCursorPos(int X, int Y);
typedef BOOL(WINAPI* GETCURSORPOSPROC)(LPPOINT);
extern GETCURSORPOSPROC oGetCursorPos;
BOOL WINAPI hkGetCursorPos(LPPOINT point);
typedef BOOL(WINAPI* CLIPCURSORPROC)(const RECT*);
extern CLIPCURSORPROC oClipCursor;
BOOL WINAPI hkClipCursor(const RECT* lpRect);
typedef HCURSOR(WINAPI* SETCURSORPROC)(HCURSOR);
extern SETCURSORPROC oSetCursor;
HCURSOR WINAPI hkSetCursor(HCURSOR hCursor);
typedef UINT(WINAPI* GETRAWINPUTDATAPROC)(HRAWINPUT hRawInput, UINT uiCommand, LPVOID pData, PUINT pcbSize, UINT cbSizeHeader);
extern GETRAWINPUTDATAPROC oGetRawInputData;
UINT WINAPI hkGetRawInputData(HRAWINPUT hRawInput, UINT uiCommand, LPVOID pData, PUINT pcbSize, UINT cbSizeHeader);

// What GetCursorPos reports on this thread while GLFW grabs the cursor.
struct GrabCenterOverride {
    bool active = false;
    POINT center{};
};
extern thread_local GrabCenterOverride t_grabCenterOverride;
bool TryGetViewportCenterOnScreen(HWND hwnd, POINT& center);
