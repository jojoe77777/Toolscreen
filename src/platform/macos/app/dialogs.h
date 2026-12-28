#pragma once

#import <AppKit/AppKit.h>

#include <vector>

// Dark windows with the texts of the Windows installer. Main thread.
namespace installer {

enum class Mood { Success, Warning, Failure, Plain };

// Lines of body text. The marks <b> and </b> print bold.
struct Dialog {
    NSString* title = @"";
    NSString* heading = @"";
    Mood mood = Mood::Plain;
    std::vector<NSString*> lines;
    NSString* smallPrint = nil;
    NSArray<NSString*>* buttons = @[ @"OK" ];
    NSUInteger defaultButton = 0;
    bool floats = false; // Above the launcher, which can keep the focus
};

constexpr NSInteger kClosed = -1;

// Returns the button, or kClosed.
NSInteger ShowDialog(const Dialog& dialog);

void ShowError(NSString* error);

} // namespace installer

// A dialog that changes while it is open.
@interface ToolscreenDialog : NSObject
@property(readonly) NSWindow* window;
- (instancetype)initWithDialog:(const installer::Dialog&)dialog;
// A small button next to the heading
- (void)addHeadingButton:(NSString*)title action:(void (^)(NSButton* button))action;
- (void)addView:(NSView*)view;
- (void)setHeading:(NSString*)heading mood:(installer::Mood)mood;
- (NSInteger)run;
@end
