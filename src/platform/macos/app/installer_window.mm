#include "installer_window.h"

#include "install_script.h"

#include <algorithm>
#include <utility>
#include <vector>

using namespace installer;

namespace {

constexpr CGFloat kMargin = 20.0;
constexpr CGFloat kMinWidth = 480.0;

struct Row {
    Instance instance;
    bool isChecked = false;
};

NSTextField* MakeText(NSString* text, NSFont* font, NSColor* color) {
    NSTextField* const field = [NSTextField wrappingLabelWithString:text];
    field.font = font;
    field.textColor = color;
    field.selectable = NO;
    return field;
}

NSStackView* MakeStack(NSUserInterfaceLayoutOrientation orientation, NSArray<NSView*>* views) {
    NSStackView* const stack = [NSStackView stackViewWithViews:views];
    stack.orientation = orientation;
    stack.spacing = 10.0;
    stack.alignment = orientation == NSUserInterfaceLayoutOrientationVertical ? NSLayoutAttributeLeading : NSLayoutAttributeCenterY;
    return stack;
}

// install.sh names the folder of an instance like this.
NSString* NormalizeFolder(NSString* folder) {
    NSString* const path = folder.stringByResolvingSymlinksInPath;
    for (NSString* file in @[ @"instance.cfg", @"instance.json" ]) {
        if ([NSFileManager.defaultManager fileExistsAtPath:[path stringByAppendingPathComponent:file]]) { return path; }
    }
    NSString* const last = path.lastPathComponent;
    return [last isEqualToString:@"minecraft"] || [last isEqualToString:@".minecraft"] ? path.stringByDeletingLastPathComponent : path;
}

Row* FindRow(std::vector<Row>& rows, NSString* folder) {
    NSString* const wanted = NormalizeFolder(folder);
    const auto found = std::find_if(rows.begin(), rows.end(), [&](const Row& row) { return [NormalizeFolder(row.instance.folder) isEqualToString:wanted]; });
    return found == rows.end() ? nullptr : &*found;
}

NSURL* GetInstalledApp(const Installation& installation) {
    return [NSURL fileURLWithPath:[installation.folder stringByAppendingPathComponent:@"Toolscreen.app"]];
}

bool IsInstalledAppNewer(const Installation& installation) {
    return installation.version.length > 0 && CompareVersions(ReadAppVersion(GetInstalledApp(installation)), GetAppVersion()) > 0;
}

// Unlike a block on the main queue, this one can open a dialog. The main queue stands still until its block returns, and the dialog
// needs it.
void RunOnMainThread(void (^block)(void)) {
    CFRunLoopPerformBlock(CFRunLoopGetMain(), kCFRunLoopCommonModes, block);
    CFRunLoopWakeUp(CFRunLoopGetMain());
}

NSString* GetNoUpdateCheckFile(const Installation& installation) {
    return [installation.folder stringByAppendingPathComponent:@"no-update-check"];
}

} // namespace

namespace installer {

void ShowError(NSString* title, NSString* text) {
    NSAlert* const alert = [[NSAlert alloc] init];
    alert.alertStyle = NSAlertStyleWarning;
    alert.messageText = title;
    alert.informativeText = text;
    [alert runModal];
}

NSString* InstallUpdateWithProgress(const Release& release) {
    NSProgressIndicator* const bar = [[NSProgressIndicator alloc] init];
    bar.indeterminate = NO;
    bar.maxValue = 1.0;
    NSTextField* const text = [NSTextField labelWithString:[NSString stringWithFormat:@"Downloading Toolscreen %@…", release.version]];
    NSStackView* const stack = MakeStack(NSUserInterfaceLayoutOrientationVertical, @[ text, bar ]);
    stack.edgeInsets = NSEdgeInsetsMake(kMargin, kMargin, kMargin, kMargin);
    [bar.widthAnchor constraintEqualToConstant:320.0].active = YES;

    NSWindow* const window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 360, 90)
                                                         styleMask:NSWindowStyleMaskTitled
                                                           backing:NSBackingStoreBuffered
                                                             defer:NO];
    window.releasedWhenClosed = NO;
    window.title = @"Toolscreen";
    window.contentView = stack;
    window.level = NSFloatingWindowLevel;
    [window center];

    __block NSString* problem = nil;
    const Release copy = release;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSString* const result = InstallUpdate(copy, ^(double share) {
            dispatch_async(dispatch_get_main_queue(), ^{
                bar.doubleValue = share;
                if (share >= 1.0) { text.stringValue = [NSString stringWithFormat:@"Installing Toolscreen %@…", copy.version]; }
            });
        });
        dispatch_async(dispatch_get_main_queue(), ^{
            problem = result;
            [NSApp stopModal];
        });
    });
    [NSApp runModalForWindow:window];
    [window close];
    return problem;
}

} // namespace installer

@implementation ToolscreenInstallerWindow {
    Installation _installation;
    std::vector<Row> _rows;
    UpdateSearch _update;
    BOOL _busy;

    NSTableView* _table;
    NSTextField* _status;
    NSTextField* _noInstances;
    NSButton* _add;
    NSButton* _install;
    NSButton* _uninstall;
    NSButton* _checkForUpdates;
    NSButton* _updateChecks;
    NSProgressIndicator* _spinner;
}

- (instancetype)init {
    NSWindow* const window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 520, 480)
                                                         styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                                                   NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable
                                                           backing:NSBackingStoreBuffered
                                                             defer:NO];
    window.title = @"Toolscreen";
    window.minSize = NSMakeSize(kMinWidth, 420);
    self = [super initWithWindow:window];
    if (!self) { return nil; }
    window.delegate = self;
    [self addViews];
    [window center];
    [self setBusy:YES text:@"Looking for instances…"];
    [self reloadKeepingChoices:NO then:^{ [self searchForUpdate:NO]; }];
    return self;
}

- (NSButton*)buttonWithTitle:(NSString*)title action:(SEL)action {
    NSButton* const button = [NSButton buttonWithTitle:title target:self action:action];
    [button setContentCompressionResistancePriority:NSLayoutPriorityRequired forOrientation:NSLayoutConstraintOrientationHorizontal];
    return button;
}

- (void)addViews {
    NSImageView* const icon = [NSImageView imageViewWithImage:NSApp.applicationIconImage];
    [icon.widthAnchor constraintEqualToConstant:64.0].active = YES;
    [icon.heightAnchor constraintEqualToConstant:64.0].active = YES;
    _status = MakeText(@"", [NSFont systemFontOfSize:NSFont.systemFontSize], NSColor.secondaryLabelColor);
    _spinner = [[NSProgressIndicator alloc] init];
    _spinner.style = NSProgressIndicatorStyleSpinning;
    _spinner.controlSize = NSControlSizeSmall;
    _spinner.displayedWhenStopped = NO;
    NSTextField* const title = MakeText([@"Toolscreen " stringByAppendingString:GetAppVersion()], [NSFont boldSystemFontOfSize:20.0], NSColor.labelColor);
    NSStackView* const head = MakeStack(NSUserInterfaceLayoutOrientationHorizontal,
                                        @[ icon, MakeStack(NSUserInterfaceLayoutOrientationVertical, @[ title, _status ]), _spinner ]);

    _table = [[NSTableView alloc] init];
    [_table addTableColumn:[[NSTableColumn alloc] initWithIdentifier:@"instance"]];
    _table.headerView = nil;
    _table.rowHeight = 26.0;
    _table.selectionHighlightStyle = NSTableViewSelectionHighlightStyleNone;
    _table.dataSource = self;
    _table.delegate = self;
    NSScrollView* const list = [[NSScrollView alloc] init];
    list.documentView = _table;
    list.hasVerticalScroller = YES;
    list.borderType = NSBezelBorder;
    [list.heightAnchor constraintGreaterThanOrEqualToConstant:140.0].active = YES;

    _noInstances = MakeText(@"Found no instances of Prism Launcher or MultiMC. Add the folder of an instance.",
                            [NSFont systemFontOfSize:NSFont.smallSystemFontSize], NSColor.secondaryLabelColor);
    _add = [self buttonWithTitle:@"Add Instance Folder…" action:@selector(addFolder:)];
    _updateChecks = [NSButton checkboxWithTitle:@"Look for updates before each start of the game" target:self action:@selector(changeUpdateChecks:)];
    NSTextField* const warning = MakeText(@"This version is experimental. It is not cleared for speedrun.com or MCSR Ranked, so do not use it in runs.",
                                          [NSFont systemFontOfSize:NSFont.smallSystemFontSize], NSColor.secondaryLabelColor);

    _uninstall = [self buttonWithTitle:@"Uninstall…" action:@selector(uninstall:)];
    _checkForUpdates = [self buttonWithTitle:@"Check for Updates" action:@selector(checkForUpdates:)];
    _install = [self buttonWithTitle:@"Install" action:@selector(install:)];
    _install.keyEquivalent = @"\r";
    NSStackView* const buttons = MakeStack(NSUserInterfaceLayoutOrientationHorizontal, @[]);
    [buttons addView:_uninstall inGravity:NSStackViewGravityLeading];
    [buttons addView:_checkForUpdates inGravity:NSStackViewGravityLeading];
    [buttons addView:_install inGravity:NSStackViewGravityTrailing];

    NSStackView* const all = MakeStack(NSUserInterfaceLayoutOrientationVertical, @[
        head, MakeText(@"Use Toolscreen in these instances:", [NSFont systemFontOfSize:NSFont.systemFontSize], NSColor.labelColor), list, _noInstances,
        _add, _updateChecks, warning, buttons
    ]);
    all.edgeInsets = NSEdgeInsetsMake(kMargin, kMargin, kMargin, kMargin);
    self.window.contentView = all;
    for (NSView* view in @[ head, list, buttons ]) {
        [view.widthAnchor constraintEqualToAnchor:all.widthAnchor constant:-2 * kMargin].active = YES;
    }
    // Long texts continue on a second line. A constant fits, because a stack view drops other constraints of a hidden view.
    for (NSTextField* text in @[ _noInstances, warning ]) { [text.widthAnchor constraintLessThanOrEqualToConstant:kMinWidth - 2 * kMargin].active = YES; }
    [_status.widthAnchor constraintLessThanOrEqualToConstant:kMinWidth - 2 * kMargin - 110.0].active = YES;
}

// --- State ---

- (void)setBusy:(BOOL)busy text:(NSString*)text {
    _busy = busy;
    if (busy) {
        [_spinner startAnimation:nil];
    } else {
        [_spinner stopAnimation:nil];
    }
    if (text) { _status.stringValue = text; }
    [self refresh];
}

- (void)refresh {
    const BOOL installed = _installation.version.length > 0;
    _noInstances.hidden = _busy || !_rows.empty();
    _table.enabled = !_busy;
    _add.enabled = !_busy;
    _install.enabled = !_busy && [self hasChanges];
    _install.title = installed ? @"Apply" : @"Install";
    _uninstall.hidden = !installed;
    _uninstall.enabled = !_busy;
    _checkForUpdates.enabled = !_busy;
    _checkForUpdates.title = _update.found ? [@"Update to " stringByAppendingString:_update.release.version] : @"Check for Updates";
    _updateChecks.hidden = !installed;
    _updateChecks.enabled = !_busy;
    _updateChecks.state =
        [NSFileManager.defaultManager fileExistsAtPath:GetNoUpdateCheckFile(_installation)] ? NSControlStateValueOff : NSControlStateValueOn;
    [_table reloadData];
}

// The installed files can be older than this app, and then "Apply" brings them up to date.
- (BOOL)isOutdated { return _installation.version.length > 0 && CompareVersions(_installation.version, GetAppVersion()) < 0; }

- (BOOL)hasChanges {
    return [self isOutdated] || std::any_of(_rows.begin(), _rows.end(), [](const Row& row) { return row.isChecked != row.instance.isOn; });
}

- (NSString*)describeState {
    if (_installation.error.length > 0) { return [@"Could not look for instances: " stringByAppendingString:_installation.error]; }
    if (_installation.version.length == 0) { return @"Not installed. Choose the instances that should use it."; }
    const auto on = std::count_if(_rows.begin(), _rows.end(), [](const Row& row) { return row.instance.isOn; });
    if ([self isOutdated]) { return [NSString stringWithFormat:@"Version %@ is installed. Apply installs this one.", _installation.version]; }
    return [NSString stringWithFormat:@"Installed, and on for %ld %@.", static_cast<long>(on), on == 1 ? @"instance" : @"instances"];
}

- (void)reloadKeepingChoices:(BOOL)keepChoices then:(void (^)(void))then {
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        const Installation installation = ReadInstallation();
        RunOnMainThread(^{
            std::vector<Row> old = std::move(self->_rows);
            self->_installation = installation;
            self->_rows.clear();
            for (const Instance& instance : installation.instances) { self->_rows.push_back({ instance, instance.isOn }); }
            if (keepChoices) {
                for (const Row& row : old) {
                    if (Row* const known = FindRow(self->_rows, row.instance.folder)) {
                        known->isChecked = row.isChecked;
                    } else {
                        self->_rows.push_back(row);
                    }
                }
            }
            void (^const finish)(void) = ^{
                [self setBusy:NO text:[self describeState]];
                if (then) { then(); }
            };
            // An update replaces the installed app and not the one in the player's downloads, which hands over to it.
            if (IsInstalledAppNewer(installation)) {
                [self openInstalledAppOr:finish];
            } else {
                finish();
            }
        });
    });
}

- (void)openInstalledAppOr:(void (^)(void))otherwise {
    NSWorkspaceOpenConfiguration* const configuration = [NSWorkspaceOpenConfiguration configuration];
    configuration.createsNewApplicationInstance = YES;
    [NSWorkspace.sharedWorkspace openApplicationAtURL:GetInstalledApp(_installation)
                                        configuration:configuration
                                    completionHandler:^(NSRunningApplication* application, NSError* problem) {
                                        RunOnMainThread(^{
                                            if (application && !problem) {
                                                [NSApp terminate:nil];
                                            } else {
                                                otherwise();
                                            }
                                        });
                                    }];
}

// --- Buttons ---

// Runs the calls of install.sh one after the other, up to the first that fails.
- (void)runScript:(NSArray<NSArray<NSString*>*>*)calls installs:(BOOL)installs text:(NSString*)text errorTitle:(NSString*)errorTitle {
    _isChanging = YES;
    [self setBusy:YES text:text];
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        Result result{ .ok = true };
        {
            const InstallLock lock;
            // The start of a game can have installed an update since this window opened.
            if (installs && IsInstalledAppNewer(ReadInstallation())) {
                result = { .error = @"A newer version of Toolscreen is installed. Open that one: ~/.config/toolscreen/macos/Toolscreen.app" };
            }
            for (NSArray<NSString*>* call in calls) {
                if (!result.ok) { break; }
                result = RunInstallScript(call);
            }
        }
        const Result last = result;
        RunOnMainThread(^{
            self->_isChanging = NO;
            if (last.ok && WasThisAppDeleted()) { // Uninstalled itself
                NSAlert* const alert = [[NSAlert alloc] init];
                alert.messageText = @"Toolscreen is removed";
                alert.informativeText = @"Your settings are still there. To use Toolscreen again, download it again.";
                [alert runModal];
                [NSApp terminate:nil];
                return;
            }
            [self reloadKeepingChoices:installs && !last.ok then:^{
                if (!last.ok) { ShowError(errorTitle, last.error); }
            }];
        });
    });
}

- (void)install:(id)sender {
    NSMutableArray<NSString*>* const on = [NSMutableArray array];
    NSMutableArray<NSString*>* const off = [NSMutableArray arrayWithObject:@"--remove"];
    for (const Row& row : _rows) {
        if (row.isChecked == row.instance.isOn) { continue; }
        [row.isChecked ? on : off addObject:row.instance.folder];
    }
    NSMutableArray<NSArray<NSString*>*>* const calls = [NSMutableArray array];
    if (on.count > 0) {
        [calls addObject:on];
    } else if ([self isOutdated]) {
        [calls addObject:@[ @"--update" ]];
    }
    if (off.count > 1) { [calls addObject:off]; }
    if (calls.count > 0) { [self runScript:calls installs:YES text:@"Installing…" errorTitle:@"Toolscreen could not change everything"]; }
}

- (void)uninstall:(id)sender {
    NSAlert* const alert = [[NSAlert alloc] init];
    alert.messageText = @"Uninstall Toolscreen?";
    alert.informativeText = @"This turns it off in all instances and deletes the program. Your Toolscreen settings stay.";
    [alert addButtonWithTitle:@"Uninstall"];
    [alert addButtonWithTitle:@"Cancel"];
    if ([alert runModal] != NSAlertFirstButtonReturn) { return; }
    [self runScript:@[ @[ @"--uninstall" ] ] installs:NO text:@"Uninstalling…" errorTitle:@"Toolscreen is not removed completely"];
}

- (void)addFolder:(id)sender {
    NSOpenPanel* const panel = [NSOpenPanel openPanel];
    panel.canChooseFiles = NO;
    panel.canChooseDirectories = YES;
    panel.allowsMultipleSelection = YES;
    panel.showsHiddenFiles = YES; // MCSR Launcher keeps its instances in a hidden folder
    panel.message = @"Choose the folder of an instance of Prism Launcher, MultiMC or MCSR Launcher.";
    panel.prompt = @"Add";
    if ([panel runModal] != NSModalResponseOK) { return; }
    for (NSURL* url in panel.URLs) {
        if (Row* const known = FindRow(_rows, url.path)) {
            known->isChecked = true;
        } else {
            NSString* const folder = NormalizeFolder(url.path);
            _rows.push_back({ { .folder = folder, .name = folder.lastPathComponent, .launcher = @"Added" }, true });
        }
    }
    [self refresh];
}

- (void)changeUpdateChecks:(id)sender {
    NSString* const file = GetNoUpdateCheckFile(_installation);
    if (_updateChecks.state == NSControlStateValueOn) {
        [NSFileManager.defaultManager removeItemAtPath:file error:nil];
    } else {
        [NSFileManager.defaultManager createFileAtPath:file contents:nil attributes:nil];
    }
    [self refresh];
}

- (void)checkForUpdates:(id)sender {
    if (!_update.found) {
        [self searchForUpdate:YES];
        return;
    }
    NSString* const problem = InstallUpdateWithProgress(_update.release);
    if (problem) {
        ShowError(@"The update did not work", problem);
        return;
    }
    [self setBusy:YES text:@"Updated."];
    [self reloadKeepingChoices:NO then:nil]; // Goes on in the new app
}

- (void)searchForUpdate:(BOOL)wasAsked {
    if (wasAsked) { [self setBusy:YES text:@"Looking for updates…"]; }
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        const UpdateSearch search = FindUpdate(GetAppVersion(), 15.0);
        RunOnMainThread(^{
            self->_update = search;
            if (!wasAsked && self->_busy) { // Another button is at work, and its end shows the state again
                return;
            }
            NSString* text = [self describeState];
            if (search.found) {
                text = [NSString stringWithFormat:@"Version %@ is available.", search.release.version];
            } else if (wasAsked) {
                text = search.error.length > 0 ? [@"Could not look for updates: " stringByAppendingString:search.error] : @"This is the newest version.";
            }
            [self setBusy:NO text:text];
        });
    });
}

// --- List ---

- (NSInteger)numberOfRowsInTableView:(NSTableView*)table { return static_cast<NSInteger>(_rows.size()); }

- (NSView*)tableView:(NSTableView*)table viewForTableColumn:(NSTableColumn*)column row:(NSInteger)index {
    const Row& row = _rows[static_cast<std::size_t>(index)];
    NSButton* const box = [NSButton checkboxWithTitle:row.instance.name target:self action:@selector(toggleRow:)];
    box.tag = index;
    box.state = row.isChecked ? NSControlStateValueOn : NSControlStateValueOff;
    box.enabled = !_busy;
    box.toolTip = row.instance.folder;
    box.lineBreakMode = NSLineBreakByTruncatingMiddle;
    NSTextField* const launcher = [NSTextField labelWithString:row.instance.launcher];
    launcher.textColor = NSColor.secondaryLabelColor;
    NSStackView* const cell = MakeStack(NSUserInterfaceLayoutOrientationHorizontal, @[]);
    [cell addView:box inGravity:NSStackViewGravityLeading];
    [cell addView:launcher inGravity:NSStackViewGravityTrailing];
    return cell;
}

- (void)toggleRow:(NSButton*)box {
    const auto index = static_cast<std::size_t>(box.tag);
    if (_busy || index >= _rows.size()) { return; }
    _rows[index].isChecked = box.state == NSControlStateValueOn;
    _install.enabled = [self hasChanges];
}

- (BOOL)windowShouldClose:(NSWindow*)window { return !_isChanging; }

- (void)windowWillClose:(NSNotification*)notification { [NSApp terminate:nil]; }

@end
