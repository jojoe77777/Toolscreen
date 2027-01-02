#include "installer.h"

#include "dialogs.h"
#include "install_script.h"
#include "launchers.h"

#include <Security/Security.h>
#include <dlfcn.h>

namespace installer {
namespace {

struct Instance {
    NSString* kind = @""; // Empty when the folder belongs to none
    NSString* folder = @"";

    // The others have to be closed by the player: they are Java programs, or can have unsaved work.
    bool ClosesItsLauncher() const { return [kind isEqualToString:@"cfg"]; }
};

NSString* GetLauncherName(NSString* kind) { return [kind isEqualToString:@"mcsr"] ? @"MCSR Launcher" : @"ATLauncher"; }

enum class Action { Install, Uninstall };

struct Problem {
    enum class Kind { None, Cancelled, LauncherStaysOpen, FileIsLocked, NoDatabase, Sandbox, Other };
    Kind kind = Kind::None;
    NSString* detail = @""; // The launcher, the file or the reason
};

Problem GetProblem(const Result& result) {
    if (result.ok) { return {}; }
    if (result.status == kFileIsLocked) {
        // A program that the script runs can have said something before.
        return { Problem::Kind::FileIsLocked, [result.error componentsSeparatedByString:@"\n"].lastObject };
    }
    if (result.status == kModrinthSandbox) { return { Problem::Kind::Sandbox, @"" }; }
    return { result.status == kNoDatabase ? Problem::Kind::NoDatabase : Problem::Kind::Other, result.error };
}

void ShowProblem(const Problem& problem, Action action) {
    std::vector<Block> blocks;
    switch (problem.kind) {
    case Problem::Kind::None:
    case Problem::Kind::Cancelled: return;
    case Problem::Kind::LauncherStaysOpen:
        blocks = { { .text = [Fill(problem.detail) stringByAppendingString:@" did not close. Close the launcher, then try the Toolscreen installation again."] } };
        break;
    case Problem::Kind::FileIsLocked:
        blocks = { { .text = [NSString stringWithFormat:@"Access to %@ was denied. Close the program that is currently using it (or restart your pc), then try again.",
                                                        Fill(problem.detail.lastPathComponent)] },
                   { .kind = Block::Kind::Path, .text = problem.detail } };
        break;
    case Problem::Kind::NoDatabase:
        blocks = { { .text = @"Toolscreen could not read this instance from Modrinth App." }, { .kind = Block::Kind::Path, .text = problem.detail } };
        break;
    case Problem::Kind::Sandbox:
        blocks = { { .text = @"Modrinth App runs this instance in a sandbox, and Toolscreen can’t load there. Turn off sandboxing for this instance, then try again." } };
        break;
    case Problem::Kind::Other: blocks = { { .text = [@"Something went wrong: " stringByAppendingString:problem.detail] } }; break;
    }
    ShowDialog({ .icon = Icon::Failed,
                 .heading = action == Action::Install ? @"Toolscreen could not be installed" : @"Toolscreen could not be uninstalled",
                 .blocks = blocks,
                 .buttons = { { @"Close" } } });
}

// Asks until the launcher is closed. False: the player gave up.
bool AskToClose(NSString* launcher, Action action) {
    NSString* const name = action == Action::Install ? @"Install" : @"Uninstall";
    return ShowDialog({ .icon = Icon::Info,
                        .heading = [NSString stringWithFormat:@"Close %@ first", launcher],
                        .blocks = { { .text = [NSString stringWithFormat:@"Toolscreen can’t change this instance while %@ is open. Close it, then click %@.",
                                                                         launcher, name] } },
                        .buttons = { { @"Cancel", ButtonStyle::Normal }, { name } },
                        .defaultButton = 1 }) == 1;
}

Problem ChangeInstance(const Instance& instance, Action action) {
    if (instance.ClosesItsLauncher()) {
        if (NSString* const launcher = CloseLaunchers()) { return { Problem::Kind::LauncherStaysOpen, launcher }; }
    }
    NSArray<NSString*>* const arguments = action == Action::Install ? @[ instance.folder ] : @[ @"--remove", instance.folder ];
    while (true) {
        const Result result = RunInstallScript(arguments);
        if (result.status != kLauncherIsOpen) { return GetProblem(result); }
        // The script names the one that somebody has opened again.
        if (instance.ClosesItsLauncher()) { return { Problem::Kind::LauncherStaysOpen, @"Prism Launcher or MultiMC" }; }
        if (!AskToClose(GetLauncherName(instance.kind), action)) { return { Problem::Kind::Cancelled }; }
    }
}

// Returns whether the installation is still there.
bool Uninstall(const Instance& instance) {
    NSString* const name = Fill(instance.folder.lastPathComponent);
    if (ShowDialog({ .icon = Icon::Bin,
                     .heading = @"Uninstall Toolscreen from this instance?",
                     .blocks = { { .text = [@"Toolscreen will be removed from " stringByAppendingString:name] } },
                     .buttons = { { @"Cancel", ButtonStyle::Normal }, { @"Uninstall", ButtonStyle::Destructive } } }) != 1) {
        return true;
    }
    const Problem problem = ChangeInstance(instance, Action::Uninstall);
    if (problem.kind != Problem::Kind::None) {
        ShowProblem(problem, Action::Uninstall);
        return true;
    }
    ShowDialog({ .icon = Icon::Done,
                 .heading = @"Toolscreen is uninstalled",
                 .blocks = { { .text = [name stringByAppendingString:@" no longer has Toolscreen"] } },
                 .buttons = { { @"Done" } } });
    return false;
}

void ShowInstalled(const Instance& instance) {
    NSString* const text =
        [NSString stringWithFormat:@"%@ now has Toolscreen %@", Fill(instance.folder.lastPathComponent), ReadInstalledVersion()];
    const Dialog dialog{ .icon = Icon::Done,
                         .heading = @"Installation completed",
                         .blocks = { { .text = text }, { .kind = Block::Kind::Path, .text = ShortenPath(instance.folder) } },
                         .buttons = { { @"Done" } },
                         .link = @"Uninstall" };
    while (ShowDialog(dialog) == kLink && Uninstall(instance)) {}
}

void ShowGdLauncher() {
    ShowDialog({ .icon = Icon::Info,
                 .heading = @"GDLauncher is not supported",
                 .blocks = { { .text = @"Use an instance in Prism Launcher, MultiMC, ATLauncher or Modrinth App." } },
                 .buttons = { { @"Close" } } });
}

void ShowWrongFolder() {
    ShowDialog({ .icon = Icon::Folder,
                 .heading = @"Move this file into your instance folder",
                 .blocks = { { .text = @"Right-click the instance in your launcher and choose the entry below. Put this file into the folder that "
                                       @"opens, then double-click it." },
                             { .kind = Block::Kind::Launchers } },
                 .buttons = { { @"Close" } } });
}

Result FindInstance(NSString* folder, Instance& instance) {
    const Result result = RunInstallScript(@[ @"--kind", folder ]);
    NSArray<NSString*>* const parts = [[result.output stringByTrimmingCharactersInSet:NSCharacterSet.newlineCharacterSet] componentsSeparatedByString:@"\t"];
    if (parts.count == 2) { instance = { .kind = parts[0], .folder = parts[1] }; }
    return result;
}

} // namespace

int InstallInto(NSString* folder) {
    Instance instance;
    const Result search = FindInstance(folder, instance);
    if (!search.ok) {
        ShowProblem(GetProblem(search), Action::Install);
        return 1;
    }
    if (instance.kind.length == 0) {
        ShowWrongFolder();
        return 1;
    }
    if ([instance.kind isEqualToString:@"gdlauncher"]) {
        ShowGdLauncher();
        return 1;
    }
    Problem problem;
    {
        const InstallLock lock;
        problem = ChangeInstance(instance, Action::Install);
    }
    if (problem.kind == Problem::Kind::None) {
        ShowInstalled(instance);
    } else {
        ShowProblem(problem, Action::Install);
    }
    ReopenLaunchers();
    return problem.kind == Problem::Kind::None ? 0 : 1;
}

NSURL* OriginalURL(NSURL* url) {
    // macOS runs a downloaded app from a random folder until the player has moved it in the Finder. Only the Security framework knows
    // where the app is, and its header does not have these.
    const auto isMoved = reinterpret_cast<Boolean (*)(CFURLRef, bool*, CFErrorRef*)>(dlsym(RTLD_DEFAULT, "SecTranslocateIsTranslocatedURL"));
    const auto getOriginal = reinterpret_cast<CFURLRef (*)(CFURLRef, CFErrorRef*)>(dlsym(RTLD_DEFAULT, "SecTranslocateCreateOriginalPathForURL"));
    bool isTranslocated = false;
    if (isMoved && getOriginal && isMoved((__bridge CFURLRef)url, &isTranslocated, nullptr) && isTranslocated) {
        if (NSURL* const original = CFBridgingRelease(getOriginal((__bridge CFURLRef)url, nullptr))) { return original; }
    }
    return url;
}

NSString* GetAppFolder() { return OriginalURL(NSBundle.mainBundle.bundleURL).path.stringByDeletingLastPathComponent; }

} // namespace installer
