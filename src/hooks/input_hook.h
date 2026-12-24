#pragma once

#include <atomic>
#include <Windows.h>
#include <string>
#include <vector>

struct Config;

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

struct InputHandlerResult {
    bool consumed;
    LRESULT result;
};

// Custom message: treat payload as WM_CHAR/WM_SYSCHAR without running HandleCharRebinding.
inline constexpr UINT WM_TOOLSCREEN_CHAR_NO_REBIND = WM_APP + 0x2A1;
// Custom messages: treat payload as WM_KEYDOWN/WM_KEYUP without running HandleKeyRebinding.
inline constexpr UINT WM_TOOLSCREEN_KEYDOWN_NO_REBIND = WM_APP + 0x2A2;
inline constexpr UINT WM_TOOLSCREEN_KEYUP_NO_REBIND = WM_APP + 0x2A3;
inline constexpr UINT WM_TOOLSCREEN_APPLY_FOCUS_REGAIN_SIZE = WM_APP + 0x2A4;
inline constexpr UINT WM_TOOLSCREEN_LOCAL_KEY_REPEAT = WM_APP + 0x2A5;
inline constexpr UINT WM_TOOLSCREEN_INVOKE_GLFW_RESIZE_CALLBACKS = WM_APP + 0x2A6;
// Posted by the low-level keyboard hook on Vulkan: process the queued early copies of key events.
inline constexpr UINT WM_TOOLSCREEN_VULKAN_FAST_PATH_KEY = WM_APP + 0x2A7;
// Posted on WM_DISPLAYCHANGE: sends an SDL3 game the mode size again.
inline constexpr UINT WM_TOOLSCREEN_SDL_DISPLAY_CHANGED = WM_APP + 0x2A8;

InputHandlerResult HandleMouseMoveViewportOffset(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM& lParam);

InputHandlerResult HandleShutdownCheck(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

InputHandlerResult HandleWindowValidation(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

// Registered window message that Toolscreen's window procedure answers with 1.
UINT GetToolscreenIsInstalledMessageId();
InputHandlerResult HandleToolscreenQueryMessages(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

InputHandlerResult HandleNonFullscreenCheck(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

void HandleCharLogging(UINT uMsg, WPARAM wParam, LPARAM lParam);

InputHandlerResult HandleAltF4(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

InputHandlerResult HandleConfigLoadFailure(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

InputHandlerResult HandleSetCursor(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam, const std::string& gameState);

InputHandlerResult HandleDestroy(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

InputHandlerResult HandleImGuiInput(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

InputHandlerResult HandleGuiToggle(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
void ToggleSettingsGuiFromRenderer(HWND hWnd);
bool ConsumeVulkanGuiHotkeyPress();
// True once after the window procedure handled a press of the GUI hotkey, which the renderer's poll must then ignore.
bool ConsumeGuiHotkeyHandledByWindow();
// Whether another hotkey with the GUI hotkey's main key and more keys is held. The longer one takes the press.
bool IsLongerHotkeyThanGuiHotkeyHeld(const Config& cfg);

InputHandlerResult HandleBorderlessToggle(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

InputHandlerResult HandleImageOverlaysToggle(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
InputHandlerResult HandleWindowOverlaysToggle(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
InputHandlerResult HandleNinjabrainOverlayToggle(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
InputHandlerResult HandleKeyRebindsToggle(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

InputHandlerResult HandleWindowOverlayKeyboard(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

InputHandlerResult HandleWindowOverlayMouse(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

// Block input when GUI is open (mouse button releases are forwarded to the game)
InputHandlerResult HandleGuiInputBlocking(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

InputHandlerResult HandleActivate(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

// Whether this message moved or resized the client area that Confine Cursor keeps the cursor in. Call it once per message.
bool IsConfinedCursorAreaChange(HWND hWnd, UINT uMsg, LPARAM lParam);

InputHandlerResult HandleHotkeys(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam, const std::string& currentModeId,
                                 const std::string& gameState);

InputHandlerResult HandleMouseCoordinateTranslationPhase(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM& lParam);
// While SDL3's window procedure handles a mouse message Toolscreen translated, the point the game should get, in
// the logical units of the mode-sized window Minecraft believes it has. False on other threads and messages.
bool TryGetSdlTranslatedMousePoint(float& x, float& y);

// Makes the mouse events SDL3 queues on this thread carry this game point, whatever SDL itself holds.
class ScopedSdlGameMousePoint {
  public:
    ScopedSdlGameMousePoint(float x, float y);
    ~ScopedSdlGameMousePoint();
    ScopedSdlGameMousePoint(const ScopedSdlGameMousePoint&) = delete;
    ScopedSdlGameMousePoint& operator=(const ScopedSdlGameMousePoint&) = delete;

  private:
    bool m_previousActive;
    float m_previousX;
    float m_previousY;
};

// Inverse of HandleMouseCoordinateTranslationPhase: maps a point in the game's client space (the mode size the
// game believes its window is) to where it is presented in the real window's client area.
bool MapGameClientPointToWindowClient(HWND hWnd, int& x, int& y);
// The other way round. False for a point outside the client area.
bool MapWindowClientPointToGameClient(HWND hWnd, int& x, int& y);

InputHandlerResult HandleKeyRebinding(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

InputHandlerResult HandleCustomKeyNoRebind(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

InputHandlerResult HandleCustomCharNoRebind(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

InputHandlerResult HandleCharRebinding(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

void ResetLocalKeyRepeatState(HWND hWnd);

// Releases everything the rebinds hold in the game. The source keys still count as held (and hidden, if the low-level
// hook hides them), so their repeats and key-ups do not look like new presses.
void ReleaseRebindOutputs(HWND hWnd);
// Also forgets the source keys, for when their key-ups may not arrive (focus loss).
void ReleaseActiveLowLevelRebindKeys(HWND hWnd);
// Stops the thread that owns the low-level keyboard hook (removing the hook). Called on DLL detach.
void StopLowLevelKeyboardHookThread();
// Reports whether the low-level keyboard hook is installed and which thread owns it.
bool GetLowLevelKeyboardHookState(DWORD& outHookThreadId);

void ReleaseHeldPassthroughRebindSources(HWND hWnd);

bool IsKeyCurrentlyLowLevelSuppressed(DWORD vk);
// Whether an early Vulkan copy of a key event is being handled and the key was pressed before it. GetKeyState may not know
// about the key yet.
bool IsKeyDownForVulkanFastPathCopy(DWORD key);
// Whether the player holds a key that a hotkey needs. Unlike GetKeyState this includes keys the low-level hook hides
// from Windows, except those whose rebind presses another modifier instead. releasedVk is a key the current event
// releases (0 for none); it counts as up.
bool IsHotkeyKeyHeld(DWORD key, DWORD releasedVk = 0);
// The same for a key pressed before the hotkey's main key. A key hidden by a rebind that has sourceCountsForHotkeys off
// only counts for release hotkeys.
bool IsHotkeyPrefixKeyHeld(DWORD key, bool isReleaseHotkey);
// GetAsyncKeyState as if no rebind existed: a key that only a rebind presses is up, a key a rebind hides is down.
SHORT GetPhysicalAsyncKeyState(DWORD key);

// SDL3's relative mouse mode reads mouse buttons on its own thread, past the window procedure. True for a queued SDL
// button press or wheel event whose source a rebind replaces, and for the release of such a press.
bool ShouldHideSdlMouseEventFromGame(const void* sdlEvent);

// The SDL3 functions that deliver a rebind's mouse output while relative mouse mode ignores window messages.
struct SdlMouseApi {
    void* (*getKeyboardFocus)() = nullptr;
    uint32_t (*getWindowId)(void* window) = nullptr;
    bool (*getWindowRelativeMouseMode)(void* window) = nullptr;
    bool (*pushEvent)(void* event) = nullptr;
    uint32_t (*getMouseState)(float* x, float* y) = nullptr;
    // Calls filter for every queued event and drops those it returns false for. May be missing.
    void (*filterEvents)(bool (*filter)(void* userdata, void* event), void* userdata) = nullptr;
};

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
void SetDispatchingVulkanFastPathKeyCopyForTest(bool dispatching);
size_t CountVulkanFastPathCopiesOfResentKeyForTest(HWND hWnd, DWORD vk, bool resend);
bool IsVulkanFastPathCopyQueuedWithoutFocusForTest(HWND hWnd, DWORD vk);
size_t CountModifierReleaseRecordsAfterSwallowForTest(HWND hWnd, DWORD vk);
void QueueLateVulkanFastPathCopyForTest(DWORD vk, UINT scanCodeWithFlags, DWORD time);
void NoteAltGrControlPressForTest(DWORD time);
void SetGuiHotkeyPhysicalPressTimeForTest(DWORD time);
// Stands in for SDL3.dll. An empty one goes back to the real one.
void SetSdlMouseApiForTest(const SdlMouseApi& api);
void ClearLowLevelSuppressedKeysForTest();
void ResetSyntheticRebindKeyEventsForTest();
size_t GetSyntheticRebindKeyEventCountForTest();
bool GetSyntheticRebindKeyEventForTest(size_t index, UINT& outScanCodeWithFlags, bool& outKeyDown);
size_t GetActiveSyntheticRebindOutputCountForTest();
void ResetExactKeyboardMessageStateForTest();
size_t GetUnreboundKeyDownCountForTest();
void ResetHotkeyRuntimeStateForTest();
// Installs then removes the low-level keyboard hook through its owning thread.
bool CycleLowLevelKeyboardHookForTest(DWORD& outHookThreadId, bool& outInstalled, bool& outRemoved);
void ResetLowLevelExactModifierStateForTest();
void SetLowLevelExactModifierDownForTest(DWORD vk, bool isDown);
bool DoesLowLevelHotkeyChordMatchForTest(const std::vector<DWORD>& keys, DWORD incomingVk);
void SetPhysicalModifierDownForTest(DWORD vk, bool isDown);
void ResetPhysicalModifierStateForTest();
void QueueSuppressedLowLevelKeyForTest(DWORD vk, UINT scanCodeWithFlags, bool isSystemKey);
void QueueLowLevelExactModifierKeydownForTest(DWORD vk);
void QueueLowLevelExactModifierKeyupForTest(DWORD vk);
DWORD ResolveTrackedKeyboardVkFromMessageForTest(UINT uMsg, WPARAM wParam, LPARAM lParam);
bool IsDeepSuppressionEligibleSourceVkForTest(DWORD vk);
bool ShouldDeepSuppressRebindForTest(DWORD fromKey, DWORD toKey);
#endif

LRESULT CALLBACK SubclassedWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);


