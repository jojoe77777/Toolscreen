// Stands in for the libraries that Minecraft brings. hook_test.cmake builds it several times:
//   HOOK_TEST_ID            tells the copies apart
//   HOOK_TEST_SDL2          without the function that only SDL3 has
#define EXPORT extern "C" __attribute__((visibility("default")))

EXPORT int glfwCreateWindow() { return HOOK_TEST_ID; }
EXPORT int glfwPollEvents() { return HOOK_TEST_ID; }
EXPORT int glfwSwapBuffers() { return HOOK_TEST_ID; }
EXPORT int glfwGetTime() { return HOOK_TEST_ID; }

EXPORT int SDL_PollEvent() { return HOOK_TEST_ID; }
#ifndef HOOK_TEST_SDL2
EXPORT int SDL_GetWindowProperties() { return HOOK_TEST_ID; }
#endif

EXPORT int vkCreateInstance() { return HOOK_TEST_ID; }
