#include "platform/windows/cursor.h"

#include "common/profiler.h"
#include "common/utils.h"
#include "features/fake_cursor.h"
#include "gui/gui.h"
#include "platform/windows/game_window.h"
#include "platform/windows/glfw_hooks.h"
#include "platform/windows/input_internal.h"
#include "runtime/app_state.h"
#include "window/sdl_game_window.h"

#include <string>

std::atomic<HCURSOR> g_specialCursorHandle{ NULL };

void EnsureSystemCursorVisible() {
    if (g_gameVersion < GameVersion(1, 13, 0)) { return; }

    CURSORINFO ci{ sizeof(CURSORINFO) };
    if (GetCursorInfo(&ci) && (ci.flags & CURSOR_SHOWING)) { return; }
    ShowCursor(TRUE);
}

void EnsureSystemCursorHidden() {
    if (g_gameVersion < GameVersion(1, 13, 0)) { return; }

    CURSORINFO ci{ sizeof(CURSORINFO) };
    if (GetCursorInfo(&ci) && !(ci.flags & CURSOR_SHOWING)) { return; }
    ShowCursor(FALSE);
}

static HCURSOR s_forcedCursorCached = nullptr;
static uint64_t s_forcedCursorCachedConfigVersion = UINT64_MAX;
static std::string s_forcedCursorCachedGameState;

HCURSOR ResolveForcedVisibleGuiCursor(const std::string& gameState) {
    const uint64_t version = g_configSnapshotVersion.load(std::memory_order_acquire);
    if (s_forcedCursorCached && version == s_forcedCursorCachedConfigVersion &&
        gameState == s_forcedCursorCachedGameState) {
        return s_forcedCursorCached;
    }
    static HCURSOR s_arrowCursor = LoadCursorW(NULL, IDC_ARROW);
    const CursorTextures::CursorData* cursorData = CursorTextures::GetSelectedCursor(gameState, 64);
    HCURSOR resolved = (cursorData && cursorData->hCursor) ? static_cast<HCURSOR>(cursorData->hCursor) : s_arrowCursor;
    s_forcedCursorCached = resolved;
    s_forcedCursorCachedConfigVersion = version;
    s_forcedCursorCachedGameState = gameState;
    return resolved;
}

std::string CurrentGameStateForCursor() {
    return GetPublishedGameState();
}

static bool IsCursorHiddenBySdlGame() {
    static const auto cursorVisible = [] {
        const HMODULE sdl = GetModuleHandleW(L"SDL3.dll");
        return sdl ? reinterpret_cast<bool (*)()>(GetProcAddress(sdl, "SDL_CursorVisible")) : nullptr;
    }();
    return cursorVisible && !cursorVisible();
}

InputHandlerResult HandleSetCursor(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam, const std::string& gameState) {
    if (uMsg != WM_SETCURSOR) { return { false, 0 }; }
    PROFILE_SCOPE("HandleSetCursor");

    if (g_showGui.load() && g_forceVisibleCursorWhileGuiOpen.load(std::memory_order_acquire) &&
        g_gameVersion >= GameVersion(1, 13, 0)) {
        EnsureSystemCursorVisible();
        SetCursor(ResolveForcedVisibleGuiCursor(gameState));
        return { true, true };
    }

    // Only the client area belongs to the game. Over the title bar and borders, let
    // DefWindowProc pick the arrow or resize cursor, the same as GLFW and SDL do.
    if (LOWORD(lParam) != HTCLIENT) { return { false, 0 }; }

    const bool isModern = g_gameVersion >= GameVersion(1, 13, 0);
    const bool cursorShouldHide = isModern ? g_nativeCursorGrabbed.load(std::memory_order_acquire) : !IsCursorVisible();
    if (cursorShouldHide && !g_showGui.load()) {
        SetCursor(NULL);
        return { true, true };
    }

    // Minecraft 26.4 hides the cursor in menus after keyboard navigation. SDL keeps it hidden.
    if (!g_showGui.load() && IsCursorHiddenBySdlGame()) { return { false, 0 }; }

    if (isModern) { EnsureSystemCursorVisible(); }

    const CursorTextures::CursorData* cursorData = CursorTextures::GetSelectedCursor(gameState, 64);
    if (cursorData && cursorData->hCursor) {
        SetCursor(static_cast<HCURSOR>(cursorData->hCursor));
        return { true, true };
    }
    return { false, 0 };
}

namespace platform {

bool IsSystemCursorShown() {
    if (g_gameVersion >= GameVersion(1, 13, 0)) {
        CURSORINFO ci = { sizeof(CURSORINFO) };
        if (!GetCursorInfo(&ci)) {
            Log("Failed to get cursor info");
            return false;
        }
        return (ci.flags & CURSOR_SHOWING) != 0;
    }

    if (g_specialCursorHandle.load() == NULL) { return true; }

    HCURSOR cur = GetCursor();
    return cur != NULL && cur != g_specialCursorHandle.load();
}

bool GetCursorInWindow(WindowHandle window, ScreenPoint& position) {
    POINT point{};
    if (!GetCursorPos(&point) || !ScreenToClient(static_cast<HWND>(window), &point)) { return false; }
    position = { static_cast<int>(point.x), static_cast<int>(point.y) };
    return true;
}

void ShowCursorForGui() {
    const bool wasCursorVisible = IsCursorVisible();
    g_forceVisibleCursorWhileGuiOpen.store(
        false, std::memory_order_release);
    if (!ApplyCursorConfinement()) {
        ClipCursor(NULL);
    }
    if (!wasCursorVisible &&
        g_gameVersion >= GameVersion(1, 13, 0)) {
        g_forceVisibleCursorWhileGuiOpen.store(
            true, std::memory_order_release);
        EnsureSystemCursorVisible();
        SetCursor(
            ResolveForcedVisibleGuiCursor(
                CurrentGameStateForCursor()));
    }
}

void RestoreCursorAfterGui() {
    HWND hwnd = g_minecraftHwnd.load(std::memory_order_relaxed);
    ApplyDeferredGuiCursorModeAfterClose();
    ApplyDeferredSdlRelativeMouseMode();

    const bool cursorVisibleAfterClose = g_wasCursorVisible.load(std::memory_order_acquire);
    if (ApplyCursorConfinement()) {
        // Confining only restricts movement; a menu cursor must stay visible.
        if (!cursorVisibleAfterClose) { SetCursor(NULL); }
    } else if (!cursorVisibleAfterClose) {
        RECT clipRect{};
        if (GetWindowClientRectInScreen(hwnd, clipRect)) {
            ClipCursor(&clipRect);
        } else {
            ClipCursor(NULL);
        }
        SetCursor(NULL);
    }

    FinalizeGuiCursorStateAfterClose();
}

} // namespace platform
