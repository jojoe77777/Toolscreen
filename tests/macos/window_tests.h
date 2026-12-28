#pragma once

#include "platform/platform_types.h"

#include <string>
#include <vector>

// What window_tests.cpp and window_tests_native.mm need from each other.
namespace window_tests {

constexpr int kSkipped = 77;

void Check(bool condition, const char* label);

struct Mode {
    std::string id = "Fullscreen";
    int width = 0; // 0: the whole window
    int height = 0;
};
extern Mode g_mode;
extern std::vector<std::string> g_events; // What reached the game and the stand-ins for shared code, in order

// window_tests_native.mm
bool HasWindowServer();
void* MakeNativeWindow(int width, int height);
void ShowNativeWindow(void* window, bool show);
void BorderlessWindow();
void Lwjgl2Window();

} // namespace window_tests
