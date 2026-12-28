#include "platform/windows/cursor_hooks.h"

#include "common/utils.h"
#include "features/fake_cursor.h"
#include "gui/gui.h"
#include "input/mouse_sensitivity.h"
#include "platform/windows/cursor.h"
#include "platform/windows/game_window.h"
#include "platform/windows/sdl_hooks.h"
#include "runtime/app_state.h"
#include "version.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

SETCURSORPOSPROC oSetCursorPos = NULL;
SETCURSORPOSPROC g_oSetCursorPosThirdParty = NULL;
std::atomic<void*> g_setCursorPosThirdPartyHookTarget{ nullptr };
GETCURSORPOSPROC oGetCursorPos = NULL;
CLIPCURSORPROC oClipCursor = NULL;
CLIPCURSORPROC g_oClipCursorThirdParty = NULL;
std::atomic<void*> g_clipCursorThirdPartyHookTarget{ nullptr };
SETCURSORPROC oSetCursor = NULL;
SETCURSORPROC g_oSetCursorThirdParty = NULL;
std::atomic<void*> g_setCursorThirdPartyHookTarget{ nullptr };

BOOL ClipCursorDirect(const RECT* lpRect) {
    CLIPCURSORPROC directProc = oClipCursor ? oClipCursor : ::ClipCursor;
    if (!directProc) return FALSE;
    return directProc(lpRect);
}

namespace platform {

bool ApplyCursorConfinement() {
    if (!g_config.confineCursor) { return false; }

    RECT clipRect{};
    HWND hwnd = g_minecraftHwnd.load(std::memory_order_relaxed);
    if (!IsWindowInForegroundTree(hwnd)) { return false; }
    if (!GetWindowClientRectInScreen(hwnd, clipRect)) { return false; }

    return ClipCursorDirect(&clipRect) != FALSE;
}

void ReleaseCursorConfinement() { ClipCursorDirect(NULL); }

} // namespace platform

GETRAWINPUTDATAPROC oGetRawInputData = NULL;
GETRAWINPUTDATAPROC g_oGetRawInputDataThirdParty = NULL;
std::atomic<void*> g_getRawInputDataThirdPartyHookTarget{ nullptr };

static const RECT* ResolveClipCursorRect(const RECT* lpRect, RECT& resolvedRect) {
    if (g_config.confineCursor) {
        HWND hwnd = g_minecraftHwnd.load();
        if (IsWindowInForegroundTree(hwnd) && GetWindowClientRectInScreen(hwnd, resolvedRect)) { return &resolvedRect; }
    }

    if (g_showGui.load()) { return NULL; }

    if (g_gameVersion < GameVersion(1, 13, 0) && g_config.allowCursorEscape) { return NULL; }

    return lpRect;
}

static BOOL ClipCursorHook_Impl(CLIPCURSORPROC next, const RECT* lpRect) {
    if (!next) return FALSE;

    RECT resolvedRect{};
    return next(ResolveClipCursorRect(lpRect, resolvedRect));
}

BOOL WINAPI hkClipCursor(const RECT* lpRect) { return ClipCursorHook_Impl(oClipCursor, lpRect); }

BOOL WINAPI hkClipCursor_ThirdParty(const RECT* lpRect) {
    CLIPCURSORPROC next = g_oClipCursorThirdParty ? g_oClipCursorThirdParty : oClipCursor;
    return ClipCursorHook_Impl(next, lpRect);
}

// LWJGL 2 hides the cursor by setting a fully transparent one, sized for the display scaling.
bool IsBlankCursor(HCURSOR cursor) {
    ICONINFO info{};
    if (!GetIconInfo(cursor, &info)) return false;

    // Reads a bitmap as 32-bit pixels. Black and white mask bits become 0x000000 and 0xFFFFFF.
    const auto readPixels = [](HBITMAP bitmap, std::vector<uint32_t>& pixels) {
        BITMAP size{};
        if (!bitmap || !GetObject(bitmap, sizeof(size), &size) || size.bmWidth <= 0 || size.bmHeight <= 0) return false;
        BITMAPINFO format{};
        format.bmiHeader.biSize = sizeof(format.bmiHeader);
        format.bmiHeader.biWidth = size.bmWidth;
        format.bmiHeader.biHeight = -size.bmHeight;
        format.bmiHeader.biPlanes = 1;
        format.bmiHeader.biBitCount = 32;
        format.bmiHeader.biCompression = BI_RGB;
        pixels.assign(static_cast<size_t>(size.bmWidth) * size.bmHeight, 0);
        HDC dc = GetDC(NULL);
        const int rows = GetDIBits(dc, bitmap, 0, size.bmHeight, pixels.data(), &format, DIB_RGB_COLORS);
        ReleaseDC(NULL, dc);
        return rows == size.bmHeight;
    };

    std::vector<uint32_t> mask;
    std::vector<uint32_t> color;
    bool blank = readPixels(info.hbmMask, mask) && (!info.hbmColor || readPixels(info.hbmColor, color));
    if (blank && !info.hbmColor) {
        // Without a color bitmap, the lower half of the mask holds the colors.
        color.assign(mask.begin() + mask.size() / 2, mask.end());
        mask.resize(mask.size() / 2);
    }
    blank = blank && std::all_of(mask.begin(), mask.end(), [](uint32_t pixel) { return (pixel & 0xFFFFFF) == 0xFFFFFF; }) &&
            std::all_of(color.begin(), color.end(), [](uint32_t pixel) { return pixel == 0; });

    if (info.hbmMask) DeleteObject(info.hbmMask);
    if (info.hbmColor) DeleteObject(info.hbmColor);
    return blank;
}

static HCURSOR SetCursorHook_Impl(SETCURSORPROC next, HCURSOR hCursor) {
    if (!next) return NULL;

    if (g_gameVersion >= GameVersion(1, 13, 0)) {
        if (hCursor != NULL && !g_nativeCursorGrabbed.load(std::memory_order_acquire)) {
            const std::string localGameState = GetPublishedGameState();
            const CursorTextures::CursorData* cursorData = CursorTextures::GetSelectedCursor(localGameState, 64);
            if (cursorData && cursorData->hCursor) { return next(static_cast<HCURSOR>(cursorData->hCursor)); }
        }
        return next(hCursor);
    }

    if (g_showGui.load()) {
        const std::string localGameState = GetPublishedGameState();
        const CursorTextures::CursorData* cursorData = CursorTextures::GetSelectedCursor(localGameState, 64);
        if (cursorData && cursorData->hCursor) { return next(static_cast<HCURSOR>(cursorData->hCursor)); }
    }

    if (hCursor == NULL || g_specialCursorHandle.load() != NULL) { return next(hCursor); }

    static std::mutex s_scannedCursorHandlesMutex;
    static std::unordered_set<HCURSOR> s_scannedCursorHandles;
    {
        std::lock_guard<std::mutex> lock(s_scannedCursorHandlesMutex);
        if (!s_scannedCursorHandles.insert(hCursor).second) {
            return next(hCursor);
        }
    }

    if (IsBlankCursor(hCursor)) {
        Log("hkSetCursor: Detected the game's blank cursor, caching for later use");
        g_specialCursorHandle.store(hCursor);
    }

    return next(hCursor);
}

HCURSOR WINAPI hkSetCursor(HCURSOR hCursor) { return SetCursorHook_Impl(oSetCursor, hCursor); }

HCURSOR WINAPI hkSetCursor_ThirdParty(HCURSOR hCursor) {
    SETCURSORPROC next = g_oSetCursorThirdParty ? g_oSetCursorThirdParty : oSetCursor;
    return SetCursorHook_Impl(next, hCursor);
}
static BOOL SetCursorPosHook_Impl(SETCURSORPOSPROC next, int X, int Y) {
    if (!next) return FALSE;

    const bool guiOpen = g_showGui.load(std::memory_order_acquire);
    const CapturingState capturingState = g_capturingMousePos.load(std::memory_order_acquire);
    HWND hwnd = g_minecraftHwnd.load(std::memory_order_relaxed);
    if (hwnd != NULL && !IsWindowInForegroundTree(hwnd)) {
        if (guiOpen || capturingState != CapturingState::NONE) {
            g_capturingMousePos.store(CapturingState::NONE, std::memory_order_release);
            return TRUE;
        }
        return next(X, Y);
    }

    if (guiOpen) { return TRUE; }
    if (g_isShuttingDown.load()) { return next(X, Y); }

    return next(X, Y);
}

BOOL WINAPI hkSetCursorPos(int X, int Y) { return SetCursorPosHook_Impl(oSetCursorPos, X, Y); }

BOOL WINAPI hkSetCursorPos_ThirdParty(int X, int Y) {
    SETCURSORPOSPROC next = g_oSetCursorPosThirdParty ? g_oSetCursorPosThirdParty : oSetCursorPos;
    return SetCursorPosHook_Impl(next, X, Y);
}

// Set while GLFW grabs the cursor. GLFW reads the cursor position during the grab and puts the cursor back there when
// the next game GUI opens. A mouse move handled between the game's centering warp and that read would displace the
// cursor (UCD), so the read reports the center instead. The release is left alone: GLFW's own saved position is what
// makes intentional cursor manipulation (ICM) by refocusing or resizing the window work.
thread_local GrabCenterOverride t_grabCenterOverride;

BOOL WINAPI hkGetCursorPos(LPPOINT point) {
    if (t_grabCenterOverride.active && point) {
        *point = t_grabCenterOverride.center;
        return TRUE;
    }
    return oGetCursorPos ? oGetCursorPos(point) : FALSE;
}

bool TryGetViewportCenterOnScreen(HWND hwnd, POINT& center) {
    const ModeViewportInfo viewport = GetCurrentModeViewport();
    if (!viewport.valid) { return false; }

    RECT originRect{};
    if (!GetWindowClientRectInScreen(hwnd, originRect) && !GetMonitorRectForWindow(hwnd, originRect)) { return false; }

    center.x = originRect.left + viewport.stretchX + viewport.stretchWidth / 2;
    center.y = originRect.top + viewport.stretchY + viewport.stretchHeight / 2;
    return true;
}

void FinalizeGuiCursorStateAfterClose() {
    if (g_forceVisibleCursorWhileGuiOpen.load(std::memory_order_acquire)) {
        if (g_gameVersion >= GameVersion(1, 13, 0) && IsCursorVisible()) {
            ShowCursor(FALSE);
        }
        g_forceVisibleCursorWhileGuiOpen.store(false, std::memory_order_release);
    }

    if (!g_wasCursorVisible.load(std::memory_order_acquire) && g_gameVersion < GameVersion(1, 13, 0)) {
        HCURSOR airCursor = g_specialCursorHandle.load(std::memory_order_acquire);
        if (airCursor != NULL) {
            SetCursor(airCursor);
        }
    }
}

static UINT GetRawInputDataHook_Impl(GETRAWINPUTDATAPROC next, HRAWINPUT hRawInput, UINT uiCommand, LPVOID pData, PUINT pcbSize,
                                    UINT cbSizeHeader) {
    if (!next) return static_cast<UINT>(-1);

    UINT result = next(hRawInput, uiCommand, pData, pcbSize, cbSizeHeader);

    if (result == static_cast<UINT>(-1) || pData == nullptr || uiCommand != RID_INPUT) { return result; }

    if (g_showGui.load() || g_isShuttingDown.load()) { return result; }

    RAWINPUT* raw = reinterpret_cast<RAWINPUT*>(pData);

    // SDL3 scales its motion events in ToolscreenSdlEventFilter instead. Its raw input thread reads through
    // GetRawInputBuffer, and scaling here as well would apply the sensitivity twice to any WM_INPUT it handles.
    if (g_sdlMotionScalingInstalled.load(std::memory_order_acquire)) { return result; }

    if (raw->header.dwType == RIM_TYPEMOUSE) {
        float sensitivityX = 1.0f;
        float sensitivityY = 1.0f;
        ResolveMouseSensitivity(sensitivityX, sensitivityY);

        if (!(raw->data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)) {
            static float xAccum = 0.0f;
            static float yAccum = 0.0f;
            static float lastSensitivityX = 1.0f;
            static float lastSensitivityY = 1.0f;
            static bool hasLastSensitivity = false;

            const bool sensitivityChanged = !hasLastSensitivity || (std::fabs(sensitivityX - lastSensitivityX) > 0.000001f) ||
                                          (std::fabs(sensitivityY - lastSensitivityY) > 0.000001f);
            if (sensitivityChanged) {
                xAccum = 0.0f;
                yAccum = 0.0f;
                lastSensitivityX = sensitivityX;
                lastSensitivityY = sensitivityY;
                hasLastSensitivity = true;
            }

            const LONG rawX = raw->data.mouse.lLastX;
            const LONG rawY = raw->data.mouse.lLastY;

            // Prevent stale remainder from one direction delaying opposite-direction output.
            if (rawX != 0 && xAccum != 0.0f && ((rawX > 0) != (xAccum > 0.0f))) { xAccum = 0.0f; }
            if (rawY != 0 && yAccum != 0.0f && ((rawY > 0) != (yAccum > 0.0f))) { yAccum = 0.0f; }

            if (sensitivityX != 1.0f || sensitivityY != 1.0f) {
                xAccum += rawX * sensitivityX;
                yAccum += rawY * sensitivityY;

                float roundedX = std::round(xAccum);
                float roundedY = std::round(yAccum);

                if (roundedX > static_cast<float>(LONG_MAX)) roundedX = static_cast<float>(LONG_MAX);
                if (roundedX < static_cast<float>(LONG_MIN)) roundedX = static_cast<float>(LONG_MIN);
                if (roundedY > static_cast<float>(LONG_MAX)) roundedY = static_cast<float>(LONG_MAX);
                if (roundedY < static_cast<float>(LONG_MIN)) roundedY = static_cast<float>(LONG_MIN);

                LONG outputX = static_cast<LONG>(roundedX);
                LONG outputY = static_cast<LONG>(roundedY);

                xAccum -= static_cast<float>(outputX);
                yAccum -= static_cast<float>(outputY);

                raw->data.mouse.lLastX = outputX;
                raw->data.mouse.lLastY = outputY;
            } else {
                // No scaling: avoid carrying stale fractional remainder across future overrides.
                xAccum = 0.0f;
                yAccum = 0.0f;
            }
        }
    }

    return result;
}

UINT WINAPI hkGetRawInputData(HRAWINPUT hRawInput, UINT uiCommand, LPVOID pData, PUINT pcbSize, UINT cbSizeHeader) {
    return GetRawInputDataHook_Impl(oGetRawInputData, hRawInput, uiCommand, pData, pcbSize, cbSizeHeader);
}

UINT WINAPI hkGetRawInputData_ThirdParty(HRAWINPUT hRawInput, UINT uiCommand, LPVOID pData, PUINT pcbSize, UINT cbSizeHeader) {
    GETRAWINPUTDATAPROC next = g_oGetRawInputDataThirdParty ? g_oGetRawInputDataThirdParty : oGetRawInputData;
    return GetRawInputDataHook_Impl(next, hRawInput, uiCommand, pData, pcbSize, cbSizeHeader);
}
