#pragma once

#include <cstddef>
#include <cstdint>

// The parts of SDL3 that Toolscreen uses, with SDL's names and exact layouts, checked against 3.2.0 and 3.4.14. SDL comes with
// Minecraft 26.3+, so there is no header to include. Do not include this together with SDL's own headers.
// Window sizes and mouse positions are in points on macOS. platform/sdl_window.h has what shared code uses.

struct SDL_Window;

using SDL_WindowID = std::uint32_t;
using SDL_DisplayID = std::uint32_t;
using SDL_KeyboardID = std::uint32_t;
using SDL_MouseID = std::uint32_t;
using SDL_PropertiesID = std::uint32_t;
using SDL_WindowFlags = std::uint64_t;
using SDL_MouseButtonFlags = std::uint32_t;
using SDL_Keycode = std::uint32_t;
using SDL_Keymod = std::uint16_t;

struct SDL_Rect {
    int x;
    int y;
    int w;
    int h;
};

inline constexpr SDL_WindowFlags SDL_WINDOW_FULLSCREEN = 0x0000000000000001;
inline constexpr SDL_WindowFlags SDL_WINDOW_OPENGL = 0x0000000000000002;
inline constexpr SDL_WindowFlags SDL_WINDOW_OCCLUDED = 0x0000000000000004;
inline constexpr SDL_WindowFlags SDL_WINDOW_HIDDEN = 0x0000000000000008;
inline constexpr SDL_WindowFlags SDL_WINDOW_BORDERLESS = 0x0000000000000010;
inline constexpr SDL_WindowFlags SDL_WINDOW_RESIZABLE = 0x0000000000000020;
inline constexpr SDL_WindowFlags SDL_WINDOW_MINIMIZED = 0x0000000000000040;
inline constexpr SDL_WindowFlags SDL_WINDOW_MAXIMIZED = 0x0000000000000080;
inline constexpr SDL_WindowFlags SDL_WINDOW_INPUT_FOCUS = 0x0000000000000200;
inline constexpr SDL_WindowFlags SDL_WINDOW_MOUSE_FOCUS = 0x0000000000000400;
inline constexpr SDL_WindowFlags SDL_WINDOW_HIGH_PIXEL_DENSITY = 0x0000000000002000;
inline constexpr SDL_WindowFlags SDL_WINDOW_MOUSE_RELATIVE_MODE = 0x0000000000008000;
inline constexpr SDL_WindowFlags SDL_WINDOW_VULKAN = 0x0000000010000000;
inline constexpr SDL_WindowFlags SDL_WINDOW_METAL = 0x0000000020000000;

inline constexpr const char* SDL_PROP_WINDOW_COCOA_WINDOW_POINTER = "SDL.window.cocoa.window"; // NSWindow*

inline constexpr SDL_Keymod SDL_KMOD_NONE = 0x0000;
inline constexpr SDL_Keymod SDL_KMOD_LSHIFT = 0x0001;
inline constexpr SDL_Keymod SDL_KMOD_RSHIFT = 0x0002;
inline constexpr SDL_Keymod SDL_KMOD_LEVEL5 = 0x0004;
inline constexpr SDL_Keymod SDL_KMOD_LCTRL = 0x0040;
inline constexpr SDL_Keymod SDL_KMOD_RCTRL = 0x0080;
inline constexpr SDL_Keymod SDL_KMOD_LALT = 0x0100;
inline constexpr SDL_Keymod SDL_KMOD_RALT = 0x0200;
inline constexpr SDL_Keymod SDL_KMOD_LGUI = 0x0400;
inline constexpr SDL_Keymod SDL_KMOD_RGUI = 0x0800;
inline constexpr SDL_Keymod SDL_KMOD_NUM = 0x1000;
inline constexpr SDL_Keymod SDL_KMOD_CAPS = 0x2000;
inline constexpr SDL_Keymod SDL_KMOD_MODE = 0x4000;
inline constexpr SDL_Keymod SDL_KMOD_SCROLL = 0x8000;
inline constexpr SDL_Keymod SDL_KMOD_CTRL = SDL_KMOD_LCTRL | SDL_KMOD_RCTRL;
inline constexpr SDL_Keymod SDL_KMOD_SHIFT = SDL_KMOD_LSHIFT | SDL_KMOD_RSHIFT;
inline constexpr SDL_Keymod SDL_KMOD_ALT = SDL_KMOD_LALT | SDL_KMOD_RALT;
inline constexpr SDL_Keymod SDL_KMOD_GUI = SDL_KMOD_LGUI | SDL_KMOD_RGUI;

inline constexpr std::uint8_t SDL_BUTTON_LEFT = 1;
inline constexpr std::uint8_t SDL_BUTTON_MIDDLE = 2;
inline constexpr std::uint8_t SDL_BUTTON_RIGHT = 3;
inline constexpr std::uint8_t SDL_BUTTON_X1 = 4;
inline constexpr std::uint8_t SDL_BUTTON_X2 = 5;
// The bit of a button in SDL_MouseButtonFlags
constexpr SDL_MouseButtonFlags SDL_BUTTON_MASK(int button) { return 1u << (button - 1); }

// Key positions. The letters are where a US keyboard has them.
enum SDL_Scancode : int {
    SDL_SCANCODE_UNKNOWN = 0, SDL_SCANCODE_A = 4, SDL_SCANCODE_B = 5, SDL_SCANCODE_C = 6, SDL_SCANCODE_D = 7, SDL_SCANCODE_E = 8,
    SDL_SCANCODE_F = 9, SDL_SCANCODE_G = 10, SDL_SCANCODE_H = 11, SDL_SCANCODE_I = 12, SDL_SCANCODE_J = 13, SDL_SCANCODE_K = 14,
    SDL_SCANCODE_L = 15, SDL_SCANCODE_M = 16, SDL_SCANCODE_N = 17, SDL_SCANCODE_O = 18, SDL_SCANCODE_P = 19, SDL_SCANCODE_Q = 20,
    SDL_SCANCODE_R = 21, SDL_SCANCODE_S = 22, SDL_SCANCODE_T = 23, SDL_SCANCODE_U = 24, SDL_SCANCODE_V = 25, SDL_SCANCODE_W = 26,
    SDL_SCANCODE_X = 27, SDL_SCANCODE_Y = 28, SDL_SCANCODE_Z = 29, SDL_SCANCODE_1 = 30, SDL_SCANCODE_2 = 31, SDL_SCANCODE_3 = 32,
    SDL_SCANCODE_4 = 33, SDL_SCANCODE_5 = 34, SDL_SCANCODE_6 = 35, SDL_SCANCODE_7 = 36, SDL_SCANCODE_8 = 37, SDL_SCANCODE_9 = 38,
    SDL_SCANCODE_0 = 39, SDL_SCANCODE_RETURN = 40, SDL_SCANCODE_ESCAPE = 41, SDL_SCANCODE_BACKSPACE = 42, SDL_SCANCODE_TAB = 43,
    SDL_SCANCODE_SPACE = 44, SDL_SCANCODE_MINUS = 45, SDL_SCANCODE_EQUALS = 46, SDL_SCANCODE_LEFTBRACKET = 47,
    SDL_SCANCODE_RIGHTBRACKET = 48, SDL_SCANCODE_BACKSLASH = 49, SDL_SCANCODE_NONUSHASH = 50, SDL_SCANCODE_SEMICOLON = 51,
    SDL_SCANCODE_APOSTROPHE = 52, SDL_SCANCODE_GRAVE = 53, SDL_SCANCODE_COMMA = 54, SDL_SCANCODE_PERIOD = 55, SDL_SCANCODE_SLASH = 56,
    SDL_SCANCODE_CAPSLOCK = 57, SDL_SCANCODE_F1 = 58, SDL_SCANCODE_F2 = 59, SDL_SCANCODE_F3 = 60, SDL_SCANCODE_F4 = 61,
    SDL_SCANCODE_F5 = 62, SDL_SCANCODE_F6 = 63, SDL_SCANCODE_F7 = 64, SDL_SCANCODE_F8 = 65, SDL_SCANCODE_F9 = 66, SDL_SCANCODE_F10 = 67,
    SDL_SCANCODE_F11 = 68, SDL_SCANCODE_F12 = 69, SDL_SCANCODE_PRINTSCREEN = 70, SDL_SCANCODE_SCROLLLOCK = 71, SDL_SCANCODE_PAUSE = 72,
    SDL_SCANCODE_INSERT = 73, SDL_SCANCODE_HOME = 74, SDL_SCANCODE_PAGEUP = 75, SDL_SCANCODE_DELETE = 76, SDL_SCANCODE_END = 77,
    SDL_SCANCODE_PAGEDOWN = 78, SDL_SCANCODE_RIGHT = 79, SDL_SCANCODE_LEFT = 80, SDL_SCANCODE_DOWN = 81, SDL_SCANCODE_UP = 82,
    SDL_SCANCODE_NUMLOCKCLEAR = 83, SDL_SCANCODE_KP_DIVIDE = 84, SDL_SCANCODE_KP_MULTIPLY = 85, SDL_SCANCODE_KP_MINUS = 86,
    SDL_SCANCODE_KP_PLUS = 87, SDL_SCANCODE_KP_ENTER = 88, SDL_SCANCODE_KP_1 = 89, SDL_SCANCODE_KP_2 = 90, SDL_SCANCODE_KP_3 = 91,
    SDL_SCANCODE_KP_4 = 92, SDL_SCANCODE_KP_5 = 93, SDL_SCANCODE_KP_6 = 94, SDL_SCANCODE_KP_7 = 95, SDL_SCANCODE_KP_8 = 96,
    SDL_SCANCODE_KP_9 = 97, SDL_SCANCODE_KP_0 = 98, SDL_SCANCODE_KP_PERIOD = 99, SDL_SCANCODE_NONUSBACKSLASH = 100,
    SDL_SCANCODE_APPLICATION = 101, SDL_SCANCODE_POWER = 102, SDL_SCANCODE_KP_EQUALS = 103, SDL_SCANCODE_F13 = 104,
    SDL_SCANCODE_F14 = 105, SDL_SCANCODE_F15 = 106, SDL_SCANCODE_F16 = 107, SDL_SCANCODE_F17 = 108, SDL_SCANCODE_F18 = 109,
    SDL_SCANCODE_F19 = 110, SDL_SCANCODE_F20 = 111, SDL_SCANCODE_F21 = 112, SDL_SCANCODE_F22 = 113, SDL_SCANCODE_F23 = 114,
    SDL_SCANCODE_F24 = 115, SDL_SCANCODE_EXECUTE = 116, SDL_SCANCODE_HELP = 117, SDL_SCANCODE_MENU = 118, SDL_SCANCODE_SELECT = 119,
    SDL_SCANCODE_STOP = 120, SDL_SCANCODE_AGAIN = 121, SDL_SCANCODE_UNDO = 122, SDL_SCANCODE_CUT = 123, SDL_SCANCODE_COPY = 124,
    SDL_SCANCODE_PASTE = 125, SDL_SCANCODE_FIND = 126, SDL_SCANCODE_MUTE = 127, SDL_SCANCODE_VOLUMEUP = 128,
    SDL_SCANCODE_VOLUMEDOWN = 129, SDL_SCANCODE_KP_COMMA = 133, SDL_SCANCODE_KP_EQUALSAS400 = 134, SDL_SCANCODE_INTERNATIONAL1 = 135,
    SDL_SCANCODE_INTERNATIONAL2 = 136, SDL_SCANCODE_INTERNATIONAL3 = 137, SDL_SCANCODE_INTERNATIONAL4 = 138,
    SDL_SCANCODE_INTERNATIONAL5 = 139, SDL_SCANCODE_INTERNATIONAL6 = 140, SDL_SCANCODE_INTERNATIONAL7 = 141,
    SDL_SCANCODE_INTERNATIONAL8 = 142, SDL_SCANCODE_INTERNATIONAL9 = 143, SDL_SCANCODE_LANG1 = 144, SDL_SCANCODE_LANG2 = 145,
    SDL_SCANCODE_LANG3 = 146, SDL_SCANCODE_LANG4 = 147, SDL_SCANCODE_LANG5 = 148, SDL_SCANCODE_LANG6 = 149, SDL_SCANCODE_LANG7 = 150,
    SDL_SCANCODE_LANG8 = 151, SDL_SCANCODE_LANG9 = 152, SDL_SCANCODE_ALTERASE = 153, SDL_SCANCODE_SYSREQ = 154,
    SDL_SCANCODE_CANCEL = 155, SDL_SCANCODE_CLEAR = 156, SDL_SCANCODE_PRIOR = 157, SDL_SCANCODE_RETURN2 = 158,
    SDL_SCANCODE_SEPARATOR = 159, SDL_SCANCODE_OUT = 160, SDL_SCANCODE_OPER = 161, SDL_SCANCODE_CLEARAGAIN = 162,
    SDL_SCANCODE_CRSEL = 163, SDL_SCANCODE_EXSEL = 164, SDL_SCANCODE_LCTRL = 224, SDL_SCANCODE_LSHIFT = 225, SDL_SCANCODE_LALT = 226,
    SDL_SCANCODE_LGUI = 227, SDL_SCANCODE_RCTRL = 228, SDL_SCANCODE_RSHIFT = 229, SDL_SCANCODE_RALT = 230, SDL_SCANCODE_RGUI = 231,
    SDL_SCANCODE_COUNT = 512,
};

enum SDL_EventType : std::uint32_t {
    SDL_EVENT_QUIT = 0x100,

    SDL_EVENT_DISPLAY_ORIENTATION = 0x151,
    SDL_EVENT_DISPLAY_ADDED,
    SDL_EVENT_DISPLAY_REMOVED,
    SDL_EVENT_DISPLAY_MOVED,
    SDL_EVENT_DISPLAY_DESKTOP_MODE_CHANGED,
    SDL_EVENT_DISPLAY_CURRENT_MODE_CHANGED,
    SDL_EVENT_DISPLAY_CONTENT_SCALE_CHANGED,
    SDL_EVENT_DISPLAY_USABLE_BOUNDS_CHANGED, // 3.4

    SDL_EVENT_WINDOW_SHOWN = 0x202,
    SDL_EVENT_WINDOW_HIDDEN,
    SDL_EVENT_WINDOW_EXPOSED,
    SDL_EVENT_WINDOW_MOVED,              // data1, data2: position
    SDL_EVENT_WINDOW_RESIZED,            // data1, data2: size in points
    SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED, // data1, data2: size in pixels
    SDL_EVENT_WINDOW_METAL_VIEW_RESIZED,
    SDL_EVENT_WINDOW_MINIMIZED,
    SDL_EVENT_WINDOW_MAXIMIZED,
    SDL_EVENT_WINDOW_RESTORED,
    SDL_EVENT_WINDOW_MOUSE_ENTER,
    SDL_EVENT_WINDOW_MOUSE_LEAVE,
    SDL_EVENT_WINDOW_FOCUS_GAINED,
    SDL_EVENT_WINDOW_FOCUS_LOST,
    SDL_EVENT_WINDOW_CLOSE_REQUESTED,
    SDL_EVENT_WINDOW_HIT_TEST,
    SDL_EVENT_WINDOW_ICCPROF_CHANGED,
    SDL_EVENT_WINDOW_DISPLAY_CHANGED,
    SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED,
    SDL_EVENT_WINDOW_SAFE_AREA_CHANGED,
    SDL_EVENT_WINDOW_OCCLUDED,
    SDL_EVENT_WINDOW_ENTER_FULLSCREEN,
    SDL_EVENT_WINDOW_LEAVE_FULLSCREEN,
    SDL_EVENT_WINDOW_DESTROYED,
    SDL_EVENT_WINDOW_HDR_STATE_CHANGED,

    SDL_EVENT_KEY_DOWN = 0x300,
    SDL_EVENT_KEY_UP,
    SDL_EVENT_TEXT_EDITING,
    SDL_EVENT_TEXT_INPUT,
    SDL_EVENT_KEYMAP_CHANGED,
    SDL_EVENT_KEYBOARD_ADDED,
    SDL_EVENT_KEYBOARD_REMOVED,
    SDL_EVENT_TEXT_EDITING_CANDIDATES,

    SDL_EVENT_MOUSE_MOTION = 0x400,
    SDL_EVENT_MOUSE_BUTTON_DOWN,
    SDL_EVENT_MOUSE_BUTTON_UP,
    SDL_EVENT_MOUSE_WHEEL,
    SDL_EVENT_MOUSE_ADDED,
    SDL_EVENT_MOUSE_REMOVED,

    SDL_EVENT_USER = 0x8000, // The first number that SDL_RegisterEvents gives out
};

// type is an SDL_EventType in each event. timestamp counts nanoseconds. SDL_PushEvent fills it in when it is 0.
struct SDL_CommonEvent {
    std::uint32_t type;
    std::uint32_t reserved;
    std::uint64_t timestamp;
};

struct SDL_DisplayEvent {
    std::uint32_t type;
    std::uint32_t reserved;
    std::uint64_t timestamp;
    SDL_DisplayID displayID;
    std::int32_t data1;
    std::int32_t data2;
};

struct SDL_WindowEvent {
    std::uint32_t type;
    std::uint32_t reserved;
    std::uint64_t timestamp;
    SDL_WindowID windowID;
    std::int32_t data1;
    std::int32_t data2;
};

struct SDL_KeyboardEvent {
    std::uint32_t type;
    std::uint32_t reserved;
    std::uint64_t timestamp;
    SDL_WindowID windowID; // 0: no window has the focus
    SDL_KeyboardID which;
    SDL_Scancode scancode;
    SDL_Keycode key;
    SDL_Keymod mod;
    std::uint16_t raw; // -[NSEvent keyCode], 0 for modifiers
    bool down;
    bool repeat;
};

struct SDL_TextEditingEvent {
    std::uint32_t type;
    std::uint32_t reserved;
    std::uint64_t timestamp;
    SDL_WindowID windowID;
    const char* text;
    std::int32_t start;
    std::int32_t length;
};

struct SDL_TextInputEvent {
    std::uint32_t type;
    std::uint32_t reserved;
    std::uint64_t timestamp;
    SDL_WindowID windowID;
    const char* text; // UTF-8. SDL does not copy or free the text of an event that others push
};

struct SDL_MouseMotionEvent {
    std::uint32_t type;
    std::uint32_t reserved;
    std::uint64_t timestamp;
    SDL_WindowID windowID; // 0: no window has the mouse
    SDL_MouseID which;
    SDL_MouseButtonFlags state;
    float x;
    float y;
    float xrel;
    float yrel;
};

struct SDL_MouseButtonEvent {
    std::uint32_t type;
    std::uint32_t reserved;
    std::uint64_t timestamp;
    SDL_WindowID windowID;
    SDL_MouseID which;
    std::uint8_t button;
    bool down;
    std::uint8_t clicks;
    std::uint8_t padding;
    float x;
    float y;
};

enum SDL_MouseWheelDirection : int { SDL_MOUSEWHEEL_NORMAL, SDL_MOUSEWHEEL_FLIPPED };

struct SDL_MouseWheelEvent {
    std::uint32_t type;
    std::uint32_t reserved;
    std::uint64_t timestamp;
    SDL_WindowID windowID;
    SDL_MouseID which;
    float x; // Positive to the right
    float y; // Positive away from the player
    SDL_MouseWheelDirection direction;
    float mouse_x;
    float mouse_y;
    std::int32_t integer_x; // Whole notches. SDL before 3.2.12 does not fill these in
    std::int32_t integer_y;
};

union SDL_Event {
    std::uint32_t type;
    SDL_CommonEvent common;
    SDL_DisplayEvent display;
    SDL_WindowEvent window;
    SDL_KeyboardEvent key;
    SDL_TextEditingEvent edit;
    SDL_TextInputEvent text;
    SDL_MouseMotionEvent motion;
    SDL_MouseButtonEvent button;
    SDL_MouseWheelEvent wheel;
    std::uint8_t padding[128];
};

static_assert(sizeof(SDL_Event) == 128 && alignof(SDL_Event) == 8);
static_assert(offsetof(SDL_WindowEvent, data1) == 20 && offsetof(SDL_DisplayEvent, data1) == 20);
static_assert(offsetof(SDL_KeyboardEvent, scancode) == 24 && offsetof(SDL_KeyboardEvent, mod) == 32);
static_assert(offsetof(SDL_KeyboardEvent, down) == 36);
static_assert(offsetof(SDL_TextInputEvent, text) == 24 && offsetof(SDL_TextEditingEvent, start) == 32);
static_assert(offsetof(SDL_MouseMotionEvent, x) == 28 && offsetof(SDL_MouseMotionEvent, xrel) == 36);
static_assert(offsetof(SDL_MouseButtonEvent, button) == 24 && offsetof(SDL_MouseButtonEvent, x) == 28);
static_assert(offsetof(SDL_MouseWheelEvent, direction) == 32 && offsetof(SDL_MouseWheelEvent, integer_x) == 44);

// Returns false to drop the event. Any thread that pushes events calls it. It may change the event.
using SDL_EventFilter = bool (*)(void* userdata, SDL_Event* event);

// Types of the functions. platform::sdl::Api has some of them with void* for the window, which is the same call.
namespace sdl3 {

// Windows. Main thread only.
using CreateWindowFn = SDL_Window* (*)(const char* title, int width, int height, SDL_WindowFlags flags);
using CreateWindowWithPropertiesFn = SDL_Window* (*)(SDL_PropertiesID properties);
using DestroyWindowFn = void (*)(SDL_Window* window);
using GetWindowPropertiesFn = SDL_PropertiesID (*)(SDL_Window* window);
using GetPointerPropertyFn = void* (*)(SDL_PropertiesID properties, const char* name, void* defaultValue);
using GetWindowFlagsFn = SDL_WindowFlags (*)(SDL_Window* window);
using GetWindowIdFn = SDL_WindowID (*)(SDL_Window* window);
using GetWindowSizeFn = bool (*)(SDL_Window* window, int* width, int* height);
using GetWindowSizeInPixelsFn = bool (*)(SDL_Window* window, int* width, int* height);
using GetWindowPixelDensityFn = float (*)(SDL_Window* window);
using SetWindowMouseRectFn = bool (*)(SDL_Window* window, const SDL_Rect* rect); // Points in the window. Null: no limit
using GlGetCurrentWindowFn = SDL_Window* (*)();
using GlSwapWindowFn = bool (*)(SDL_Window* window);

// Events
using PumpEventsFn = void (*)();
using PollEventFn = bool (*)(SDL_Event* event);
using WaitEventFn = bool (*)(SDL_Event* event);
using WaitEventTimeoutFn = bool (*)(SDL_Event* event, std::int32_t timeoutMs);
using PushEventFn = bool (*)(SDL_Event* event); // Any thread
using RegisterEventsFn = std::uint32_t (*)(int count); // Any thread. 0 when none is left
using SetEventFilterFn = void (*)(SDL_EventFilter filter, void* userdata);
using GetEventFilterFn = bool (*)(SDL_EventFilter* filter, void** userdata);

// Keyboard and text
using GetKeyboardStateFn = const bool* (*)(int* count);
using GetModStateFn = SDL_Keymod (*)();
using GetKeyFromScancodeFn = SDL_Keycode (*)(SDL_Scancode scancode, SDL_Keymod modifiers, bool keyEvent);
using StartTextInputFn = bool (*)(SDL_Window* window);
using StopTextInputFn = bool (*)(SDL_Window* window);
using TextInputActiveFn = bool (*)(SDL_Window* window);
using SetTextInputAreaFn = bool (*)(SDL_Window* window, const SDL_Rect* rect, int cursor);

// Mouse
using GetMouseStateFn = SDL_MouseButtonFlags (*)(float* x, float* y);
using GetRelativeMouseStateFn = SDL_MouseButtonFlags (*)(float* x, float* y);
using GetWindowRelativeMouseModeFn = bool (*)(SDL_Window* window);
using ShowCursorFn = bool (*)();
using HideCursorFn = bool (*)();
using CursorVisibleFn = bool (*)();

} // namespace sdl3
