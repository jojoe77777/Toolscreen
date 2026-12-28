#pragma once

#include <span>

namespace platform {

// Options that make sense on this system. All true on Windows, except trackingSpeed and superInHotkeys. The settings hide the others, but still show one whose stored
// value is on, so that the player can turn it off. Hiding does not change the config.
struct UiFeatures {
    bool separateCaptureImage = false; // "Only on OBS", "Only on my screen", "Hide animations in game"
    bool pointerSpeed = false;
    bool trackingSpeed = false; // The pointer speed of macOS. False on Windows
    bool rawInputNote = false;
    bool cursorEscape = false;
    bool systemWindowSwitch = false; // Allow System Alt+Tab
    bool systemQuitShortcut = false; // Allow System Alt+F4
    bool capsLockSuppression = false;
    bool windowOverlays = false; // Off: without their tab
    bool windowCaptureMethods = false;
    bool windowForceUpdate = false;
    bool windowInteraction = false;
    bool browserHardwareAcceleration = false;
    bool browserMediaKeys = false;
    bool hookChaining = false;
    bool pcKeyboardLayout = false; // Draw a PC keyboard in the layout window. Off: a Mac keyboard
    bool superInHotkeys = false;   // Cmd is held for a combination like Ctrl. Windows keeps most of those with its key to itself.
};
const UiFeatures& GetUiFeatures();

// Texts that need other words on this system. LoadTranslation copies the replacement over the key.
struct TextOverride {
    const char* key;
    const char* replacementKey;
};
std::span<const TextOverride> GetTextOverrides();

// Licences of libraries that only this system's build contains. An empty paragraph is a gap, one that starts with "* " a bullet.
struct LicenseText {
    const char* name;
    std::span<const char* const> paragraphs;
};
std::span<const LicenseText> GetPlatformLicenses();

} // namespace platform
