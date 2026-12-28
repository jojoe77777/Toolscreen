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

Result RunProgram(NSString* path, NSArray<NSString*>* arguments) {
    NSTask* const task = [[NSTask alloc] init];
    const OutputFile output;
    const OutputFile errors;
    task.executableURL = [NSURL fileURLWithPath:path];
    task.arguments = arguments;
    task.standardInput = NSFileHandle.fileHandleWithNullDevice;
    task.standardOutput = output.GetHandle();
    task.standardError = errors.GetHandle();
    NSError* problem = nil;
    if (![task launchAndReturnError:&problem]) { return { .error = problem.localizedDescription ?: @"" }; }

    [task waitUntilExit];

    Result result{ .ok = task.terminationStatus == 0, .output = output.Read(), .error = Trim(errors.Read()) };
    if ([result.error hasPrefix:@"Error: "]) { result.error = [result.error substringFromIndex:7]; } // As install.sh writes it
    if (!result.ok && result.error.length == 0) {
        result.error = [NSString stringWithFormat:@"%@ ended with %d.", path.lastPathComponent, task.terminationStatus];
    }
    return result;
}

Result RunInstallScript(NSArray<NSString*>* arguments) {
    if (WasThisAppDeleted()) { return { .error = @"This copy of Toolscreen.app is incomplete. Download Toolscreen again." }; }
    return RunProgram(@"/bin/bash", [@[ GetScript() ] arrayByAddingObjectsFromArray:arguments]);
}

Installation ReadInstallation() {
    Installation installation;
    const Result list = RunInstallScript(@[ @"--list" ]);
    if (!list.ok) { installation.error = list.error; }
    for (NSString* line in [list.output componentsSeparatedByString:@"\n"]) {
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

NSString* ReadAppVersion(NSURL* app) {
    NSDictionary* const info = [NSDictionary dictionaryWithContentsOfURL:[app URLByAppendingPathComponent:@"Contents/Info.plist"] error:nil];
    NSString* const version = info[@"CFBundleShortVersionString"];
    return [version isKindOfClass:NSString.class] ? version : @"";
}

bool WasThisAppDeleted() { return ![NSFileManager.defaultManager fileExistsAtPath:GetScript()]; }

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
