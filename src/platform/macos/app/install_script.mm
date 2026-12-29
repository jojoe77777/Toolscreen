#include "install_script.h"

#include <algorithm>
#include <cstdio>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

namespace installer {
namespace {

NSString* Trim(NSString* text) { return [text stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]; }

// A file without a name for the output of a program. A pipe would end the program as soon as this app quits.
class OutputFile {
  public:
    ~OutputFile() {
        if (m_file) { std::fclose(m_file); }
    }
    NSFileHandle* GetHandle() const {
        return m_file ? [[NSFileHandle alloc] initWithFileDescriptor:fileno(m_file) closeOnDealloc:NO] : NSFileHandle.fileHandleWithNullDevice;
    }
    NSString* Read() const {
        if (!m_file) { return @""; }
        NSMutableData* const data = [NSMutableData data];
        std::rewind(m_file);
        char buffer[4096];
        while (const std::size_t count = std::fread(buffer, 1, sizeof(buffer), m_file)) { [data appendBytes:buffer length:count]; }
        return [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding] ?: @"";
    }

  private:
    std::FILE* const m_file = std::tmpfile();
};

NSString* GetScript() { return [NSBundle.mainBundle.bundlePath stringByAppendingPathComponent:@"Contents/Resources/install.sh"]; }

} // namespace

InstallLock::InstallLock() {
    NSString* const path = [NSTemporaryDirectory() stringByAppendingPathComponent:@"toolscreen-install.lock"];
    m_file = open(path.fileSystemRepresentation, O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (m_file >= 0) { flock(m_file, LOCK_EX); }
}

InstallLock::~InstallLock() {
    if (m_file >= 0) { close(m_file); }
}

bool WaitUntil(bool (^condition)(void), NSTimeInterval seconds) {
    NSDate* const end = [NSDate dateWithTimeIntervalSinceNow:seconds];
    while (!condition()) {
        if (end.timeIntervalSinceNow <= 0) { return false; }
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.05, false);
    }
    return true;
}

Result RunProgram(NSString* path, NSArray<NSString*>* arguments) {
    NSTask* const task = [[NSTask alloc] init];
    const OutputFile output;
    const OutputFile errors;
    task.executableURL = [NSURL fileURLWithPath:path];
    task.arguments = arguments;
    NSMutableDictionary<NSString*, NSString*>* const environment = [NSProcessInfo.processInfo.environment mutableCopy];
    environment[@"TOOLSCREEN_APP"] = @"1"; // For the errors of install.sh
    task.environment = environment;
    task.standardInput = NSFileHandle.fileHandleWithNullDevice;
    task.standardOutput = output.GetHandle();
    task.standardError = errors.GetHandle();
    NSError* problem = nil;
    if (![task launchAndReturnError:&problem]) { return { .error = problem.localizedDescription ?: @"" }; }

    if (NSThread.isMainThread) {
        while (!WaitUntil(^bool { return !task.running; }, 60.0)) {}
    } else {
        [task waitUntilExit];
    }

    Result result{ .ok = task.terminationStatus == 0, .status = task.terminationStatus, .output = output.Read(), .error = Trim(errors.Read()) };
    // install.sh writes its own error last. The programs that it runs can have written theirs before.
    const NSRange own = [[@"\n" stringByAppendingString:result.error] rangeOfString:@"\nError: " options:NSBackwardsSearch];
    if (own.length > 0) { result.error = [result.error substringFromIndex:own.location + own.length - 1]; }
    if (!result.ok && result.error.length == 0) {
        result.error = [NSString stringWithFormat:@"%@ ended with %d.", path.lastPathComponent, task.terminationStatus];
    }
    return result;
}

Result RunInstallScript(NSArray<NSString*>* arguments) {
    if (![NSFileManager.defaultManager fileExistsAtPath:GetScript()]) {
        return { .error = @"This copy of Toolscreen.app is incomplete. Download Toolscreen again." };
    }
    return RunProgram(@"/bin/bash", [@[ GetScript() ] arrayByAddingObjectsFromArray:arguments]);
}

NSString* ReadInstalledVersion() { return Trim(RunInstallScript(@[ @"--installed" ]).output); }

NSString* GetAppVersion() { return [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleShortVersionString"] ?: @""; }

NSString* ReadAppVersion(NSURL* app) {
    NSDictionary* const info = [NSDictionary dictionaryWithContentsOfURL:[app URLByAppendingPathComponent:@"Contents/Info.plist"] error:nil];
    NSString* const version = info[@"CFBundleShortVersionString"];
    return [version isKindOfClass:NSString.class] ? version : @"";
}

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
