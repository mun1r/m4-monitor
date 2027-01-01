/* Standalone macOS AppKit + IOKit Keep Awake menu bar utility (Ember). */
#import <AppKit/AppKit.h>
#import <IOKit/pwr_mgt/IOPMLib.h>
#include <dispatch/dispatch.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include "awake.h"
#include "sampler_internal.h"
#include "snapshot.h"

static NSString *const kPrefAwakeMode = @"AwakeMode";
static NSString *const kPrefShowCountdown = @"ShowCountdownInBar";
static NSString *const kPrefShowMetrics = @"ShowMetricsInBar";

static const struct {
    const char *title;
    int64_t seconds;
} kPresets[] = {
    { "15 Minutes", 900 },
    { "30 Minutes", 1800 },
    { "1 Hour", 3600 },
    { "2 Hours", 7200 },
    { "4 Hours", 14400 },
    { "8 Hours", 28800 },
    { "Until Disabled", 0 }
};

static int64_t monotonic_ms(void) {
    double s = probe_continuous_seconds();
    return s >= 0.0 ? (int64_t)(s * 1000.0) : 0;
}

static void activate_app_for_dialog(void) {
#if __MAC_OS_X_VERSION_MIN_REQUIRED >= 140000
    [NSApp activate];
#else
    [NSApp activateIgnoringOtherApps:YES];
#endif
}

static dispatch_source_t make_terminate_signal_source(int sig) {
    signal(sig, SIG_IGN);
    dispatch_source_t src = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, (uintptr_t)sig, 0,
                                                   dispatch_get_main_queue());
    dispatch_source_set_event_handler(src, ^{ [NSApp terminate:nil]; });
    dispatch_resume(src);
    return src;
}

@interface EmberAppDelegate : NSObject <NSApplicationDelegate, NSMenuDelegate>
@property (nonatomic, strong) NSStatusItem *statusItem;
@property (nonatomic, strong) NSMenu *menu;
@property (nonatomic, strong) NSTimer *timer;
@property (nonatomic, strong) dispatch_queue_t sampleQueue;
@property (nonatomic, copy) NSArray<dispatch_source_t> *signalSources;

@property (nonatomic, strong) NSMenuItem *keepAwakeRootItem;
@property (nonatomic, strong) NSMenuItem *offItem;
@property (nonatomic, copy) NSArray<NSMenuItem *> *presetItems;
@property (nonatomic, strong) NSMenuItem *customItem;
@property (nonatomic, strong) NSMenuItem *modeSystemItem;
@property (nonatomic, strong) NSMenuItem *modeDisplayItem;
@property (nonatomic, strong) NSTextField *metricsLine1Label;
@property (nonatomic, strong) NSTextField *metricsLine2Label;
@property (nonatomic, strong) NSMenuItem *versionItem;
@property (nonatomic, strong) NSMenuItem *showCountdownItem;
@property (nonatomic, strong) NSMenuItem *showMetricsItem;

@property (nonatomic, assign) AwakeState awakeState;
@property (nonatomic, assign) AwakeMetricsSummary metrics;
@property (nonatomic, assign) IOPMAssertionID assertionID;
@property (nonatomic, assign) IOPMAssertionID pendingRelease;
@property (nonatomic, assign) BOOL showCountdownInBar;
@property (nonatomic, assign) BOOL showMetricsInBar;
@property (nonatomic, assign) BOOL menuOpen;
@property (nonatomic, assign) BOOL sampleInFlight;
@property (nonatomic, assign) int64_t lastSampleMs;
@property (nonatomic, copy) NSString *assertionError;

@property (nonatomic, assign) BOOL buttonInitialized;
@property (nonatomic, copy) NSString *lastSymbol;
@property (nonatomic, assign) BOOL lastAppearsDisabled;
@property (nonatomic, copy) NSString *lastBarTitle;
@end

@implementation EmberAppDelegate

- (instancetype)init {
    self = [super init];
    if (self) {
        _assertionID = kIOPMNullAssertionID;
        _sampleQueue = dispatch_queue_create("io.github.mun1r.ember.sample", DISPATCH_QUEUE_SERIAL);
        awake_init(&_awakeState, AWAKE_MODE_SYSTEM);
        awake_format_metrics(NULL, &_metrics);
    }
    return self;
}

- (void)loadPreferences {
    NSUserDefaults *defaults = [NSUserDefaults standardUserDefaults];
    [defaults registerDefaults:@{
        kPrefAwakeMode: @(AWAKE_MODE_SYSTEM),
        kPrefShowCountdown: @YES,
        kPrefShowMetrics: @NO
    }];
    AwakeMode mode = ([defaults integerForKey:kPrefAwakeMode] == AWAKE_MODE_DISPLAY)
        ? AWAKE_MODE_DISPLAY : AWAKE_MODE_SYSTEM;
    awake_init(&_awakeState, mode);
    _showCountdownInBar = [defaults boolForKey:kPrefShowCountdown];
    _showMetricsInBar = [defaults boolForKey:kPrefShowMetrics];
}

- (void)savePreferences {
    NSUserDefaults *defaults = [NSUserDefaults standardUserDefaults];
    [defaults setInteger:(NSInteger)_awakeState.mode forKey:kPrefAwakeMode];
    [defaults setBool:_showCountdownInBar forKey:kPrefShowCountdown];
    [defaults setBool:_showMetricsInBar forKey:kPrefShowMetrics];
}

- (IOReturn)releasePowerID:(IOPMAssertionID)identifier {
    return IOPMAssertionRelease(identifier);
}

- (BOOL)releaseID:(IOPMAssertionID *)identifier {
    if (*identifier == kIOPMNullAssertionID) return YES;
    IOReturn ret = [self releasePowerID:*identifier];
    if (ret != kIOReturnSuccess && ret != kIOReturnNotFound) {
        self.assertionError = [NSString stringWithFormat:@"Release failed (0x%x). Retry Off.", (unsigned int)ret];
        return NO;
    }
    *identifier = kIOPMNullAssertionID;
    return YES;
}

- (BOOL)releaseAssertion {
    BOOL pendingOK = [self releaseID:&_pendingRelease];
    BOOL activeOK = [self releaseID:&_assertionID];
    return pendingOK && activeOK;
}

- (BOOL)applyAssertionForMode:(AwakeMode)mode errorMessage:(NSString **)outError {
    if (![self releaseID:&_pendingRelease]) {
        if (outError) *outError = self.assertionError;
        return NO;
    }
    CFStringRef type = (mode == AWAKE_MODE_DISPLAY)
        ? kIOPMAssertionTypePreventUserIdleDisplaySleep
        : kIOPMAssertionTypePreventUserIdleSystemSleep;
    IOPMAssertionID newID = kIOPMNullAssertionID;
    IOReturn ret = IOPMAssertionCreateWithName(type, kIOPMAssertionLevelOn,
                                               CFSTR("Ember keeping Mac awake"), &newID);
    if (ret != kIOReturnSuccess || newID == kIOPMNullAssertionID) {
        if (outError) {
            *outError = [NSString stringWithFormat:@"Power assertion failed (0x%x)", (unsigned int)ret];
        }
        return NO;
    }
    if (![self releaseID:&_assertionID]) {
        // Keep the previous mode if the change could not be committed.
        _pendingRelease = newID;
        [self releaseID:&_pendingRelease];
        if (outError) *outError = self.assertionError;
        return NO;
    }
    _assertionID = newID;
    return YES;
}

- (void)activateWithMode:(AwakeMode)mode durationSeconds:(int64_t)durationSeconds {
    if (_pendingRelease != kIOPMNullAssertionID || _assertionID == kIOPMNullAssertionID || !_awakeState.active || _awakeState.mode != mode) {
        NSString *err = nil;
        if (![self applyAssertionForMode:mode errorMessage:&err]) {
            self.assertionError = err;
            [self updateUI];
            return;
        }
    }
    self.assertionError = nil;
    awake_start(&_awakeState, mode, durationSeconds, monotonic_ms());
    [self savePreferences];
    [self syncTimer];
    [self updateUI];
}

- (void)deactivate {
    if (![self releaseAssertion]) {
        [self updateUI];
        return;
    }
    self.assertionError = nil;
    awake_stop(&_awakeState);
    [self syncTimer];
    [self updateUI];
}

/* Keep all IOKit/SMC sampling off the main thread so menu clicks never block. */
- (void)sampleMetricsAsync:(BOOL)primeOnly {
    if (_sampleInFlight) return;
    _sampleInFlight = YES;
    __weak typeof(self) weakSelf = self;
    dispatch_async(self.sampleQueue, ^{
        Snapshot snap = sample_live(SAMPLE_THERMAL);
        AwakeMetricsSummary summary;
        awake_format_metrics(&snap, &summary);
        dispatch_async(dispatch_get_main_queue(), ^{
            __strong typeof(weakSelf) strongSelf = weakSelf;
            if (!strongSelf) return;
            strongSelf.sampleInFlight = NO;
            if (primeOnly) return;
            strongSelf->_metrics = summary;
            int64_t nowMs = monotonic_ms();
            strongSelf.lastSampleMs = nowMs;
            if (strongSelf.menuOpen) {
                [strongSelf updateMenuItemsAtMs:nowMs];
            }
            if (strongSelf.showMetricsInBar) {
                [strongSelf updateStatusButtonAtMs:nowMs];
            }
        });
    });
}

/* Attach read-only NSTextField views so AppKit does not dim metric text on Liquid Glass. */
- (NSTextField *)attachMetricLabelToItem:(NSMenuItem *)item
                                   width:(CGFloat)width
                                    font:(NSFont *)font {
    NSTextField *label = [NSTextField labelWithString:@""];
    label.font = font;
    label.textColor = [NSColor labelColor];
    label.lineBreakMode = NSLineBreakByTruncatingTail;
    label.frame = NSMakeRect(14.0, 2.0, width - 28.0, 16.0);
    NSView *container = [[NSView alloc] initWithFrame:NSMakeRect(0.0, 0.0, width, 20.0)];
    [container addSubview:label];
    item.view = container;
    return label;
}

- (NSMenuItem *)makeItem:(NSString *)title
                  action:(SEL)action
                     key:(NSString *)key
                     tag:(NSInteger)tag {
    NSMenuItem *item = [[NSMenuItem alloc] initWithTitle:title action:action keyEquivalent:key];
    item.target = self;
    item.tag = tag;
    return item;
}

- (void)buildMenu {
    self.menu = [[NSMenu alloc] initWithTitle:@"Ember"];
    self.menu.autoenablesItems = NO;
    self.menu.delegate = self;
    NSFont *metricFont = [NSFont monospacedDigitSystemFontOfSize:12.0 weight:NSFontWeightRegular];
    CGFloat metricW = [@"CPU 100.0% \u00b7 RAM 99.9/96 GiB (Normal)"
        sizeWithAttributes:@{ NSFontAttributeName: metricFont }].width;
    self.menu.minimumWidth = (CGFloat)((NSInteger)metricW + 44);

    NSMenu *keepMenu = [[NSMenu alloc] initWithTitle:@"Keep Awake"];
    keepMenu.autoenablesItems = NO;
    self.offItem = [self makeItem:@"Off" action:@selector(turnOff:) key:@"" tag:0];
    [keepMenu addItem:self.offItem];

    NSMutableArray<NSMenuItem *> *presets =
        [NSMutableArray arrayWithCapacity:sizeof(kPresets) / sizeof(kPresets[0])];
    for (size_t i = 0; i < sizeof(kPresets) / sizeof(kPresets[0]); i++) {
        NSString *title = [NSString stringWithUTF8String:kPresets[i].title];
        NSMenuItem *p = [self makeItem:title action:@selector(selectDurationPreset:)
                                   key:@"" tag:(NSInteger)kPresets[i].seconds];
        [keepMenu addItem:p];
        [presets addObject:p];
    }
    self.presetItems = presets;
    self.customItem = [self makeItem:@"Custom\u2026"
                              action:@selector(promptCustomDuration:) key:@"" tag:0];
    [keepMenu addItem:self.customItem];

    [keepMenu addItem:[NSMenuItem separatorItem]];
    self.modeSystemItem = [self makeItem:@"System Only"
                                  action:@selector(selectMode:) key:@"" tag:AWAKE_MODE_SYSTEM];
    self.modeDisplayItem = [self makeItem:@"System & Display"
                                   action:@selector(selectMode:) key:@"" tag:AWAKE_MODE_DISPLAY];
    [keepMenu addItem:self.modeSystemItem];
    [keepMenu addItem:self.modeDisplayItem];

    self.keepAwakeRootItem = [[NSMenuItem alloc] initWithTitle:@"Keep Awake" action:nil keyEquivalent:@""];
    self.keepAwakeRootItem.submenu = keepMenu;
    [self.menu addItem:self.keepAwakeRootItem];

    NSMenu *barMenu = [[NSMenu alloc] initWithTitle:@"Menu Bar"];
    barMenu.autoenablesItems = NO;
    self.showCountdownItem = [self makeItem:@"Show Countdown"
                                     action:@selector(toggleShowCountdown:) key:@"" tag:0];
    self.showMetricsItem = [self makeItem:@"Show Metrics"
                                   action:@selector(toggleShowMetrics:) key:@"" tag:0];
    [barMenu addItem:self.showCountdownItem];
    [barMenu addItem:self.showMetricsItem];

    NSMenuItem *barRoot = [[NSMenuItem alloc] initWithTitle:@"Menu Bar" action:nil keyEquivalent:@""];
    barRoot.submenu = barMenu;
    [self.menu addItem:barRoot];

    [self.menu addItem:[NSMenuItem separatorItem]];

    NSMenuItem *line1Item = [[NSMenuItem alloc] initWithTitle:@"" action:nil keyEquivalent:@""];
    NSMenuItem *line2Item = [[NSMenuItem alloc] initWithTitle:@"" action:nil keyEquivalent:@""];
    line1Item.enabled = line2Item.enabled = NO;
    self.metricsLine1Label = [self attachMetricLabelToItem:line1Item
                                                     width:self.menu.minimumWidth
                                                      font:metricFont];
    self.metricsLine2Label = [self attachMetricLabelToItem:line2Item
                                                     width:self.menu.minimumWidth
                                                      font:metricFont];
    [self.menu addItem:line1Item];
    [self.menu addItem:line2Item];

    [self.menu addItem:[NSMenuItem separatorItem]];

    [self.menu addItem:[self makeItem:@"Open Nadi" action:@selector(openNadi:) key:@"n" tag:0]];
    [self.menu addItem:[self makeItem:@"Open m4-monitor in Terminal" action:@selector(openMonitor:) key:@"t" tag:0]];
    [self.menu addItem:[NSMenuItem separatorItem]];

    self.versionItem = [[NSMenuItem alloc] initWithTitle:@"Ember " M4_MONITOR_VERSION
                                                  action:nil keyEquivalent:@""];
    self.versionItem.enabled = NO;
    [self.menu addItem:self.versionItem];

    [self.menu addItem:[self makeItem:@"Quit Ember" action:@selector(quitApp:) key:@"q" tag:0]];
}

/* Apple HIG active indicator: template SF Symbol + appearsDisabled (dimmed when Off, solid when On). */
- (void)updateStatusButtonAtMs:(int64_t)nowMs {
    NSStatusBarButton *button = self.statusItem.button;
    if (!button) return;

    NSString *symbol = @"cup.and.saucer";
    NSString *label = @"Ember inactive";
    NSString *fallback = @"zz";
    BOOL appearsDisabled = YES;
    if (_awakeState.active) {
        BOOL display = (_awakeState.mode == AWAKE_MODE_DISPLAY);
        symbol = display ? @"sun.max.fill" : @"cup.and.saucer.fill";
        label = display ? @"Ember active (System & Display)" : @"Ember active (System Only)";
        fallback = display ? @"ON*" : @"ON";
        appearsDisabled = NO;
    }

    char barBuf[128];
    awake_format_menubar_title(&_awakeState, nowMs,
                               _showCountdownInBar ? true : false,
                               _showMetricsInBar ? true : false,
                               &_metrics, barBuf, sizeof(barBuf));
    BOOL hasSymbol = NO;
    if (@available(macOS 11.0, *)) hasSymbol = YES;
    NSString *barTitle = @"";
    if (barBuf[0] != '\0') {
        NSString *text = [NSString stringWithUTF8String:barBuf] ?: @"";
        barTitle = hasSymbol
            ? [@" " stringByAppendingString:text]
            : [NSString stringWithFormat:@"%@ %@", fallback, text];
    } else if (!hasSymbol) {
        barTitle = fallback;
    }

    if (_buttonInitialized &&
        [self.lastSymbol isEqualToString:symbol] &&
        _lastAppearsDisabled == appearsDisabled &&
        [self.lastBarTitle isEqualToString:barTitle]) {
        return;
    }

    // During menu tracking update text only when the icon is unchanged.
    if (_buttonInitialized && [self.lastSymbol isEqualToString:symbol] && button.image &&
        (_lastBarTitle.length == 0) == (barTitle.length == 0)) {
        button.title = barTitle;
        self.lastBarTitle = barTitle;
        return;
    }

    NSImage *icon = nil;
    if (@available(macOS 11.0, *)) {
        icon = [NSImage imageWithSystemSymbolName:symbol accessibilityDescription:label];
    }
    if (icon) {
        [icon setTemplate:YES];
        button.image = icon;
        button.imagePosition = (barBuf[0] != '\0') ? NSImageLeading : NSImageOnly;
    } else {
        button.image = nil;
        if (barBuf[0] == '\0') barTitle = fallback;
    }
    button.appearsDisabled = appearsDisabled;
    button.title = barTitle;

    _buttonInitialized = YES;
    self.lastSymbol = symbol;
    _lastAppearsDisabled = appearsDisabled;
    self.lastBarTitle = barTitle;
}

- (void)updateMenuItemsAtMs:(int64_t)nowMs {
    char labelBuf[64];
    awake_format_menu_label(&_awakeState, nowMs, labelBuf, sizeof(labelBuf));
    NSString *rootTitle = [NSString stringWithUTF8String:labelBuf] ?: @"Keep Awake";
    if (![self.keepAwakeRootItem.title isEqualToString:rootTitle]) {
        self.keepAwakeRootItem.title = rootTitle;
    }

    NSControlStateValue offState = _awakeState.active ? NSControlStateValueOff : NSControlStateValueOn;
    if (self.offItem.state != offState) self.offItem.state = offState;

    BOOL matchedPreset = NO;
    for (NSMenuItem *item in self.presetItems) {
        BOOL matched = _awakeState.active && (_awakeState.duration_s == (int64_t)item.tag);
        if (matched) matchedPreset = YES;
        NSControlStateValue want = matched ? NSControlStateValueOn : NSControlStateValueOff;
        if (item.state != want) item.state = want;
    }
    NSControlStateValue customState = (_awakeState.active && _awakeState.duration_s > 0 && !matchedPreset)
        ? NSControlStateValueOn : NSControlStateValueOff;
    if (self.customItem.state != customState) self.customItem.state = customState;

    NSControlStateValue sysState = (_awakeState.mode == AWAKE_MODE_SYSTEM)
        ? NSControlStateValueOn : NSControlStateValueOff;
    NSControlStateValue dispState = (_awakeState.mode == AWAKE_MODE_DISPLAY)
        ? NSControlStateValueOn : NSControlStateValueOff;
    if (self.modeSystemItem.state != sysState) self.modeSystemItem.state = sysState;
    if (self.modeDisplayItem.state != dispState) self.modeDisplayItem.state = dispState;

    NSControlStateValue cdState = _showCountdownInBar ? NSControlStateValueOn : NSControlStateValueOff;
    NSControlStateValue metState = _showMetricsInBar ? NSControlStateValueOn : NSControlStateValueOff;
    if (self.showCountdownItem.state != cdState) self.showCountdownItem.state = cdState;
    if (self.showMetricsItem.state != metState) self.showMetricsItem.state = metState;

    NSString *line1 = [NSString stringWithUTF8String:_metrics.line1] ?: @"CPU -- \xc2\xb7 RAM --";
    NSString *line2 = [NSString stringWithUTF8String:_metrics.line2] ?: @"Thermal --";
    if (![self.metricsLine1Label.stringValue isEqualToString:line1]) {
        self.metricsLine1Label.stringValue = line1;
    }
    if (![self.metricsLine2Label.stringValue isEqualToString:line2]) {
        self.metricsLine2Label.stringValue = line2;
    }

    if (self.assertionError.length > 0) {
        NSString *errTitle = [@"Error: " stringByAppendingString:self.assertionError];
        if (![self.versionItem.title isEqualToString:errTitle]) {
            self.versionItem.title = errTitle;
            self.versionItem.attributedTitle = [[NSAttributedString alloc]
                initWithString:errTitle
                    attributes:@{ NSForegroundColorAttributeName: [NSColor systemRedColor] }];
        }
    } else if (![self.versionItem.title isEqualToString:@"Ember " M4_MONITOR_VERSION]) {
        self.versionItem.title = @"Ember " M4_MONITOR_VERSION;
        self.versionItem.attributedTitle = nil;
    }
}

- (void)updateUI {
    int64_t nowMs = monotonic_ms();
    [self updateStatusButtonAtMs:nowMs];
    [self updateMenuItemsAtMs:nowMs];
}

/* Keep the timer off while idle so the app causes zero wakeups when nothing updates. */
- (void)syncTimer {
    BOOL needed = (_awakeState.active && _awakeState.expires_ms > 0) || _menuOpen || _showMetricsInBar;
    if (!needed) {
        [self.timer invalidate];
        self.timer = nil;
        return;
    }
    if (self.timer) return;

    __weak typeof(self) weakSelf = self;
    self.timer = [NSTimer timerWithTimeInterval:1.0 repeats:YES block:^(NSTimer *timer) {
        (void)timer;
        __strong typeof(weakSelf) strongSelf = weakSelf;
        if (!strongSelf) return;

        int64_t nowMs = monotonic_ms();
        AwakeState next = strongSelf->_awakeState;
        BOOL expired = awake_tick(&next, nowMs);
        if (expired) {
            if ([strongSelf releaseAssertion]) {
                strongSelf->_awakeState = next;
                strongSelf.assertionError = nil;
            } else {
                // No unbounded timer retries. Off retries the retained IDs.
                awake_start(&strongSelf->_awakeState, next.mode, 0, nowMs);
            }
            [strongSelf syncTimer];
        }
        if ((strongSelf.menuOpen || strongSelf.showMetricsInBar) &&
            (strongSelf.lastSampleMs == 0 || nowMs - strongSelf.lastSampleMs >= 2000)) {
            [strongSelf sampleMetricsAsync:NO];
        }
        [strongSelf updateStatusButtonAtMs:nowMs];
        if (strongSelf.menuOpen || expired) [strongSelf updateMenuItemsAtMs:nowMs];
    }];
    self.timer.tolerance = 0.2;
    [[NSRunLoop mainRunLoop] addTimer:self.timer forMode:NSRunLoopCommonModes];
}

#pragma mark - Actions

- (void)turnOff:(id)sender {
    (void)sender;
    [self deactivate];
}

- (void)selectDurationPreset:(id)sender {
    [self activateWithMode:_awakeState.mode durationSeconds:(int64_t)((NSMenuItem *)sender).tag];
}

- (void)promptCustomDuration:(id)sender {
    (void)sender;
    /* Defer until the next run-loop turn so the status menu finishes closing cleanly. */
    dispatch_async(dispatch_get_main_queue(), ^{
        NSAlert *alert = [[NSAlert alloc] init];
        alert.messageText = @"Custom Duration";
        alert.informativeText = @"Enter a duration such as 45m, 1h 30m, 2h, 1:30, or 90 (minutes).";
        [alert addButtonWithTitle:@"Start"];
        [alert addButtonWithTitle:@"Cancel"];

        NSTextField *input = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 0, 260, 24)];
        input.placeholderString = @"45m, 1h 30m, 2h, 1:30, or 90";
        alert.accessoryView = input;
        [alert layout];
        alert.window.initialFirstResponder = input;
        alert.window.level = NSFloatingWindowLevel;
        activate_app_for_dialog();
        [alert.window makeKeyAndOrderFront:nil];

        if ([alert runModal] != NSAlertFirstButtonReturn) return;

        int64_t seconds = awake_parse_duration_s(input.stringValue.UTF8String);
        if (seconds <= 0) {
            NSAlert *err = [[NSAlert alloc] init];
            err.alertStyle = NSAlertStyleWarning;
            err.messageText = @"Invalid Duration";
            err.informativeText = @"Enter a positive duration up to 7 days (e.g. 45m, 1h 30m, 2h, 1:30, or 90).";
            [err addButtonWithTitle:@"OK"];
            [err runModal];
            return;
        }
        [self activateWithMode:self->_awakeState.mode durationSeconds:seconds];
    });
}

- (void)selectMode:(id)sender {
    AwakeMode newMode = (((NSMenuItem *)sender).tag == AWAKE_MODE_DISPLAY)
        ? AWAKE_MODE_DISPLAY : AWAKE_MODE_SYSTEM;
    if (_awakeState.active && newMode != _awakeState.mode) {
        NSString *err = nil;
        if (![self applyAssertionForMode:newMode errorMessage:&err]) {
            self.assertionError = err;
            [self updateUI];
            return;
        }
        self.assertionError = nil;
    }
    awake_set_mode(&_awakeState, newMode);
    [self savePreferences];
    [self updateUI];
}

- (void)toggleShowCountdown:(id)sender {
    (void)sender;
    _showCountdownInBar = !_showCountdownInBar;
    [self savePreferences];
    [self updateUI];
}

- (void)toggleShowMetrics:(id)sender {
    (void)sender;
    _showMetricsInBar = !_showMetricsInBar;
    [self savePreferences];
    if (_showMetricsInBar) [self sampleMetricsAsync:NO];
    [self syncTimer];
    [self updateUI];
}

- (void)showLaunchError:(NSString *)message {
    dispatch_async(dispatch_get_main_queue(), ^{
        activate_app_for_dialog();
        NSAlert *alert = [NSAlert new];
        alert.messageText = @"Ember could not open the monitor";
        alert.informativeText = message;
        [alert runModal];
    });
}

- (void)openNadi:(id)sender {
    (void)sender;
    NSWorkspace *workspace = NSWorkspace.sharedWorkspace;
    NSString *identifier = @"io.github.mun1r.nadi";
    NSURL *url = [NSBundle.mainBundle.bundleURL.URLByDeletingLastPathComponent
                  URLByAppendingPathComponent:@"Nadi.app"];
    if (![[NSBundle bundleWithURL:url].bundleIdentifier isEqualToString:identifier]) {
        url = [workspace URLForApplicationWithBundleIdentifier:identifier];
    }
    if (!url) {
        [self showLaunchError:@"Install Nadi.app in Applications alongside Ember, then try again."];
        return;
    }
    [workspace openApplicationAtURL:url configuration:[NSWorkspaceOpenConfiguration configuration]
                  completionHandler:^(NSRunningApplication *app, NSError *error) {
        (void)app;
        if (error) [self showLaunchError:error.localizedDescription];
    }];
}

- (void)openMonitor:(id)sender {
    (void)sender;
    NSWorkspace *workspace = NSWorkspace.sharedWorkspace;
    NSURL *terminal = [workspace URLForApplicationWithBundleIdentifier:@"com.apple.Terminal"];
    NSURL *cli = [NSBundle.mainBundle.bundleURL URLByAppendingPathComponent:@"Contents/Helpers/m4-monitor"];
    if (!terminal || ![NSFileManager.defaultManager isExecutableFileAtPath:cli.path]) {
        [self showLaunchError:@"Check that Terminal is available and reinstall Ember with its bundled m4-monitor."];
        return;
    }
    [workspace openURLs:@[cli] withApplicationAtURL:terminal
          configuration:[NSWorkspaceOpenConfiguration configuration]
      completionHandler:^(NSRunningApplication *app, NSError *error) {
        (void)app;
        if (error) [self showLaunchError:error.localizedDescription];
    }];
}

- (void)quitApp:(id)sender {
    (void)sender;
    [NSApp terminate:nil];
}

#pragma mark - NSMenuDelegate

- (void)menuWillOpen:(NSMenu *)menu {
    if (menu != self.menu) return;
    _menuOpen = YES;
    int64_t nowMs = monotonic_ms();
    [self updateMenuItemsAtMs:nowMs];
    if (_lastSampleMs == 0 || nowMs - _lastSampleMs >= 2000) {
        [self sampleMetricsAsync:NO];
    }
    [self syncTimer];
}

- (void)menuDidClose:(NSMenu *)menu {
    if (menu != self.menu) return;
    _menuOpen = NO;
    [self updateStatusButtonAtMs:monotonic_ms()];
    [self syncTimer];
}

#pragma mark - NSApplicationDelegate

- (void)applicationDidFinishLaunching:(NSNotification *)notification {
    (void)notification;
    NSString *bundleID = [[NSBundle mainBundle] bundleIdentifier];
    if (bundleID.length > 0 &&
        [NSRunningApplication runningApplicationsWithBundleIdentifier:bundleID].count > 1) {
        fprintf(stderr, "ember: already running.\n");
        [NSApp terminate:nil];
        return;
    }

    [self loadPreferences];
    [self buildMenu];
    self.statusItem = [[NSStatusBar systemStatusBar] statusItemWithLength:NSVariableStatusItemLength];
    self.statusItem.menu = self.menu;
    self.statusItem.button.font = [NSFont monospacedDigitSystemFontOfSize:0 weight:NSFontWeightRegular];

    self.signalSources = @[
        make_terminate_signal_source(SIGTERM),
        make_terminate_signal_source(SIGINT)
    ];

    [self updateUI];
    [self sampleMetricsAsync:YES];
    [self syncTimer];
}

- (void)applicationWillTerminate:(NSNotification *)notification {
    (void)notification;
    [self.timer invalidate];
    self.timer = nil;
    [self releaseAssertion];
}

@end

int main(int argc, char **argv) {
    if (argc > 1) {
        if (argc == 2 && (strcmp(argv[1], "--version") == 0 || strcmp(argv[1], "-V") == 0)) {
            fputs("ember " M4_MONITOR_VERSION " (AppKit/IOKit)\n", stdout);
            return 0;
        }
        if (argc == 2 && (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0)) {
            fputs("Usage: ember [--help | --version]\n", stdout);
            return 0;
        }
        fprintf(stderr, "ember: unknown option: %s\nUsage: ember [--help | --version]\n", argv[1]);
        return 2;
    }

    @autoreleasepool {
        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyAccessory];
        EmberAppDelegate *delegate = [[EmberAppDelegate alloc] init];
        app.delegate = delegate;
        [app run];
        (void)delegate;
    }
    return 0;
}
