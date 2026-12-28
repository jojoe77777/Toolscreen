#include "platform/macos/cocoa.h"

#include "platform/cursor.h"
#include "platform/imgui_platform.h"
#include "platform/macos/guard.h"
#include "platform/macos/main_thread.h"
#include "platform/macos/method_replacement.h"
#include "platform/macos/sdl_types.h"
#include "platform/macos/symbol_hooks.h"
#include "platform/macos/tracked_window.h"
#include "platform/shell.h"

#include "imgui.h"

#include <algorithm>
#include <chrono>
#include <clocale>
#include <cmath>
#include <memory>
#include <mutex>
#include <string>

// AppKit has no public diagonal cursors before macOS 15.
@interface NSCursor (ToolscreenPrivate)
+ (NSCursor*)_windowResizeNorthEastSouthWestCursor;
+ (NSCursor*)_windowResizeNorthWestSouthEastCursor;
@end

namespace {

using Clock = std::chrono::steady_clock;
using platform::macos::WindowLibrary;

// The size of the settings window at scale 1, as in gui.cpp
constexpr double kSettingsWidth = 850.0;
constexpr double kSettingsHeight = 650.0;

struct BackendData {
    platform::WindowHandle window = nullptr;
    Clock::time_point lastFrame{};
};

BackendData* GetBackendData() {
    return ImGui::GetCurrentContext() != nullptr ? static_cast<BackendData*>(ImGui::GetIO().BackendPlatformUserData) : nullptr;
}

// --- Cursor shape. Main thread ---

NSCursor* CreateDiagonalCursor(bool northWest) {
    if (@available(macOS 15.0, *)) {
        return [NSCursor frameResizeCursorFromPosition:northWest ? NSCursorFrameResizePositionTopLeft : NSCursorFrameResizePositionTopRight
                                          inDirections:NSCursorFrameResizeDirectionsAll];
    }
    if (northWest && [NSCursor respondsToSelector:@selector(_windowResizeNorthWestSouthEastCursor)]) {
        return [NSCursor _windowResizeNorthWestSouthEastCursor];
    }
    if (!northWest && [NSCursor respondsToSelector:@selector(_windowResizeNorthEastSouthWestCursor)]) {
        return [NSCursor _windowResizeNorthEastSouthWestCursor];
    }
    return NSCursor.closedHandCursor;
}

NSCursor* FindCursor(ImGuiMouseCursor shape) {
    switch (shape) {
    case ImGuiMouseCursor_TextInput:
        return NSCursor.IBeamCursor;
    case ImGuiMouseCursor_ResizeAll:
        return NSCursor.closedHandCursor;
    case ImGuiMouseCursor_ResizeNS:
        return NSCursor.resizeUpDownCursor;
    case ImGuiMouseCursor_ResizeEW:
        return NSCursor.resizeLeftRightCursor;
    case ImGuiMouseCursor_ResizeNESW: {
        static NSCursor* const cursor = CreateDiagonalCursor(false);
        return cursor;
    }
    case ImGuiMouseCursor_ResizeNWSE: {
        static NSCursor* const cursor = CreateDiagonalCursor(true);
        return cursor;
    }
    case ImGuiMouseCursor_Hand:
        return NSCursor.pointingHandCursor;
    case ImGuiMouseCursor_NotAllowed:
        return NSCursor.operationNotAllowedCursor;
    default:
        return NSCursor.arrowCursor;
    }
}

NSCursor* s_shownCursor = nil; // What AppKit showed after our last call

void ShowCursorShape(ImGuiMouseCursor shape) {
    platform::macos::RunNoThrowObjC("setting the cursor of the settings", [&] {
        [FindCursor(shape) set];
        s_shownCursor = NSCursor.currentCursor;
    });
}

void UpdateCursorShape(const ImGuiIO& io, platform::WindowHandle window, const platform::macos::WindowMetrics& metrics) {
    // Render thread
    static ImGuiMouseCursor s_shape = ImGuiMouseCursor_None;
    static Clock::time_point s_shapeTime{};

    const ImGuiMouseCursor shape = ImGui::GetMouseCursor();
    if ((io.ConfigFlags & ImGuiConfigFlags_NoMouseCursorChange) != 0 || shape == ImGuiMouseCursor_None || io.MouseDrawCursor) {
        s_shape = ImGuiMouseCursor_None;
        return;
    }
    // Outside, the cursor belongs to the title bar or to another program.
    ScreenPoint position;
    if (!metrics.focused || !platform::GetCursorInWindow(window, position) || position.x < 0 || position.y < 0 ||
        position.x >= metrics.framebufferWidth || position.y >= metrics.framebufferHeight) {
        s_shape = ImGuiMouseCursor_None;
        return;
    }

    // GLFW, SDL and AppKit set their own cursor now and then, and cursor.mm can answer the same call with another cursor
    // after a change of the settings. Windows asks again at every mouse move, macOS does not.
    const Clock::time_point now = Clock::now();
    const bool isMainThread = platform::macos::IsMainThread();
    const bool isReplaced = isMainThread && NSCursor.currentCursor != s_shownCursor;
    if (shape == s_shape && !isReplaced && now - s_shapeTime < std::chrono::milliseconds(100)) { return; }
    s_shape = shape;
    s_shapeTime = now;
    if (isMainThread) {
        ShowCursorShape(shape);
    } else {
        platform::macos::RunOnMainThread([shape] { ShowCursorShape(shape); });
    }
}

// --- Text input. Main thread, so not for LWJGL 2 ---

sdl3::StartTextInputFn s_sdlStartTextInput = nullptr;
sdl3::StopTextInputFn s_sdlStopTextInput = nullptr;
sdl3::TextInputActiveFn s_sdlTextInputActive = nullptr;
sdl3::SetTextInputAreaFn s_sdlSetTextInputArea = nullptr;

bool StartTextInputWrapper(SDL_Window* window);
bool StopTextInputWrapper(SDL_Window* window);

const platform::macos::SymbolHook kTextInputHooks[] = {
    platform::macos::WrapSymbol("SDL_StartTextInput", StartTextInputWrapper, s_sdlStartTextInput),
    platform::macos::WrapSymbol("SDL_StopTextInput", StopTextInputWrapper, s_sdlStopTextInput),
    platform::macos::ImportSymbol("SDL_TextInputActive", s_sdlTextInputActive),
    platform::macos::ImportSymbol("SDL_SetTextInputArea", s_sdlSetTextInputArea),
};
const platform::macos::SymbolHookGroup kTextInputHookGroup(platform::macos::HookLibrary::Sdl3, kTextInputHooks);

constexpr std::chrono::milliseconds kCaretLifetime{ 250 };

struct TextInput {
    bool wanted = false;       // A text field has the focus
    bool caretVisible = false; // The caret is where an input method shows its suggestions
    ImVec2 caret{};            // Its top, in pixels of the window
    float caretHeight = 0.0f;
    platform::WindowHandle window = nullptr;
    Clock::time_point lastFrame{};
    SDL_Window* startedIn = nullptr; // SDL sends text to this window because of us
    bool isWatched = false;
};
TextInput s_text;

// When the settings close, no more frames may follow, and then ImGui does not report that its text field is gone.
bool IsTextInputCurrent() { return s_text.wanted && Clock::now() - s_text.lastFrame < kCaretLifetime; }

NSRect GetCaretOnScreen(NSWindow* window) {
    platform::macos::WindowMetrics metrics;
    platform::macos::GetWindowMetrics((__bridge platform::WindowHandle)window, metrics);
    const double scale = metrics.PixelsPerPoint();
    const double height = s_text.caretHeight / scale;
    const NSRect inWindow = NSMakeRect(s_text.caret.x / scale, window.contentView.frame.size.height - s_text.caret.y / scale - height, 1.0, height);
    return [window convertRectToScreen:inWindow];
}

// GLFW always answers with the corner of the window. SDL has a function for this.
NSRect (*s_glfwFirstRect)(id self, SEL command, NSRange range, NSRangePointer actualRange) = nullptr;

NSRect FirstRectReplacement(id self, SEL command, NSRange range, NSRangePointer actualRange) {
    if (s_text.caretVisible && IsTextInputCurrent()) {
        NSWindow* const window = static_cast<NSView*>(self).window;
        if (window != nil && (__bridge platform::WindowHandle)window == s_text.window) {
            if (actualRange != nullptr) { *actualRange = range; }
            return GetCaretOnScreen(window);
        }
    }
    return s_glfwFirstRect(self, command, range, actualRange);
}

// GLFW reports each key before the input method gets it, and never says that a text is being composed. SDL keeps such keys back.
// GLFW's own hasMarkedText stays true after the text was typed.
bool s_isComposing = false;
void (*s_glfwSetMarkedText)(id self, SEL command, id text, NSRange selected, NSRange replaced) = nullptr;
void (*s_glfwUnmarkText)(id self, SEL command) = nullptr;
void (*s_glfwInsertText)(id self, SEL command, id text, NSRange replaced) = nullptr;

void SetMarkedTextReplacement(id self, SEL command, id text, NSRange selected, NSRange replaced) {
    s_isComposing = [text length] > 0; // NSString or NSAttributedString
    s_glfwSetMarkedText(self, command, text, selected, replaced);
}

void UnmarkTextReplacement(id self, SEL command) {
    s_isComposing = false;
    s_glfwUnmarkText(self, command);
}

void InsertTextReplacement(id self, SEL command, id text, NSRange replaced) {
    s_isComposing = false;
    s_glfwInsertText(self, command, text, replaced);
}

void ReplaceGlfwTextMethods(NSWindow* window) {
    const Class view = [window.contentView class];
    platform::macos::ReplaceMethod<NSRect(id, SEL, NSRange, NSRangePointer)>(view, @selector(firstRectForCharacterRange:actualRange:),
                                                                            FirstRectReplacement, s_glfwFirstRect);
    platform::macos::ReplaceMethod<void(id, SEL, id, NSRange, NSRange)>(view, @selector(setMarkedText:selectedRange:replacementRange:),
                                                                       SetMarkedTextReplacement, s_glfwSetMarkedText);
    platform::macos::ReplaceMethod<void(id, SEL)>(view, @selector(unmarkText), UnmarkTextReplacement, s_glfwUnmarkText);
    platform::macos::ReplaceMethod<void(id, SEL, id, NSRange)>(view, @selector(insertText:replacementRange:), InsertTextReplacement,
                                                              s_glfwInsertText);
}

void StopSdlTextInput() {
    // A window that is gone took its text input along.
    if (s_text.startedIn != nullptr && platform::macos::IsTrackedWindow(s_text.startedIn) && s_sdlStopTextInput != nullptr) {
        s_sdlStopTextInput(s_text.startedIn);
    }
    s_text.startedIn = nullptr;
}

void WatchSdlTextInput() {
    s_text.isWatched = true;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 250 * NSEC_PER_MSEC), dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
      platform::macos::RunOnMainThread([] {
          s_text.isWatched = false;
          if (s_text.startedIn == nullptr) { return; }
          if (IsTextInputCurrent()) {
              WatchSdlTextInput();
          } else {
              StopSdlTextInput();
          }
      });
    });
}

// The game and the settings share SDL's one switch. While both want text, the game counts as the one who turned it on.
bool StartTextInputWrapper(SDL_Window* window) {
    if (s_text.startedIn == window) { s_text.startedIn = nullptr; }
    return s_sdlStartTextInput(window);
}

bool StopTextInputWrapper(SDL_Window* window) {
    if (!IsTextInputCurrent() || !platform::macos::IsTrackedWindow(window) || !s_sdlTextInputActive || !s_sdlTextInputActive(window)) {
        return s_sdlStopTextInput(window);
    }
    s_text.startedIn = window; // It goes off with the text field of the settings.
    if (!s_text.isWatched) { WatchSdlTextInput(); }
    return true;
}

// SDL sends text only after it was asked to. The game asks for its own text fields.
void SyncSdlTextInput(const platform::macos::TrackedWindow& tracked) {
    if (!s_text.wanted) {
        StopSdlTextInput();
        return;
    }
    if (!s_sdlStartTextInput || !s_sdlStopTextInput || !s_sdlTextInputActive) { return; }

    SDL_Window* const window = static_cast<SDL_Window*>(tracked.libraryWindow);
    if (!s_sdlTextInputActive(window)) {
        StopSdlTextInput();
        if (!s_sdlStartTextInput(window)) { return; }
        s_text.startedIn = window;
    }
    if (s_text.startedIn != nullptr && !s_text.isWatched) { WatchSdlTextInput(); }
}

void MoveSdlCaret(const platform::macos::TrackedWindow& tracked) {
    if (!s_text.caretVisible || s_sdlSetTextInputArea == nullptr) { return; }
    platform::macos::WindowMetrics metrics;
    if (!platform::macos::GetWindowMetrics(tracked.window, metrics)) { return; }
    const double scale = metrics.PixelsPerPoint();
    const SDL_Rect area{ static_cast<int>(s_text.caret.x / scale), static_cast<int>(s_text.caret.y / scale), 1,
                         static_cast<int>(std::ceil(s_text.caretHeight / scale)) };
    s_sdlSetTextInputArea(static_cast<SDL_Window*>(tracked.libraryWindow), &area, 0);
}

void SetImeData(ImGuiContext*, ImGuiViewport*, ImGuiPlatformImeData* ime) {
    if (!platform::macos::IsMainThread()) { return; }
    const BackendData* const data = GetBackendData();
    const platform::macos::TrackedWindow tracked = platform::macos::GetTrackedWindow();
    if (data == nullptr) { return; }

    if (!s_text.wanted) { s_isComposing = false; }
    s_text.wanted = ime->WantTextInput;
    s_text.caretVisible = ime->WantVisible;
    s_text.caret = ime->InputPos;
    s_text.caretHeight = ime->InputLineHeight;
    s_text.window = data->window;
    s_text.lastFrame = Clock::now();
    if (tracked.window == nullptr || tracked.window != data->window) { return; }
    if (tracked.library == WindowLibrary::Sdl3) {
        MoveSdlCaret(tracked);
        SyncSdlTextInput(tracked);
    } else if (tracked.library == WindowLibrary::Glfw && !s_glfwFirstRect) {
        ReplaceGlfwTextMethods(platform::macos::ToNSWindow(tracked.window));
    }
}

// --- Clipboard ---

std::string ReadClipboard() {
    std::string text;
    platform::macos::RunNoThrowObjC("reading the clipboard", [&] {
        @autoreleasepool {
            NSString* const content = [NSPasteboard.generalPasteboard stringForType:NSPasteboardTypeString];
            if (const char* const utf8 = content.UTF8String) { text = utf8; }
        }
    });
    return text;
}

const char* ReadClipboardForImGui(ImGuiContext*) {
    static std::string s_clipboard; // ImGui reads it after the call
    if (platform::macos::IsMainThread()) {
        s_clipboard = ReadClipboard();
        return s_clipboard.c_str();
    }

    // LWJGL 2. AppKit's thread can be waiting for this one, so do not wait for long.
    struct Request {
        std::mutex mutex;
        std::string text;
        dispatch_semaphore_t finished = dispatch_semaphore_create(0);
    };
    const auto request = std::make_shared<Request>();
    platform::macos::RunOnMainThread([request] {
        std::string text = ReadClipboard();
        {
            const std::lock_guard lock(request->mutex);
            request->text = std::move(text);
        }
        dispatch_semaphore_signal(request->finished);
    });
    if (dispatch_semaphore_wait(request->finished, dispatch_time(DISPATCH_TIME_NOW, 250 * NSEC_PER_MSEC)) != 0) { return nullptr; }
    const std::lock_guard lock(request->mutex);
    s_clipboard = request->text;
    return s_clipboard.c_str();
}

void WriteClipboardForImGui(ImGuiContext*, const char* text) { platform::SetClipboardText(text); }

// ImGui's own version forks the Java process.
bool OpenInShell(ImGuiContext*, const char* url) { return platform::OpenUrl(url); }

} // namespace

namespace platform::macos {

// For imgui_input.cpp. An input method takes the keys that come now, although GLFW reports them. Main thread.
bool IsInputMethodComposing() { return s_isComposing && IsTextInputCurrent(); }

} // namespace platform::macos

namespace platform::imgui {

bool Init(WindowHandle window) {
    IM_ASSERT(ImGui::GetIO().BackendPlatformUserData == nullptr && "Already initialized a platform backend!");
    if (window == nullptr) { return false; }

    ImGuiIO& io = ImGui::GetIO();
    BackendData* const data = IM_NEW(BackendData)();
    data->window = window;
    io.BackendPlatformUserData = data;
    io.BackendPlatformName = "toolscreen_macos";
    io.BackendFlags |= ImGuiBackendFlags_HasMouseCursors;
    ImGuiViewport* const viewport = ImGui::GetMainViewport();
    viewport->PlatformHandle = viewport->PlatformHandleRaw = window;

    ImGuiPlatformIO& platformIo = ImGui::GetPlatformIO();
    platformIo.Platform_GetClipboardTextFn = ReadClipboardForImGui;
    platformIo.Platform_SetClipboardTextFn = WriteClipboardForImGui;
    platformIo.Platform_OpenInShellFn = OpenInShell;
    platformIo.Platform_SetImeDataFn = SetImeData;
    // Java switches the process to the player's locale, and ImGui writes and reads its number fields with that one.
    if (const char* const point = localeconv()->decimal_point; point[0] != '\0' && point[1] == '\0') {
        platformIo.Platform_LocaleDecimalPoint = static_cast<unsigned char>(point[0]);
    }
    return true;
}

void Shutdown() {
    BackendData* const data = GetBackendData();
    if (data == nullptr) { return; }
    if (macos::IsMainThread()) {
        s_text.wanted = false;
        StopSdlTextInput();
    }

    ImGuiIO& io = ImGui::GetIO();
    io.BackendPlatformName = nullptr;
    io.BackendPlatformUserData = nullptr;
    io.BackendFlags &= ~ImGuiBackendFlags_HasMouseCursors;
    ImGui::GetPlatformIO().ClearPlatformHandlers();
    ImGuiViewport* const viewport = ImGui::GetMainViewport();
    viewport->PlatformHandle = viewport->PlatformHandleRaw = nullptr;
    IM_DELETE(data);
}

void NewFrame() {
    BackendData* const data = GetBackendData();
    IM_ASSERT(data != nullptr && "No platform backend");
    if (data == nullptr) { return; }

    ImGuiIO& io = ImGui::GetIO();
    const Clock::time_point now = Clock::now();
    const bool isFirstFrame = data->lastFrame == Clock::time_point{};
    // ImGui does not accept 0.
    io.DeltaTime = isFirstFrame ? 1.0f / 60.0f : (std::max)(1e-6f, std::chrono::duration<float>(now - data->lastFrame).count());
    data->lastFrame = now;

    macos::WindowMetrics metrics;
    if (!macos::GetWindowMetrics(data->window, metrics)) { return; }
    if (metrics.framebufferWidth > 0 && metrics.framebufferHeight > 0) {
        io.DisplaySize = ImVec2(static_cast<float>(metrics.framebufferWidth), static_cast<float>(metrics.framebufferHeight));
    }
    io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);

    // Events tell where the mouse is, but none comes when the settings open or the window moves under a mouse that rests.
    // The last position ImGui got can be from long ago. Windows asks every frame too.
    ScreenPoint position;
    if ((metrics.focused || !ImGui::IsMousePosValid(&io.MousePos)) && GetCursorInWindow(data->window, position)) {
        io.AddMousePosEvent(static_cast<float>(position.x), static_cast<float>(position.y));
    }
    UpdateCursorShape(io, data->window, metrics);

    if (s_text.wanted && macos::IsMainThread() && s_text.window == data->window) {
        s_text.lastFrame = now;
        // The game can have stopped it for a text field of its own.
        const macos::TrackedWindow tracked = macos::GetTrackedWindow();
        if (tracked.library == WindowLibrary::Sdl3 && tracked.window == data->window) { SyncSdlTextInput(tracked); }
    }
}

bool IsErrorScreenInputQueued() { return true; }

float GetMinimumGuiScale() {
    const macos::WindowMetrics metrics = macos::GetWindowMetrics();
    if (metrics.framebufferWidth <= 0 || metrics.framebufferHeight <= 0) { return 1.0f; }
    // Text is as large as in other programs, unless the settings would not fit the window. Steps of a quarter, as in gui_runtime.cpp.
    const double fitting = (std::min)(metrics.framebufferWidth / kSettingsWidth, metrics.framebufferHeight / kSettingsHeight);
    const double scale = std::floor((std::min)(metrics.PixelsPerPoint(), fitting) * 4.0) / 4.0;
    return static_cast<float>((std::max)(1.0, scale));
}

int GetDefaultCursorSize() {
    // The config can load before AppKit does.
    constexpr int kPoints = 32;
    const CGDisplayModeRef mode = CGDisplayCopyDisplayMode(CGMainDisplayID());
    if (mode == nullptr) { return kPoints; }
    const size_t points = CGDisplayModeGetWidth(mode);
    const size_t pixels = CGDisplayModeGetPixelWidth(mode);
    CGDisplayModeRelease(mode);
    if (points == 0 || pixels <= points) { return kPoints; }
    return static_cast<int>(std::lround(kPoints * static_cast<double>(pixels) / static_cast<double>(points)));
}

} // namespace platform::imgui
