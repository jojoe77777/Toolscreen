#pragma once

// Points the imports of dlsym and CFBundleGetFunctionPointerForName in the game's libraries at Toolscreen, so that symbol_hooks.h
// decides what a lookup returns. LWJGL up to 3.3.1 finds OpenGL functions through CFBundle, everything else goes through dlsym.
namespace platform::macos {

// Covers the images that are loaded now and each later one before its first code runs. Leaves out Toolscreen itself, macOS and
// Java's AWT, which draws with OpenGL on threads of its own. Call once.
void InstallImportRebinding();

// Logs the images that changed since the last call. The dyld callback cannot do it: it must not allocate or take locks.
void LogReboundImages();

} // namespace platform::macos
