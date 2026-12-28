#include "platform/windows/input_sdl_mouse.h"

#include "common/utils.h"
#include "gui/gui.h"
#include "input/key_rules.h"
#include "platform/game_input.h"
#include "platform/windows/input_internal.h"
#include "platform/windows/keyboard.h"
#include "runtime/app_state.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <mutex>
#include <optional>
#include <type_traits>
#include <vector>

// Bit per SDL button whose physical press was hidden from the game. SDL reports the release even so.
static std::atomic<uint32_t> s_hiddenSdlMouseButtons{ 0 };

static SdlMouseApi s_sdlMouseApi;
// Set while this thread queues a rebind's own mouse output, which must not be mistaken for the physical button.
static thread_local bool t_pushingSdlMouseOutput = false;

// The SDL3 window that has the keyboard focus and is in relative mouse mode, or 0 (always 0 on GLFW and LWJGL 2).
uint32_t GetRelativeMouseSdlWindowId() {
    if (!s_sdlMouseApi.pushEvent) {
        const HMODULE sdl = GetModuleHandleW(L"SDL3.dll");
        if (!sdl) return 0;
        SdlMouseApi api;
        const auto resolve = [&](auto& function, const char* name) {
            function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(GetProcAddress(sdl, name));
        };
        resolve(api.getKeyboardFocus, "SDL_GetKeyboardFocus");
        resolve(api.getWindowId, "SDL_GetWindowID");
        resolve(api.getWindowRelativeMouseMode, "SDL_GetWindowRelativeMouseMode");
        resolve(api.pushEvent, "SDL_PushEvent");
        resolve(api.getMouseState, "SDL_GetMouseState");
        resolve(api.filterEvents, "SDL_FilterEvents");
        if (!api.getKeyboardFocus || !api.getWindowId || !api.getWindowRelativeMouseMode || !api.pushEvent || !api.getMouseState) return 0;
        s_sdlMouseApi = api;
    }

    void* window = s_sdlMouseApi.getKeyboardFocus();
    if (!window || !s_sdlMouseApi.getWindowRelativeMouseMode(window)) return 0;
    return s_sdlMouseApi.getWindowId(window);
}

std::uint32_t platform::game_input::GetMouseRoute() { return GetRelativeMouseSdlWindowId(); }

static constexpr uint32_t kSdlEventMouseButtonDown = 0x401;
static constexpr uint32_t kSdlEventMouseButtonUp = 0x402;
static constexpr uint32_t kSdlEventMouseWheel = 0x403;

// Layouts of SDL3's SDL_MouseButtonEvent and SDL_MouseWheelEvent inside the 128-byte SDL_Event union.
struct SdlMouseButtonEvent {
    uint32_t type;
    uint32_t reserved;
    uint64_t timestamp;
    uint32_t windowID;
    uint32_t which;
    uint8_t button;
    bool down;
    uint8_t clicks;
    uint8_t padding;
    float x;
    float y;
};
struct SdlMouseWheelEvent {
    uint32_t type;
    uint32_t reserved;
    uint64_t timestamp;
    uint32_t windowID;
    uint32_t which;
    float x;
    float y;
    uint32_t direction;
    float mouseX;
    float mouseY;
    int32_t integerX;
    int32_t integerY;
};
union SdlMouseEvent {
    SdlMouseButtonEvent button;
    SdlMouseWheelEvent wheel;
    uint8_t padding[128];
};
static_assert(offsetof(SdlMouseButtonEvent, x) == 28 && offsetof(SdlMouseWheelEvent, y) == 28 && sizeof(SdlMouseEvent) == 128,
              "SDL mouse event layout");

static constexpr DWORD kSdlMouseButtonVks[] = { 0, VK_LBUTTON, VK_MBUTTON, VK_RBUTTON, VK_XBUTTON1, VK_XBUTTON2 };
// In SdlMouseButtonEvent::padding, which SDL does not use: marks a rebind's output in the event queue.
static constexpr uint8_t kSdlRebindOutputMark = 0xA7;

static void PushSdlMouseEvent(SdlMouseEvent& event) {
    t_pushingSdlMouseOutput = true;
    (void)s_sdlMouseApi.pushEvent(&event);
    t_pushingSdlMouseOutput = false;
}

void PushSdlMouseButton(uint32_t windowId, DWORD buttonVk, bool down) {
    const auto button = std::find(std::begin(kSdlMouseButtonVks), std::end(kSdlMouseButtonVks), buttonVk);
    if (button == std::end(kSdlMouseButtonVks)) return;

    SdlMouseEvent event{};
    event.button.type = down ? kSdlEventMouseButtonDown : kSdlEventMouseButtonUp;
    event.button.windowID = windowId;
    event.button.button = static_cast<uint8_t>(button - std::begin(kSdlMouseButtonVks));
    event.button.down = down;
    event.button.clicks = 1;
    event.button.padding = kSdlRebindOutputMark;
    (void)s_sdlMouseApi.getMouseState(&event.button.x, &event.button.y);
    PushSdlMouseEvent(event);
}

void PushSdlMouseWheel(uint32_t windowId, int wheelDelta) {
    SdlMouseEvent event{};
    event.wheel.type = kSdlEventMouseWheel;
    event.wheel.windowID = windowId;
    event.wheel.y = static_cast<float>(wheelDelta) / WHEEL_DELTA;
    event.wheel.integerY = wheelDelta / WHEEL_DELTA;
    (void)s_sdlMouseApi.getMouseState(&event.wheel.mouseX, &event.wheel.mouseY);
    PushSdlMouseEvent(event);
}

static bool DoesRebindReplaceSdlMouseSource(DWORD sourceVk) {
    if (!g_nativeCursorGrabbed.load(std::memory_order_acquire)) return false;

    const auto cfg = GetConfigSnapshot();
    if (!cfg || !cfg->keyRebinds.enabled) return false;
    // A hotkey on this button can take the press instead of the rebind and leave the raw button to the game. Only the
    // window thread can tell; it removes the press from the queue if the rebind takes it.
    const auto isMainKey = [&](const std::vector<DWORD>& keys) { return !keys.empty() && keys.back() == sourceVk; };
    for (const auto& hotkey : cfg->hotkeys) {
        if (isMainKey(hotkey.keys)) return false;
        for (const auto& alt : hotkey.altSecondaryModes) {
            if (isMainKey(alt.keys)) return false;
        }
    }
    for (const auto& hotkey : cfg->sensitivityHotkeys) {
        if (isMainKey(hotkey.keys)) return false;
    }
    return FindPreferredEnabledKeyRebind(cfg->keyRebinds.rebinds, false,
                                         [&](const KeyRebind& rebind) { return rebind.fromKey == sourceVk; }) != nullptr;
}

// The last press of an SDL button that ran through the event filter.
struct SdlMousePress {
    uint64_t timestamp = 0; // SDL's own. The queued event keeps it.
    DWORD tick = 0;
    bool seen = false;
    bool hidden = false;
};
static SdlMousePress s_lastSdlMousePresses[std::size(kSdlMouseButtonVks)];
// The message time of a press the window procedure took before SDL queued it.
static std::optional<DWORD> s_hideLateSdlMousePresses[std::size(kSdlMouseButtonVks)];
static std::mutex s_sdlMousePressMutex;

// SDL's raw input thread and the window procedure get the same press at about the same time.
static bool IsSameMousePressTime(DWORD sdlTick, DWORD messageTime) {
    constexpr int kMaxDifferenceMs = 50;
    return std::abs(static_cast<int>(sdlTick - messageTime)) <= kMaxDifferenceMs;
}

void ForgetHiddenSdlMousePresses() {
    std::lock_guard<std::mutex> lock(s_sdlMousePressMutex);
    s_hiddenSdlMouseButtons.store(0);
    for (auto& messageTime : s_hideLateSdlMousePresses) { messageTime.reset(); }
}

struct SdlMousePressRemoval {
    uint8_t button = 0;
    uint64_t timestamp = 0;
    bool removedPress = false;
    bool removedRelease = false;
};

static bool KeepSdlEventDuringPressRemoval(void* userdata, void* sdlEvent) {
    auto& removal = *static_cast<SdlMousePressRemoval*>(userdata);
    const auto& event = static_cast<const SdlMouseEvent*>(sdlEvent)->button;
    const bool isPress = event.type == kSdlEventMouseButtonDown;
    if ((!isPress && event.type != kSdlEventMouseButtonUp) || event.button != removal.button || event.padding == kSdlRebindOutputMark) {
        return true;
    }
    bool& removed = isPress ? removal.removedPress : removal.removedRelease;
    if (removed || (isPress ? event.timestamp != removal.timestamp : !removal.removedPress)) return true;
    removed = true;
    return false;
}

// Called for a mouse press the window procedure keeps from the game. In relative mouse mode the press also went to SDL's
// queue, which the game reads after the window messages. Takes it out again, together with its release. If the game
// already has the press, it gets the release too.
void platform::game_input::HideMousePress(KeyCode buttonVk) {
    if (GetRelativeMouseSdlWindowId() == 0 || !s_sdlMouseApi.filterEvents) return;
    const auto found = std::find(std::begin(kSdlMouseButtonVks), std::end(kSdlMouseButtonVks), buttonVk);
    if (found == std::end(kSdlMouseButtonVks)) return;
    const size_t button = static_cast<size_t>(found - std::begin(kSdlMouseButtonVks));
    const DWORD messageTime = GetInputEventTime();

    std::lock_guard<std::mutex> lock(s_sdlMousePressMutex);
    SdlMousePress& press = s_lastSdlMousePresses[button];
    if (!press.seen || !IsSameMousePressTime(press.tick, messageTime)) {
        s_hideLateSdlMousePresses[button] = messageTime;
        return;
    }
    press.seen = false; // each press has one message
    if (press.hidden) return;

    SdlMousePressRemoval removal;
    removal.button = static_cast<uint8_t>(button);
    removal.timestamp = press.timestamp;
    s_sdlMouseApi.filterEvents(&KeepSdlEventDuringPressRemoval, &removal);
    if (removal.removedPress && !removal.removedRelease) { s_hiddenSdlMouseButtons.fetch_or(1u << button); }
}

// Runs on SDL's raw input thread, and on the window thread for events SDL queues from window messages.
bool ShouldHideSdlMouseEventFromGame(const void* sdlEvent) {
    if (!sdlEvent || t_pushingSdlMouseOutput) return false;

    const auto& event = *static_cast<const SdlMouseEvent*>(sdlEvent);
    if (event.button.type == kSdlEventMouseWheel && event.wheel.y != 0.0f) {
        return DoesRebindReplaceSdlMouseSource(event.wheel.y > 0.0f ? VK_TOOLSCREEN_SCROLL_UP : VK_TOOLSCREEN_SCROLL_DOWN);
    }
    if (event.button.type != kSdlEventMouseButtonDown && event.button.type != kSdlEventMouseButtonUp) return false;
    if (event.button.button == 0 || event.button.button >= std::size(kSdlMouseButtonVks)) return false;

    // A release follows its press, whatever the config and the cursor do in between. The game would take the release of
    // a press it never saw for the release of the same button held by another rebind.
    const uint32_t buttonBit = 1u << event.button.button;
    std::lock_guard<std::mutex> lock(s_sdlMousePressMutex);
    if (event.button.type == kSdlEventMouseButtonUp) return (s_hiddenSdlMouseButtons.fetch_and(~buttonBit) & buttonBit) != 0;

    const DWORD tick = GetTickCount();
    const std::optional<DWORD> lateMessageTime = std::exchange(s_hideLateSdlMousePresses[event.button.button], std::nullopt);
    const bool hide = DoesRebindReplaceSdlMouseSource(kSdlMouseButtonVks[event.button.button]) ||
                      (lateMessageTime && IsSameMousePressTime(tick, *lateMessageTime));
    s_lastSdlMousePresses[event.button.button] = { event.button.timestamp, tick, true, hide };
    if (hide) {
        s_hiddenSdlMouseButtons.fetch_or(buttonBit);
    } else {
        s_hiddenSdlMouseButtons.fetch_and(~buttonBit);
    }
    return hide;
}

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
void SetSdlMouseApiForTest(const SdlMouseApi& api) { s_sdlMouseApi = api; }
#endif
