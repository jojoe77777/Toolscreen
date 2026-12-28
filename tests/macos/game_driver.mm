// Sends real key presses and mouse events for scripts/macos/check_game.py, and finds the window of a game.
// The program that runs it needs the Accessibility permission.
#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

constexpr useconds_t kHoldTime = 80'000; // Longer than a frame, so that the game sees the key as held

void Post(CGEventRef event) {
    CGEventPost(kCGHIDEventTap, event);
    CFRelease(event);
}

struct Modifier {
    const char* name;
    CGKeyCode keyCode;
    CGEventFlags flag;
};
constexpr Modifier kModifiers[] = {
    { "command", 55, kCGEventFlagMaskCommand },
    { "control", 59, kCGEventFlagMaskControl },
};

void PostKey(CGKeyCode keyCode, bool down, CGEventFlags flags) {
    const CGEventRef event = CGEventCreateKeyboardEvent(nullptr, keyCode, down);
    CGEventSetFlags(event, flags);
    Post(event);
    usleep(kHoldTime);
}

int PressKey(CGKeyCode keyCode, const std::vector<std::string>& modifierNames) {
    CGEventFlags flags = 0;
    std::vector<Modifier> held;
    for (const std::string& name : modifierNames) {
        for (const Modifier& modifier : kModifiers) {
            if (name != modifier.name) continue;
            flags |= modifier.flag;
            held.push_back(modifier);
            PostKey(modifier.keyCode, true, flags);
        }
    }
    PostKey(keyCode, true, flags);
    PostKey(keyCode, false, flags);
    for (auto modifier = held.rbegin(); modifier != held.rend(); ++modifier) {
        flags &= ~modifier->flag;
        PostKey(modifier->keyCode, false, flags);
    }
    return held.size() == modifierNames.size() ? 0 : 1;
}

CGPoint GetPointer() {
    const CGEventRef event = CGEventCreate(nullptr);
    const CGPoint position = CGEventGetLocation(event);
    CFRelease(event);
    return position;
}

int Click(CGPoint position) {
    for (const CGEventType type : { kCGEventMouseMoved, kCGEventLeftMouseDown, kCGEventLeftMouseUp }) {
        Post(CGEventCreateMouseEvent(nullptr, type, position, kCGMouseButtonLeft));
        usleep(kHoldTime);
    }
    return 0;
}

// As a real mouse, which reports how far it moved. A game that hides the cursor reads only that.
int Move(int x, int y) {
    constexpr int kSteps = 20;
    for (int step = 0; step < kSteps; ++step) {
        CGPoint position = GetPointer();
        position.x += x / kSteps;
        position.y += y / kSteps;
        const CGEventRef event = CGEventCreateMouseEvent(nullptr, kCGEventMouseMoved, position, kCGMouseButtonLeft);
        CGEventSetIntegerValueField(event, kCGMouseEventDeltaX, x / kSteps);
        CGEventSetIntegerValueField(event, kCGMouseEventDeltaY, y / kSteps);
        Post(event);
        usleep(16'000);
    }
    return 0;
}

// "<window number> <x> <y> <width> <height>" in points, for the largest window of the process
int PrintWindow(pid_t process) {
    NSArray* const windows =
        CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID));
    CGRect largest = CGRectZero;
    int number = 0;
    for (NSDictionary* window in windows) {
        if ([window[(__bridge NSString*)kCGWindowOwnerPID] intValue] != process || [window[(__bridge NSString*)kCGWindowLayer] intValue] != 0) continue;
        CGRect bounds;
        if (!CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)window[(__bridge NSString*)kCGWindowBounds], &bounds)) continue;
        if (bounds.size.width * bounds.size.height <= largest.size.width * largest.size.height) continue;
        largest = bounds;
        number = [window[(__bridge NSString*)kCGWindowNumber] intValue];
    }
    if (number == 0) return 1;
    std::printf("%d %.0f %.0f %.0f %.0f\n", number, largest.origin.x, largest.origin.y, largest.size.width, largest.size.height);
    return 0;
}

int PrintStatus() {
    const CGRect display = CGDisplayBounds(CGMainDisplayID());
    std::printf("Display: %.0fx%.0f points. Accessibility: %s. Screen Recording: %s. In front: %s.\n", display.size.width, display.size.height,
                AXIsProcessTrusted() ? "yes" : "no", CGPreflightScreenCaptureAccess() ? "yes" : "no",
                NSWorkspace.sharedWorkspace.frontmostApplication.localizedName.UTF8String ?: "nothing");
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    @autoreleasepool {
        const std::string command = argc > 1 ? argv[1] : "";
        const auto number = [&](int index) { return std::atoi(argv[index]); };
        if (command == "status") return PrintStatus();
        if (command == "window" && argc == 3) return PrintWindow(number(2));
        if (command == "key" && argc >= 3) return PressKey(static_cast<CGKeyCode>(number(2)), { argv + 3, argv + argc });
        if (command == "click" && argc == 4) return Click(CGPointMake(number(2), number(3)));
        if (command == "move" && argc == 4) return Move(number(2), number(3));
        std::fprintf(stderr, "Usage: toolscreen_game_driver status | window <pid> | key <key code> [command|control]... | click <x> <y> | move <x> <y>\n");
        return 64;
    }
}
