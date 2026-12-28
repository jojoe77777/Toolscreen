#pragma once

#include "platform/input_event.h"
#include "platform/macos/key_table.h"

#include <cstdint>
#include <string_view>

// How game_input.cpp reaches the game: one GameOutput for each of GLFW, SDL3 and LWJGL 2. Contains no Cocoa.
namespace platform::macos {

// InputEvent::native. What the library reported, so that an event can go on exactly as it came.
struct NativeInput {
    int libraryKey = -1;         // GLFW key or SDL scancode. LWJGL 2: the macKeyCode plus 1, since 0 is no key elsewhere
    int macKeyCode = 0;          // As the library reported it, before CorrectIsoKeyCode
    std::uint32_t modifiers = 0; // In the bits of the library
    double x = 0.0;              // Points in the window, from the top left corner
    double y = 0.0;
    ScreenPoint pixel; // The same as InputEvent::position had it before shared code mapped it to the game
    double scrollX = 0.0; // As the library counts: SDL to the right, GLFW and AppKit to the left
    double scrollY = 0.0;
    void* event = nullptr;          // SDL_Event* or NSEvent*. Null for GLFW and for repeats that Toolscreen makes
    mutable bool forwarded = false; // The game gets the event itself
};

struct GameKey {
    int libraryKey = -1; // -1: the library has no name for it
    int macKeyCode = 0; // On a US keyboard, before CorrectIsoKeyCode takes effect
};

enum class KeyAction { Release, Press, Repeat };

// native is null for input that Toolscreen makes itself. The state in input_state.h is up to date before each call.
class GameOutput {
  public:
    // -1 when the library has no name for it.
    virtual int GetLibraryKey(const KeyEntry& entry) const = 0;

    virtual void SendKey(const GameKey& key, KeyAction action, const NativeInput* native) = 0;
    virtual void SendText(char32_t text, const NativeInput* native) = 0;
    virtual void SendMouseButton(KeyCode button, bool down, const NativeInput* native) = 0;
    // In the units of the window size that the game was told, from the top left corner
    virtual void SendMousePosition(double x, double y, const NativeInput* native) = 0;
    // Notches in the directions of the library. y is positive away from the player.
    virtual void SendScroll(double x, double y, const NativeInput* native) = 0;

    // Around a key press and the text that it types. text is what the event of the library types itself, where it is known.
    virtual void BeginKeyPress(const NativeInput& native, std::u32string_view text) {
        (void)native;
        (void)text;
    }
    virtual void EndKeyPress() {}

  protected:
    ~GameOutput() = default;
};

// The library of the tracked window. Null: the game gets nothing.
void SetGameOutput(GameOutput* output);
GameOutput* GetGameOutput();

// The modifier keys as Windows would report them to the game. A side counts only when a rebind hides or presses a key of its
// family. All others stay as the library reports them.
struct GameModifiers {
    bool isChanged = false; // Of the family
    bool left = false;
    bool right = false;

    bool Either() const { return left || right; }
};
GameModifiers GetGameModifiers(KeyCode family); // Key::Shift, Key::Control, Key::Alt or Key::LeftSuper

// Framebuffer pixels of the game's own picture to the units it expects, and back.
void GamePixelsToUnits(double pixelX, double pixelY, double& x, double& y);
void GameUnitsToPixels(double x, double y, double& pixelX, double& pixelY);

// Lets go of everything that the game believes to be down.
void ReleaseGameKeys();

} // namespace platform::macos
