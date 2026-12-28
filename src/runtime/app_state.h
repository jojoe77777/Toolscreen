#pragma once

#include "platform/key_codes.h"

#include <atomic>
#include <string>
#include <thread>
#include <unordered_set>

typedef unsigned int GLuint;

// State of the running program that several parts share. gui.h, utils.h and render.h declare the rest of what app_state.cpp
// defines.

extern std::atomic<bool> g_configLoaded;
extern std::atomic<bool> g_gameWindowActive;
extern std::unordered_set<KeyCode> g_hotkeyMainKeys; // Guarded by g_hotkeyMainKeysMutex

// Whether the game holds the cursor: GLFW's disabled cursor mode or SDL3's relative mouse mode. While the settings are open
// this is what the game had before.
extern std::atomic<bool> g_nativeCursorGrabbed;
extern std::atomic<void*> g_lastSdlCursorWindow; // SDL_Window*
// What the game asked SDL3 for while the settings were open: 0 or 1.
inline constexpr int kDeferredGuiSdlRelativeMouseModeNone = -1;
extern std::atomic<int> g_deferredGuiSdlRelativeMouseMode;
// The game changed its cursor mode while the settings are open. Closing them then shows or hides the cursor accordingly.
void UpdateGuiCursorRestoreState(bool cursorVisibleAfterClose);

enum class CapturingState { NONE = 0, DISABLED = 1, NORMAL = 2 };
extern std::atomic<CapturingState> g_capturingMousePos;

extern std::atomic<bool> g_glewLoaded;
extern std::atomic<bool> g_isTransitioningMode;
extern std::string g_lastFrameModeId;
extern std::atomic<GLuint> g_lastTrackedGameFramebufferTextureId;
extern std::atomic<GLuint> g_lastTrackedGameTextureBindId;
extern std::atomic<unsigned long> g_lastSwapBuffersThreadId;
extern std::atomic<bool> g_graphicsHookDetected;
extern std::atomic<bool> g_obsCaptureReady;

extern std::thread& g_monitorThread;
extern std::thread& g_imageMonitorThread;
