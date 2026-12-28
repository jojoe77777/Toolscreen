#include "imgui_input_queue.h"

#include "imgui.h"

#include <array>

std::atomic<bool> g_imguiWantCaptureMouse{ false };
std::atomic<bool> g_imguiWantCaptureKeyboard{ false };
std::atomic<bool> g_imguiAnyItemActive{ false };
std::atomic<bool> g_imguiWantTextInput{ false };

namespace {

static inline void ApplyMods(ImGuiIO& io, const InputModifiers& m) {
    io.AddKeyEvent(ImGuiMod_Ctrl, m.control);
    io.AddKeyEvent(ImGuiMod_Shift, m.shift);
    io.AddKeyEvent(ImGuiMod_Alt, m.alt);
    io.AddKeyEvent(ImGuiMod_Super, m.super);
}

enum class EventType : uint8_t {
    MousePos,
    MouseButton,
    MouseWheel,
    Key,
    CharUTF16,
    Char,
    Focus,
};

struct Event {
    EventType type{};
    InputModifiers mods{};

    float mouseX = 0.0f;
    float mouseY = 0.0f;
    int mouseButton = 0;
    bool mouseDown = false;
    float wheelX = 0.0f;
    float wheelY = 0.0f;

    ImGuiKey key = ImGuiKey_None;
    bool keyDown = false;
    int nativeKeycode = 0;
    int nativeScancode = -1;

    char32_t ch = 0;

    bool focused = false;
};

// Single-producer (WndProc thread) / single-consumer (render thread) ring buffer.
static constexpr uint32_t kQueueSize = 2048; // Must be power-of-two? (not required with modulo but kept large)
static std::array<Event, kQueueSize> s_queue;
static std::atomic<uint32_t> s_write{ 0 };
static std::atomic<uint32_t> s_read{ 0 };
static std::atomic<bool> s_resetRequested{ false };

static bool TryPush(const Event& e) {
    uint32_t w = s_write.load(std::memory_order_relaxed);
    uint32_t r = s_read.load(std::memory_order_acquire);
    uint32_t next = (w + 1) % kQueueSize;
    if (next == r) {
        // Queue full: drop event to avoid blocking the window thread.
        return false;
    }

    s_queue[w] = e;
    s_write.store(next, std::memory_order_release);
    return true;
}

static bool TryPop(Event& out) {
    uint32_t r = s_read.load(std::memory_order_relaxed);
    uint32_t w = s_write.load(std::memory_order_acquire);
    if (r == w) return false;

    out = s_queue[r];
    uint32_t next = (r + 1) % kQueueSize;
    s_read.store(next, std::memory_order_release);
    return true;
}

static void ClearPublishedCaptureState() {
    g_imguiWantCaptureMouse.store(false, std::memory_order_release);
    g_imguiWantCaptureKeyboard.store(false, std::memory_order_release);
    g_imguiAnyItemActive.store(false, std::memory_order_release);
    g_imguiWantTextInput.store(false, std::memory_order_release);
}

}

void ImGuiInputQueue_EnqueueMousePos(InputModifiers modifiers, float x, float y) {
    Event e;
    e.type = EventType::MousePos;
    e.mods = modifiers;
    e.mouseX = x;
    e.mouseY = y;
    TryPush(e);
}

void ImGuiInputQueue_EnqueueMouseButton(InputModifiers modifiers, int button, bool down) {
    Event e;
    e.type = EventType::MouseButton;
    e.mods = modifiers;
    e.mouseButton = button;
    e.mouseDown = down;
    TryPush(e);
}

void ImGuiInputQueue_EnqueueMouseWheel(InputModifiers modifiers, float x, float y) {
    Event e;
    e.type = EventType::MouseWheel;
    e.mods = modifiers;
    e.wheelX = x;
    e.wheelY = y;
    TryPush(e);
}

void ImGuiInputQueue_EnqueueKey(InputModifiers modifiers, ImGuiKey key, bool down, int nativeKey, int nativeScanCode) {
    Event e;
    e.type = EventType::Key;
    e.mods = modifiers;
    e.key = key;
    e.keyDown = down;
    e.nativeKeycode = nativeKey;
    e.nativeScancode = nativeScanCode;
    TryPush(e);
}

void ImGuiInputQueue_EnqueueText(char32_t text) {
    Event e;
    // A half of a pair comes on its own on Windows.
    e.type = text <= 0xFFFF ? EventType::CharUTF16 : EventType::Char;
    e.ch = text;
    TryPush(e);
}

void ImGuiInputQueue_EnqueueFocus(bool focused) {
    Event e;
    e.type = EventType::Focus;
    e.focused = focused;
    TryPush(e);
}

void ImGuiInputQueue_Clear() {
    const uint32_t w = s_write.load(std::memory_order_acquire);
    s_read.store(w, std::memory_order_release);
}

void ImGuiInputQueue_RequestReset() {
    s_resetRequested.store(true, std::memory_order_release);
    ClearPublishedCaptureState();
}

void ImGuiInputQueue_DrainToImGui() {
    if (!ImGui::GetCurrentContext()) {
        ImGuiInputQueue_Clear();
        return;
    }

    ImGuiIO& io = ImGui::GetIO();
    if (s_resetRequested.exchange(false, std::memory_order_acq_rel)) {
        io.ClearEventsQueue();
        io.ClearInputKeys();
        io.ClearInputMouse();
    }

    Event e;
    while (TryPop(e)) {
        switch (e.type) {
        case EventType::MousePos:
            ApplyMods(io, e.mods);
            io.AddMousePosEvent(e.mouseX, e.mouseY);
            break;
        case EventType::MouseButton:
            ApplyMods(io, e.mods);
            io.AddMouseButtonEvent(e.mouseButton, e.mouseDown);
            break;
        case EventType::MouseWheel:
            ApplyMods(io, e.mods);
            io.AddMouseWheelEvent(e.wheelX, e.wheelY);
            break;
        case EventType::Key:
            ApplyMods(io, e.mods);
            io.AddKeyEvent(e.key, e.keyDown);
            io.SetKeyEventNativeData(e.key, e.nativeKeycode, e.nativeScancode);
            break;
        case EventType::CharUTF16:
            io.AddInputCharacterUTF16(static_cast<ImWchar16>(e.ch));
            break;
        case EventType::Char:
            io.AddInputCharacter(static_cast<unsigned int>(e.ch));
            break;
        case EventType::Focus:
            io.AddFocusEvent(e.focused);
            break;
        default:
            break;
        }
    }
}

void ImGuiInputQueue_PublishCaptureState() {
    if (!ImGui::GetCurrentContext()) {
        ClearPublishedCaptureState();
        return;
    }

    ImGuiIO& io = ImGui::GetIO();
    g_imguiWantCaptureMouse.store(io.WantCaptureMouse, std::memory_order_release);
    g_imguiWantCaptureKeyboard.store(io.WantCaptureKeyboard, std::memory_order_release);
    g_imguiAnyItemActive.store(ImGui::IsAnyItemActive(), std::memory_order_release);
    g_imguiWantTextInput.store(io.WantTextInput, std::memory_order_release);
}


