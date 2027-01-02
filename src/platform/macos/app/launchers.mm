#include "launchers.h"

#include "install_script.h"
#include "installer.h"

#import <AppKit/AppKit.h>

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <libproc.h>
#include <string>
#include <sys/sysctl.h>
#include <unistd.h>
#include <vector>

namespace installer {
namespace {

struct Launcher {
    pid_t process = 0;
    NSString* program = nil;
    NSString* dataFolder = nil; // Only when it was started with one
};

std::vector<Launcher> g_closed;

bool IsRunning(pid_t process) { return kill(process, 0) == 0 || errno == EPERM; }

NSArray<NSString*>* GetArguments(pid_t process) {
    int key[] = { CTL_KERN, KERN_PROCARGS2, process };
    std::size_t size = 0;
    if (sysctl(key, 3, nullptr, &size, nullptr, 0) != 0) { return @[]; }
    std::string text(size, 0);
    if (sysctl(key, 3, text.data(), &size, nullptr, 0) != 0 || size < sizeof(int)) { return @[]; }
    text.resize(size);
    // The count, the path of the program, zeros, and then the arguments with a zero after each
    int count = 0;
    text.copy(reinterpret_cast<char*>(&count), sizeof(count));
    std::size_t position = text.find('\0', sizeof(count));
    position = position == std::string::npos ? position : text.find_first_not_of('\0', position);
    NSMutableArray<NSString*>* const arguments = [NSMutableArray array];
    for (; count > 0 && position < text.size(); --count) {
        const std::string argument = text.c_str() + position;
        [arguments addObject:@(argument.c_str()) ?: @""];
        position += argument.size() + 1;
    }
    return arguments;
}

bool HasLauncherSettings(NSString* folder) {
    NSFileManager* const files = NSFileManager.defaultManager;
    return [files fileExistsAtPath:[folder stringByAppendingPathComponent:@"prismlauncher.cfg"]] ||
           [files fileExistsAtPath:[folder stringByAppendingPathComponent:@"multimc.cfg"]];
}

// The other arguments are left out. One of them could start a game.
NSString* GetDataFolder(pid_t process) {
    NSString* folder = nil;
    NSArray<NSString*>* const arguments = GetArguments(process);
    for (NSUInteger i = 1; i < arguments.count; ++i) {
        NSString* const argument = arguments[i];
        if (([argument isEqualToString:@"-d"] || [argument isEqualToString:@"--dir"]) && i + 1 < arguments.count) {
            folder = arguments[++i];
        } else if ([argument hasPrefix:@"-d="] || [argument hasPrefix:@"--dir="]) {
            folder = [argument substringFromIndex:[argument rangeOfString:@"="].location + 1];
        }
    }
    if (folder.length == 0 || folder.absolutePath) { return folder.length > 0 ? folder : nil; }
    // The launcher makes its data folder the working directory, so that is where a relative path led.
    proc_vnodepathinfo info{};
    if (proc_pidinfo(process, PROC_PIDVNODEPATHINFO, 0, &info, sizeof(info)) != sizeof(info)) { return nil; }
    NSString* const current = @(info.pvi_cdir.vip_path);
    return current && HasLauncherSettings(current) ? current : nil;
}

std::vector<Launcher> FindLaunchers() {
    std::vector<pid_t> processes(static_cast<std::size_t>(proc_listallpids(nullptr, 0)) + 64);
    const int count = proc_listallpids(processes.data(), static_cast<int>(processes.size() * sizeof(pid_t)));
    std::vector<Launcher> launchers;
    for (int i = 0; i < count; ++i) {
        const pid_t process = processes[static_cast<std::size_t>(i)];
        char path[PROC_PIDPATHINFO_MAXSIZE] = {};
        proc_bsdshortinfo info{};
        if (proc_pidinfo(process, PROC_PIDT_SHORTBSDINFO, 0, &info, sizeof(info)) != sizeof(info) || info.pbsi_uid != getuid()) { continue; }
        if (proc_pidpath(process, path, sizeof(path)) <= 0) { continue; }
        NSString* const program = @(path);
        NSString* const name = program.lastPathComponent.lowercaseString;
        if ([name isEqualToString:@"prismlauncher"] || [name isEqualToString:@"multimc"]) {
            // macOS can unmount the translocated app as soon as the launcher quits.
            NSString* const original = OriginalURL([NSURL fileURLWithPath:program]).path;
            launchers.push_back({ process, original, GetDataFolder(process) });
        }
    }
    return launchers;
}

bool WaitForEnd(const std::vector<Launcher>& launchers, NSTimeInterval seconds) {
    return WaitUntil(^bool { return std::none_of(launchers.begin(), launchers.end(), [](const Launcher& launcher) { return IsRunning(launcher.process); }); },
                     seconds);
}

} // namespace

NSString* CloseLaunchers() {
    const std::vector<Launcher> launchers = FindLaunchers();
    if (launchers.empty()) { return nil; }
    for (const Launcher& launcher : launchers) {
        NSRunningApplication* const application = [NSRunningApplication runningApplicationWithProcessIdentifier:launcher.process];
        if (![application terminate]) { kill(launcher.process, SIGTERM); }
    }
    // One with a running game, or with a question on its screen, stays.
    if (!WaitForEnd(launchers, 4.0)) {
        for (const Launcher& launcher : launchers) {
            if (IsRunning(launcher.process)) { kill(launcher.process, SIGKILL); }
        }
        if (!WaitForEnd(launchers, 5.0)) {
            for (const Launcher& launcher : launchers) {
                if (IsRunning(launcher.process)) { return [launcher.program.lastPathComponent.lowercaseString isEqualToString:@"multimc"] ? @"MultiMC" : @"Prism Launcher"; }
            }
        }
    }
    for (const Launcher& launcher : launchers) {
        const bool isKnown = std::any_of(g_closed.begin(), g_closed.end(), [&](const Launcher& other) {
            return [other.program isEqualToString:launcher.program] &&
                   (other.dataFolder == launcher.dataFolder || [other.dataFolder isEqualToString:launcher.dataFolder]);
        });
        if (!isKnown) { g_closed.push_back(launcher); }
    }
    return nil;
}

void ReopenLaunchers() {
    for (const Launcher& launcher : g_closed) {
        // <name>.app/Contents/MacOS/<program>
        NSString* const app = launcher.program.stringByDeletingLastPathComponent.stringByDeletingLastPathComponent.stringByDeletingLastPathComponent;
        NSArray<NSString*>* const arguments = launcher.dataFolder ? @[ @"--dir", launcher.dataFolder ] : @[];
        if (![app.pathExtension isEqualToString:@"app"]) {
            [NSTask launchedTaskWithExecutableURL:[NSURL fileURLWithPath:launcher.program] arguments:arguments error:nil terminationHandler:nil];
            continue;
        }
        NSWorkspaceOpenConfiguration* const configuration = [NSWorkspaceOpenConfiguration configuration];
        configuration.arguments = arguments;
        configuration.createsNewApplicationInstance = YES; // Two can have run, each with a data folder of its own.
        __block bool isDone = false;
        [NSWorkspace.sharedWorkspace openApplicationAtURL:[NSURL fileURLWithPath:app]
                                            configuration:configuration
                                        completionHandler:^(NSRunningApplication*, NSError*) {
                                            dispatch_async(dispatch_get_main_queue(), ^{ isDone = true; });
                                        }];
        WaitUntil(^bool { return isDone; }, 10.0);
    }
    g_closed.clear();
}

} // namespace installer
