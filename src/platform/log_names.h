#pragma once

namespace platform {

// Words in log lines that shared code writes. Those of Windows stay as older versions wrote them.
struct LogNames {
    const char* library;      // What Toolscreen is loaded as
    const char* windowSystem; // Whose windows, surfaces and input the game uses
    const char* openGl;       // The system's OpenGL interface
    const char* fonts;        // The kind of fonts in GetSystemFontDirectories
    const char* textInput;    // A typed character
    const char* windowResize; // The size change that RequestGameResize sends
};
const LogNames& GetLogNames();

} // namespace platform
