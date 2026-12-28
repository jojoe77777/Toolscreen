#pragma once

#include "platform/input_event.h"

// Three views of the keys: what the player holds, what rebinds make of it, and what the game believes. The key state
// functions of platform/keyboard.h answer from the first two. glfwGetKey, SDL_GetKeyboardState and their relatives answer
// from the third.
// Setters run on the main thread. Getters run on any thread, except GetGameKeys and GetGameCursor.
// Contains no Cocoa: the tests of the input code use it on Windows as well.
namespace platform::macos {

// --- The player ---

// Modifiers name their side. Mouse buttons count as keys.
void SetPlayerKey(KeyCode key, bool down);
void SetCapsLockOn(bool on);
// Ignores rebinds. Key::Shift, Key::Control and Key::Alt mean either side.
bool IsPlayerKeyDown(KeyCode key);
InputModifiers GetPlayerModifiers();

// --- Rebinds ---

// A rebind takes this held key away. IsKeyDown reports it as up until ShowKey, which the release calls.
void HideKey(KeyCode key, bool ignoredByHotkeys);
void ShowKey(KeyCode key);
// A rebind presses a modifier. IsKeyDown reports it as down, the player's keys stay as they are.
void SetRebindModifier(KeyCode key, bool down);

// --- The game ---

// Only game_input.cpp writes this part, before it calls the game. Keys are numbers of the game's own library: GLFW keys or
// SDL scancodes. Other numbers, such as GLFW_KEY_UNKNOWN, are ignored and read as up.
inline constexpr int kGameKeyCount = 512; // SDL_SCANCODE_COUNT, more than GLFW_KEY_LAST

// Both return whether the game believed the key to be down before.
bool SetGameKey(int libraryKey, bool down);
bool SetGameMouseButton(KeyCode button, bool down);
bool IsGameKeyDown(int libraryKey);
bool IsGameMouseButtonDown(KeyCode button);
// kGameKeyCount values at an address that never changes, since the game can keep what SDL_GetKeyboardState returns.
const bool* GetGameKeys();

enum class GameCursorMode { Normal, Hidden, Grabbed };
struct GameCursor {
    GameCursorMode mode = GameCursorMode::Normal; // What the game asked for, also while the settings are open
    double x = 0.0;                               // In the units of the window size that the game was told. Endless while grabbed
    double y = 0.0;
};
GameCursor GetGameCursor();
void SetGameCursor(const GameCursor& cursor);

// --- Reset ---

// The game has another window, or lost its focus and got all releases.
void ForgetGameKeys();
// Everything, also the cursor.
void ResetInputState();

} // namespace platform::macos
