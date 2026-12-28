#pragma once

#include <cstdint>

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
// Stands in for SDL3.dll. An empty one goes back to the real one.
void SetSdlMouseApiForTest(const SdlMouseApi& api);
#endif
