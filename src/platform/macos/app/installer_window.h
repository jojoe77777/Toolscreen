#pragma once

#import <AppKit/AppKit.h>

#include "updater.h"

// The window of the app: the instances, and the buttons for all the rest.
@interface ToolscreenInstallerWindow : NSWindowController <NSTableViewDataSource, NSTableViewDelegate, NSWindowDelegate>
// While the script changes instances. The app must not quit then.
@property(readonly) BOOL isChanging;
@end

namespace installer {

// Shows a small window with a bar while the update is installed. Returns what went wrong, or nil. Main thread.
NSString* InstallUpdateWithProgress(const Release& release);

void ShowError(NSString* title, NSString* text);

} // namespace installer
