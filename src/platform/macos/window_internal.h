#pragma once

#include "platform/macos/tracked_window.h"

#include <string>

#ifdef __OBJC__
@class NSView;
#endif

// What the window and frame files (main_thread, tracked_window, game_window, glfw_window_hooks, sdl_window_hooks,
// opengl_present) need from each other. Main thread, unless a comment says otherwise.
namespace platform::macos {

// --- main_thread.mm ---

// The first one comes before the real pump, poll or wait function, the second one after it returned. queueEmpty is false when
// SDL_PollEvent found an event: windows and tasks then wait until the game has read the last one.
void BeginEventPump();
void FinishEventPump(bool queueEmpty = true);

// While it lives, the game waits for events and RunOnMainThread calls wake to end that. wake runs on any thread.
class EventWaitScope {
  public:
    explicit EventWaitScope(void (*wake)());
    ~EventWaitScope();
    EventWaitScope(const EventWaitScope&) = delete;
    EventWaitScope& operator=(const EventWaitScope&) = delete;
};

// Any thread. For LWJGL 2: the main dispatch queue runs the waiting tasks.
void DrainThroughMainQueue();

// Drawing, hotkeys and mode resizes start here, once a window is visible. LWJGL 2 calls it on its render thread.
void MakeWindowHooksReady();
// Any thread
bool AreWindowHooksReady();

// --- tracked_window.mm ---

// Any thread. False when the window is not listed.
bool FindListedWindow(const void* libraryWindow, TrackedWindow& window);
bool FindListedSdlWindow(std::uint32_t sdlWindowId, TrackedWindow& window);
// When the library shuts down, which destroys its windows without a call that Toolscreen sees.
void ForgetWindowsOf(WindowLibrary library);
// The game renders with Vulkan, or shows a window for it already.
bool UsesVulkanWindow();

// Call these before the game gets the size.
void SetToldFramebufferSize(const void* libraryWindow, int width, int height);
void SetToldWindowSize(const void* libraryWindow, int width, int height);

// Going fullscreen, Minecraft remembers the last size that it was told as its windowed size. That can be the size of a mode,
// so the real size is kept beside it. Does nothing while the window is fullscreen.
void RememberWindowedSize(const void* libraryWindow);
struct WindowedSize {
    int width = 0; // Points
    int height = 0;
    int toldWidth = 0;
    int toldHeight = 0;
};
WindowedSize GetWindowedSize(const void* libraryWindow);

// --- game_window.mm ---

// The mode size that the game gets in place of the real framebuffer size. False: it gets the real one.
bool GetGameSizeForRealSize(const TrackedWindow& window, int& width, int& height);
// After each new reading of the tracked window. Compares it with the last one and tells shared code what changed.
void FollowTrackedWindow(const TrackedWindow& window, const WindowMetrics& metrics);
// The game can drop sizes while it is in the background.
void ResyncAfterFocus(const TrackedWindow& window, const WindowMetrics& metrics);
// Requests that came before the window hooks were ready.
void DeliverWaitingResize();
// Asks for the size of the current mode again. The game may have dropped it.
void RequestCurrentModeSize(platform::WindowHandle window, const char* source);
// The game leaves fullscreen and passes a size of at least the given minimum. Replaces a mode size with the real one.
void RestoreRealWindowedSize(const void* libraryWindow, int minWidth, int minHeight, int& width, int& height);

// The game goes fullscreen itself, so Toolscreen gives back what its own borderless window took.
void EndBorderless(platform::WindowHandle window);
void ForgetBorderless(platform::WindowHandle window);
// The game or the player can give a borderless window its title bar back.
void CheckBorderless();

// --- glfw_window_hooks.mm, sdl_window_hooks.mm ---

// Tell the game that its framebuffer has this size, whatever the real one is.
void TellGlfwGameSize(const TrackedWindow& window, int width, int height);
void TellSdlGameSize(const TrackedWindow& window, int width, int height);
bool IsGlfwWindowFullscreen(const TrackedWindow& window);
bool IsSdlWindowFullscreen(const TrackedWindow& window);

// --- opengl_present.mm ---

#ifdef __OBJC__
// The view of LWJGL 2's current window, or nil
NSView* GetLwjgl2View();
#endif
// LWJGL 2 gives a fullscreen framebuffer a fixed size. False when the size follows the window.
bool GetLwjgl2FixedSize(int& width, int& height);

} // namespace platform::macos
