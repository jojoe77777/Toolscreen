#include "dialogs.h"

#include "install_script.h"

#include <CoreText/CoreText.h>
#include <algorithm>
#include <utility>

using namespace installer;

namespace {

constexpr CGFloat kWidth = 460.0;
constexpr CGFloat kMargin = 20.0;
constexpr CGFloat kTextWidth = kWidth - 2 * kMargin;
constexpr CGFloat kGap = 10.0;
constexpr CGFloat kLineHeight = 1.45;
constexpr unichar kFillStart = 0x01;
constexpr unichar kFillEnd = 0x02;

NSColor* Color(unsigned rgb) {
    return [NSColor colorWithSRGBRed:((rgb >> 16) & 0xff) / 255.0 green:((rgb >> 8) & 0xff) / 255.0 blue:(rgb & 0xff) / 255.0 alpha:1.0];
}
NSColor* Background() { return Color(0x151619); }
NSColor* Ink() { return Color(0xf1f1f3); }
NSColor* Muted() { return Color(0xa9aab1); }
NSColor* Dim() { return Color(0x8f9098); }

// macOS itself finds another font for characters that Figtree does not have.
NSFont* Font(CGFloat size, NSString* weight) {
    static const bool isLoaded = [] {
        for (NSURL* file in [NSBundle.mainBundle URLsForResourcesWithExtension:@"ttf" subdirectory:@"fonts"]) {
            CTFontManagerRegisterFontsForURL((__bridge CFURLRef)file, kCTFontManagerScopeProcess, nullptr);
        }
        return true;
    }();
    (void)isLoaded;
    if (NSFont* const font = [NSFont fontWithName:[@"Figtree-" stringByAppendingString:weight] size:size]) { return font; }
    return [NSFont systemFontOfSize:size weight:[weight isEqualToString:@"Regular"] ? NSFontWeightRegular : NSFontWeightSemibold];
}

NSAttributedString* MakeText(NSString* text, NSFont* font, NSColor* color, CGFloat lineHeight) {
    const CGFloat height = std::round(font.pointSize * lineHeight);
    NSMutableParagraphStyle* const paragraph = [[NSMutableParagraphStyle alloc] init];
    paragraph.minimumLineHeight = height;
    paragraph.maximumLineHeight = height;
    NSDictionary* const style = @{
        NSFontAttributeName : font,
        NSForegroundColorAttributeName : color,
        NSParagraphStyleAttributeName : paragraph,
        // A fixed line height puts all the extra space above the letters.
        NSBaselineOffsetAttributeName : @((height - (font.ascender - font.descender)) / 4.0),
    };
    NSMutableAttributedString* const result = [[NSMutableAttributedString alloc] initWithString:text attributes:style];
    NSRange start;
    while ((start = [result.string rangeOfString:[NSString stringWithCharacters:&kFillStart length:1]]).length > 0) {
        [result deleteCharactersInRange:start];
        const NSRange end = [result.string rangeOfString:[NSString stringWithCharacters:&kFillEnd length:1]];
        [result deleteCharactersInRange:end];
        [result addAttribute:NSForegroundColorAttributeName value:Ink() range:NSMakeRange(start.location, end.location - start.location)];
    }
    return result;
}

NSTextField* MakeLabel(NSAttributedString* text, CGFloat width) {
    NSTextField* const label = [NSTextField wrappingLabelWithString:@""];
    label.attributedStringValue = text;
    label.selectable = NO;
    if (width > 0) { [label.widthAnchor constraintEqualToConstant:width].active = YES; }
    return label;
}

NSString* Shorten(NSString* path, NSFont* font) {
    path = path.stringByAbbreviatingWithTildeInPath;
    const auto fits = [&](NSString* text) { return [text sizeWithAttributes:@{ NSFontAttributeName : font }].width <= kTextWidth - 6; };
    NSArray<NSString*>* const parts = path.pathComponents;
    for (NSUInteger kept = 2; !fits(path) && parts.count > 4 && kept > 0; --kept) {
        NSArray<NSString*>* const start = [parts subarrayWithRange:NSMakeRange(0, kept)];
        NSArray<NSString*>* const end = [parts subarrayWithRange:NSMakeRange(parts.count - 2, 2)];
        path = [NSString pathWithComponents:[[start arrayByAddingObject:@"…"] arrayByAddingObjectsFromArray:end]];
    }
    return path;
}

// Each launcher, and what opens the folder of an instance there
NSView* MakeLaunchers() {
    NSFont* const font = Font(13.0, @"Regular");
    NSMutableArray<NSArray<NSView*>*>* const rows = [NSMutableArray array];
    for (NSArray<NSString*>* row in @[ @[ @"Prism Launcher:", @"Folder", @"MultiMC:", @"Instance Folder" ],
                                       @[ @"ATLauncher:", @"Open Folder", @"Modrinth App:", @"⋮ Open folder" ] ]) {
        NSMutableArray<NSView*>* const views = [NSMutableArray array];
        for (NSUInteger i = 0; i < row.count; ++i) { [views addObject:MakeLabel(MakeText(row[i], font, i % 2 ? Ink() : Muted(), kLineHeight), 0)]; }
        [rows addObject:views];
    }
    constexpr CGFloat kColumnGap = 12.0;
    CGFloat rest = kTextWidth - 3 * kColumnGap; // For the second column
    for (NSUInteger column = 0; column < 4; ++column) {
        CGFloat width = 0;
        for (NSArray<NSView*>* views in rows) { width = std::max(width, views[column].fittingSize.width); }
        if (column != 1) { rest -= width; }
    }
    NSGridView* const grid = [NSGridView gridViewWithViews:rows];
    grid.rowSpacing = 5.0;
    grid.columnSpacing = kColumnGap;
    [grid columnAtIndex:1].width = rest;
    return grid;
}

} // namespace

@interface ToolscreenIcon : NSView
@property Icon icon;
@end

@implementation ToolscreenIcon
- (BOOL)isFlipped { return YES; }
- (NSSize)intrinsicContentSize { return NSMakeSize(20, 20); }
- (void)drawRect:(NSRect)rect {
    NSBezierPath* const path = [NSBezierPath bezierPath];
    path.lineWidth = 1.6;
    path.lineCapStyle = NSLineCapStyleRound;
    path.lineJoinStyle = NSLineJoinStyleRound;
    const auto lines = [&](std::initializer_list<NSPoint> points) {
        const NSPoint* point = points.begin();
        [path moveToPoint:*point];
        while (++point != points.end()) { [path lineToPoint:*point]; }
    };
    unsigned color = 0xe0a63a;
    if (_icon != Icon::Folder && _icon != Icon::Bin) { [path appendBezierPathWithOvalInRect:NSMakeRect(1.8, 1.8, 16.4, 16.4)]; }
    switch (_icon) {
    case Icon::Done:
        color = 0x4cc38a;
        lines({ { 6.4, 10.3 }, { 8.9, 12.8 }, { 13.6, 7.6 } });
        break;
    case Icon::Failed:
        color = 0xf0626c;
        lines({ { 7.3, 7.3 }, { 12.7, 12.7 } });
        lines({ { 12.7, 7.3 }, { 7.3, 12.7 } });
        break;
    case Icon::Info:
        lines({ { 10, 5.8 }, { 10, 10.8 } });
        lines({ { 10, 13.9 }, { 10, 14 } });
        break;
    case Icon::Download:
        color = 0x6ea2ec;
        lines({ { 10, 6 }, { 10, 13.4 } });
        lines({ { 6.9, 10.5 }, { 10, 13.6 }, { 13.1, 10.5 } });
        break;
    case Icon::Folder: {
        const NSPoint corners[] = { { 2, 3.8 }, { 7.3, 3.8 }, { 9.3, 6.1 }, { 18, 6.1 }, { 18, 16.2 }, { 2, 16.2 } };
        const CGFloat radii[] = { 1.4, 0.2, 0.2, 1.4, 1.4, 1.4 };
        [path moveToPoint:NSMakePoint(2, 10)];
        for (int i = 0; i < 6; ++i) { [path appendBezierPathWithArcFromPoint:corners[i] toPoint:corners[(i + 1) % 6] radius:radii[i]]; }
        [path closePath];
        break;
    }
    case Icon::Bin:
        color = 0xf0626c;
        lines({ { 3.4, 5.3 }, { 16.6, 5.3 } });
        lines({ { 7.6, 5.1 }, { 7.6, 3.2 }, { 12.4, 3.2 }, { 12.4, 5.1 } });
        lines({ { 5, 5.5 }, { 5.8, 16.8 }, { 14.2, 16.8 }, { 15, 5.5 } });
        lines({ { 8.4, 8.8 }, { 8.4, 13.6 } });
        lines({ { 11.6, 8.8 }, { 11.6, 13.6 } });
        break;
    }
    [Color(color) setStroke];
    [path stroke];
}
@end

@interface ToolscreenProgress : NSView
@property(nonatomic) double share;
@end

@implementation ToolscreenProgress
- (NSSize)intrinsicContentSize { return NSMakeSize(kTextWidth, 6); }
- (void)setShare:(double)share {
    _share = std::clamp(share, 0.0, 1.0);
    self.needsDisplay = YES;
}
- (void)drawRect:(NSRect)rect {
    NSRect bar = self.bounds;
    [Color(0x2b2c32) setFill];
    [[NSBezierPath bezierPathWithRoundedRect:bar xRadius:3 yRadius:3] fill];
    if (_share <= 0) { return; }
    bar.size.width = std::max(6.0, bar.size.width * _share);
    [Color(0xe6e6ea) setFill];
    [[NSBezierPath bezierPathWithRoundedRect:bar xRadius:3 yRadius:3] fill];
}
- (BOOL)isAccessibilityElement { return YES; }
- (NSAccessibilityRole)accessibilityRole { return NSAccessibilityProgressIndicatorRole; }
- (id)accessibilityValue { return @(_share); }
@end

// AppKit would draw its own button around the title.
@interface ToolscreenButton : NSButton
@property ButtonStyle style;
@property BOOL isLink;
@end

@implementation ToolscreenButton {
    BOOL _isHovered;
}
- (NSAttributedString*)text {
    if (_isLink) {
        return [[NSAttributedString alloc] initWithString:self.title
                                               attributes:@{
                                                   NSFontAttributeName : Font(13.5, @"Regular"),
                                                   NSForegroundColorAttributeName : _isHovered ? Ink() : Muted(),
                                               }];
    }
    NSColor* const color = _style == ButtonStyle::Main ? Background() : _style == ButtonStyle::Destructive ? NSColor.whiteColor : Ink();
    return [[NSAttributedString alloc] initWithString:self.title
                                           attributes:@{ NSFontAttributeName : Font(13.5, @"Medium"), NSForegroundColorAttributeName : color }];
}
- (NSSize)intrinsicContentSize {
    const CGFloat width = std::ceil(self.text.size.width);
    return NSMakeSize(_isLink ? width : std::max(80.0, width + 28.0), 32);
}
- (void)drawRect:(NSRect)rect {
    NSAttributedString* const text = self.text;
    const NSSize size = text.size;
    const NSRect bounds = self.bounds;
    if (!_isLink) {
        NSBezierPath* const shape = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(bounds, 0.5, 0.5) xRadius:6 yRadius:6];
        const unsigned fill = _style == ButtonStyle::Main ? 0xe6e6ea : _style == ButtonStyle::Destructive ? 0xc83a45 : 0x24252a;
        NSColor* color = Color(fill);
        if (self.isHighlighted) {
            color = [color blendedColorWithFraction:0.14 ofColor:NSColor.blackColor];
        } else if (_isHovered) {
            color = [color blendedColorWithFraction:_style == ButtonStyle::Main ? 0.6 : 0.08 ofColor:NSColor.whiteColor];
        }
        [color setFill];
        [shape fill];
        [(_style == ButtonStyle::Normal ? Color(0x383a41) : color) setStroke];
        [shape stroke];
    }
    const NSPoint origin = NSMakePoint(_isLink ? 0 : std::round((bounds.size.width - size.width) / 2), std::round((bounds.size.height - size.height) / 2) - 1);
    [text drawAtPoint:origin];
    if (_isLink) {
        [Color(0x4a4b53) setFill];
        NSRectFill(NSMakeRect(0, origin.y + size.height + 1, size.width, 1));
    }
}
- (void)drawFocusRingMask { [[NSBezierPath bezierPathWithRoundedRect:self.focusRingMaskBounds xRadius:6 yRadius:6] fill]; }
- (NSRect)focusRingMaskBounds { return self.bounds; }
- (void)resetCursorRects {
    if (_isLink) { [self addCursorRect:self.bounds cursor:NSCursor.pointingHandCursor]; }
}
- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    for (NSTrackingArea* area in self.trackingAreas) { [self removeTrackingArea:area]; }
    [self addTrackingArea:[[NSTrackingArea alloc] initWithRect:NSZeroRect
                                                       options:NSTrackingMouseEnteredAndExited | NSTrackingActiveAlways | NSTrackingInVisibleRect
                                                         owner:self
                                                      userInfo:nil]];
}
- (void)mouseEntered:(NSEvent*)event {
    _isHovered = YES;
    self.needsDisplay = YES;
}
- (void)mouseExited:(NSEvent*)event {
    _isHovered = NO;
    self.needsDisplay = YES;
}
@end

@interface ToolscreenWindow : NSWindow
@end

@implementation ToolscreenWindow
- (void)keyDown:(NSEvent*)event {
    if (event.keyCode == 53 /* Escape */) {
        [[self standardWindowButton:NSWindowCloseButton] performClick:nil];
    } else {
        [super keyDown:event];
    }
}
@end

@implementation ToolscreenDialog {
    ToolscreenProgress* _progress;
    NSTextField* _size;
    NSURL* _page;
}

- (NSView*)makeBlock:(const Block&)block {
    switch (block.kind) {
    case Block::Kind::Text: return MakeLabel(MakeText(block.text, Font(14.0, @"Regular"), Muted(), kLineHeight), kTextWidth);
    case Block::Kind::Small: return MakeLabel(MakeText(block.text, Font(13.0, @"Regular"), Muted(), kLineHeight), kTextWidth);
    case Block::Kind::Path: return MakeLabel(MakeText(block.text, Font(13.0, @"Regular"), Dim(), kLineHeight), kTextWidth);
    case Block::Kind::Launchers: return MakeLaunchers();
    case Block::Kind::Progress: break;
    }
    _progress = [[ToolscreenProgress alloc] init];
    _size = MakeLabel(MakeText(@" ", Font(13.0, @"Regular"), Muted(), kLineHeight), kTextWidth);
    NSStackView* const both = [NSStackView stackViewWithViews:@[ _progress, _size ]];
    both.orientation = NSUserInterfaceLayoutOrientationVertical;
    both.alignment = NSLayoutAttributeLeading;
    both.spacing = kGap;
    return both;
}

- (ToolscreenButton*)makeButton:(NSString*)title tag:(NSInteger)tag {
    ToolscreenButton* const button = [[ToolscreenButton alloc] init];
    button.title = title;
    button.tag = tag;
    button.bordered = NO;
    button.target = self;
    button.action = @selector(answer:);
    return button;
}

- (instancetype)initWithDialog:(const Dialog&)dialog {
    self = [super init];
    if (!self) { return nil; }
    _page = dialog.page;
    _window = [[ToolscreenWindow alloc] initWithContentRect:NSMakeRect(0, 0, kWidth, 200)
                                                  styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
                                                    backing:NSBackingStoreBuffered
                                                      defer:NO];
    _window.releasedWhenClosed = NO;
    _window.title = [@"Toolscreen " stringByAppendingString:GetAppVersion()];
    _window.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    _window.backgroundColor = Background();
    _window.titlebarAppearsTransparent = YES;
    if (dialog.floats) { _window.level = NSFloatingWindowLevel; }
    // The close button ends the dialog without an answer.
    NSButton* const close = [_window standardWindowButton:NSWindowCloseButton];
    close.target = self;
    close.action = @selector(close:);
    close.enabled = !dialog.buttons.empty();

    ToolscreenIcon* const icon = [[ToolscreenIcon alloc] init];
    icon.icon = dialog.icon;
    NSTextField* const heading = MakeLabel(MakeText(dialog.heading, Font(18.0, @"SemiBold"), Ink(), 1.3), kTextWidth - 29.0);
    NSStackView* const head = [NSStackView stackViewWithViews:@[ icon, heading ]];
    head.alignment = NSLayoutAttributeTop;
    head.spacing = 9.0;
    [icon.topAnchor constraintEqualToAnchor:heading.topAnchor constant:2.0].active = YES;

    NSStackView* const all = [NSStackView stackViewWithViews:@[ head ]];
    all.orientation = NSUserInterfaceLayoutOrientationVertical;
    all.alignment = NSLayoutAttributeLeading;
    all.spacing = kGap;
    all.edgeInsets = NSEdgeInsetsMake(kGap, kMargin, 18.0, kMargin);
    NSView* last = head;
    for (const Block& block : dialog.blocks) {
        last = [self makeBlock:block];
        [all addArrangedSubview:last];
    }

    if (!dialog.buttons.empty()) {
        NSStackView* const footer = [NSStackView stackViewWithViews:@[]];
        footer.spacing = 8.0;
        if (dialog.link) {
            ToolscreenButton* const link = [self makeButton:dialog.link tag:kLink];
            link.isLink = YES;
            [footer addView:link inGravity:NSStackViewGravityLeading];
        }
        NSInteger index = 0;
        for (const Button& button : dialog.buttons) {
            ToolscreenButton* const view = [self makeButton:button.title tag:index];
            view.style = button.style;
            if (index == dialog.defaultButton) { view.keyEquivalent = @"\r"; }
            [footer addView:view inGravity:NSStackViewGravityTrailing];
            ++index;
        }
        [footer.widthAnchor constraintEqualToConstant:kTextWidth].active = YES;
        [all setCustomSpacing:16.0 afterView:last];
        [all addArrangedSubview:footer];
    }
    [all.widthAnchor constraintEqualToConstant:kWidth].active = YES;
    _window.contentView = all;
    return self;
}

- (void)setDownloaded:(int64_t)bytes of:(int64_t)total {
    constexpr double kMegabyte = 1024.0 * 1024.0;
    _progress.share = total > 0 ? static_cast<double>(bytes) / static_cast<double>(total) : 0.0;
    NSString* const text = [NSString stringWithFormat:@"%.1f MB of %.1f MB", bytes / kMegabyte, total / kMegabyte];
    _size.attributedStringValue = MakeText(text, Font(13.0, @"Regular"), Muted(), kLineHeight);
}

- (NSInteger)run {
    [_window setContentSize:_window.contentView.fittingSize];
    [_window center];
    [NSApp activateIgnoringOtherApps:YES];
    const NSModalResponse answer = [NSApp runModalForWindow:_window];
    [_window orderOut:nil];
    return answer;
}

- (void)answer:(NSButton*)button {
    if (button.tag == kLink && _page) {
        [NSWorkspace.sharedWorkspace openURL:_page];
    } else {
        [NSApp stopModalWithCode:button.tag];
    }
}
- (void)close:(id)sender { [NSApp stopModalWithCode:kClosed]; }

@end

namespace installer {

NSString* Fill(NSString* text) { return [NSString stringWithFormat:@"%C%@%C", kFillStart, text, kFillEnd]; }

NSString* ShortenPath(NSString* path) { return Shorten(path, Font(13.0, @"Regular")); }

NSInteger ShowDialog(const Dialog& dialog) { return [[[ToolscreenDialog alloc] initWithDialog:dialog] run]; }

} // namespace installer
