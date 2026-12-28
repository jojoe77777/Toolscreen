// Sends real key presses and mouse events for scripts/macos/check_game.py, and finds the window of a game. For check_app.py it reads
// the texts of a program and presses its buttons by name.
// The program that runs it needs the Accessibility permission.
#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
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
        // Normal windows, and dialogs that stay in front
        const int layer = [window[(__bridge NSString*)kCGWindowLayer] intValue];
        if ([window[(__bridge NSString*)kCGWindowOwnerPID] intValue] != process || layer < 0 || layer > kCGModalPanelWindowLevel) continue;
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

// The process of each normal window, from front to back
int PrintOrder() {
    NSArray* const windows =
        CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID));
    for (NSDictionary* window in windows) {
        if ([window[(__bridge NSString*)kCGWindowLayer] intValue] == 0) std::printf("%d\n", [window[(__bridge NSString*)kCGWindowOwnerPID] intValue]);
    }
    return 0;
}

int PrintStatus() {
    const CGRect display = CGDisplayBounds(CGMainDisplayID());
    std::printf("Display: %.0fx%.0f points. Accessibility: %s. Screen Recording: %s. In front: %s.\n", display.size.width, display.size.height,
                AXIsProcessTrusted() ? "yes" : "no", CGPreflightScreenCaptureAccess() ? "yes" : "no",
                NSWorkspace.sharedWorkspace.frontmostApplication.localizedName.UTF8String ?: "nothing");
    return 0;
}

// --- Other programs through their accessibility information ---

NSString* GetText(AXUIElementRef element, CFStringRef attribute) {
    CFTypeRef value = nullptr;
    if (AXUIElementCopyAttributeValue(element, attribute, &value) != kAXErrorSuccess || !value) return @"";
    const id object = CFBridgingRelease(value);
    return [object isKindOfClass:NSString.class] ? object : @"";
}

NSArray* GetElements(AXUIElementRef element, CFStringRef attribute) {
    CFTypeRef value = nullptr;
    if (AXUIElementCopyAttributeValue(element, attribute, &value) != kAXErrorSuccess || !value) return @[];
    const id object = CFBridgingRelease(value);
    return [object isKindOfClass:NSArray.class] ? object : @[];
}

// Calls visit for each element, until it returns true.
bool VisitElements(AXUIElementRef element, int depth, const std::function<bool(AXUIElementRef)>& visit) {
    if (visit(element)) return true;
    if (depth == 0) return false;
    for (id child in GetElements(element, kAXChildrenAttribute)) {
        if (VisitElements((__bridge AXUIElementRef)child, depth - 1, visit)) return true;
    }
    return false;
}

bool VisitWindows(pid_t process, const std::function<bool(AXUIElementRef)>& visit) {
    const AXUIElementRef application = AXUIElementCreateApplication(process);
    bool found = false;
    for (id window in GetElements(application, kAXWindowsAttribute)) { found = found || VisitElements((__bridge AXUIElementRef)window, 12, visit); }
    CFRelease(application);
    return found;
}

// One line for each text, button and checkbox. "[x]" is a checkbox that is on, and "-" a button that is off.
int PrintTexts(pid_t process) {
    const AXUIElementRef application = AXUIElementCreateApplication(process);
    CFTypeRef windows = nullptr;
    if (const AXError problem = AXUIElementCopyAttributeValue(application, kAXWindowsAttribute, &windows); problem != kAXErrorSuccess) {
        std::printf("(error %d instead of windows)\n", static_cast<int>(problem));
    }
    if (windows) CFRelease(windows);
    CFRelease(application);
    VisitWindows(process, [](AXUIElementRef element) {
        NSString* const role = GetText(element, kAXRoleAttribute);
        CFTypeRef value = nullptr;
        AXUIElementCopyAttributeValue(element, kAXValueAttribute, &value);
        const id state = CFBridgingRelease(value);
        CFTypeRef enabledValue = nullptr;
        AXUIElementCopyAttributeValue(element, kAXEnabledAttribute, &enabledValue);
        const char* const enabled = [CFBridgingRelease(enabledValue) boolValue] ? "" : " -";
        if ([role isEqualToString:(__bridge NSString*)kAXStaticTextRole] && [state isKindOfClass:NSString.class]) {
            std::printf("%s\n", [state UTF8String]);
        } else if ([role isEqualToString:(__bridge NSString*)kAXButtonRole]) {
            std::printf("<%s>%s\n", GetText(element, kAXTitleAttribute).UTF8String, enabled);
        } else if ([role isEqualToString:(__bridge NSString*)kAXCheckBoxRole]) {
            std::printf("[%s] %s%s\n", [state isKindOfClass:NSNumber.class] && [state intValue] ? "x" : " ", GetText(element, kAXTitleAttribute).UTF8String, enabled);
        }
        return false;
    });
    return 0;
}

int PressButton(pid_t process, NSString* title) {
    return VisitWindows(process, [&](AXUIElementRef element) {
        if (![GetText(element, kAXTitleAttribute) isEqualToString:title]) return false;
        const AXError result = AXUIElementPerformAction(element, kAXPressAction);
        return result == kAXErrorSuccess || result == kAXErrorCannotComplete; // The second when the button opens a dialog
    }) ? 0 : 1;
}

// --- A window for a window overlay, which writes down what it gets ---

void WriteLine(NSString* text) {
    std::printf("%s\n", text.UTF8String);
    std::fflush(stdout);
}

} // namespace

// Red and blue halves. A click turns the left one yellow, "r" makes the window larger and "m" puts it into the Dock.
@interface ToolscreenPanelView : NSView
@end

@implementation ToolscreenPanelView {
    BOOL _clicked;
}
- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstResponder { return YES; }
- (void)drawRect:(NSRect)area {
    NSRect left, right;
    NSDivideRect(self.bounds, &left, &right, self.bounds.size.width / 2, NSMinXEdge);
    [(_clicked ? [NSColor colorWithSRGBRed:0.95 green:0.8 blue:0.1 alpha:1] : [NSColor colorWithSRGBRed:0.9 green:0.2 blue:0.2 alpha:1]) setFill];
    NSRectFill(left);
    [[NSColor colorWithSRGBRed:0.2 green:0.2 blue:0.9 alpha:1] setFill];
    NSRectFill(right);
}
- (void)write:(NSString*)what event:(NSEvent*)event {
    const NSPoint point = [self convertPoint:event.locationInWindow fromView:nil];
    WriteLine([NSString stringWithFormat:@"%@ %.0f %.0f", what, point.x, point.y]);
}
- (void)mouseDown:(NSEvent*)event {
    _clicked = YES;
    self.needsDisplay = YES;
    [self write:@"down" event:event];
}
- (void)mouseUp:(NSEvent*)event { [self write:@"up" event:event]; }
- (void)rightMouseDown:(NSEvent*)event { [self write:@"right" event:event]; }
- (void)keyDown:(NSEvent*)event {
    WriteLine([@"key " stringByAppendingString:event.characters]);
    if ([event.characters isEqualToString:@"r"]) [self.window setContentSize:NSMakeSize(400, 250)];
    if ([event.characters isEqualToString:@"m"]) [self.window miniaturize:nil];
}
@end

namespace {

int ShowPanel(NSString* title) {
    [NSApplication sharedApplication];
    NSApp.activationPolicy = NSApplicationActivationPolicyRegular;
    NSWindow* const window = [[NSWindow alloc] initWithContentRect:NSMakeRect(30, 60, 300, 200)
                                                         styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskMiniaturizable
                                                           backing:NSBackingStoreBuffered
                                                             defer:NO];
    window.title = title;
    window.contentView = [[ToolscreenPanelView alloc] init];
    [window makeFirstResponder:window.contentView];
    for (NSNotificationName name in @[ NSApplicationDidBecomeActiveNotification, NSApplicationDidResignActiveNotification ]) {
        [NSNotificationCenter.defaultCenter addObserverForName:name object:nil queue:nil usingBlock:^(NSNotification* change) {
            WriteLine([change.name isEqualToString:NSApplicationDidBecomeActiveNotification] ? @"active" : @"inactive");
        }];
    }
    [window orderFrontRegardless];
    WriteLine([NSString stringWithFormat:@"window %ld", static_cast<long>(window.windowNumber)]);
    [NSApp run];
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    @autoreleasepool {
        const std::string command = argc > 1 ? argv[1] : "";
        const auto number = [&](int index) { return std::atoi(argv[index]); };
        if (command == "status") return PrintStatus();
        if (command == "order") return PrintOrder();
        if (command == "window" && argc == 3) return PrintWindow(number(2));
        if (command == "key" && argc >= 3) return PressKey(static_cast<CGKeyCode>(number(2)), { argv + 3, argv + argc });
        if (command == "click" && argc == 4) return Click(CGPointMake(number(2), number(3)));
        if (command == "move" && argc == 4) return Move(number(2), number(3));
        if (command == "texts" && argc == 3) return PrintTexts(number(2));
        if (command == "panel" && argc == 3) return ShowPanel(@(argv[2]));
        if (command == "press" && argc == 4) return PressButton(number(2), @(argv[3]));
        std::fprintf(stderr, "Usage: toolscreen_game_driver status | order | window <pid> | texts <pid> | press <pid> <title> | key <key code> [command|control]... | click <x> <y> | move <x> <y> | panel <title>\n");
        return 64;
    }
}
