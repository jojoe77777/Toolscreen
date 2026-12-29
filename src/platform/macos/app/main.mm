// Toolscreen.app installs Toolscreen into the instance whose folder it is in, and keeps it up to date.
//   Toolscreen                        the installer
//   Toolscreen --instance <folder>    the installer, for the .jar in that folder
//   Toolscreen --before-launch        toolscreen-wrapper runs this before the game. It shows nothing unless there is an update.
//   Toolscreen --modrinth ...         see modrinth.h
#import <AppKit/AppKit.h>

#include "dialogs.h"
#include "install_script.h"
#include "installer.h"
#include "modrinth.h"
#include "updater.h"

#include <cstdio>
#include <unistd.h>

using namespace installer;

namespace {

constexpr NSTimeInterval kLaunchTimeoutSeconds = 4.0;
// The game waits for this program, so it must end even when something in it hangs.
constexpr unsigned kLaunchLimitSeconds = 10;

void Say(NSString* text) { std::fprintf(stderr, "[Toolscreen] %s\n", text.UTF8String); }

void PrepareWindows() {
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    // macOS looks for the icon only when a dialog needs it, which can be too late.
    NSString* const path = [NSBundle.mainBundle pathForResource:@"AppIcon" ofType:@"icns"];
    if (NSImage* const icon = path ? [[NSImage alloc] initWithContentsOfFile:path] : nil) { NSApp.applicationIconImage = icon; }
    [NSApp finishLaunching];
    [NSApp activateIgnoringOtherApps:YES];
}

// Returns what went wrong, or nil.
NSString* InstallUpdateWithProgress(const Release& release) {
    ToolscreenDialog* const dialog = [[ToolscreenDialog alloc] initWithDialog:{ .icon = Icon::Download,
                                                                                .heading = [@"Downloading Toolscreen " stringByAppendingString:release.version],
                                                                                .blocks = { { .kind = Block::Kind::Progress } },
                                                                                .floats = true }];
    __block NSString* problem = nil;
    const Release copy = release;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSString* const result = InstallUpdate(copy, ^(int64_t bytes, int64_t total) {
            dispatch_async(dispatch_get_main_queue(), ^{ [dialog setDownloaded:bytes of:total]; });
        });
        dispatch_async(dispatch_get_main_queue(), ^{
            problem = result;
            [NSApp stopModal];
        });
    });
    [dialog run];
    return problem;
}

int UpdateBeforeLaunch() {
    alarm(kLaunchLimitSeconds);
    NSString* const version = GetAppVersion();
    const UpdateSearch search = FindUpdate(version, kLaunchTimeoutSeconds);
    alarm(0); // From here on, the player decides
    if (search.error.length > 0) { Say([@"Could not look for updates: " stringByAppendingString:search.error]); }
    if (!search.found) { return 0; }

    PrepareWindows();
    const NSInteger answer =
        ShowDialog({ .icon = Icon::Download,
                     .heading = [NSString stringWithFormat:@"Toolscreen %@ is available", search.release.version],
                     .blocks = { { .text = [NSString stringWithFormat:@"You have %@. The game starts after the update.", version] } },
                     .buttons = { { @"Not now", ButtonStyle::Normal }, { @"Update" } },
                     .defaultButton = 1,
                     .link = @"Release notes",
                     .page = [NSURL URLWithString:@"https://github.com/jojoe77777/Toolscreen/releases/latest"],
                     .floats = true });
    if (answer != 1) {
        Say([NSString stringWithFormat:@"Version %@ is available, but you chose to stay on %@.", search.release.version, version]);
        return 0;
    }
    if (NSString* const problem = InstallUpdateWithProgress(search.release)) {
        Say([@"The update did not work: " stringByAppendingString:problem]);
        NSString* const reason = [problem hasSuffix:@"."] ? problem : [problem stringByAppendingString:@"."];
        ShowDialog({ .icon = Icon::Failed,
                     .heading = @"The update did not work",
                     .blocks = { { .text = [NSString stringWithFormat:@"%@ The game starts with version %@.", reason, version] } },
                     .buttons = { { @"OK" } },
                     .floats = true });
        return 0;
    }
    Say([@"Updated to " stringByAppendingString:search.release.version]);
    return 0;
}

} // namespace

int main() {
    @autoreleasepool {
        NSArray<NSString*>* const arguments = NSProcessInfo.processInfo.arguments;
        NSString* const command = arguments.count > 1 ? arguments[1] : @"";
        if ([command isEqualToString:@"--before-launch"]) { return UpdateBeforeLaunch(); }
        if ([command isEqualToString:@"--modrinth"]) { return RunModrinthCommand([arguments subarrayWithRange:NSMakeRange(2, arguments.count - 2)]); }
        PrepareWindows();
        return InstallInto([command isEqualToString:@"--instance"] && arguments.count > 2 ? arguments[2] : GetAppFolder());
    }
}
