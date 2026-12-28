#include "install_script.h"

#include <algorithm>

namespace installer {
namespace {

NSString* Trim(NSString* text) { return [text stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]; }

NSString* ReadText(NSFileHandle* file) {
    NSData* const data = [file readDataToEndOfFileAndReturnError:nil];
    return [[NSString alloc] initWithData:data ?: [NSData data] encoding:NSUTF8StringEncoding] ?: @"";
}

} // namespace

Result RunProgram(NSString* path, NSArray<NSString*>* arguments) {
    NSTask* const task = [[NSTask alloc] init];
    NSPipe* const output = [NSPipe pipe];
    NSPipe* const errors = [NSPipe pipe];
    task.executableURL = [NSURL fileURLWithPath:path];
    task.arguments = arguments;
    task.standardInput = NSFileHandle.fileHandleWithNullDevice;
    task.standardOutput = output;
    task.standardError = errors;
    NSError* problem = nil;
    if (![task launchAndReturnError:&problem]) { return { .error = problem.localizedDescription ?: @"" }; }

    // Both at once, because a full pipe stops the program.
    __block NSString* errorText = @"";
    const dispatch_group_t group = dispatch_group_create();
    dispatch_group_async(group, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{ errorText = ReadText(errors.fileHandleForReading); });
    NSString* const outputText = ReadText(output.fileHandleForReading);
    dispatch_group_wait(group, DISPATCH_TIME_FOREVER);
    [task waitUntilExit];

    Result result{ .ok = task.terminationStatus == 0, .output = outputText, .error = Trim(errorText) };
    if ([result.error hasPrefix:@"Error: "]) { result.error = [result.error substringFromIndex:7]; } // As install.sh writes it
    if (!result.ok && result.error.length == 0) {
        result.error = [NSString stringWithFormat:@"%@ ended with %d.", path.lastPathComponent, task.terminationStatus];
    }
    return result;
}

Result RunInstallScript(NSArray<NSString*>* arguments) {
    NSString* const script = [NSBundle.mainBundle pathForResource:@"install" ofType:@"sh"];
    if (!script) { return { .error = @"This copy of Toolscreen.app is incomplete. Download Toolscreen again." }; }
    return RunProgram(@"/bin/bash", [@[ script ] arrayByAddingObjectsFromArray:arguments]);
}

Installation ReadInstallation() {
    Installation installation;
    for (NSString* line in [RunInstallScript(@[ @"--list" ]).output componentsSeparatedByString:@"\n"]) {
        NSArray<NSString*>* const parts = [line componentsSeparatedByString:@"\t"];
        if (parts.count == 3 && [parts[0] isEqualToString:@"installed"]) {
            installation.version = parts[1];
            installation.folder = parts[2];
        } else if (parts.count == 5 && [parts[0] isEqualToString:@"instance"]) {
            installation.instances.push_back(
                { .folder = parts[4], .name = parts[3], .launcher = parts[2], .isOn = [parts[1] isEqualToString:@"on"] == YES });
        }
    }
    return installation;
}

NSString* GetAppVersion() { return [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleShortVersionString"] ?: @""; }

int CompareVersions(NSString* first, NSString* second) {
    NSArray<NSString*>* const a = [first componentsSeparatedByString:@"."];
    NSArray<NSString*>* const b = [second componentsSeparatedByString:@"."];
    for (NSUInteger i = 0; i < std::max(a.count, b.count); ++i) {
        const NSInteger left = i < a.count ? a[i].integerValue : 0;
        const NSInteger right = i < b.count ? b[i].integerValue : 0;
        if (left != right) { return left < right ? -1 : 1; }
    }
    return 0;
}

} // namespace installer
