#pragma once

#include "platform/platform_types.h"

#include <cstdint>

// What src/window/sdl_game_window.cpp needs from the platform to handle Minecraft 26.3+, which runs on SDL3.
// SDL counts window sizes and mouse positions in its own units: pixels on Windows, points on macOS.
namespace platform::sdl {

// SDL_WindowFlags
inline constexpr std::uint64_t kWindowFullscreen = 0x0000000000000001ull;
inline constexpr std::uint64_t kWindowOpenGl = 0x0000000000000002ull;
inline constexpr std::uint64_t kWindowBorderless = 0x0000000000000010ull;
inline constexpr std::uint64_t kWindowVulkan = 0x0000000010000000ull;

// SDL's real functions, never Toolscreen's wrappers. The platform fills them in when it finds SDL. Null: not there.
struct Api {
    bool (*setWindowRelativeMouseMode)(void* window, bool enabled) = nullptr;
    void (*warpMouseInWindow)(void* window, float x, float y) = nullptr;
    std::uint32_t (*getGlobalMouseState)(float* x, float* y) = nullptr;
    bool (*setWindowFullscreenMode)(void* window, const void* mode) = nullptr;
    bool (*setWindowSize)(void* window, int width, int height) = nullptr;
    bool (*getWindowSize)(void* window, int* width, int* height) = nullptr;
    std::uint64_t (*getWindowFlags)(void* window) = nullptr;
    std::uint32_t (*getWindowId)(void* window) = nullptr;
    bool (*pushEvent)(void* event) = nullptr;
    // Pixels per SDL unit. Null on Windows, which counts as 1.
    float (*getWindowPixelDensity)(void* window) = nullptr;
};

struct TrackedWindow {
    void* window = nullptr; // SDL_Window*
    WindowHandle handle = nullptr;
    std::uint64_t generation = 0; // Changes whenever another window is tracked
    bool noApi = false;           // Vulkan
};
// The game's SDL window. False when there is none or its system window is gone.
bool GetTrackedWindow(TrackedWindow& tracked);

} // namespace platform::sdl
