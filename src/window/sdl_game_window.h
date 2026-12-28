#pragma once

#include "platform/platform_types.h"
#include "platform/sdl_window.h"

#include <cstdint>

// Minecraft 26.3+ on SDL3: its window gets the size of the mode and its mouse the matching points. The SDL functions are the
// same on every system. The platform installs the hkSdl* functions in front of SDL's own.

extern platform::sdl::Api g_sdlApi;

bool hkSdlSetWindowRelativeMouseMode(void* window, bool enabled);
void hkSdlWarpMouseInWindow(void* window, float x, float y);
std::uint32_t hkSdlGetGlobalMouseState(float* x, float* y);
bool hkSdlSetWindowFullscreenMode(void* window, const void* mode);
bool hkSdlSetWindowSize(void* window, int width, int height);

// The settings close: applies the mouse mode that the game asked for meanwhile.
void ApplyDeferredSdlRelativeMouseMode();

// Parts of the event filter, which each platform installs itself. event is an SDL_Event.
bool ShouldBlockSdlEventWhileGuiOpen(std::uint32_t type);
void ApplySensitivityToSdlMotion(void* event);
void ApplyTranslatedSdlMousePoint(void* event);

bool PushSdlGameWindowResize(platform::WindowHandle window, int width, int height, int clientWidth, int clientHeight);
// True on this thread while the function above queues its events, so that the filter knows them.
bool IsPushingSdlGameWindowResize();
bool ForgetLastSdlGameWindowResize(platform::WindowHandle window);
bool GetSdlWindowUnitsPerClientPixel(platform::WindowHandle window, int clientWidth, int clientHeight, float& outX, float& outY);
bool IsSdlGameSizingWindow();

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

// For the window procedure: the point that belongs to the message it handles.
void SetSdlTranslatedMousePoint(float x, float y);
void ClearSdlTranslatedMousePoint();
