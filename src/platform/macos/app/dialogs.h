#pragma once

#import <AppKit/AppKit.h>

#include <cstdint>
#include <vector>

// The windows of the installer. They look and read like those of the Windows installer. Main thread.
namespace installer {

enum class Icon { Done, Failed, Info, Folder, Bin, Download };
enum class ButtonStyle { Main, Normal, Destructive };

struct Block {
    enum class Kind { Text, Small, Path, Launchers, Progress };
    Kind kind = Kind::Text;
    NSString* text = @"";
};

struct Button {
    NSString* title = @"";
    ButtonStyle style = ButtonStyle::Main;
};

struct Dialog {
    Icon icon = Icon::Info;
    NSString* heading = @"";
    std::vector<Block> blocks;
    // From left to right
    std::vector<Button> buttons;
    NSInteger defaultButton = 0;
    NSString* link = nil;
    NSURL* page = nil; // Of the link. Without one, the link ends the dialog.
    bool floats = false; // Above the launcher, which can keep the focus
};

constexpr NSInteger kClosed = -1;
constexpr NSInteger kLink = -2;

// A word that the installer fills in: brighter than the text around it.
NSString* Fill(NSString* text);
// On one line: the home folder as "~", and "…" for the folders in the middle that do not fit.
NSString* ShortenPath(NSString* path);

// Returns the button, kLink or kClosed.
NSInteger ShowDialog(const Dialog& dialog);

} // namespace installer

// A dialog that changes while it is open.
@interface ToolscreenDialog : NSObject
@property(readonly) NSWindow* window;
- (instancetype)initWithDialog:(const installer::Dialog&)dialog;
- (void)setDownloaded:(int64_t)bytes of:(int64_t)total;
- (NSInteger)run;
@end
