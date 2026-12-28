#include "installer.h"

#include "dialogs.h"
#include "install_script.h"
#include "launchers.h"

#include <Security/Security.h>
#include <dlfcn.h>

namespace installer {
namespace {

constexpr int kLauncherIsOpen = 75; // From install.sh

struct Instance {
    NSString* kind = @""; // Empty when the folder belongs to none
    NSString* folder = @"";

    // The others have to be closed by the player: they are Java programs, or can have unsaved work.
    bool ClosesItsLauncher() const { return [kind isEqualToString:@"cfg"]; }
};

NSString* GetLauncherName(NSString* kind) { return [kind isEqualToString:@"mcsr"] ? @"MCSR Launcher" : @"ATLauncher"; }

// Asks until the launcher is closed. False: the player gave up.
bool AskToClose(NSString* launcher, NSString* action) {
    return ShowDialog({ .title = [launcher stringByAppendingString:@" Running"],
                        .heading = [launcher stringByAppendingString:@" Is Running"],
                        .mood = Mood::Warning,
                        .lines = { [launcher stringByAppendingString:@" must be closed before this instance config can be edited."],
                                   [NSString stringWithFormat:@"Close %@, then click <b>%@</b>.", launcher, action] },
                        .buttons = @[ action, @"Cancel" ] }) == 0;
}

// Returns what went wrong, or nil. note gets what the player should know.
NSString* ChangeInstance(const Instance& instance, NSArray<NSString*>* arguments, NSString* action, NSString** note = nullptr) {
    if (instance.ClosesItsLauncher()) {
        if (NSString* const problem = CloseLaunchers()) { return problem; }
    }
    while (true) {
        const Result result = RunInstallScript(arguments);
        if (result.ok) {
            for (NSString* line in [result.output componentsSeparatedByString:@"\n"]) {
                if (note && [line hasPrefix:@"Note: "]) { *note = line; }
            }
            return nil;
        }
        if (result.status != kLauncherIsOpen || instance.ClosesItsLauncher()) { return result.error; }
        if (!AskToClose(GetLauncherName(instance.kind), action)) {
            return [action isEqualToString:@"Install"] ? @"Installation cancelled by user." : @"Uninstall cancelled by user.";
        }
    }
}

void ShowInstalled(const Instance& instance, NSString* hint) {
    NSString* const warning = @"The macOS version is experimental. It is not cleared for speedrun.com or MCSR Ranked, so do not use it in runs.";
    ToolscreenDialog* const dialog = [[ToolscreenDialog alloc]
        initWithDialog:{ .title = MakeTitle(@"Installed"),
                         .heading = @"Installed Successfully!",
                         .mood = Mood::Success,
                         .lines = { @"Toolscreen has been configured for this instance.",
                                    [NSString stringWithFormat:@"Instance: <b>%@</b>", instance.folder.lastPathComponent],
                                    [@"Path: " stringByAppendingString:instance.folder],
                                    @"You can now launch Minecraft from your launcher." },
                         .smallPrint = hint ? [NSString stringWithFormat:@"%@\n\n%@", hint, warning] : warning }];
    __weak ToolscreenDialog* const weakDialog = dialog;
    [dialog addHeadingButton:@"Uninstall"
                      action:^(NSButton* button) {
                          NSString* const note = instance.ClosesItsLauncher()
                                                     ? @"If Prism Launcher or MultiMC is open, it is closed now and reopened when you close the installer."
                                                     : nil;
                          const NSInteger answer = ShowDialog({ .title = @"Confirm Uninstall",
                                                                .heading = @"Are you sure you want to undo the installation?",
                                                                .mood = Mood::Warning,
                                                                .lines = { @"This will remove the launcher integration." },
                                                                .smallPrint = note,
                                                                .buttons = @[ @"Yes", @"No" ],
                                                                .defaultButton = 1 });
                          if (answer != 0) { return; }
                          button.enabled = NO;
                          if (NSString* const problem = ChangeInstance(instance, @[ @"--remove", instance.folder ], @"Uninstall")) {
                              button.enabled = YES;
                              ShowDialog({ .title = @"Error", .heading = @"Failed", .mood = Mood::Failure, .lines = { problem } });
                              return;
                          }
                          button.title = @"Uninstalled";
                          [weakDialog setHeading:@"Uninstalled!" mood:Mood::Plain];
                      }];
    [dialog run];
}

void ShowSetupRequired(bool isJar) {
    NSString* const file = isJar ? @"JAR file" : @"app";
    ShowDialog({ .title = MakeTitle(@"Setup Required"),
                 .heading = @"Setup Required",
                 .mood = Mood::Warning,
                 .lines = { @"To install Toolscreen, follow these steps:",
                            @"1. Open your instance folder:\n"
                            @"     <b>Prism:</b> Right-click instance → Folder\n"
                            @"     <b>MultiMC:</b> Right-click instance → Instance Folder\n"
                            @"     <b>Modrinth App:</b> Click the ⋮ button on the instance → Open folder\n"
                            @"     <b>ATLauncher:</b> Right-click instance → Open Folder\n"
                            @"     <b>MCSR Launcher:</b> Open the folder of the instance\n"
                            @"     <b>Other launchers:</b> Not currently supported",
                            [NSString stringWithFormat:@"2. Drop this %@ into that folder.", file],
                            [NSString stringWithFormat:@"3. Double-click the %@ in that folder to install.", file] } });
}

Result FindInstance(NSString* folder, Instance& instance) {
    const Result result = RunInstallScript(@[ @"--kind", folder ]);
    NSArray<NSString*>* const parts = [[result.output stringByTrimmingCharactersInSet:NSCharacterSet.newlineCharacterSet] componentsSeparatedByString:@"\t"];
    if (parts.count == 2) { instance = { .kind = parts[0], .folder = parts[1] }; }
    return result;
}

} // namespace

int InstallInto(NSString* folder, bool isJar) {
    Instance instance;
    const Result search = FindInstance(folder, instance);
    if (!search.ok) {
        ShowError(search.error);
        return 1;
    }
    if (instance.kind.length == 0) {
        ShowSetupRequired(isJar);
        return 1;
    }
    NSString* problem = nil;
    NSString* note = nil;
    {
        const InstallLock lock;
        problem = ChangeInstance(instance, @[ instance.folder ], @"Install", &note);
    }
    if (problem) {
        ShowError(problem);
    } else {
        ShowInstalled(instance, note);
    }
    ReopenLaunchers();
    return problem ? 1 : 0;
}

NSString* GetAppFolder() {
    NSURL* url = NSBundle.mainBundle.bundleURL;
    // macOS runs a downloaded app from a random folder until the player has moved it in the Finder. Only the Security framework knows
    // where the app is, and its header does not have these.
    const auto isMoved = reinterpret_cast<Boolean (*)(CFURLRef, bool*, CFErrorRef*)>(dlsym(RTLD_DEFAULT, "SecTranslocateIsTranslocatedURL"));
    const auto getOriginal = reinterpret_cast<CFURLRef (*)(CFURLRef, CFErrorRef*)>(dlsym(RTLD_DEFAULT, "SecTranslocateCreateOriginalPathForURL"));
    bool isTranslocated = false;
    if (isMoved && getOriginal && isMoved((__bridge CFURLRef)url, &isTranslocated, nullptr) && isTranslocated) {
        if (NSURL* const original = CFBridgingRelease(getOriginal((__bridge CFURLRef)url, nullptr))) { url = original; }
    }
    return url.path.stringByDeletingLastPathComponent;
}

} // namespace installer
