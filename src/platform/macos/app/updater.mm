#include "updater.h"

#include "install_script.h"

#import <CommonCrypto/CommonDigest.h>

#include <cstdint>
#include <cstdlib>

namespace {

constexpr NSUInteger kMaxAnswerBytes = 4 * 1024 * 1024;
constexpr std::int64_t kMaxPackageBytes = 512LL * 1024 * 1024;

bool IsThisMac(NSURL* url) { return [url.host isEqualToString:@"127.0.0.1"]; }

// GitHub alone, over an encrypted connection. The tests bring a server on this Mac.
bool IsTrusted(NSURL* url) {
    if (getenv("TOOLSCREEN_UPDATE_URL") && IsThisMac(url)) { return true; }
    NSString* const host = url.host.lowercaseString;
    return [url.scheme.lowercaseString isEqualToString:@"https"] &&
           ([host isEqualToString:@"github.com"] || [host hasSuffix:@".github.com"] || [host hasSuffix:@".githubusercontent.com"]);
}

NSURL* GetLatestReleaseUrl() {
    const char* const test = getenv("TOOLSCREEN_UPDATE_URL");
    NSURL* const url = test ? [NSURL URLWithString:@(test)] : nil;
    return url && IsThisMac(url) ? url : [NSURL URLWithString:@"https://api.github.com/repos/jojoe77777/Toolscreen/releases/latest"];
}

NSString* HashFile(NSURL* file) {
    NSData* const data = [NSData dataWithContentsOfURL:file options:NSDataReadingMappedIfSafe error:nil];
    if (!data) { return @""; }
    unsigned char hash[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(data.bytes, static_cast<CC_LONG>(data.length), hash);
    NSMutableString* const text = [NSMutableString string];
    for (const unsigned char byte : hash) { [text appendFormat:@"%02x", byte]; }
    return text;
}

} // namespace

// One request that somebody waits for. Without a file it keeps the answer in memory.
@interface ToolscreenDownload : NSObject <NSURLSessionDownloadDelegate>
@property(copy) void (^progress)(double);
@property(strong) NSURL* destination;
@property(strong) NSString* error;
- (void)run:(NSURL*)url timeout:(NSTimeInterval)timeout idle:(NSTimeInterval)idle;
@end

@implementation ToolscreenDownload {
    dispatch_semaphore_t _finished;
}

- (void)run:(NSURL*)url timeout:(NSTimeInterval)timeout idle:(NSTimeInterval)idle {
    _finished = dispatch_semaphore_create(0);
    NSURLSessionConfiguration* const configuration = NSURLSessionConfiguration.ephemeralSessionConfiguration;
    configuration.timeoutIntervalForRequest = idle;
    configuration.timeoutIntervalForResource = timeout;
    NSURLSession* const session = [NSURLSession sessionWithConfiguration:configuration delegate:self delegateQueue:nil];
    NSMutableURLRequest* const request = [NSMutableURLRequest requestWithURL:url];
    [request setValue:@"Toolscreen" forHTTPHeaderField:@"User-Agent"];
    [[session downloadTaskWithRequest:request] resume];
    dispatch_semaphore_wait(_finished, DISPATCH_TIME_FOREVER);
    [session finishTasksAndInvalidate];
}

- (void)URLSession:(NSURLSession*)session
                          task:(NSURLSessionTask*)task
    willPerformHTTPRedirection:(NSHTTPURLResponse*)response
                    newRequest:(NSURLRequest*)request
             completionHandler:(void (^)(NSURLRequest*))completionHandler {
    completionHandler(IsTrusted(request.URL) ? request : nil);
}

- (void)URLSession:(NSURLSession*)session
                 downloadTask:(NSURLSessionDownloadTask*)task
                 didWriteData:(int64_t)bytes
            totalBytesWritten:(int64_t)written
    totalBytesExpectedToWrite:(int64_t)expected {
    if (written > kMaxPackageBytes) {
        self.error = @"The file is too large.";
        [task cancel];
    } else if (self.progress && expected > 0) {
        self.progress(static_cast<double>(written) / static_cast<double>(expected));
    }
}

// The file is gone once this returns.
- (void)URLSession:(NSURLSession*)session downloadTask:(NSURLSessionDownloadTask*)task didFinishDownloadingToURL:(NSURL*)location {
    const NSInteger status = [task.response isKindOfClass:NSHTTPURLResponse.class] ? ((NSHTTPURLResponse*)task.response).statusCode : 0;
    if (status != 200) {
        self.error = [NSString stringWithFormat:@"GitHub answered with status %ld.", static_cast<long>(status)];
        return;
    }
    NSError* problem = nil;
    if (![NSFileManager.defaultManager moveItemAtURL:location toURL:self.destination error:&problem]) { self.error = problem.localizedDescription; }
}

- (void)URLSession:(NSURLSession*)session task:(NSURLSessionTask*)task didCompleteWithError:(NSError*)problem {
    if (problem && !self.error) { self.error = problem.localizedDescription; }
    dispatch_semaphore_signal(_finished);
}

@end

namespace installer {
namespace {

// A folder that goes away with this object
class TemporaryFolder {
  public:
    TemporaryFolder() {
        NSString* const name = [@"toolscreen-update-" stringByAppendingString:NSUUID.UUID.UUIDString];
        m_url = [NSURL fileURLWithPath:[NSTemporaryDirectory() stringByAppendingPathComponent:name] isDirectory:YES];
        m_exists = [NSFileManager.defaultManager createDirectoryAtURL:m_url
                                          withIntermediateDirectories:YES
                                                           attributes:@{ NSFilePosixPermissions : @0700 }
                                                                error:nil];
    }
    ~TemporaryFolder() { [NSFileManager.defaultManager removeItemAtURL:m_url error:nil]; }
    TemporaryFolder(const TemporaryFolder&) = delete;
    TemporaryFolder& operator=(const TemporaryFolder&) = delete;

    bool Exists() const { return m_exists; }
    NSURL* File(NSString* name) const { return [m_url URLByAppendingPathComponent:name]; }

  private:
    NSURL* m_url = nil;
    bool m_exists = false;
};

NSString* Download(NSURL* url, NSURL* destination, NSTimeInterval timeout, NSTimeInterval idle, void (^progress)(double)) {
    if (!url || !IsTrusted(url)) { return @"The address of the download is not one of GitHub's."; }
    ToolscreenDownload* const download = [[ToolscreenDownload alloc] init];
    download.destination = destination;
    download.progress = progress;
    [download run:url timeout:timeout idle:idle];
    return download.error;
}

NSString* GetString(NSDictionary* object, NSString* key) {
    NSString* const value = object[key];
    return [value isKindOfClass:NSString.class] ? value : @"";
}

// The app is in the only folder of the package.
NSURL* FindApp(NSURL* folder) {
    NSFileManager* const files = NSFileManager.defaultManager;
    for (NSURL* entry in [files contentsOfDirectoryAtURL:folder includingPropertiesForKeys:nil options:0 error:nil]) {
        NSURL* const app = [entry URLByAppendingPathComponent:@"Toolscreen.app"];
        if ([files fileExistsAtPath:app.path]) { return app; }
    }
    return nil;
}

} // namespace

UpdateSearch FindUpdate(NSString* currentVersion, NSTimeInterval timeout) {
    const TemporaryFolder folder;
    if (!folder.Exists()) { return { .error = @"There is no room for temporary files." }; }
    NSURL* const answer = folder.File(@"release.json");
    if (NSString* const problem = Download(GetLatestReleaseUrl(), answer, timeout, timeout, nil)) { return { .error = problem }; }
    NSData* const data = [NSData dataWithContentsOfURL:answer];
    NSDictionary* const json = data && data.length <= kMaxAnswerBytes ? [NSJSONSerialization JSONObjectWithData:data options:0 error:nil] : nil;
    if (![json isKindOfClass:NSDictionary.class]) { return { .error = @"GitHub gave an answer that Toolscreen cannot read." }; }

    NSArray* const assets = json[@"assets"];
    if (![assets isKindOfClass:NSArray.class]) { return { .error = @"GitHub gave an answer that Toolscreen cannot read." }; }
    // The version comes from the name of the package, because a tag can have another form.
    NSRegularExpression* const names = [NSRegularExpression regularExpressionWithPattern:@"^Toolscreen-([0-9]+(?:\\.[0-9]+)*)-macos\\.zip$"
                                                                                 options:NSRegularExpressionCaseInsensitive
                                                                                   error:nil];
    for (NSDictionary* asset in assets) {
        if (![asset isKindOfClass:NSDictionary.class]) { continue; }
        NSString* const name = GetString(asset, @"name");
        NSString* const digest = GetString(asset, @"digest").lowercaseString;
        NSTextCheckingResult* const match = [names firstMatchInString:name options:0 range:NSMakeRange(0, name.length)];
        if (!match || ![digest hasPrefix:@"sha256:"]) { continue; }
        NSString* const version = [name substringWithRange:[match rangeAtIndex:1]];
        if (CompareVersions(version, currentVersion) <= 0) { continue; }
        return { .found = true,
                 .release = { .version = version,
                              .url = [NSURL URLWithString:GetString(asset, @"browser_download_url")],
                              .sha256 = [digest substringFromIndex:7] } };
    }
    return {}; // Nothing newer, or a release for Windows only
}

NSString* InstallUpdate(const Release& release, void (^progress)(double)) {
    const TemporaryFolder folder;
    if (!folder.Exists()) { return @"There is no room for temporary files."; }
    NSURL* const package = folder.File(@"package.zip");
    if (NSString* const problem = Download(release.url, package, 10 * 60, 30, progress)) { return problem; }
    if (![HashFile(package) isEqualToString:release.sha256]) { return @"The download is damaged."; }

    NSURL* const unpacked = folder.File(@"unpacked");
    const Result unpack = RunProgram(@"/usr/bin/ditto", @[ @"-x", @"-k", package.path, unpacked.path ]);
    if (!unpack.ok) { return unpack.error; }
    NSURL* const app = FindApp(unpacked);
    if (!app) { return @"The download has no Toolscreen.app in it."; }
    if (![ReadAppVersion(app) isEqualToString:release.version]) { return @"The download has another version in it."; }
    if (!RunProgram(@"/usr/bin/codesign", @[ @"--verify", @"--strict", app.path ]).ok) { return @"The download is damaged."; }

    const InstallLock lock;
    // The start of another game can have done it meanwhile.
    if (CompareVersions(ReadInstallation().version, release.version) >= 0) { return nil; }
    const Result install = RunProgram(@"/bin/bash", @[ [app URLByAppendingPathComponent:@"Contents/Resources/install.sh"].path, @"--update" ]);
    return install.ok ? nil : install.error;
}

} // namespace installer
