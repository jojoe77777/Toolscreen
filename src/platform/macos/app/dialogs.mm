#include "dialogs.h"

#include "install_script.h"

using namespace installer;

namespace {

constexpr CGFloat kTextWidth = 440.0;
constexpr CGFloat kMargin = 20.0;

NSColor* GetColor(Mood mood) {
    switch (mood) {
    case Mood::Success: return [NSColor colorWithSRGBRed:76 / 255.0 green:175 / 255.0 blue:80 / 255.0 alpha:1.0];
    case Mood::Warning: return [NSColor colorWithSRGBRed:255 / 255.0 green:167 / 255.0 blue:38 / 255.0 alpha:1.0];
    case Mood::Failure: return [NSColor colorWithSRGBRed:239 / 255.0 green:83 / 255.0 blue:80 / 255.0 alpha:1.0];
    case Mood::Plain: break;
    }
    return NSColor.labelColor;
}

NSString* GetMark(Mood mood) {
    switch (mood) {
    case Mood::Success: return @"✓ ";
    case Mood::Warning: return @"⚠ ";
    case Mood::Failure: return @"✗ ";
    case Mood::Plain: break;
    }
    return @"";
}

NSAttributedString* MakeText(NSString* text, CGFloat size, NSColor* color) {
    NSMutableAttributedString* const result = [[NSMutableAttributedString alloc] init];
    bool isBold = false;
    for (NSString* part in [[text stringByReplacingOccurrencesOfString:@"</b>" withString:@"<b>"] componentsSeparatedByString:@"<b>"]) {
        NSDictionary* const style = @{
            NSFontAttributeName : isBold ? [NSFont boldSystemFontOfSize:size] : [NSFont systemFontOfSize:size],
            NSForegroundColorAttributeName : color,
        };
        [result appendAttributedString:[[NSAttributedString alloc] initWithString:part attributes:style]];
        isBold = !isBold;
    }
    return result;
}

NSTextField* MakeLabel(NSAttributedString* text) {
    NSTextField* const label = [NSTextField wrappingLabelWithString:@""];
    label.attributedStringValue = text;
    label.selectable = NO;
    [label.widthAnchor constraintEqualToConstant:kTextWidth].active = YES;
    return label;
}

} // namespace

@implementation ToolscreenDialog {
    NSTextField* _heading;
    NSStackView* _head;
    NSStackView* _body;
    void (^_headingAction)(NSButton*);
}

- (instancetype)initWithDialog:(const Dialog&)dialog {
    self = [super init];
    if (!self) { return nil; }
    _window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 480, 200)
                                          styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
                                            backing:NSBackingStoreBuffered
                                              defer:NO];
    _window.releasedWhenClosed = NO;
    _window.title = dialog.title;
    _window.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    if (dialog.floats) { _window.level = NSFloatingWindowLevel; }
    // The close button ends the dialog without an answer.
    [_window standardWindowButton:NSWindowCloseButton].target = self;
    [_window standardWindowButton:NSWindowCloseButton].action = @selector(close:);

    _heading = [NSTextField labelWithString:@""];
    _heading.font = [NSFont boldSystemFontOfSize:17.0];
    [self setHeading:dialog.heading mood:dialog.mood];
    _head = [NSStackView stackViewWithViews:@[]];
    [_head addView:_heading inGravity:NSStackViewGravityLeading];
    _body = [NSStackView stackViewWithViews:@[ _head ]];
    _body.orientation = NSUserInterfaceLayoutOrientationVertical;
    _body.alignment = NSLayoutAttributeLeading;
    _body.spacing = 8.0;
    [_head.widthAnchor constraintEqualToConstant:kTextWidth].active = YES;
    [_body setCustomSpacing:14.0 afterView:_head];
    for (NSString* line : dialog.lines) { [_body addArrangedSubview:MakeLabel(MakeText(line, 13.0, NSColor.labelColor))]; }
    if (dialog.smallPrint) { [_body addArrangedSubview:MakeLabel(MakeText(dialog.smallPrint, 11.0, NSColor.secondaryLabelColor))]; }

    NSStackView* const buttons = [NSStackView stackViewWithViews:@[]];
    buttons.spacing = 12.0;
    [dialog.buttons enumerateObjectsUsingBlock:^(NSString* title, NSUInteger index, BOOL*) {
        NSButton* const button = [NSButton buttonWithTitle:title target:self action:@selector(answer:)];
        button.tag = static_cast<NSInteger>(index);
        if (index == dialog.defaultButton) { button.keyEquivalent = @"\r"; }
        [button.widthAnchor constraintGreaterThanOrEqualToConstant:90.0].active = YES;
        [buttons addArrangedSubview:button];
    }];
    NSStackView* const all = [NSStackView stackViewWithViews:@[ _body, buttons ]];
    all.orientation = NSUserInterfaceLayoutOrientationVertical;
    all.alignment = NSLayoutAttributeCenterX;
    all.spacing = 20.0;
    all.edgeInsets = NSEdgeInsetsMake(kMargin, kMargin, kMargin, kMargin);
    [all.widthAnchor constraintEqualToConstant:kTextWidth + 2 * kMargin].active = YES;
    _window.contentView = all;
    return self;
}

- (void)addHeadingButton:(NSString*)title action:(void (^)(NSButton*))action {
    _headingAction = action;
    NSButton* const button = [NSButton buttonWithTitle:title target:self action:@selector(pressHeadingButton:)];
    [_head addView:button inGravity:NSStackViewGravityTrailing];
}

- (void)addView:(NSView*)view {
    [view.widthAnchor constraintEqualToConstant:kTextWidth].active = YES;
    [_body addArrangedSubview:view];
}

- (void)setHeading:(NSString*)heading mood:(Mood)mood {
    _heading.stringValue = [GetMark(mood) stringByAppendingString:heading];
    _heading.textColor = GetColor(mood);
}

- (NSInteger)run {
    [_window setContentSize:_window.contentView.fittingSize];
    [_window center];
    [NSApp activateIgnoringOtherApps:YES];
    const NSModalResponse answer = [NSApp runModalForWindow:_window];
    [_window orderOut:nil];
    return answer;
}

- (void)pressHeadingButton:(NSButton*)button { _headingAction(button); }
- (void)answer:(NSButton*)button { [NSApp stopModalWithCode:button.tag]; }
- (void)close:(id)sender { [NSApp stopModalWithCode:kClosed]; }

@end

namespace installer {

NSInteger ShowDialog(const Dialog& dialog) { return [[[ToolscreenDialog alloc] initWithDialog:dialog] run]; }

void ShowError(NSString* error) {
    ShowDialog({ .title = MakeTitle(@"Error"),
                 .heading = @"Installation Failed",
                 .mood = Mood::Failure,
                 .lines = { error } });
}

} // namespace installer
