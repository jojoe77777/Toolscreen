#pragma once

#include "platform/platform_types.h"

#include <chrono>
#include <string>

struct OpenGlFrame {
    std::chrono::high_resolution_clock::time_point start, presentStart;
    std::chrono::duration<double, std::milli> waited{};
    std::string modeId;
};

// One frame of an OpenGL game, on the render thread. The platform calls these in this order around the real present. When one
// of them returns false, it only presents.
void StartOpenGlFrame(OpenGlFrame& frame);
bool PrepareOpenGlRenderer();
bool DrawOpenGlFrame(OpenGlFrame& frame, platform::WindowHandle window);
void MarkOpenGlPresent(OpenGlFrame& frame);
void FinishOpenGlFrame(OpenGlFrame& frame); // After the present
