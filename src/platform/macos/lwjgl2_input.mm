#include "platform/macos/cocoa.h"

#include "common/utils.h"
#include "gui/gui.h"
#include "input/mouse_sensitivity.h"
#include "platform/macos/cursor_control.h"
#include "platform/macos/game_output.h"
#include "platform/macos/guard.h"
#include "platform/macos/input_callbacks.h"
#include "platform/macos/input_dispatch.h"
#include "platform/macos/input_state.h"
#include "platform/macos/key_repeat.h"
#include "platform/macos/keyboard_layout.h"
#include "platform/macos/main_thread.h"
#include "platform/macos/method_replacement.h"
#include "platform/macos/native_event.h"
#include "platform/macos/tracked_window.h"
#include "platform/macos/window_internal.h"
#include "platform/text.h"
#include "runtime/app_state.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <dlfcn.h>
#include <iterator>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

// Minecraft 1.12.2 and older. AppKit calls the view of LWJGL 2 on the main thread, and the view puts what it gets into queues that
// the game reads on its own thread. Toolscreen replaces the methods of the view and calls the original ones with what the game should
// see. LWJGL 2.9.4: org_lwjgl_opengl_Display.m, MacOSXNativeKeyboard.java, MacOSXNativeMouse.java.

// What the view reads of an NSEvent
@interface ToolscreenLwjglEvent : NSObject
@property(nonatomic) NSTimeInterval timestamp;
@property(nonatomic) unsigned short keyCode;
@property(nonatomic, copy) NSString* characters;
@property(nonatomic) NSEventModifierFlags modifierFlags;
@property(nonatomic) NSPoint locationInWindow;
@property(nonatomic) CGFloat deltaX;
@property(nonatomic) CGFloat deltaY;
@end

@implementation ToolscreenLwjglEvent
@end

namespace platform::macos {
namespace {

enum Handler {
    kKeyDown, kKeyUp, kFlagsChanged, kLeftDown, kLeftUp, kRightDown, kRightUp, kOtherDown, kOtherUp,
    kLeftDragged, kRightDragged, kOtherDragged, kMoved, kScroll, kHandlerCount
};
constexpr const char* kSelectors[kHandlerCount] = {
    "keyDown:", "keyUp:", "flagsChanged:", "mouseDown:", "mouseUp:", "rightMouseDown:", "rightMouseUp:", "otherMouseDown:", "otherMouseUp:",
    "mouseDragged:", "rightMouseDragged:", "otherMouseDragged:", "mouseMoved:", "scrollWheel:"
};

using EventMethod = void(id self, SEL command, NSEvent* event);
EventMethod* s_originals[kHandlerCount];

// A key code that LWJGL 2 knows and that no keyboard has. It carries text that no key press can take along.
constexpr int kTextCarrierKeyCode = 0x129;
constexpr int kCapsLockKeyCode = 0x39;

struct Modifier {
    int macKeyCode;
    NSEventModifierFlags family;
    NSUInteger side; // NX_DEVICE*KEYMASK
    NSUInteger otherSide;
};
constexpr Modifier kModifiers[] = {
    { 0x3B, NSEventModifierFlagControl, 0x0001, 0x2000 }, { 0x3E, NSEventModifierFlagControl, 0x2000, 0x0001 },
    { 0x38, NSEventModifierFlagShift, 0x0002, 0x0004 },   { 0x3C, NSEventModifierFlagShift, 0x0004, 0x0002 },
    { 0x37, NSEventModifierFlagCommand, 0x0008, 0x0010 }, { 0x36, NSEventModifierFlagCommand, 0x0010, 0x0008 },
    { 0x3A, NSEventModifierFlagOption, 0x0020, 0x0040 },  { 0x3D, NSEventModifierFlagOption, 0x0040, 0x0020 },
    { 0x3F, NSEventModifierFlagFunction, 0, 0 }, // Fn has one side
};

// Main thread
bool s_isInOriginal = false;
std::array<bool, std::size(kModifiers)> s_modifiersDown{};
bool s_isLeftClickRight = false;
double s_lastTimestamp = 0.0;
double s_restX = 0.0;
double s_restY = 0.0;

// The cursor: the game's thread changes it, and any thread can open or close the settings.
std::mutex s_grabMutex;
constinit std::atomic<bool> s_isGrabbed{ false }; // The system, not what the game asked for
bool s_isHidden = false;
bool s_wasGrabbedBeforeGui = false;
constinit std::atomic<bool> s_dropsNextMove{ false };

// Pixels of the display mode for each point of the window. LWJGL 2 counts in these while it is fullscreen, and in points otherwise.
constinit std::atomic<double> s_gameUnitsPerPointX{ 1.0 };
constinit std::atomic<double> s_gameUnitsPerPointY{ 1.0 };

// --- To the game ---

void CallOriginal(Handler handler, id event) {
    NSView* const view = GetLwjgl2View();
    if (!view || !s_originals[handler]) return;
    const bool wasInOriginal = std::exchange(s_isInOriginal, true);
    s_originals[handler](view, sel_registerName(kSelectors[handler]), event);
    s_isInOriginal = wasInOriginal;
}

// LWJGL 2 takes a release and a press of a key for a repeat when both have the same time.
ToolscreenLwjglEvent* MakeEvent() {
    ToolscreenLwjglEvent* const event = [ToolscreenLwjglEvent new];
    s_lastTimestamp = std::max(NSProcessInfo.processInfo.systemUptime, s_lastTimestamp + 1e-6);
    event.timestamp = s_lastTimestamp;
    event.characters = @"";
    return event;
}

NSEvent* GetEvent(const NativeInput* native) { return native ? (__bridge NSEvent*)native->event : nil; }

void SendKeyEvent(int macKeyCode, bool down, char32_t text) {
    ToolscreenLwjglEvent* const event = MakeEvent();
    event.keyCode = static_cast<unsigned short>(macKeyCode);
    if (text != 0 && text <= 0xFFFF) {
        const unichar character = static_cast<unichar>(text);
        event.characters = [NSString stringWithCharacters:&character length:1];
    }
    CallOriginal(down ? kKeyDown : kKeyUp, event);
}

// LWJGL 2 has the text in the event of the key press, so a press waits until the shared code is done with its text.
class Lwjgl2Output final : public GameOutput {
  public:
    // The numbers start at 1, since 0 is the A key.
    int GetLibraryKey(const KeyEntry& entry) const override {
        return entry.macKeyCode == kNoMacKeyCode ? -1 : CorrectIsoKeyCode(entry.macKeyCode, IsIsoKeyboard()) + 1;
    }

    void SendKey(const GameKey& key, KeyAction action, const NativeInput* native) override {
        if (key.libraryKey <= 0) return;
        // The settings let go of rebinds on the thread that draws them.
        if (!IsMainThread()) return RunOnMainThread([this, key, action] { SendKey(key, action, nullptr); });
        const int macKeyCode = key.libraryKey - 1;
        FlushKey();
        if (action == KeyAction::Release) {
            NSEvent* const event = GetEvent(native);
            if (event && event.type == NSEventTypeKeyUp) return CallOriginal(kKeyUp, event);
            return SendKeyEvent(macKeyCode, false, 0);
        }
        NSEvent* const event = GetEvent(native);
        if (m_isOpen) {
            m_keyCode = macKeyCode;
            m_event = event;
        } else if (event && event.type == NSEventTypeKeyDown) {
            CallOriginal(kKeyDown, event);
        } else {
            SendKeyEvent(macKeyCode, true, 0);
        }
    }

    void SendText(char32_t text, const NativeInput*) override {
        if (m_isOpen) {
            m_text += text;
        } else {
            SendTextAlone(text);
        }
    }

    void SendMouseButton(KeyCode button, bool down, const NativeInput* native) override {
        // LWJGL 2 has three buttons on macOS and takes each other one for the middle one.
        if (!native && button != Key::MouseLeft && button != Key::MouseRight && button != Key::MouseMiddle) return;
        if (!IsMainThread()) return RunOnMainThread([this, button, down] { SendMouseButton(button, down, nullptr); });
        const Handler handler = button == Key::MouseLeft    ? (down ? kLeftDown : kLeftUp)
                                : button == Key::MouseRight ? (down ? kRightDown : kRightUp)
                                                            : (down ? kOtherDown : kOtherUp);
        CallOriginal(handler, MakeEvent()); // It reads the time only. A held Ctrl would turn the left button into the right one.
    }

    void SendMousePosition(double x, double y, const NativeInput* native) override {
        NSView* const view = GetLwjgl2View();
        const ToldSize told = GetToldSize();
        NSEvent* const event = GetEvent(native);
        if (!view) return;
        if (event && x == native->x && y == native->y && told.windowHeight == std::lround(GetWindowMetrics().pointsHeight)) {
            return CallOriginal(kMoved, event);
        }
        ToolscreenLwjglEvent* const moved = MakeEvent();
        // From the bottom up, and inside the pixel since LWJGL 2 cuts off the fraction. It converts the point the other way round.
        const double gameX = std::floor(x * s_gameUnitsPerPointX) + 0.5;
        const double gameY = std::round(told.windowHeight * s_gameUnitsPerPointY) - std::floor(y * s_gameUnitsPerPointY) - 0.5;
        moved.locationInWindow = [view convertPoint:NSMakePoint(gameX, gameY) fromView:nil];
        CallOriginal(kMoved, moved);
    }

    void SendScroll(double x, double y, const NativeInput* native) override {
        if (NSEvent* const event = GetEvent(native)) return CallOriginal(kScroll, event);
        ToolscreenLwjglEvent* const turned = MakeEvent();
        turned.locationInWindow = GetLwjgl2View().window.mouseLocationOutsideOfEventStream;
        turned.deltaX = x;
        turned.deltaY = y;
        CallOriginal(kScroll, turned);
    }

    void BeginKeyPress(const NativeInput&, std::u32string_view text) override {
        m_isOpen = true;
        m_keyCode = -1;
        m_event = nil;
        m_text.clear();
        m_typedText = text;
    }

    void EndKeyPress() override {
        m_isOpen = false;
        const std::u32string text = std::move(m_text);
        m_text.clear();
        std::size_t sent = 0;
        if (m_keyCode >= 0) {
            NSEvent* const event = std::exchange(m_event, nil);
            const int keyCode = std::exchange(m_keyCode, -1);
            if (event && event.type == NSEventTypeKeyDown && text == m_typedText) {
                CallOriginal(kKeyDown, event);
            } else {
                SendKeyEvent(keyCode, true, text.empty() ? 0 : text.front());
            }
            sent = 1;
        }
        for (std::size_t i = sent; i < text.size(); ++i) SendTextAlone(text[i]);
    }

  private:
    // Another key follows. The text belongs to the last one.
    void FlushKey() {
        if (m_keyCode < 0) return;
        m_event = nil;
        SendKeyEvent(std::exchange(m_keyCode, -1), true, 0);
    }

    static void SendTextAlone(char32_t text) {
        if (text < 0x20) return;
        SendKeyEvent(kTextCarrierKeyCode, true, text);
        SendKeyEvent(kTextCarrierKeyCode, false, 0);
    }

    bool m_isOpen = false;
    int m_keyCode = -1; // Of the press that waits
    NSEvent* m_event = nil;
    std::u32string m_text;      // For the game
    std::u32string m_typedText; // What the player typed
};
Lwjgl2Output s_output;

// --- From AppKit ---

NativeInput MakeNative(NSEvent* event) {
    NativeInput native;
    native.event = (__bridge void*)event;
    if (s_isGrabbed) {
        (void)GetGameCenter(native.x, native.y);
    } else {
        NSPoint position;
        bool isInside = false;
        const platform::WindowHandle window = GetTrackedWindow().window;
        // An event can belong to no window. Its location is on the screen then.
        const NSPoint inWindow = event.window ? event.locationInWindow : ToNSWindow(window).mouseLocationOutsideOfEventStream;
        if (GetPointInGame(window, inWindow, position, isInside)) {
            native.x = position.x;
            native.y = position.y;
        }
    }
    SetPixelPosition(native);
    return native;
}

NativeInput MakeKeyNative(NSEvent* event, int macKeyCode) {
    NativeInput native = MakeNative(event);
    native.macKeyCode = macKeyCode;
    native.libraryKey = macKeyCode + 1;
    return native;
}

std::u32string GetTypedText(NSEvent* event) {
    std::u32string text;
    const char* const characters = event.characters.UTF8String;
    for (const wchar_t character : Utf8ToWide(characters ? characters : "")) {
        const auto codePoint = static_cast<char32_t>(character);
        // Arrows and function keys have characters of Apple's own.
        if (codePoint >= 0x20 && codePoint != 0x7F && (codePoint < 0xF700 || codePoint > 0xF8FF)) text += codePoint;
    }
    return text;
}

const KeyEntry* FindKey(int macKeyCode) { return FindKeyByMacKeyCode(CorrectIsoKeyCode(macKeyCode, IsIsoKeyboard())); }

void HandleFlags(NSEvent* event) {
    const NSUInteger flags = event.modifierFlags;
    for (std::size_t i = 0; i < std::size(kModifiers); ++i) {
        const Modifier& modifier = kModifiers[i];
        const bool wasDown = s_modifiersDown[i];
        bool isDown = false;
        if (modifier.side == 0) { // Arrows and function keys set the flag of Fn as well.
            if (event.keyCode != modifier.macKeyCode) continue;
            isDown = (flags & modifier.family) != 0;
        } else if ((flags & modifier.family) != 0) {
            if ((flags & (modifier.side | modifier.otherSide)) != 0) {
                isDown = (flags & modifier.side) != 0;
            } else { // Made by a program that names no side
                isDown = event.keyCode == modifier.macKeyCode ? !wasDown : wasDown;
            }
        }
        if (isDown == wasDown) continue;
        s_modifiersDown[i] = isDown;
        const NativeInput native = MakeKeyNative(event, modifier.macKeyCode);
        if (isDown) {
            HandleKeyPress(FindKey(modifier.macKeyCode), false, native);
        } else {
            HandleKeyRelease(FindKey(modifier.macKeyCode), native);
        }
    }
    HandleCapsLock((flags & NSEventModifierFlagCapsLock) != 0, MakeKeyNative(event, kCapsLockKeyCode));
}

void HandleButton(Handler handler, NSEvent* event) {
    const bool down = handler == kLeftDown || handler == kRightDown || handler == kOtherDown;
    KeyCode button = Key::MouseLeft;
    if (handler == kRightDown || handler == kRightUp) {
        button = Key::MouseRight;
    } else if (handler == kOtherDown || handler == kOtherUp) {
        button = event.buttonNumber == 3 ? Key::MouseX1 : event.buttonNumber == 4 ? Key::MouseX2 : Key::MouseMiddle;
    } else if (down) {
        // LWJGL 2 does this too, but it does not know about rebinds of Ctrl.
        const GameModifiers control = GetGameModifiers(Key::Control);
        s_isLeftClickRight = control.isChanged ? control.Either() : (event.modifierFlags & NSEventModifierFlagControl) != 0;
        if (s_isLeftClickRight) button = Key::MouseRight;
    } else if (std::exchange(s_isLeftClickRight, false)) {
        button = Key::MouseRight;
    }
    HandleMouseButton(button, down, MakeNative(event));
}

void HandleGrabbedMove(NSEvent* event) {
    if (s_dropsNextMove.exchange(false)) return;
    float sensitivityX = 1.0f, sensitivityY = 1.0f;
    if (AreInputFeaturesReady()) ResolveMouseSensitivity(sensitivityX, sensitivityY);
    if (sensitivityX == 1.0f && sensitivityY == 1.0f) return CallOriginal(kMoved, event);
    // LWJGL 2 cuts fractions off, so they wait for the next move.
    s_restX += event.deltaX * sensitivityX;
    s_restY += event.deltaY * sensitivityY;
    ToolscreenLwjglEvent* const moved = MakeEvent();
    moved.locationInWindow = event.locationInWindow;
    moved.deltaX = std::trunc(s_restX);
    moved.deltaY = std::trunc(s_restY);
    s_restX -= moved.deltaX;
    s_restY -= moved.deltaY;
    if (moved.deltaX != 0.0 || moved.deltaY != 0.0) CallOriginal(kMoved, moved);
}

void HandleWheel(NSEvent* event) {
    NativeInput native = MakeNative(event);
    const bool isPrecise = event.hasPreciseScrollingDeltas;
    // As GLFW counts
    native.scrollX = isPrecise ? event.scrollingDeltaX * 0.1 : event.deltaX;
    native.scrollY = isPrecise ? event.scrollingDeltaY * 0.1 : event.deltaY;
    HandleScroll(native, GetScrollSource(event));
}

void HandleEvent(Handler handler, NSEvent* event) {
    switch (handler) {
    case kKeyDown: {
        if (!event.isARepeat) RefreshKeyboardLayout();
        const std::u32string text = GetTypedText(event);
        return HandleKeyPress(FindKey(event.keyCode), event.isARepeat, MakeKeyNative(event, event.keyCode), text);
    }
    case kKeyUp: return HandleKeyRelease(FindKey(event.keyCode), MakeKeyNative(event, event.keyCode));
    case kFlagsChanged: return HandleFlags(event);
    case kLeftDown:
    case kLeftUp:
    case kRightDown:
    case kRightUp:
    case kOtherDown:
    case kOtherUp: return HandleButton(handler, event);
    case kLeftDragged:
    case kRightDragged:
    case kOtherDragged:
    case kMoved: return s_isGrabbed ? HandleGrabbedMove(event) : HandleMouseMove(MakeNative(event));
    case kScroll: return HandleWheel(event);
    case kHandlerCount: return;
    }
}

// Nothing pumps events here, so a timer has to send the key repeats of Toolscreen.
void ScheduleRepeats() {
    static std::uint64_t s_scheduled = 0;
    const std::uint64_t next = key_repeat::GetNextRepeatNs();
    if (next == s_scheduled) return;
    s_scheduled = next;
    if (next == 0) return;
    const auto now = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const std::int64_t wait = std::max<std::int64_t>(static_cast<std::int64_t>(next) - now, 0);
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, wait), dispatch_get_main_queue(), ^{
        if (s_scheduled != next) return; // The key is up, or another one is down.
        s_scheduled = 0;
        RunNoThrowObjC("the key repeat", [] {
            OnEventPumpStart();
            OnEventPumpEnd();
            ScheduleRepeats();
        });
    });
}

template <Handler kHandler> void EventReplacement(id self, SEL command, NSEvent* event) {
    bool isHandled = false;
    // LWJGL 2 calls mouseMoved: itself on the game's thread when it creates the mouse.
    if (event && IsMainThread() && !s_isInOriginal && self == GetLwjgl2View()) {
        @autoreleasepool {
            RunNoThrowObjC("an input of LWJGL 2", [&] {
                OnEventPumpStart();
                isHandled = true;
                HandleEvent(kHandler, event);
                OnEventPumpEnd();
                ScheduleRepeats();
            });
        }
    }
    if (!isHandled) s_originals[kHandler](self, command, event);
}

template <std::size_t... kHandlers> bool ReplaceEventMethods(Class cls, std::index_sequence<kHandlers...>) {
    return (ReplaceMethod<EventMethod>(cls, sel_registerName(kSelectors[kHandlers]), EventReplacement<static_cast<Handler>(kHandlers)>,
                                       s_originals[kHandlers]) &&
            ...);
}

void WatchKeyReleases() {
    // While Cmd is held AppKit keeps the releases of other keys to itself, and they would stay down.
    [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyUp
                                          handler:^NSEvent*(NSEvent* event) {
                                              NSView* const view = GetLwjgl2View();
                                              const bool isOurs = view && view.window == event.window && event.window.firstResponder == view;
                                              if (!isOurs || (event.modifierFlags & NSEventModifierFlagCommand) == 0) return event;
                                              [view keyUp:event];
                                              return nil;
                                          }];
}

void WatchFocus() {
    const auto watch = [](NSNotificationName name, bool focused) {
        [NSNotificationCenter.defaultCenter addObserverForName:name
                                                        object:nil
                                                         queue:nil
                                                    usingBlock:^(NSNotification* notification) {
                                                        const TrackedWindow tracked = GetTrackedWindow();
                                                        if (tracked.library != WindowLibrary::Lwjgl2 ||
                                                            (__bridge void*)notification.object != tracked.window) {
                                                            return;
                                                        }
                                                        RunNoThrowObjC("the focus of LWJGL 2's window", [&] {
                                                            PublishWindowFocus(tracked.libraryWindow, focused);
                                                            HandleFocusChange(focused);
                                                            s_modifiersDown.fill(false);
                                                            OnEventPumpEnd(); // Sends the releases
                                                            ScheduleRepeats();
                                                        });
                                                    }];
    };
    watch(NSWindowDidBecomeKeyNotification, true);
    watch(NSWindowDidResignKeyNotification, false);
}

// --- Cursor ---

void WarpCursor(double x, double y) {
    const WindowMetrics metrics = GetWindowMetrics();
    if (metrics.pointsWidth <= 0.0) return; // LWJGL 2 replaces its window right now.
    const double scale = metrics.PixelsPerPoint();
    CGWarpMouseCursorPosition(CGPointMake(metrics.clientOnScreen.left / scale + x, metrics.clientOnScreen.top / scale + y));
    // Without this the system ignores the mouse for a moment.
    if (!s_isGrabbed) CGAssociateMouseAndMouseCursorPosition(true);
}

void WarpCursorToGameCenter() {
    double x, y;
    if (GetGameCenter(x, y)) WarpCursor(x, y);
}

// With s_grabMutex held. What LWJGL 2 does itself, except that hiding does not add up.
void ApplyGrab(bool grab) {
    if (grab && !s_isGrabbed && AreInputFeaturesReady()) WarpCursorToGameCenter();
    s_isGrabbed = grab;
    CGAssociateMouseAndMouseCursorPosition(!grab);
    if (!grab) {
        CGDisplayShowCursor(kCGDirectMainDisplay);
    } else if (!s_isHidden) {
        CGDisplayHideCursor(kCGDirectMainDisplay);
    }
    s_isHidden = grab;
}

void SetGameGrab(bool grab) {
    GameCursor cursor = GetGameCursor();
    cursor.mode = grab ? GameCursorMode::Grabbed : GameCursorMode::Normal;
    SetGameCursor(cursor);
    g_nativeCursorGrabbed.store(grab, std::memory_order_release);
}

// The parts of jni.h and jvmti.h that this file needs. The build has no JDK. The numbers are in the specifications of JNI and JVM TI
// and never change.
namespace jni {
using Env = void* const*; // JNIEnv is a pointer to the table, and so is JavaVM
using Class = void*;
struct NativeMethod {
    const char* name;
    const char* signature;
    void* function;
};
constexpr int kVersion1_6 = 0x00010006;
constexpr int kToolVersion1_0 = 0x30010000;
enum VmFunction { kGetEnv = 6, kAttachCurrentThreadAsDaemon = 7 };
enum EnvFunction {
    kFindClass = 6, kExceptionClear = 17, kPushLocalFrame = 19, kPopLocalFrame = 20, kGetStaticFieldId = 144,
    kGetStaticBooleanField = 146, kRegisterNatives = 215, kExceptionCheck = 228
};
enum ToolFunction { kDeallocate = 46, kGetClassSignature = 47, kGetLoadedClasses = 77, kDisposeEnvironment = 126 }; // JVM TI counts from 1.

template <typename Result, typename... Arguments> Result Call(Env* env, int function, Arguments... arguments) {
    return reinterpret_cast<Result (*)(Env*, Arguments...)>((*env)[function])(env, arguments...);
}

Env* GetVm() {
    using GetCreatedJavaVmsFn = int (*)(Env** vms, int size, int* count);
    static const auto getVms = reinterpret_cast<GetCreatedJavaVmsFn>(dlsym(RTLD_DEFAULT, "JNI_GetCreatedJavaVMs"));
    Env* vm = nullptr;
    int count = 0;
    return getVms && getVms(&vm, 1, &count) == 0 && count > 0 ? vm : nullptr;
}

Env* GetEnv(Env* vm) {
    void* env = nullptr;
    if (Call<int, void**, int>(vm, kGetEnv, &env, kVersion1_6) != 0 &&
        Call<int, void**, void*>(vm, kAttachCurrentThreadAsDaemon, &env, nullptr) != 0) {
        return nullptr;
    }
    return static_cast<Env*>(env);
}

bool ClearException(Env* env) {
    if (Call<std::uint8_t>(env, kExceptionCheck) == 0) return false;
    Call<void>(env, kExceptionClear);
    return true;
}

// Calls use for each loaded class with this signature. Returns whether there was one.
template <typename Use> bool ForEachLoadedClass(Env* vm, Env* env, std::string_view signature, Use& use) {
    void* tool = nullptr;
    if (Call<int, void**, int>(vm, kGetEnv, &tool, kToolVersion1_0) != 0) return false;
    Env* const tools = static_cast<Env*>(tool);
    bool isFound = false;
    int count = 0;
    Class* classes = nullptr;
    if (Call<int, int*, Class**>(tools, kGetLoadedClasses, &count, &classes) == 0) {
        for (int i = 0; i < count; ++i) {
            char* name = nullptr;
            if (Call<int, Class, char**, char**>(tools, kGetClassSignature, classes[i], &name, nullptr) != 0) continue;
            const bool isWanted = signature == name;
            Call<int, void*>(tools, kDeallocate, name);
            if (!isWanted) continue;
            isFound = true;
            use(env, classes[i]);
        }
        Call<int, void*>(tools, kDeallocate, classes);
    }
    Call<int>(tools, kDisposeEnvironment);
    return isFound;
}

// Calls use with the class that the game uses. FindClass asks the system's class loader, but Fabric loads LWJGL with its own one.
template <typename Use> void UseGameClass(const char* name, Use&& use) {
    Env* const vm = GetVm();
    Env* const env = vm ? GetEnv(vm) : nullptr;
    if (!env) return;
    if (Call<int, int>(env, kPushLocalFrame, 16) != 0) { // AppKit's thread never returns to Java, which would free the references.
        (void)ClearException(env);
        return;
    }
    if (!ForEachLoadedClass(vm, env, "L" + std::string(name) + ";", use)) {
        const Class found = Call<Class, const char*>(env, kFindClass, name);
        if (!ClearException(env) && found) use(env, found);
    }
    Call<void*, void*>(env, kPopLocalFrame, nullptr);
}
} // namespace jni

// MacOSXNativeMouse.nGrabMouse and nSetCursorPosition. Java calls both on the game's thread.
void GrabMouseReplacement(jni::Env*, jni::Class, std::uint8_t grab) {
    RunNoThrow("the grab of the mouse", [&] {
        const std::lock_guard<std::mutex> lock(s_grabMutex);
        SetGameGrab(grab != 0);
        if (g_showGui.load(std::memory_order_acquire)) { // RestoreLwjgl2CursorAfterGui applies it.
            UpdateGuiCursorRestoreState(grab == 0);
        } else {
            ApplyGrab(grab != 0);
        }
    });
}

void SetCursorPositionReplacement(jni::Env*, void*, void*, std::int32_t x, std::int32_t y) {
    RunNoThrow("placing the mouse", [&] {
        const std::lock_guard<std::mutex> lock(s_grabMutex);
        double pointX = x / s_gameUnitsPerPointX;
        double pointY = GetToldSize().windowHeight - (y + 1.0) / s_gameUnitsPerPointY; // LWJGL 2 counts from the bottom.
        GameCursor cursor = GetGameCursor();
        cursor.x = pointX;
        cursor.y = pointY;
        SetGameCursor(cursor);
        if (g_showGui.load(std::memory_order_acquire)) return;
        MapGameUnitsToWindowPoint(pointX, pointY);
        WarpCursor(pointX, pointY);
    });
}

void ReplaceMouseFunctions() {
    bool isReplaced = false;
    jni::UseGameClass("org/lwjgl/opengl/MacOSXNativeMouse", [&](jni::Env* env, jni::Class mouse) {
        const jni::NativeMethod methods[] = {
            { "nGrabMouse", "(Z)V", reinterpret_cast<void*>(&GrabMouseReplacement) },
            { "nSetCursorPosition", "(Ljava/nio/ByteBuffer;II)V", reinterpret_cast<void*>(&SetCursorPositionReplacement) },
        };
        const int result = jni::Call<int, jni::Class, const jni::NativeMethod*, int>(env, jni::kRegisterNatives, mouse, methods,
                                                                                    static_cast<int>(std::size(methods)));
        isReplaced |= !jni::ClearException(env) && result == 0;
    });
    if (!isReplaced) Log("[INPUT] ERROR: LWJGL 2's mouse was not found. The cursor will not show in the settings during the game.");
}

// The field and not the method: that one waits for a lock which the game can hold while it waits for the main thread.
bool IsMouseGrabbedInJava() {
    bool isKnown = false, isGrabbed = false;
    jni::UseGameClass("org/lwjgl/input/Mouse", [&](jni::Env* env, jni::Class mouse) {
        void* const field = jni::Call<void*, jni::Class, const char*, const char*>(env, jni::kGetStaticFieldId, mouse, "isGrabbed", "Z");
        if (jni::ClearException(env) || !field) return;
        isKnown = true;
        isGrabbed |= jni::Call<std::uint8_t, jni::Class, void*>(env, jni::kGetStaticBooleanField, mouse, field) != 0;
    });
    return isKnown ? isGrabbed : s_isGrabbed.load();
}

void ReadGameUnits() {
    int width = 0, height = 0;
    const WindowMetrics metrics = GetWindowMetrics();
    const bool isFixed = GetLwjgl2FixedSize(width, height) && metrics.pointsWidth > 0.0 && metrics.pointsHeight > 0.0;
    s_gameUnitsPerPointX = isFixed ? width / metrics.pointsWidth : 1.0;
    s_gameUnitsPerPointY = isFixed ? height / metrics.pointsHeight : 1.0;
}

// The view got the presses of these while it was unknown. Without this their releases would not reach the game.
void AdoptHeldInput() {
    constexpr auto kSource = kCGEventSourceStateCombinedSessionState;
    for (const KeyEntry& entry : GetKeyTable()) {
        const int macKeyCode = s_output.GetLibraryKey(entry) - 1;
        if (macKeyCode < 0 || macKeyCode == kCapsLockKeyCode || !CGEventSourceKeyState(kSource, static_cast<CGKeyCode>(macKeyCode))) continue;
        SetGameKey(macKeyCode + 1, true);
        SetPlayerKey(GetKeyOf(entry), true);
        for (std::size_t i = 0; i < std::size(kModifiers); ++i) {
            if (kModifiers[i].macKeyCode == macKeyCode) s_modifiersDown[i] = true;
        }
    }
    constexpr std::pair<CGMouseButton, KeyCode> kButtons[] = { { kCGMouseButtonLeft, Key::MouseLeft }, { kCGMouseButtonRight, Key::MouseRight } };
    for (const auto& [button, key] : kButtons) {
        if (!CGEventSourceButtonState(kSource, button)) continue;
        SetGameMouseButton(key, true);
        SetPlayerKey(key, true);
    }
}

} // namespace

void InstallLwjgl2Input(const TrackedWindow&) {
    static bool isInstalled = false;
    if (std::exchange(isInstalled, true)) return;
    NSView* const view = GetLwjgl2View();
    if (!view || !ReplaceEventMethods(objc_getClass("MacOSXOpenGLView"), std::make_index_sequence<kHandlerCount>())) {
        Log("[INPUT] ERROR: LWJGL 2's view lacks an event method. Some keys or buttons do not reach Toolscreen.");
    }
    WatchKeyReleases();
    WatchFocus();
    ReplaceMouseFunctions();
    RefreshKeyboardLayout();
}

void TrackLwjgl2Input(const TrackedWindow&) {
    SetGameOutput(&s_output);
    s_modifiersDown.fill(false);
    s_isLeftClickRight = false;
    s_restX = s_restY = 0.0;
    ReadGameUnits();
    if (GetWindowMetrics().focused) AdoptHeldInput();
    const std::lock_guard<std::mutex> lock(s_grabMutex);
    const bool isGrabbed = IsMouseGrabbedInJava();
    SetGameGrab(isGrabbed);
    if (!g_showGui.load(std::memory_order_acquire)) s_isGrabbed = s_isHidden = isGrabbed;
}

void ShowLwjgl2CursorForGui() {
    const std::lock_guard<std::mutex> lock(s_grabMutex);
    s_wasGrabbedBeforeGui = s_isGrabbed;
    if (s_isGrabbed) ApplyGrab(false);
}

void RestoreLwjgl2CursorAfterGui() {
    const std::lock_guard<std::mutex> lock(s_grabMutex);
    const bool grab = GetGameCursor().mode == GameCursorMode::Grabbed;
    const bool wasGrabbed = std::exchange(s_wasGrabbedBeforeGui, false);
    s_dropsNextMove = grab;
    if (grab || wasGrabbed) ApplyGrab(grab);
    if (!grab && wasGrabbed) WarpCursorToGameCenter(); // The game opened a screen meanwhile and expects the cursor there.
}

} // namespace platform::macos
