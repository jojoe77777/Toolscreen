// Toolscreen.app installs Toolscreen into the launchers and keeps it up to date.
//   Toolscreen                   the window
//   Toolscreen --before-launch   toolscreen-wrapper runs this before the game. It shows nothing unless there is an update.
#import <AppKit/AppKit.h>

#include "install_script.h"
#include "installer_window.h"
#include "updater.h"

#include <cstdio>
#include <cstring>
#include <unistd.h>

using namespace installer;

@interface ToolscreenAppDelegate : NSObject <NSApplicationDelegate>
@end

@implementation ToolscreenAppDelegate {
    ToolscreenInstallerWindow* _installer;
}

- (void)applicationDidFinishLaunching:(NSNotification*)notification {
    _installer = [[ToolscreenInstallerWindow alloc] init];
    [_installer showWindow:nil];
    [NSApp activateIgnoringOtherApps:YES];
}

- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)application {
    return _installer.isChanging ? NSTerminateCancel : NSTerminateNow;
}

- (BOOL)applicationSupportsSecureRestorableState:(NSApplication*)application { return YES; }

@end

namespace {

constexpr NSTimeInterval kLaunchTimeoutSeconds = 4.0;
// The game waits for this program, so it must end even when something in it hangs.
constexpr unsigned kLaunchLimitSeconds = 10;

// Quit, Close, and the shortcuts for text in the file dialog
NSMenu* MakeMenu() {
    NSMenu* const bar = [[NSMenu alloc] init];
    const auto add = [&](NSString* title) {
        NSMenuItem* const item = [bar addItemWithTitle:title action:nil keyEquivalent:@""];
        item.submenu = [[NSMenu alloc] initWithTitle:title];
        return item.submenu;
    };
    [add(@"Toolscreen") addItemWithTitle:@"Quit Toolscreen" action:@selector(terminate:) keyEquivalent:@"q"];
    NSMenu* const edit = add(@"Edit");
    [edit addItemWithTitle:@"Cut" action:@selector(cut:) keyEquivalent:@"x"];
    [edit addItemWithTitle:@"Copy" action:@selector(copy:) keyEquivalent:@"c"];
    [edit addItemWithTitle:@"Paste" action:@selector(paste:) keyEquivalent:@"v"];
    [edit addItemWithTitle:@"Select All" action:@selector(selectAll:) keyEquivalent:@"a"];
    [add(@"Window") addItemWithTitle:@"Close" action:@selector(performClose:) keyEquivalent:@"w"];
    return bar;
}

void Say(NSString* text) { std::fprintf(stderr, "[Toolscreen] %s\n", text.UTF8String); }

// macOS looks for the icon only when a dialog needs it. That is too late before a launch, and after the app has deleted itself.
void LoadIcon() {
    NSString* const path = [NSBundle.mainBundle pathForResource:@"AppIcon" ofType:@"icns"];
    if (NSImage* const icon = path ? [[NSImage alloc] initWithContentsOfFile:path] : nil) { NSApp.applicationIconImage = icon; }
}

int UpdateBeforeLaunch() {
    alarm(kLaunchLimitSeconds);
    NSString* const version = GetAppVersion();
    const UpdateSearch search = FindUpdate(version, kLaunchTimeoutSeconds);
    alarm(0); // From here on, the player decides
    if (search.error.length > 0) { Say([@"Could not look for updates: " stringByAppendingString:search.error]); }
    if (!search.found) { return 0; }

    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    LoadIcon();
    [NSApp finishLaunching];
    [NSApp activateIgnoringOtherApps:YES];
    NSAlert* const alert = [[NSAlert alloc] init];
    alert.messageText = [NSString stringWithFormat:@"Toolscreen %@ is available", search.release.version];
    alert.informativeText = [NSString stringWithFormat:@"You have version %@. The game starts right after your answer.", version];
    [alert addButtonWithTitle:@"Update Now"];
    [alert addButtonWithTitle:@"Not Now"];
    alert.window.level = NSFloatingWindowLevel; // The launcher can keep the focus
    if ([alert runModal] != NSAlertFirstButtonReturn) {
        Say([NSString stringWithFormat:@"Version %@ is available, but you chose to stay on %@.", search.release.version, version]);
        return 0;
    }
    if (NSString* const problem = InstallUpdateWithProgress(search.release)) {
        Say([@"The update did not work: " stringByAppendingString:problem]);
        ShowError(@"The update did not work", [NSString stringWithFormat:@"%@\n\nThe game starts with version %@.", problem, version]);
        return 0;
    }
    Say([@"Updated to " stringByAppendingString:search.release.version]);
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    @autoreleasepool {
        if (argc > 1 && std::strcmp(argv[1], "--before-launch") == 0) { return UpdateBeforeLaunch(); }
        NSApplication* const application = [NSApplication sharedApplication];
        LoadIcon();
        static ToolscreenAppDelegate* const s_delegate = [[ToolscreenAppDelegate alloc] init];
        application.delegate = s_delegate;
        application.mainMenu = MakeMenu();
        [application setActivationPolicy:NSApplicationActivationPolicyRegular];
        [application run];
    }
    return 0;
}
