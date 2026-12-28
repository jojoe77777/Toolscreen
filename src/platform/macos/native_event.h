#pragma once

#import <AppKit/AppKit.h>

#include "platform/macos/input_dispatch.h"

// For the Objective-C++ files of the input. The libraries call Toolscreen while AppKit handles the event.
namespace platform::macos {

inline ScrollSource GetScrollSource(NSEvent* event) {
    if (event == nil || event.type != NSEventTypeScrollWheel) return {};
    return { .isPrecise = event.hasPreciseScrollingDeltas != NO,
             .isMomentum = event.momentumPhase != NSEventPhaseNone,
             .begins = (event.phase & NSEventPhaseBegan) != 0,
             .turnedByShift = !event.hasPreciseScrollingDeltas && event.deltaY == 0.0 && (event.modifierFlags & NSEventModifierFlagShift) != 0
                                  ? event.deltaX
                                  : 0.0 };
}

// GLFW and SDL call the first repeat after a change of the focus a press.
inline bool IsSystemRepeat() {
    NSEvent* const event = NSApp.currentEvent;
    return event.type == NSEventTypeKeyDown && event.isARepeat;
}

// In points from the top left corner of the game's view. inWindow is in the coordinates of its window. cursor.mm has it.
bool GetPointInGame(platform::WindowHandle window, NSPoint inWindow, NSPoint& position, bool& isInside);

} // namespace platform::macos
