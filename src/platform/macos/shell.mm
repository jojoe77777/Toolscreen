#include "platform/macos/cocoa.h"

#import <OpenGL/OpenGL.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include "platform/macos/guard.h"
#include "platform/macos/main_thread.h"
#include "platform/macos/tracked_window.h"
#include "platform/shell.h"
#include "platform/text.h"

#include <atomic>
#include <memory>

namespace {

constexpr long kDialogFailed = -1;
constexpr long kMainThreadBusy = -2;

NSString* ToNSString(const std::string& utf8) {
    return [[NSString alloc] initWithBytes:utf8.data() length:utf8.size() encoding:NSUTF8StringEncoding];
}
NSString* ToNSString(const std::wstring& text) { return ToNSString(WideToUtf8(text)); }

// Empty: every file
NSArray<UTType*>* ToContentTypes(const platform::FileTypeFilter& filter) {
    NSMutableArray<UTType*>* const types = [NSMutableArray array];
    for (const std::wstring& extension : filter.extensions) {
        NSString* const text = ToNSString(extension);
        if (UTType* const type = text != nil ? [UTType typeWithFilenameExtension:text] : nil) { [types addObject:type]; }
    }
    return types;
}

} // namespace

// The menu with the file types. NSOpenPanel has none of its own.
@interface ToolscreenFileTypeMenu : NSObject
- (instancetype)initWithPanel:(NSOpenPanel*)panel filters:(const std::vector<platform::FileTypeFilter>&)filters;
@end

@implementation ToolscreenFileTypeMenu {
    __weak NSOpenPanel* _panel;
    NSMutableArray<NSArray<UTType*>*>* _types;
}

- (instancetype)initWithPanel:(NSOpenPanel*)panel filters:(const std::vector<platform::FileTypeFilter>&)filters {
    if ((self = [super init]) == nil) { return nil; }
    _panel = panel;
    _types = [NSMutableArray array];

    NSPopUpButton* const button = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    for (const platform::FileTypeFilter& filter : filters) {
        [_types addObject:ToContentTypes(filter)];
        // addItemWithTitle would drop an earlier entry with the same text.
        NSString* const label = ToNSString(filter.label);
        [button.menu addItem:[[NSMenuItem alloc] initWithTitle:label != nil ? label : @"" action:nil keyEquivalent:@""]];
    }
    button.target = self;
    button.action = @selector(chooseType:);
    [button sizeToFit];

    constexpr CGFloat kMargin = 8.0;
    NSView* const view = [[NSView alloc] initWithFrame:NSInsetRect(button.frame, -kMargin, -kMargin)];
    [button setFrameOrigin:NSMakePoint(kMargin, kMargin)];
    [view addSubview:button];
    panel.accessoryView = view;
    panel.accessoryViewDisclosed = YES;
    return self;
}

- (void)chooseType:(NSPopUpButton*)sender {
    const NSInteger index = sender.indexOfSelectedItem;
    if (index >= 0 && static_cast<NSUInteger>(index) < _types.count) { _panel.allowedContentTypes = _types[static_cast<NSUInteger>(index)]; }
}

@end

namespace {

void RunOpenPanel(const platform::FileDialogOptions& options, platform::FileDialogResult& result) {
    NSOpenPanel* const panel = [NSOpenPanel openPanel];
    if (panel == nil) {
        result.error = kDialogFailed;
        return;
    }
    panel.canChooseFiles = YES;
    panel.canChooseDirectories = NO;
    panel.allowsMultipleSelection = NO;
    panel.collectionBehavior = panel.collectionBehavior | NSWindowCollectionBehaviorFullScreenAuxiliary;
    // The panel does not show its title.
    if (NSString* const title = ToNSString(options.title); title.length > 0) { panel.message = title; }

    std::wstring directory = options.initialDirectory;
    if (directory.empty() && options.selectedFile.find(L'/') != std::wstring::npos) {
        directory = options.selectedFile.substr(0, options.selectedFile.rfind(L'/') + 1);
    }
    if (NSString* const path = ToNSString(directory); path.length > 0) { panel.directoryURL = [NSURL fileURLWithPath:path isDirectory:YES]; }

    // The panel does not retain it.
    [[maybe_unused]] __attribute__((objc_precise_lifetime)) ToolscreenFileTypeMenu* menu = nil;
    if (!options.filters.empty()) { panel.allowedContentTypes = ToContentTypes(options.filters.front()); }
    if (options.filters.size() > 1) { menu = [[ToolscreenFileTypeMenu alloc] initWithPanel:panel filters:options.filters]; }

    const NSModalResponse answer = [panel runModal];
    if (answer == NSModalResponseOK && panel.URL.fileURL) {
        // fileSystemRepresentation can split accents from their letters, which the settings would show that way.
        const char* const path = panel.URL.path.UTF8String;
        result.path = path != nullptr ? Utf8ToWide(path) : std::wstring();
        result.chosen = !result.path.empty();
        if (!result.chosen) { result.error = kDialogFailed; }
    }
}

// The game draws and reads events again as soon as this returns, so its window and OpenGL context have to be as before.
platform::FileDialogResult ShowPanelOnMainThread(const platform::FileDialogOptions& options) {
    platform::FileDialogResult result;
    @autoreleasepool {
        const CGLContextObj context = CGLGetCurrentContext();
        const platform::WindowHandle handle = platform::macos::GetTrackedWindow().window;
        const bool hasWindow = handle != nullptr && platform::macos::IsListedWindow(handle);
        NSWindow* const window = hasWindow ? platform::macos::ToNSWindow(handle) : nil;
        const NSWindowLevel level = window.level;
        const BOOL wasMinimized = window.miniaturized;

        const bool finished = platform::macos::RunNoThrowObjC("the file dialog", [&] {
            // GLFW puts a full-screen window above every panel.
            if (level > NSNormalWindowLevel) { window.level = NSNormalWindowLevel; }
            RunOpenPanel(options, result);
        });
        if (!finished) {
            result = {};
            result.error = kDialogFailed;
        }

        platform::macos::RunNoThrowObjC("closing the file dialog", [&] {
            if (!hasWindow || !platform::macos::IsListedWindow(handle)) { return; }
            if (level > NSNormalWindowLevel) { window.level = level; }
            // GLFW minimizes a full-screen window that loses the focus.
            if (window.miniaturized && !wasMinimized) { [window deminiaturize:nil]; }
            [window makeKeyAndOrderFront:nil];
        });
        if (CGLGetCurrentContext() != context) { CGLSetCurrentContext(context); }
    }
    return result;
}

// LWJGL 2 draws on a thread of its own, while the main thread runs AppKit's loop.
platform::FileDialogResult ShowPanelFromOtherThread(const platform::FileDialogOptions& options) {
    enum State { Waiting, Shown, GivenUp };
    struct Request {
        platform::FileDialogOptions options;
        platform::FileDialogResult result;
        std::atomic<int> state{ Waiting };
        dispatch_semaphore_t finished = dispatch_semaphore_create(0);
    };
    const auto request = std::make_shared<Request>();
    request->options = options;

    // Not on the main dispatch queue: it would stand still until the panel closes, and the panel needs it.
    CFRunLoopPerformBlock(CFRunLoopGetMain(), kCFRunLoopCommonModes, ^{
      int expected = Waiting;
      if (!request->state.compare_exchange_strong(expected, Shown)) { return; }
      request->result = ShowPanelOnMainThread(request->options);
      dispatch_semaphore_signal(request->finished);
    });
    CFRunLoopWakeUp(CFRunLoopGetMain());

    // The main thread can be waiting for this one.
    if (dispatch_semaphore_wait(request->finished, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC)) != 0) {
        int expected = Waiting;
        if (request->state.compare_exchange_strong(expected, GivenUp)) {
            platform::FileDialogResult result;
            result.error = kMainThreadBusy;
            return result;
        }
        dispatch_semaphore_wait(request->finished, DISPATCH_TIME_FOREVER);
    }
    return request->result;
}

bool WriteClipboard(const std::string& utf8) {
    bool written = false;
    platform::macos::RunNoThrowObjC("writing the clipboard", [&] {
        @autoreleasepool {
            NSString* const text = ToNSString(utf8);
            if (text == nil) { return; }
            NSPasteboard* const pasteboard = [NSPasteboard generalPasteboard];
            [pasteboard clearContents];
            written = [pasteboard setString:text forType:NSPasteboardTypeString];
        }
    });
    return written;
}

bool OpenInWorkspace(NSURL* url) {
    bool opened = false;
    platform::macos::RunNoThrowObjC("opening a folder or link", [&] { opened = url != nil && [[NSWorkspace sharedWorkspace] openURL:url]; });
    return opened;
}

} // namespace

namespace platform {

bool SetClipboardText(const std::string& utf8) {
    if (macos::IsMainThread()) { return WriteClipboard(utf8); }
    macos::RunOnMainThread([utf8] {
        if (!WriteClipboard(utf8)) { Log("ERROR: Could not write the clipboard."); }
    });
    return true;
}

bool OpenFolder(const std::wstring& folder) {
    @autoreleasepool {
        NSString* const path = ToNSString(folder);
        BOOL isFolder = NO;
        if (path.length == 0 || ![[NSFileManager defaultManager] fileExistsAtPath:path isDirectory:&isFolder] || !isFolder) { return false; }
        NSURL* const url = [NSURL fileURLWithPath:path isDirectory:YES];
        if (macos::IsMainThread()) { return OpenInWorkspace(url); }
        macos::RunOnMainThread([url] {
            if (!OpenInWorkspace(url)) { Log("ERROR: Could not open a folder in Finder."); }
        });
        return true;
    }
}

bool OpenUrl(const std::string& url) {
    @autoreleasepool {
        NSString* const text = ToNSString(url);
        NSURL* const link = text.length > 0 ? [NSURL URLWithString:text] : nil;
        if (link.scheme.length == 0) { return false; }
        if (macos::IsMainThread()) { return OpenInWorkspace(link); }
        macos::RunOnMainThread([link] {
            if (!OpenInWorkspace(link)) { Log("ERROR: Could not open a link in the browser."); }
        });
        return true;
    }
}

FileDialogResult ShowFileDialog(const FileDialogOptions& options) {
    return macos::IsMainThread() ? ShowPanelOnMainThread(options) : ShowPanelFromOtherThread(options);
}

} // namespace platform
