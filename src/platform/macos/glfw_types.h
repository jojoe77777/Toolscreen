#pragma once

// The parts of GLFW 3.2 to 3.4 that Toolscreen uses, with GLFW's names and exact types. GLFW comes with the game, so there
// is no header to include. Do not include this together with glfw3.h.
// Newer than 3.2: GLFW_LOCK_KEY_MODS, GLFW_RAW_MOUSE_MOTION, GLFW_COCOA_RETINA_FRAMEBUFFER, GLFW_MOD_CAPS_LOCK, GLFW_MOD_NUM_LOCK and
// glfwGetKeyScancode (3.3), GLFW_CURSOR_CAPTURED (3.4).

struct GLFWwindow;
struct GLFWmonitor;

struct GLFWvidmode {
    int width; // Points on macOS
    int height;
    int redBits;
    int greenBits;
    int blueBits;
    int refreshRate;
};

using GLFWwindowsizefun = void (*)(GLFWwindow* window, int width, int height);
using GLFWframebuffersizefun = void (*)(GLFWwindow* window, int width, int height);
using GLFWwindowfocusfun = void (*)(GLFWwindow* window, int focused);
using GLFWkeyfun = void (*)(GLFWwindow* window, int key, int scancode, int action, int mods); // scancode is -[NSEvent keyCode]
using GLFWcharfun = void (*)(GLFWwindow* window, unsigned int codepoint);
using GLFWcharmodsfun = void (*)(GLFWwindow* window, unsigned int codepoint, int mods);
using GLFWmousebuttonfun = void (*)(GLFWwindow* window, int button, int action, int mods);
using GLFWcursorposfun = void (*)(GLFWwindow* window, double x, double y);
using GLFWscrollfun = void (*)(GLFWwindow* window, double x, double y);

inline constexpr int GLFW_FALSE = 0;
inline constexpr int GLFW_TRUE = 1;

inline constexpr int GLFW_RELEASE = 0;
inline constexpr int GLFW_PRESS = 1;
inline constexpr int GLFW_REPEAT = 2;

// Hints and attributes of a window
inline constexpr int GLFW_FOCUSED = 0x00020001;
inline constexpr int GLFW_ICONIFIED = 0x00020002;
inline constexpr int GLFW_RESIZABLE = 0x00020003;
inline constexpr int GLFW_VISIBLE = 0x00020004;
inline constexpr int GLFW_DECORATED = 0x00020005;
inline constexpr int GLFW_FLOATING = 0x00020007;
inline constexpr int GLFW_MAXIMIZED = 0x00020008;
inline constexpr int GLFW_CLIENT_API = 0x00022001;
inline constexpr int GLFW_COCOA_RETINA_FRAMEBUFFER = 0x00023001;

// Values of GLFW_CLIENT_API
inline constexpr int GLFW_NO_API = 0;
inline constexpr int GLFW_OPENGL_API = 0x00030001;
inline constexpr int GLFW_OPENGL_ES_API = 0x00030002;

// Input modes
inline constexpr int GLFW_CURSOR = 0x00033001;
inline constexpr int GLFW_STICKY_KEYS = 0x00033002;
inline constexpr int GLFW_STICKY_MOUSE_BUTTONS = 0x00033003;
inline constexpr int GLFW_LOCK_KEY_MODS = 0x00033004;
inline constexpr int GLFW_RAW_MOUSE_MOTION = 0x00033005;

// Values of GLFW_CURSOR. Cocoa does not implement CAPTURED.
inline constexpr int GLFW_CURSOR_NORMAL = 0x00034001;
inline constexpr int GLFW_CURSOR_HIDDEN = 0x00034002;
inline constexpr int GLFW_CURSOR_DISABLED = 0x00034003;
inline constexpr int GLFW_CURSOR_CAPTURED = 0x00034004;

inline constexpr int GLFW_MOD_SHIFT = 0x0001;
inline constexpr int GLFW_MOD_CONTROL = 0x0002;
inline constexpr int GLFW_MOD_ALT = 0x0004;
inline constexpr int GLFW_MOD_SUPER = 0x0008;
inline constexpr int GLFW_MOD_CAPS_LOCK = 0x0010;
inline constexpr int GLFW_MOD_NUM_LOCK = 0x0020;

inline constexpr int GLFW_MOUSE_BUTTON_LEFT = 0;
inline constexpr int GLFW_MOUSE_BUTTON_RIGHT = 1;
inline constexpr int GLFW_MOUSE_BUTTON_MIDDLE = 2;
inline constexpr int GLFW_MOUSE_BUTTON_4 = 3;
inline constexpr int GLFW_MOUSE_BUTTON_5 = 4;
inline constexpr int GLFW_MOUSE_BUTTON_LAST = 7;

// F13 on a Mac keyboard is GLFW_KEY_F13 up to 3.3 and GLFW_KEY_PRINT_SCREEN from 3.4 on.
enum : int {
    GLFW_KEY_UNKNOWN = -1, GLFW_KEY_SPACE = 32, GLFW_KEY_APOSTROPHE = 39, GLFW_KEY_COMMA = 44, GLFW_KEY_MINUS = 45,
    GLFW_KEY_PERIOD = 46, GLFW_KEY_SLASH = 47, GLFW_KEY_0 = 48, GLFW_KEY_1 = 49, GLFW_KEY_2 = 50, GLFW_KEY_3 = 51, GLFW_KEY_4 = 52,
    GLFW_KEY_5 = 53, GLFW_KEY_6 = 54, GLFW_KEY_7 = 55, GLFW_KEY_8 = 56, GLFW_KEY_9 = 57, GLFW_KEY_SEMICOLON = 59, GLFW_KEY_EQUAL = 61,
    GLFW_KEY_A = 65, GLFW_KEY_B = 66, GLFW_KEY_C = 67, GLFW_KEY_D = 68, GLFW_KEY_E = 69, GLFW_KEY_F = 70, GLFW_KEY_G = 71,
    GLFW_KEY_H = 72, GLFW_KEY_I = 73, GLFW_KEY_J = 74, GLFW_KEY_K = 75, GLFW_KEY_L = 76, GLFW_KEY_M = 77, GLFW_KEY_N = 78,
    GLFW_KEY_O = 79, GLFW_KEY_P = 80, GLFW_KEY_Q = 81, GLFW_KEY_R = 82, GLFW_KEY_S = 83, GLFW_KEY_T = 84, GLFW_KEY_U = 85,
    GLFW_KEY_V = 86, GLFW_KEY_W = 87, GLFW_KEY_X = 88, GLFW_KEY_Y = 89, GLFW_KEY_Z = 90, GLFW_KEY_LEFT_BRACKET = 91,
    GLFW_KEY_BACKSLASH = 92, GLFW_KEY_RIGHT_BRACKET = 93, GLFW_KEY_GRAVE_ACCENT = 96, GLFW_KEY_WORLD_1 = 161, GLFW_KEY_WORLD_2 = 162,
    GLFW_KEY_ESCAPE = 256, GLFW_KEY_ENTER = 257, GLFW_KEY_TAB = 258, GLFW_KEY_BACKSPACE = 259, GLFW_KEY_INSERT = 260,
    GLFW_KEY_DELETE = 261, GLFW_KEY_RIGHT = 262, GLFW_KEY_LEFT = 263, GLFW_KEY_DOWN = 264, GLFW_KEY_UP = 265, GLFW_KEY_PAGE_UP = 266,
    GLFW_KEY_PAGE_DOWN = 267, GLFW_KEY_HOME = 268, GLFW_KEY_END = 269, GLFW_KEY_CAPS_LOCK = 280, GLFW_KEY_SCROLL_LOCK = 281,
    GLFW_KEY_NUM_LOCK = 282, GLFW_KEY_PRINT_SCREEN = 283, GLFW_KEY_PAUSE = 284, GLFW_KEY_F1 = 290, GLFW_KEY_F2 = 291, GLFW_KEY_F3 = 292,
    GLFW_KEY_F4 = 293, GLFW_KEY_F5 = 294, GLFW_KEY_F6 = 295, GLFW_KEY_F7 = 296, GLFW_KEY_F8 = 297, GLFW_KEY_F9 = 298,
    GLFW_KEY_F10 = 299, GLFW_KEY_F11 = 300, GLFW_KEY_F12 = 301, GLFW_KEY_F13 = 302, GLFW_KEY_F14 = 303, GLFW_KEY_F15 = 304,
    GLFW_KEY_F16 = 305, GLFW_KEY_F17 = 306, GLFW_KEY_F18 = 307, GLFW_KEY_F19 = 308, GLFW_KEY_F20 = 309, GLFW_KEY_F21 = 310,
    GLFW_KEY_F22 = 311, GLFW_KEY_F23 = 312, GLFW_KEY_F24 = 313, GLFW_KEY_F25 = 314, GLFW_KEY_KP_0 = 320, GLFW_KEY_KP_1 = 321,
    GLFW_KEY_KP_2 = 322, GLFW_KEY_KP_3 = 323, GLFW_KEY_KP_4 = 324, GLFW_KEY_KP_5 = 325, GLFW_KEY_KP_6 = 326, GLFW_KEY_KP_7 = 327,
    GLFW_KEY_KP_8 = 328, GLFW_KEY_KP_9 = 329, GLFW_KEY_KP_DECIMAL = 330, GLFW_KEY_KP_DIVIDE = 331, GLFW_KEY_KP_MULTIPLY = 332,
    GLFW_KEY_KP_SUBTRACT = 333, GLFW_KEY_KP_ADD = 334, GLFW_KEY_KP_ENTER = 335, GLFW_KEY_KP_EQUAL = 336, GLFW_KEY_LEFT_SHIFT = 340,
    GLFW_KEY_LEFT_CONTROL = 341, GLFW_KEY_LEFT_ALT = 342, GLFW_KEY_LEFT_SUPER = 343, GLFW_KEY_RIGHT_SHIFT = 344,
    GLFW_KEY_RIGHT_CONTROL = 345, GLFW_KEY_RIGHT_ALT = 346, GLFW_KEY_RIGHT_SUPER = 347, GLFW_KEY_MENU = 348,
    GLFW_KEY_LAST = GLFW_KEY_MENU,
};

// Types of the functions
namespace glfw {

// Windows. Main thread only, except PostEmptyEvent, GetCurrentContext and SwapBuffers.
using DefaultWindowHintsFn = void (*)();
using WindowHintFn = void (*)(int hint, int value);
using CreateWindowFn = GLFWwindow* (*)(int width, int height, const char* title, GLFWmonitor* monitor, GLFWwindow* share);
using DestroyWindowFn = void (*)(GLFWwindow* window);
using GetWindowAttribFn = int (*)(GLFWwindow* window, int attribute);
using GetWindowPosFn = void (*)(GLFWwindow* window, int* x, int* y);
using GetWindowSizeFn = void (*)(GLFWwindow* window, int* width, int* height);
using SetWindowSizeFn = void (*)(GLFWwindow* window, int width, int height);
using GetFramebufferSizeFn = void (*)(GLFWwindow* window, int* width, int* height);
using GetWindowMonitorFn = GLFWmonitor* (*)(GLFWwindow* window);
using SetWindowMonitorFn = void (*)(GLFWwindow* window, GLFWmonitor* monitor, int x, int y, int width, int height, int refreshRate);
using GetVideoModeFn = const GLFWvidmode* (*)(GLFWmonitor* monitor);
using GetCurrentContextFn = GLFWwindow* (*)();
using SwapBuffersFn = void (*)(GLFWwindow* window);
using PollEventsFn = void (*)();
using WaitEventsFn = void (*)();
using WaitEventsTimeoutFn = void (*)(double seconds);
using PostEmptyEventFn = void (*)();

// The library returns an object it keeps, typed id. void* leaves ARC out of it: use a __bridge cast.
using GetCocoaWindowFn = void* (*)(GLFWwindow* window); // NSWindow*
using GetNSGLContextFn = void* (*)(GLFWwindow* window); // NSOpenGLContext*

// Callback setters. Each returns the callback that was set before.
using SetWindowSizeCallbackFn = GLFWwindowsizefun (*)(GLFWwindow* window, GLFWwindowsizefun callback);
using SetFramebufferSizeCallbackFn = GLFWframebuffersizefun (*)(GLFWwindow* window, GLFWframebuffersizefun callback);
using SetWindowFocusCallbackFn = GLFWwindowfocusfun (*)(GLFWwindow* window, GLFWwindowfocusfun callback);
using SetKeyCallbackFn = GLFWkeyfun (*)(GLFWwindow* window, GLFWkeyfun callback);
using SetCharCallbackFn = GLFWcharfun (*)(GLFWwindow* window, GLFWcharfun callback);
using SetCharModsCallbackFn = GLFWcharmodsfun (*)(GLFWwindow* window, GLFWcharmodsfun callback);
using SetMouseButtonCallbackFn = GLFWmousebuttonfun (*)(GLFWwindow* window, GLFWmousebuttonfun callback);
using SetCursorPosCallbackFn = GLFWcursorposfun (*)(GLFWwindow* window, GLFWcursorposfun callback);
using SetScrollCallbackFn = GLFWscrollfun (*)(GLFWwindow* window, GLFWscrollfun callback);

// Input. Main thread only.
using GetInputModeFn = int (*)(GLFWwindow* window, int mode);
using SetInputModeFn = void (*)(GLFWwindow* window, int mode, int value);
using GetKeyFn = int (*)(GLFWwindow* window, int key);
using GetKeyScancodeFn = int (*)(int key); // The keyCode of a GLFW key, -1 when it has none
using GetMouseButtonFn = int (*)(GLFWwindow* window, int button);
using GetCursorPosFn = void (*)(GLFWwindow* window, double* x, double* y);
using SetCursorPosFn = void (*)(GLFWwindow* window, double x, double y);

} // namespace glfw
