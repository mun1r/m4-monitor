/* Standalone macOS AppKit + IOKit menu bar Keep Awake application. */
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
    { "Indefinite", 0 },
    { "15 Minutes", 900 },
    { "30 Minutes", 1800 },
    { "1 Hour", 3600 },
    { "2 Hours", 7200 },
    { "5 Hours", 18000 }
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

@interface AwakeAppDelegate : NSObject <NSApplicationDelegate, NSMenuDelegate>
@property (nonatomic, strong) NSStatusItem *statusItem;
@property (nonatomic, strong) NSMenu *menu;
@property (nonatomic, strong) NSTimer *timer;
@property (nonatomic, copy) NSArray<dispatch_source_t> *signalSources;

@property (nonatomic, strong) NSMenuItem *statusHeaderItem;
@property (nonatomic, strong) NSMenuItem *toggleItem;
@property (nonatomic, copy) NSArray<NSMenuItem *> *presetItems;
@property (nonatomic, strong) NSMenuItem *modeSystemItem;
@property (nonatomic, strong) NSMenuItem *modeDisplayItem;
@property (nonatomic, strong) NSMenuItem *cpuItem;
@property (nonatomic, strong) NSMenuItem *memItem;
@property (nonatomic, strong) NSMenuItem *thermalItem;
@property (nonatomic, strong) NSMenuItem *powerItem;
@property (nonatomic, strong) NSMenuItem *showCountdownItem;
@property (nonatomic, strong) NSMenuItem *showMetricsItem;

@property (nonatomic, assign) AwakeState awakeState;
@property (nonatomic, assign) AwakeMetricsSummary metrics;
@property (nonatomic, assign) IOPMAssertionID assertionID;
@property (nonatomic, assign) BOOL showCountdownInBar;
@property (nonatomic, assign) BOOL showMetricsInBar;
@property (nonatomic, assign) BOOL menuOpen;
@property (nonatomic, assign) int64_t lastSampleMs;
@property (nonatomic, copy) NSString *assertionError;
@end

@implementation AwakeAppDelegate

- (instancetype)init {
    self = [super init];
    if (self) {
        _assertionID = kIOPMNullAssertionID;
        awake_init(&_awakeState, AWAKE_MODE_SYSTEM);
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

- (void)releaseAssertion {
    if (_assertionID != kIOPMNullAssertionID) {
        IOPMAssertionRelease(_assertionID);
        _assertionID = kIOPMNullAssertionID;
    }
}

- (BOOL)applyAssertionForMode:(AwakeMode)mode errorMessage:(NSString **)outError {
    CFStringRef type = (mode == AWAKE_MODE_DISPLAY)
        ? kIOPMAssertionTypePreventUserIdleDisplaySleep
        : kIOPMAssertionTypePreventUserIdleSystemSleep;
    IOPMAssertionID newID = kIOPMNullAssertionID;
    IOReturn ret = IOPMAssertionCreateWithName(type, kIOPMAssertionLevelOn,
                                               CFSTR("M4 Awake keeping Mac awake"), &newID);
    if (ret != kIOReturnSuccess || newID == kIOPMNullAssertionID) {
        if (outError) {
            *outError = [NSString stringWithFormat:@"Power assertion failed (0x%x)", (unsigned int)ret];
        }
        return NO;
    }
    IOPMAssertionID oldID = _assertionID;
    _assertionID = newID;
    if (oldID != kIOPMNullAssertionID) IOPMAssertionRelease(oldID);
    return YES;
}

- (void)activateWithMode:(AwakeMode)mode durationSeconds:(int64_t)durationSeconds {
    if (_assertionID == kIOPMNullAssertionID || !_awakeState.active || _awakeState.mode != mode) {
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
    [self releaseAssertion];
    self.assertionError = nil;
    awake_stop(&_awakeState);
    [self syncTimer];
    [self updateUI];
}

- (void)sampleMetrics {
    Snapshot snap = sample_live(SAMPLE_THERMAL);
    awake_format_metrics(&snap, &_metrics);
    _lastSampleMs = monotonic_ms();
}

- (NSString *)statusTextAtMs:(int64_t)nowMs {
    if (self.assertionError.length > 0) {
        return [@"Error: " stringByAppendingString:self.assertionError];
    }
    char buf[160];
    awake_format_status_line(&_awakeState, nowMs, buf, sizeof(buf));
    return [NSString stringWithUTF8String:buf] ?: @"Keep Awake: Off";
}

- (NSMenuItem *)makeSectionHeader:(NSString *)title {
    NSMenuItem *item = [[NSMenuItem alloc] initWithTitle:title action:nil keyEquivalent:@""];
    item.enabled = NO;
    item.attributedTitle = [[NSAttributedString alloc]
        initWithString:title
            attributes:@{
                NSFontAttributeName: [NSFont systemFontOfSize:11.0 weight:NSFontWeightSemibold],
                NSForegroundColorAttributeName: [NSColor secondaryLabelColor]
            }];
    return item;
}

- (void)setMetricItem:(NSMenuItem *)item text:(NSString *)text {
    item.title = text;
    item.attributedTitle = [[NSAttributedString alloc]
        initWithString:text
            attributes:@{
                NSFontAttributeName: [NSFont monospacedDigitSystemFontOfSize:12.0 weight:NSFontWeightRegular],
                NSForegroundColorAttributeName: [NSColor labelColor]
            }];
}

- (NSMenuItem *)addItem:(NSString *)title action:(SEL)action key:(NSString *)key tag:(NSInteger)tag {
    NSMenuItem *item = [[NSMenuItem alloc] initWithTitle:title action:action keyEquivalent:key];
    item.target = self;
    item.tag = tag;
    [self.menu addItem:item];
    return item;
}

- (void)buildMenu {
    self.menu = [[NSMenu alloc] initWithTitle:@"M4 Awake"];
    self.menu.autoenablesItems = NO;
    self.menu.delegate = self;

    self.statusHeaderItem = [[NSMenuItem alloc] initWithTitle:@"Keep Awake: Off" action:nil keyEquivalent:@""];
    self.statusHeaderItem.enabled = NO;
    [self.menu addItem:self.statusHeaderItem];
    [self.menu addItem:[NSMenuItem separatorItem]];

    self.toggleItem = [self addItem:@"Turn Keep Awake On" action:@selector(toggleAwake:) key:@"k" tag:0];
    [self.menu addItem:[NSMenuItem separatorItem]];
    [self.menu addItem:[self makeSectionHeader:@"Activate for Duration"]];

    NSMutableArray<NSMenuItem *> *presets = [NSMutableArray arrayWithCapacity:sizeof(kPresets) / sizeof(kPresets[0])];
    for (size_t i = 0; i < sizeof(kPresets) / sizeof(kPresets[0]); i++) {
        NSString *title = [NSString stringWithUTF8String:kPresets[i].title];
        [presets addObject:[self addItem:title action:@selector(selectDurationPreset:)
                                     key:@"" tag:(NSInteger)kPresets[i].seconds]];
    }
    self.presetItems = presets;
    [self addItem:@"Custom Duration\u2026" action:@selector(promptCustomDuration:) key:@"" tag:0];

    [self.menu addItem:[NSMenuItem separatorItem]];
    [self.menu addItem:[self makeSectionHeader:@"Sleep Mode"]];
    self.modeSystemItem = [self addItem:@"Keep System Awake (Allow Display Sleep)"
                                 action:@selector(selectMode:) key:@"" tag:AWAKE_MODE_SYSTEM];
    self.modeDisplayItem = [self addItem:@"Keep Display & System Awake"
                                  action:@selector(selectMode:) key:@"" tag:AWAKE_MODE_DISPLAY];

    [self.menu addItem:[NSMenuItem separatorItem]];
    [self.menu addItem:[self makeSectionHeader:@"System Summary"]];
    self.cpuItem = [[NSMenuItem alloc] initWithTitle:@"CPU: --" action:nil keyEquivalent:@""];
    self.memItem = [[NSMenuItem alloc] initWithTitle:@"Memory: --" action:nil keyEquivalent:@""];
    self.thermalItem = [[NSMenuItem alloc] initWithTitle:@"Thermal: --" action:nil keyEquivalent:@""];
    self.powerItem = [[NSMenuItem alloc] initWithTitle:@"" action:nil keyEquivalent:@""];
    self.cpuItem.enabled = self.memItem.enabled = self.thermalItem.enabled = self.powerItem.enabled = NO;
    self.powerItem.hidden = YES;
    [self.menu addItem:self.cpuItem];
    [self.menu addItem:self.memItem];
    [self.menu addItem:self.thermalItem];
    [self.menu addItem:self.powerItem];

    [self.menu addItem:[NSMenuItem separatorItem]];
    self.showCountdownItem = [self addItem:@"Show Countdown in Menu Bar"
                                    action:@selector(toggleShowCountdown:) key:@"" tag:0];
    self.showMetricsItem = [self addItem:@"Show Metrics in Menu Bar"
                                  action:@selector(toggleShowMetrics:) key:@"" tag:0];
    [self.menu addItem:[NSMenuItem separatorItem]];
    [self addItem:@"Quit M4 Awake" action:@selector(quitApp:) key:@"q" tag:0];
}

- (void)updateStatusButtonAtMs:(int64_t)nowMs statusText:(NSString *)statusText {
    NSStatusBarButton *button = self.statusItem.button;
    if (!button) return;

    NSString *symbol = @"cup.and.saucer";
    NSString *label = @"M4 Awake inactive";
    NSString *fallback = @"zz";
    if (_awakeState.active) {
        BOOL display = (_awakeState.mode == AWAKE_MODE_DISPLAY);
        symbol = display ? @"sun.max.fill" : @"cup.and.saucer.fill";
        label = display ? @"M4 Awake active (Display & System)" : @"M4 Awake active (System Only)";
        fallback = display ? @"ON*" : @"ON";
    }

    NSImage *icon = nil;
    if (@available(macOS 11.0, *)) {
        icon = [NSImage imageWithSystemSymbolName:symbol accessibilityDescription:label];
    }
    if (icon) {
        [icon setTemplate:YES];
        button.image = icon;
        button.imagePosition = NSImageLeading;
    } else {
        button.image = nil;
    }

    char barBuf[128];
    awake_format_menubar_title(&_awakeState, nowMs,
                               _showCountdownInBar ? true : false,
                               _showMetricsInBar ? true : false,
                               &_metrics, barBuf, sizeof(barBuf));
    if (barBuf[0] != '\0') {
        NSString *text = [NSString stringWithUTF8String:barBuf] ?: @"";
        button.title = icon
            ? [@" " stringByAppendingString:text]
            : [NSString stringWithFormat:@"%@ %@", fallback, text];
    } else {
        button.title = icon ? @"" : fallback;
    }
    button.toolTip = statusText;
}

- (void)updateMenuItemsWithStatusText:(NSString *)statusText {
    self.statusHeaderItem.title = statusText;
    self.statusHeaderItem.attributedTitle = [[NSAttributedString alloc]
        initWithString:statusText
            attributes:@{
                NSFontAttributeName: [NSFont monospacedDigitSystemFontOfSize:13.0 weight:NSFontWeightSemibold],
                NSForegroundColorAttributeName: self.assertionError.length > 0
                    ? [NSColor systemRedColor]
                    : (_awakeState.active ? [NSColor labelColor] : [NSColor secondaryLabelColor])
            }];
    self.toggleItem.title = _awakeState.active ? @"Turn Keep Awake Off" : @"Turn Keep Awake On";

    for (NSMenuItem *item in self.presetItems) {
        BOOL matched = _awakeState.active && (_awakeState.duration_s == (int64_t)item.tag);
        item.state = matched ? NSControlStateValueOn : NSControlStateValueOff;
    }
    self.modeSystemItem.state = (_awakeState.mode == AWAKE_MODE_SYSTEM) ? NSControlStateValueOn : NSControlStateValueOff;
    self.modeDisplayItem.state = (_awakeState.mode == AWAKE_MODE_DISPLAY) ? NSControlStateValueOn : NSControlStateValueOff;
    self.showCountdownItem.state = _showCountdownInBar ? NSControlStateValueOn : NSControlStateValueOff;
    self.showMetricsItem.state = _showMetricsInBar ? NSControlStateValueOn : NSControlStateValueOff;

    [self setMetricItem:self.cpuItem text:[NSString stringWithUTF8String:_metrics.cpu_line] ?: @"CPU: --"];
    [self setMetricItem:self.memItem text:[NSString stringWithUTF8String:_metrics.mem_line] ?: @"Memory: --"];
    [self setMetricItem:self.thermalItem text:[NSString stringWithUTF8String:_metrics.thermal_line] ?: @"Thermal: --"];
    if (_metrics.power_line[0] != '\0') {
        NSString *powerText = [NSString stringWithUTF8String:_metrics.power_line] ?: @"";
        [self setMetricItem:self.powerItem text:powerText];
        self.powerItem.hidden = (powerText.length == 0);
    } else {
        self.powerItem.hidden = YES;
    }
}

- (void)updateUI {
    int64_t nowMs = monotonic_ms();
    NSString *statusText = [self statusTextAtMs:nowMs];
    [self updateStatusButtonAtMs:nowMs statusText:statusText];
    [self updateMenuItemsWithStatusText:statusText];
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
        BOOL expired = awake_tick(&strongSelf->_awakeState, nowMs);
        if (expired) {
            [strongSelf releaseAssertion];
            strongSelf.assertionError = nil;
            [strongSelf syncTimer];
        }
        if ((strongSelf.menuOpen || strongSelf.showMetricsInBar) &&
            nowMs - strongSelf.lastSampleMs >= 2000) {
            [strongSelf sampleMetrics];
        }
        NSString *statusText = [strongSelf statusTextAtMs:nowMs];
        [strongSelf updateStatusButtonAtMs:nowMs statusText:statusText];
        if (strongSelf.menuOpen || expired) {
            [strongSelf updateMenuItemsWithStatusText:statusText];
        }
    }];
    self.timer.tolerance = 0.2;
    [[NSRunLoop mainRunLoop] addTimer:self.timer forMode:NSRunLoopCommonModes];
}

#pragma mark - Actions

- (void)toggleAwake:(id)sender {
    (void)sender;
    if (_awakeState.active) [self deactivate];
    else [self activateWithMode:_awakeState.mode durationSeconds:0];
}

- (void)selectDurationPreset:(id)sender {
    [self activateWithMode:_awakeState.mode durationSeconds:(int64_t)((NSMenuItem *)sender).tag];
}

- (void)promptCustomDuration:(id)sender {
    (void)sender;
    activate_app_for_dialog();

    NSAlert *alert = [[NSAlert alloc] init];
    alert.messageText = @"Custom Keep Awake Duration";
    alert.informativeText = @"Enter a duration such as 45m, 1h 30m, 2h, 1:30, or 90 (minutes).";
    [alert addButtonWithTitle:@"Start"];
    [alert addButtonWithTitle:@"Cancel"];

    NSTextField *input = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 0, 260, 24)];
    input.placeholderString = @"45m, 1h 30m, 2h, 1:30, or 90";
    alert.accessoryView = input;
    alert.window.initialFirstResponder = input;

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
    [self activateWithMode:_awakeState.mode durationSeconds:seconds];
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
    if (_showMetricsInBar) [self sampleMetrics];
    [self syncTimer];
    [self updateUI];
}

- (void)quitApp:(id)sender {
    (void)sender;
    [NSApp terminate:nil];
}

#pragma mark - NSMenuDelegate

- (void)menuWillOpen:(NSMenu *)menu {
    (void)menu;
    _menuOpen = YES;
    [self sampleMetrics];
    [self syncTimer];
    [self updateUI];
}

- (void)menuDidClose:(NSMenu *)menu {
    (void)menu;
    _menuOpen = NO;
    [self syncTimer];
}

#pragma mark - NSApplicationDelegate

- (void)applicationDidFinishLaunching:(NSNotification *)notification {
    (void)notification;
    NSString *bundleID = [[NSBundle mainBundle] bundleIdentifier];
    if (bundleID.length > 0 &&
        [NSRunningApplication runningApplicationsWithBundleIdentifier:bundleID].count > 1) {
        fprintf(stderr, "m4-awake: already running.\n");
        [NSApp terminate:nil];
        return;
    }

    [self loadPreferences];
    /* Prime sampler deltas once; real readings wait until the menu opens or bar metrics turn on. */
    (void)sample_live(SAMPLE_THERMAL);
    awake_format_metrics(NULL, &_metrics);
    if (_showMetricsInBar) _lastSampleMs = 0;

    [self buildMenu];
    self.statusItem = [[NSStatusBar systemStatusBar] statusItemWithLength:NSVariableStatusItemLength];
    self.statusItem.menu = self.menu;
    self.statusItem.button.font = [NSFont monospacedDigitSystemFontOfSize:0 weight:NSFontWeightRegular];

    self.signalSources = @[
        make_terminate_signal_source(SIGTERM),
        make_terminate_signal_source(SIGINT)
    ];

    [self updateUI];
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
            fputs("m4-awake " M4_MONITOR_VERSION " (AppKit/IOKit)\n", stdout);
            return 0;
        }
        if (argc == 2 && (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0)) {
            fputs("Usage: m4-awake [--help | --version]\n", stdout);
            return 0;
        }
        fprintf(stderr, "m4-awake: unknown option: %s\nUsage: m4-awake [--help | --version]\n", argv[1]);
        return 2;
    }

    @autoreleasepool {
        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyAccessory];
        AwakeAppDelegate *delegate = [[AwakeAppDelegate alloc] init];
        app.delegate = delegate;
        [app run];
        (void)delegate;
    }
    return 0;
}
