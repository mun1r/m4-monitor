/* Standalone macOS AppKit + IOKit Keep Awake menu bar utility (Ember). */
#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>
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

// Keep the view independent of IOKit. All sampling is delivered on the main queue.
@interface EmberSurface : NSView {
    double _samples[3][32];
    NSUInteger _count;
}
@property(nonatomic) CGFloat progress;
- (void)record:(const Snapshot *)sample;
@end

@implementation EmberSurface
- (BOOL)isFlipped { return YES; }

- (void)record:(const Snapshot *)sample {
    double latest[] = { sample->cpu_x10, sample->mem_used, sample->net_down };
    for (NSUInteger i = 0; i < 3; i++) {
        if (_count == 32) memmove(_samples[i], _samples[i]+1, 31*sizeof(double));
        _samples[i][MIN(_count, 31)] = latest[i];
    }
    if (_count < 32) _count++;
    self.needsDisplay = YES;
}

- (void)drawRect:(NSRect)dirty {
    [super drawRect:dirty];
    NSColor *orange = [NSColor colorWithSRGBRed:0.95 green:0.36 blue:0.12 alpha:1];
    NSBezierPath *tile = [NSBezierPath bezierPathWithRoundedRect:NSMakeRect(18, 60, 313, 102)
                                                        xRadius:18 yRadius:18];
    [[orange colorWithAlphaComponent:0.11] setFill];
    [tile fill];
    for (int i = 0; i < 2; i++) {
        NSBezierPath *arc = [NSBezierPath bezierPath];
        [arc appendBezierPathWithArcWithCenter:NSMakePoint(72, 111) radius:35
            startAngle:-90 endAngle:-90 + 360 * (i ? self.progress : 1) clockwise:NO];
        arc.lineWidth = 5;
        arc.lineCapStyle = NSLineCapStyleRound;
        [[orange colorWithAlphaComponent:i ? 1 : 0.19] setStroke];
        if (!i || self.progress > 0) [arc stroke];
    }
    [NSColor.separatorColor setFill];
    NSRectFill(NSMakeRect(18, 316, 313, 1));
    NSRectFill(NSMakeRect(18, 455, 313, 1));
    NSArray<NSColor *> *colors = @[NSColor.systemTealColor, NSColor.systemOrangeColor, NSColor.systemBlueColor];
    for (NSUInteger i = 0; i < 3; i++) {
        double peak = 1;
        for (NSUInteger k = 0; k < _count; k++) peak = MAX(peak, _samples[i][k]);
        NSBezierPath *path = [NSBezierPath bezierPath];
        BOOL drawing = NO;
        for (NSUInteger k = 0; k < _count; k++) {
            double v = _samples[i][k];
            if (v < 0) { drawing = NO; continue; }
            NSPoint point = NSMakePoint(18 + 106*i + 3*(32-_count+k), 421 - 24*v/peak);
            if (drawing) [path lineToPoint:point];
            else [path moveToPoint:point];
            drawing = YES;
        }
        path.lineWidth = 1.6;
        [colors[i] setStroke];
        [path stroke];
    }
}
@end

static NSTextField *caption(NSView *parent, NSRect frame, NSString *text, CGFloat size, BOOL bold) {
    NSTextField *field = [NSTextField labelWithString:text];
    field.frame = frame;
    field.font = [NSFont monospacedDigitSystemFontOfSize:size weight:bold ? NSFontWeightSemibold : NSFontWeightRegular];
    field.textColor = bold ? NSColor.labelColor : NSColor.secondaryLabelColor;
    field.lineBreakMode = NSLineBreakByTruncatingTail;
    [parent addSubview:field];
    return field;
}

static NSButton *control(NSView *parent, NSRect frame, NSString *title, id target, SEL action) {
    NSButton *button = [NSButton buttonWithTitle:title target:target action:action];
    button.frame = frame;
    button.bordered = NO;
    button.font = [NSFont systemFontOfSize:13 weight:NSFontWeightMedium];
    button.wantsLayer = YES;
    button.layer.cornerRadius = 9;
    [parent addSubview:button];
    return button;
}
@interface EmberAppDelegate : NSObject <NSApplicationDelegate, NSPopoverDelegate>
@property (nonatomic, strong) NSStatusItem *statusItem;
@property (nonatomic, strong) NSMenu *menu;
@property (nonatomic, strong) NSTimer *timer;
@property (nonatomic, strong) dispatch_queue_t sampleQueue;
@property (nonatomic, copy) NSArray<dispatch_source_t> *signalSources;

@property (nonatomic, strong) NSPopover *popover;
@property (nonatomic, strong) EmberSurface *surface;
@property (nonatomic, strong) NSSwitch *power;
@property (nonatomic, strong) NSSegmentedControl *scope;
@property (nonatomic, strong) NSImageView *ringIcon;
@property (nonatomic, strong) NSTextField *timeTitle;
@property (nonatomic, strong) NSTextField *modeTitle;
@property (nonatomic, strong) NSTextField *endTitle;
@property (nonatomic, strong) NSTextField *machine;
@property (nonatomic, strong) NSTextField *source;
@property (nonatomic, strong) NSTextField *thermal;
@property (nonatomic, copy) NSString *sensorStatus;
@property (nonatomic, copy) NSArray<NSButton *> *presets;
@property (nonatomic, copy) NSArray<NSTextField *> *values;
@property (nonatomic) int64_t lastDuration;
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
        _lastDuration = 3600;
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
    self.lastDuration = durationSeconds;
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
        Snapshot snap = sample_live(SAMPLE_THERMAL | SAMPLE_NET);
        AwakeMetricsSummary summary;
        awake_format_metrics(&snap, &summary);
        dispatch_async(dispatch_get_main_queue(), ^{
            __strong typeof(weakSelf) strongSelf = weakSelf;
            if (!strongSelf) return;
            strongSelf.sampleInFlight = NO;
            if (primeOnly) return;
            strongSelf->_metrics = summary;
            [strongSelf recordMetrics:&snap];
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

- (NSMenuItem *)makeItem:(NSString *)title
                  action:(SEL)action
                     key:(NSString *)key
                     tag:(NSInteger)tag {
    NSMenuItem *item = [[NSMenuItem alloc] initWithTitle:title action:action keyEquivalent:key];
    item.target = self;
    item.tag = tag;
    return item;
}

- (void)buildPopover {
    self.menu = [[NSMenu alloc] initWithTitle:@"Menu Bar"];
    self.menu.autoenablesItems = NO;
    self.showCountdownItem = [self makeItem:@"Show Countdown" action:@selector(toggleShowCountdown:) key:@"" tag:0];
    self.showMetricsItem = [self makeItem:@"Show Metrics" action:@selector(toggleShowMetrics:) key:@"" tag:0];
    [self.menu addItem:self.showCountdownItem];
    [self.menu addItem:self.showMetricsItem];

    self.popover = [NSPopover new];
    self.popover.behavior = NSPopoverBehaviorTransient;
    self.popover.delegate = self;
    NSViewController *vc = [NSViewController new];
    EmberSurface *v = [[EmberSurface alloc] initWithFrame:NSMakeRect(0, 0, 349, 578)];
    self.surface = v;
    vc.view = v;
    self.popover.contentViewController = vc;
    self.popover.contentSize = v.frame.size;

    NSImageView *logo = [[NSImageView alloc] initWithFrame:NSMakeRect(14, 10, 40, 40)];
    logo.image = NSApp.applicationIconImage;
    [v addSubview:logo];
    caption(v, NSMakeRect(60, 18, 110, 26), @"Ember", 19, YES);
    caption(v, NSMakeRect(196, 22, 82, 18), @"Keep Awake", 12, NO);
    self.power = [[NSSwitch alloc] initWithFrame:NSMakeRect(284, 17, 48, 28)];
    self.power.target = self;
    self.power.action = @selector(switchAwake:);
    [self.power setAccessibilityLabel:@"Keep Awake"];
    [v addSubview:self.power];
    self.ringIcon = [[NSImageView alloc] initWithFrame:NSMakeRect(56, 95, 32, 32)];
    self.ringIcon.contentTintColor = NSColor.systemOrangeColor;
    [v addSubview:self.ringIcon];
    self.modeTitle = caption(v, NSMakeRect(128, 72, 196, 19), @"", 13, YES);
    self.timeTitle = caption(v, NSMakeRect(126, 90, 200, 40), @"", 31, YES);
    self.endTitle = caption(v, NSMakeRect(128, 133, 196, 17), @"", 12, NO);

    NSArray *labels = @[@"15m", @"30m", @"1h", @"2h", @"4h", @"8h", @"∞ Always", @"Custom…"];
    NSMutableArray *buttons = [NSMutableArray array];
    for (NSUInteger i = 0; i < labels.count; i++) {
        NSRect frame = NSMakeRect(18 + 80*(i%4), 178 + 41*(i/4), 73, 34);
        SEL action = i == 7 ? @selector(promptCustomDuration:) : @selector(selectDurationPreset:);
        NSButton *button = control(v, frame, labels[i], self, action);
        button.tag = i == 7 ? -1 : kPresets[i].seconds;
        button.toolTip = i == 7 ? @"Custom Duration" : [NSString stringWithUTF8String:kPresets[i].title];
        [buttons addObject:button];
    }
    self.presets = buttons;
    self.scope = [NSSegmentedControl segmentedControlWithLabels:@[@"System Only", @"System & Display"]
        trackingMode:NSSegmentSwitchTrackingSelectOne target:self action:@selector(selectMode:)];
    self.scope.frame = NSMakeRect(16, 265, 317, 34);
    [v addSubview:self.scope];

    self.machine = caption(v, NSMakeRect(18, 326, 180, 18), @"Mac", 13, YES);
    self.source = caption(v, NSMakeRect(196, 326, 135, 18), @"--", 11, NO);
    self.source.alignment = NSTextAlignmentRight;
    NSMutableArray *values = [NSMutableArray array];
    for (NSUInteger i = 0; i < 3; i++) {
        CGFloat x = 18 + 106*i;
        caption(v, NSMakeRect(x, 352, 102, 16), @[@"CPU", @"RAM", @"Download"][i], 12, NO);
        [values addObject:caption(v, NSMakeRect(x, 371, 105, 21), @"--", 13, YES)];
    }
    self.values = values;
    self.thermal = caption(v, NSMakeRect(18, 431, 313, 19), @"Thermal --", 12, NO);
    NSArray *titles = @[@"Open Nadi", @"Open m4-monitor"];
    for (NSUInteger i = 0; i < 2; i++) {
        NSButton *b = control(v, NSMakeRect(18, 460 + 36*i, 268, 33), titles[i], self,
                              i ? @selector(openMonitor:) : @selector(openNadi:));
        b.alignment = NSTextAlignmentLeft;
        b.image = [NSImage imageWithSystemSymbolName:i ? @"terminal" : @"waveform.path.ecg"
                            accessibilityDescription:nil];
        b.imagePosition = NSImageLeading;
        b.keyEquivalent = i ? @"t" : @"n";
        b.keyEquivalentModifierMask = NSEventModifierFlagCommand;
        caption(v, NSMakeRect(296, 469 + 36*i, 35, 18), i ? @"⌘T" : @"⌘N", 12, NO);
    }
    control(v, NSMakeRect(12, 535, 90, 30), @"Menu Bar ▾", self, @selector(barOptions:));
    caption(v, NSMakeRect(151, 542, 74, 18), @"v" M4_MONITOR_VERSION, 11, NO);
    NSButton *quit = control(v, NSMakeRect(242, 535, 94, 30), @"Quit Ember", self, @selector(quitApp:));
    quit.keyEquivalent = @"q";
    quit.keyEquivalentModifierMask = NSEventModifierFlagCommand;
}

- (void)barOptions:(NSButton *)sender {
    [self.menu popUpMenuPositioningItem:nil atLocation:NSMakePoint(0, NSHeight(sender.bounds)) inView:sender];
}

- (void)switchAwake:(NSSwitch *)sender {
    if (_awakeState.active) [self turnOff:sender];
    else [self activateWithMode:_awakeState.mode durationSeconds:self.lastDuration];
}

- (void)recordMetrics:(const Snapshot *)snap {
    [self.surface record:snap];
    char buf[48];
    self.values[0].stringValue = @(format_percent_x10(snap->cpu_x10, buf, sizeof(buf)));
    self.values[1].stringValue = @(format_bytes(snap->mem_used, buf, sizeof(buf)));
    self.values[2].stringValue = @(format_rate(snap->net_down, buf, sizeof(buf)));
    NSString *fan = snap->fan.rpm < 0 ? @"-- RPM" :
        [NSString stringWithFormat:@"%lld RPM", (long long)snap->fan.rpm];
    self.sensorStatus = [NSString stringWithFormat:@"● %s     %@     LPM %s",
        format_thermal_state(snap->thermal_state), fan, format_low_power_mode(snap->low_power_mode)];
    self.values[1].toolTip = [NSString stringWithUTF8String:_metrics.line1];
    self.machine.stringValue = snap->chip[0] ? [NSString stringWithUTF8String:snap->chip] : [NSString stringWithUTF8String:snap->model];
    self.machine.toolTip = [NSString stringWithUTF8String:snap->model];
    self.source.stringValue = snap->adapter_rating > 0
        ? [NSString stringWithFormat:@"%s · Rated %lld W", snap->power_source, (long long)snap->adapter_rating]
        : [NSString stringWithUTF8String:snap->power_source];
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
    if (!self.surface) return;
    BOOL active = _awakeState.active;
    int64_t remaining = awake_remaining_s(&_awakeState, nowMs);
    self.power.state = active ? NSControlStateValueOn : NSControlStateValueOff;
    self.modeTitle.stringValue = active ? (_awakeState.mode == AWAKE_MODE_SYSTEM ? @"System Only" : @"System & Display") : @"Keep Awake";
    NSString *icon = active && _awakeState.mode == AWAKE_MODE_DISPLAY ? @"sun.max.fill" : @"cup.and.saucer";
    self.ringIcon.image = [NSImage imageWithSystemSymbolName:icon accessibilityDescription:nil];
    if (active && _awakeState.duration_s > 0) {
        self.surface.progress = MIN(1.0, MAX(0.0, (double)remaining / _awakeState.duration_s));
        self.timeTitle.stringValue = [NSString stringWithFormat:@"%02lld:%02lld:%02lld",
            (long long)(remaining/3600), (long long)(remaining/60%60), (long long)(remaining%60)];
        NSDate *end = [NSDate dateWithTimeIntervalSinceNow:remaining];
        self.endTitle.stringValue = [@"Until " stringByAppendingString:
            [NSDateFormatter localizedStringFromDate:end dateStyle:NSDateFormatterShortStyle timeStyle:NSDateFormatterShortStyle]];
    } else {
        self.surface.progress = active ? 1 : 0;
        self.timeTitle.stringValue = active ? @"∞" : @"Off";
        self.endTitle.stringValue = active ? @"Until Disabled" : @"Allow automatic sleep";
    }
    self.surface.needsDisplay = YES;
    self.scope.selectedSegment = _awakeState.mode;
    BOOL matched = NO;
    for (NSButton *button in self.presets) {
        BOOL chosen = active && (button.tag == _awakeState.duration_s || (button.tag == -1 && !matched));
        matched |= chosen;
        button.layer.backgroundColor = (chosen ? NSColor.labelColor : NSColor.quaternaryLabelColor).CGColor;
        button.attributedTitle = [[NSAttributedString alloc] initWithString:button.title
            attributes:@{NSForegroundColorAttributeName: chosen ? NSColor.textBackgroundColor : NSColor.labelColor,
                         NSFontAttributeName: button.font ?: [NSFont systemFontOfSize:12]}];
        [button setAccessibilityValue:@(chosen)];
    }
    self.showCountdownItem.state = _showCountdownInBar ? NSControlStateValueOn : NSControlStateValueOff;
    self.showMetricsItem.state = _showMetricsInBar ? NSControlStateValueOn : NSControlStateValueOff;
    self.thermal.textColor = self.assertionError ? NSColor.systemRedColor : NSColor.secondaryLabelColor;
    self.thermal.stringValue = self.assertionError ?: self.sensorStatus ?: [NSString stringWithUTF8String:_metrics.line2];
    self.thermal.toolTip = self.thermal.stringValue;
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
    [self activateWithMode:_awakeState.mode durationSeconds:(int64_t)((NSButton *)sender).tag];
}

- (void)promptCustomDuration:(id)sender {
    (void)sender;
    [self.popover performClose:nil];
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
    AwakeMode newMode = (((NSSegmentedControl *)sender).selectedSegment == AWAKE_MODE_DISPLAY)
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
    [self.popover performClose:nil];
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
    [self.popover performClose:nil];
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


- (void)togglePopover:(id)sender {
    (void)sender;
    if (self.popover.shown) {
        [self.popover performClose:nil];
        return;
    }
    _menuOpen = YES;
    [self updateUI];
    NSStatusBarButton *button = self.statusItem.button;
    [self.popover showRelativeToRect:button.bounds ofView:button preferredEdge:NSMinYEdge];
    [self.popover.contentViewController.view.window makeKeyWindow];
    [self sampleMetricsAsync:NO];
    [self syncTimer];
}

- (void)popoverDidClose:(NSNotification *)notification {
    (void)notification;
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
    [self buildPopover];
    self.statusItem = [[NSStatusBar systemStatusBar] statusItemWithLength:NSVariableStatusItemLength];
    self.statusItem.button.target = self;
    self.statusItem.button.action = @selector(togglePopover:);
    [self.statusItem.button sendActionOn:NSEventMaskLeftMouseUp | NSEventMaskRightMouseUp];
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
