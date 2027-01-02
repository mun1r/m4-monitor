/* Standalone macOS AppKit + IOKit Keep Awake menu bar utility (Ember). */
#import <AppKit/AppKit.h>
#import <ServiceManagement/ServiceManagement.h>
#import <QuartzCore/QuartzCore.h>
#include <math.h>
#import <IOKit/pwr_mgt/IOPMLib.h>
#include <dispatch/dispatch.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include "awake.h"
#include <time.h>

static NSString *const kPrefAwakeMode = @"AwakeMode";
static NSString *const kPrefShowCountdown = @"ShowCountdownInBar";

static const int64_t kPresets[] = {900, 1800, 3600, 7200, 14400, 28800, 0};

static NSString *tr(NSString *en, NSString *idText) {
    static BOOL indonesian;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        NSArray *languages = [NSBundle preferredLocalizationsFromArray:@[@"en", @"id"]
                                                      forPreferences:NSLocale.preferredLanguages];
        indonesian = [languages.firstObject isEqual:@"id"];
    });
    return indonesian ? idText : en;
}

static int64_t parseInput(NSString *text) {
    NSString *value = text.lowercaseString;
    value = [value stringByReplacingOccurrencesOfString:@"jam" withString:@"h"];
    value = [value stringByReplacingOccurrencesOfString:@"menit" withString:@"m"];
    value = [value stringByReplacingOccurrencesOfString:@"hari" withString:@"d"];
    value = [value stringByReplacingOccurrencesOfString:@"detik" withString:@"s"];
    value = [value stringByReplacingOccurrencesOfString:@"mnt" withString:@"m"];
    value = [value stringByReplacingOccurrencesOfString:@"," withString:@"."];
    return awake_parse_duration_s(value.UTF8String);
}

static int64_t restoredDuration(BOOL remember, NSNumber *saved) {
    if (!remember || ![saved isKindOfClass:NSNumber.class] || saved.longLongValue < 0 ||
        saved.longLongValue > AWAKE_MAX_DURATION_S) return 3600;
    return saved.longLongValue;
}

static NSString *durationLabel(int64_t seconds) {
    if (!seconds) return tr(@"Until disabled", @"Hingga dimatikan");
    long long h = seconds / 3600, m = seconds / 60 % 60;
    if (seconds % 60) return [NSString stringWithFormat:@"%02lld:%02lld:%02lld", h, m, (long long)(seconds % 60)];
    NSString *hours = [NSString stringWithFormat:@"%lld %@", h, tr(@"hr", @"jam")];
    NSString *minutes = [NSString stringWithFormat:@"%lld %@", m, tr(@"min", @"mnt")];
    return h && m ? [NSString stringWithFormat:@"%@ %@", hours, minutes] : h ? hours : minutes;
}

static NSString *endLabel(NSTimeInterval seconds) {
    NSDate *date = [NSDate dateWithTimeIntervalSinceNow:seconds];
    BOOL today = [NSCalendar.currentCalendar isDateInToday:date];
    return [tr(@"Until ", @"Hingga ") stringByAppendingString:
        [NSDateFormatter localizedStringFromDate:date dateStyle:today ? NSDateFormatterNoStyle : NSDateFormatterShortStyle
                                       timeStyle:NSDateFormatterShortStyle]];
}

static void fade(NSView *view, CFTimeInterval duration) {
    if (!view.window.visible || NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion) return;
    CATransition *transition = [CATransition animation];
    transition.type = kCATransitionFade;
    transition.duration = duration;
    [view.layer addAnimation:transition forKey:@"ember.fade"];
}

static BOOL darkAppearance(void) {
    return [[NSAppearance.currentDrawingAppearance bestMatchFromAppearancesWithNames:
        @[NSAppearanceNameAqua, NSAppearanceNameDarkAqua]] isEqual:NSAppearanceNameDarkAqua];
}

static int64_t monotonic_ms(void) {
    // Darwin's monotonic clock includes time spent asleep.
    return (int64_t)(clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW) / 1000000);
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

@interface EmberSurface : NSView
@property(nonatomic) CGFloat progress;
@property(nonatomic) BOOL active;
@end

@implementation EmberSurface
- (BOOL)isFlipped { return YES; }

- (void)drawRect:(NSRect)dirty {
    [super drawRect:dirty];
    BOOL opaque = NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceTransparency;
    [[NSColor.windowBackgroundColor colorWithAlphaComponent:opaque ? 1 : 0.82] setFill];
    NSRectFill(dirty);
    NSColor *orange = darkAppearance() ? [NSColor colorWithSRGBRed:1 green:0.62 blue:0.32 alpha:1]
                                       : [NSColor colorWithSRGBRed:0.92 green:0.35 blue:0.05 alpha:1];
    if (!self.active) orange = NSColor.secondaryLabelColor;
    NSBezierPath *tile = [NSBezierPath bezierPathWithRoundedRect:NSMakeRect(18, 60, NSWidth(self.bounds)-36, 102)
                                                        xRadius:18 yRadius:18];
    [[orange colorWithAlphaComponent:0.11] setFill];
    [tile fill];
    for (int i = 0; i < 2; i++) {
        NSBezierPath *arc = [NSBezierPath bezierPath];
        [arc appendBezierPathWithArcWithCenter:NSMakePoint(72, 111) radius:35
            startAngle:-90 endAngle:-90 + 360 * (i ? self.progress : 1) clockwise:NO];
        arc.lineWidth = self.active ? 5 : 2;
        arc.lineCapStyle = NSLineCapStyleRound;
        [[orange colorWithAlphaComponent:i ? 1 : 0.19] setStroke];
        if (!i || self.progress > 0) [arc stroke];
    }
    [NSColor.separatorColor setFill];
    NSRectFill(NSMakeRect(18, 316, NSWidth(self.bounds)-36, 1));
    NSRectFill(NSMakeRect(18, 396, NSWidth(self.bounds)-36, 1));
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

// Let AppKit track the press and keyboard focus. Draw both sides of the
// contrast pair in the same appearance, including after a theme change.
@interface EmberButton : NSButton
@property(nonatomic, strong) NSTrackingArea *tracking;
@property(nonatomic) BOOL hovering;
@property(nonatomic) BOOL preset;
@property(nonatomic) BOOL chosen;
@property(nonatomic, copy) NSString *shortcut;
@end

@implementation EmberButton
- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (self.tracking) [self removeTrackingArea:self.tracking];
    self.tracking = [[NSTrackingArea alloc] initWithRect:NSZeroRect
        options:NSTrackingMouseEnteredAndExited | NSTrackingActiveAlways | NSTrackingInVisibleRect
        owner:self userInfo:nil];
    [self addTrackingArea:self.tracking];
}
- (void)mouseEntered:(NSEvent *)event {
    (void)event;
    fade(self, 0.12);
    self.hovering = YES;
    self.needsDisplay = YES;
}
- (void)mouseExited:(NSEvent *)event {
    (void)event;
    fade(self, 0.12);
    self.hovering = NO;
    self.needsDisplay = YES;
}
- (BOOL)allowsVibrancy { return NO; }

- (void)drawRect:(NSRect)dirty {
    (void)dirty;
    BOOL pressed = [(NSButtonCell *)self.cell isHighlighted];
    BOOL contrast = NSWorkspace.sharedWorkspace.accessibilityDisplayShouldIncreaseContrast;
    NSBezierPath *shape = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(self.bounds, 0.5, 0.5)
                                                        xRadius:9 yRadius:9];
    NSColor *ink = NSColor.labelColor;
    if (self.chosen) {
        BOOL dark = darkAppearance();
        ink = dark ? NSColor.blackColor : NSColor.whiteColor;
        NSColor *accent = dark ? [NSColor colorWithSRGBRed:1 green:0.57 blue:0.30 alpha:1]
                               : [NSColor colorWithSRGBRed:0.76 green:0.25 blue:0.05 alpha:1];
        [accent setFill];
        [shape fill];
    } else if (self.preset) {
        [[NSColor.labelColor colorWithAlphaComponent:0.065] setFill];
        [shape fill];
    }
    if (pressed || self.hovering) {
        [[ink colorWithAlphaComponent:pressed ? 0.15 : 0.075] setFill];
        [shape fill];
    }
    if (self.preset && contrast) {
        [NSColor.labelColor setStroke];
        [shape stroke];
    }
    if (self.shortcut) {
        NSRect imageRect = NSMakeRect(8, NSMidY(self.bounds)-9, 18, 18);
        [self.image drawInRect:imageRect fromRect:NSZeroRect operation:NSCompositingOperationSourceOver
                      fraction:1 respectFlipped:YES hints:nil];
        NSDictionary *keys = @{NSFontAttributeName:[NSFont systemFontOfSize:12],
                               NSForegroundColorAttributeName:contrast ? ink : NSColor.secondaryLabelColor};
        NSSize size = [self.shortcut sizeWithAttributes:keys];
        [self.shortcut drawAtPoint:NSMakePoint(NSWidth(self.bounds)-size.width-9,
                                               floor((NSHeight(self.bounds)-size.height)/2))
                    withAttributes:keys];
    }
    NSDictionary *attributes = @{NSFontAttributeName:self.font ?: [NSFont systemFontOfSize:13],
                                  NSForegroundColorAttributeName:ink};
    NSString *title = self.chosen ? [@"✓ " stringByAppendingString:self.title] : self.title;
    NSSize size = [title sizeWithAttributes:attributes];
    CGFloat x = self.shortcut ? 35 : floor((NSWidth(self.bounds)-size.width)/2);
    [title drawAtPoint:NSMakePoint(x, floor((NSHeight(self.bounds)-size.height)/2))
            withAttributes:attributes];
}
@end

static EmberButton *control(NSView *parent, NSRect frame, NSString *title, id target, SEL action) {
    EmberButton *button = [[EmberButton alloc] initWithFrame:frame];
    [button setButtonType:NSButtonTypeMomentaryPushIn];
    button.wantsLayer = YES;
    button.title = title;
    button.target = target;
    button.action = action;
    button.bordered = NO;
    button.font = [NSFont systemFontOfSize:13 weight:NSFontWeightMedium];
    [button setAccessibilityLabel:title];
    [parent addSubview:button];
    return button;
}
@interface EmberAppDelegate : NSObject <NSApplicationDelegate, NSPopoverDelegate, NSTextFieldDelegate>
@property(nonatomic, strong) NSMenuItem *loginItem;
@property(nonatomic, strong) NSMenuItem *rememberItem;
@property(nonatomic) BOOL remember;
@property(nonatomic, strong) NSTextField *durationHint;
@property(nonatomic, strong) NSTextField *input;
@property(nonatomic, strong) NSTextField *preview;
@property(nonatomic, strong) NSView *editor;
@property(nonatomic, strong) NSButton *startButton;
@property (nonatomic, strong) NSStatusItem *statusItem;
@property (nonatomic, strong) NSMenu *menu;
@property (nonatomic, strong) NSTimer *timer;
@property (nonatomic, copy) NSArray<dispatch_source_t> *signalSources;

@property (nonatomic, strong) NSPopover *popover;
@property (nonatomic, strong) EmberSurface *surface;
@property (nonatomic, strong) NSSwitch *power;
@property (nonatomic, strong) NSSegmentedControl *scope;
@property (nonatomic, strong) NSImageView *ringIcon;
@property (nonatomic, strong) NSTextField *timeTitle;
@property (nonatomic, strong) NSTextField *modeTitle;
@property (nonatomic, strong) NSTextField *endTitle;
@property (nonatomic, copy) NSArray<EmberButton *> *presets;
@property (nonatomic) int64_t lastDuration;
@property (nonatomic, strong) NSMenuItem *showCountdownItem;

@property (nonatomic, assign) AwakeState awakeState;
@property (nonatomic, assign) IOPMAssertionID assertionID;
@property (nonatomic, assign) IOPMAssertionID pendingRelease;
@property (nonatomic, assign) BOOL showCountdownInBar;
@property (nonatomic, assign) BOOL menuOpen;
@property (nonatomic, copy) NSString *assertionError;

@property (nonatomic, assign) BOOL buttonInitialized;
@property (nonatomic, copy) NSString *lastSymbol;
@property (nonatomic, copy) NSString *lastBarTitle;
@end

@implementation EmberAppDelegate

- (instancetype)init {
    self = [super init];
    if (self) {
        _lastDuration = 3600;
        _assertionID = kIOPMNullAssertionID;
        awake_init(&_awakeState, AWAKE_MODE_SYSTEM);
    }
    return self;
}

- (void)loadPreferences {
    NSUserDefaults *defaults = [NSUserDefaults standardUserDefaults];
    [defaults registerDefaults:@{
        kPrefAwakeMode: @(AWAKE_MODE_SYSTEM),
        kPrefShowCountdown: @YES
    }];
    AwakeMode mode = ([defaults integerForKey:kPrefAwakeMode] == AWAKE_MODE_DISPLAY)
        ? AWAKE_MODE_DISPLAY : AWAKE_MODE_SYSTEM;
    awake_init(&_awakeState, mode);
    self.remember = [defaults boolForKey:@"RememberDuration"];
    NSNumber *saved = [defaults objectForKey:@"LastDuration"];
    self.lastDuration = restoredDuration(self.remember, saved);
    _showCountdownInBar = [defaults boolForKey:kPrefShowCountdown];
}

- (void)savePreferences {
    NSUserDefaults *defaults = [NSUserDefaults standardUserDefaults];
    [defaults setBool:self.remember forKey:@"RememberDuration"];
    if (self.remember) [defaults setObject:@(self.lastDuration) forKey:@"LastDuration"];
    else [defaults removeObjectForKey:@"LastDuration"];
    [defaults setInteger:(NSInteger)_awakeState.mode forKey:kPrefAwakeMode];
    [defaults setBool:_showCountdownInBar forKey:kPrefShowCountdown];
}

- (IOReturn)releasePowerID:(IOPMAssertionID)identifier {
    return IOPMAssertionRelease(identifier);
}

- (BOOL)releaseID:(IOPMAssertionID *)identifier {
    if (*identifier == kIOPMNullAssertionID) return YES;
    IOReturn ret = [self releasePowerID:*identifier];
    if (ret != kIOReturnSuccess && ret != kIOReturnNotFound) {
        self.assertionError = [NSString stringWithFormat:@"%@ (0x%x)", tr(@"Retry turning off", @"Coba matikan lagi"), (unsigned int)ret];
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
            *outError = [NSString stringWithFormat:@"%@ (0x%x)", tr(@"Activation failed", @"Gagal mengaktifkan"), (unsigned int)ret];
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
    self.menu = [[NSMenu alloc] initWithTitle:tr(@"Settings", @"Pengaturan")];
    self.menu.autoenablesItems = NO;
    self.showCountdownItem = [self makeItem:tr(@"Show countdown", @"Tampilkan hitung mundur") action:@selector(toggleShowCountdown:) key:@"" tag:0];
    [self.menu addItem:self.showCountdownItem];

    if (@available(macOS 13.0, *)) {
        self.loginItem = [self makeItem:tr(@"Launch at login", @"Buka saat masuk") action:@selector(toggleLogin:) key:@"" tag:0];
        [self.menu addItem:self.loginItem];
    }
    self.rememberItem = [self makeItem:tr(@"Remember last duration", @"Ingat durasi terakhir") action:@selector(toggleRemember:) key:@"" tag:0];
    [self.menu addItem:self.rememberItem];
    [self.menu addItem:NSMenuItem.separatorItem];
    [self.menu addItem:[self makeItem:tr(@"About Ember", @"Tentang Ember") action:@selector(about:) key:@"" tag:0]];
    self.popover = [NSPopover new];
    self.popover.behavior = NSPopoverBehaviorTransient;
    self.popover.delegate = self;
    NSViewController *vc = [NSViewController new];
    NSMutableArray *labels = [NSMutableArray array];
    for (NSUInteger i = 0; i < 6; i++) [labels addObject:durationLabel(kPresets[i])];
    [labels addObject:@"∞"];
    [labels addObject:tr(@"Custom", @"Khusus")];
    NSFont *presetFont = [NSFont systemFontOfSize:12 weight:NSFontWeightMedium];
    CGFloat cellWidth = 73;
    for (NSString *title in labels) {
        NSString *checked = [@"✓ " stringByAppendingString:title];
        CGFloat needed = [checked sizeWithAttributes:@{NSFontAttributeName:presetFont}].width;
        cellWidth = MAX(cellWidth, ceil(needed) + 14);
    }
    CGFloat width = 36 + 4 * cellWidth + 3 * 7;
    EmberSurface *v = [[EmberSurface alloc] initWithFrame:NSMakeRect(0, 0, width, 440)];
    self.surface = v;
    v.wantsLayer = YES;
    vc.view = v;
    self.popover.contentViewController = vc;
    self.popover.contentSize = v.frame.size;

    NSImageView *logo = [[NSImageView alloc] initWithFrame:NSMakeRect(14, 10, 40, 40)];
    logo.image = NSApp.applicationIconImage;
    [v addSubview:logo];
    caption(v, NSMakeRect(60, 18, 110, 26), @"Ember", 19, YES);
    caption(v, NSMakeRect(width-153, 22, 82, 18), tr(@"Keep Awake", @"Cegah Tidur"), 12, NO);
    self.power = [[NSSwitch alloc] initWithFrame:NSMakeRect(width-65, 17, 48, 28)];
    self.power.target = self;
    self.power.action = @selector(switchAwake:);
    [self.power setAccessibilityLabel:tr(@"Keep Awake", @"Cegah Tidur")];
    [v addSubview:self.power];
    self.ringIcon = [[NSImageView alloc] initWithFrame:NSMakeRect(56, 95, 32, 32)];
    self.ringIcon.symbolConfiguration = [NSImageSymbolConfiguration configurationWithPointSize:24
                                                                                  weight:NSFontWeightMedium];
    [self.ringIcon setAccessibilityElement:NO];
    [v addSubview:self.ringIcon];
    self.modeTitle = caption(v, NSMakeRect(128, 72, width-153, 19), @"", 13, YES);
    self.timeTitle = caption(v, NSMakeRect(126, 90, 200, 40), @"", 31, YES);
    self.endTitle = caption(v, NSMakeRect(128, 133, width-153, 17), @"", 12, NO);

    self.durationHint = caption(v, NSMakeRect(18, 204, width-36, 18), @"", 12, NO);
    NSMutableArray *buttons = [NSMutableArray array];
    for (NSUInteger i = 0; i < labels.count; i++) {
        NSRect frame = NSMakeRect(18 + (cellWidth+7)*(i%4), 226 + 40*(i/4), cellWidth, 34);
        SEL action = i == 7 ? @selector(promptCustomDuration:) : @selector(selectDurationPreset:);
        EmberButton *button = control(v, frame, labels[i], self, action);
        button.preset = YES;
        button.font = presetFont;
        [button setAccessibilityValue:@NO];
        button.tag = i == 7 ? -1 : kPresets[i];
        button.toolTip = i == 7 ? tr(@"Custom duration", @"Durasi khusus") : durationLabel(kPresets[i]);
        [button setAccessibilityLabel:button.toolTip];
        [buttons addObject:button];
    }
    self.presets = buttons;
    self.scope = [NSSegmentedControl segmentedControlWithLabels:@[tr(@"System only", @"Sistem saja"), tr(@"System & display", @"Sistem & layar")]
        trackingMode:NSSegmentSwitchTrackingSelectOne target:self action:@selector(selectMode:)];
    self.scope.segmentDistribution = NSSegmentDistributionFillEqually;
    self.scope.frame = NSMakeRect(16, 166, width-32, 34);
    [v addSubview:self.scope];

    NSArray *titles = @[@"Nadi", @"m4-monitor"];
    for (NSUInteger i = 0; i < 2; i++) {
        EmberButton *b = control(v, NSMakeRect(12, 320 + 36*i, width-24, 34), titles[i], self,
                              i ? @selector(openMonitor:) : @selector(openNadi:));
        b.shortcut = i ? @"⌘T" : @"⌘N";
        b.image = [NSImage imageWithSystemSymbolName:i ? @"terminal" : @"waveform"
                            accessibilityDescription:nil];
        b.imagePosition = NSImageLeading;
        b.keyEquivalent = i ? @"t" : @"n";
        b.keyEquivalentModifierMask = NSEventModifierFlagCommand;
    }
    [self buildEditor];
    control(v, NSMakeRect(12, 402, 132, 30), tr(@"⚙ Settings ▾", @"⚙ Pengaturan ▾"), self, @selector(barOptions:));
    NSButton *quit = control(v, NSMakeRect(width-124, 402, 111, 30), tr(@"Quit  ⌘Q", @"Keluar  ⌘Q"), self, @selector(quitApp:));
    quit.keyEquivalent = @"q";
    quit.keyEquivalentModifierMask = NSEventModifierFlagCommand;
}

- (void)toggleRemember:(id)sender {
    (void)sender;
    self.remember = !self.remember;
    [self savePreferences];
}

- (void)about:(id)sender {
    [self.popover performClose:nil];
    activate_app_for_dialog();
    [NSApp orderFrontStandardAboutPanel:sender];
}

- (void)toggleLogin:(id)sender {
    (void)sender;
    if (@available(macOS 13.0, *)) {
        SMAppService *service = SMAppService.mainAppService;
        if (service.status == SMAppServiceStatusRequiresApproval) {
            [SMAppService openSystemSettingsLoginItems];
            return;
        }
        NSError *error = nil;
        BOOL ok = service.status == SMAppServiceStatusEnabled ?
            [service unregisterAndReturnError:&error] : [service registerAndReturnError:&error];
        if (!ok) {
            [self.popover performClose:nil];
            if (error) [NSApp presentError:error];
        } else if (service.status == SMAppServiceStatusRequiresApproval) {
            [SMAppService openSystemSettingsLoginItems];
        }
    }
}

- (void)barOptions:(NSButton *)sender {
    self.rememberItem.state = self.remember ? NSControlStateValueOn : NSControlStateValueOff;
    if (@available(macOS 13.0, *)) {
        SMAppServiceStatus status = SMAppService.mainAppService.status;
        self.loginItem.state = status == SMAppServiceStatusRequiresApproval ? NSControlStateValueMixed :
            status == SMAppServiceStatusEnabled ? NSControlStateValueOn : NSControlStateValueOff;
    }
    [self.menu popUpMenuPositioningItem:nil atLocation:NSMakePoint(0, NSHeight(sender.bounds)) inView:sender];
}

- (void)switchAwake:(NSSwitch *)sender {
    if (_awakeState.active) [self turnOff:sender];
    else [self activateWithMode:_awakeState.mode durationSeconds:self.lastDuration];
}

// Keep the inactive outline visible against every menu bar background.
- (void)updateStatusButtonAtMs:(int64_t)nowMs {
    NSStatusBarButton *button = self.statusItem.button;
    if (!button) return;

    NSString *symbol = @"cup.and.saucer";
    NSString *label = tr(@"Ember inactive", @"Ember nonaktif");
    NSString *fallback = @"zz";
    if (_awakeState.active) {
        BOOL display = (_awakeState.mode == AWAKE_MODE_DISPLAY);
        symbol = display ? @"sun.max.fill" : @"cup.and.saucer.fill";
        label = display ? tr(@"Ember active (System & Display)", @"Ember aktif (sistem dan layar)") : tr(@"Ember active (System Only)", @"Ember aktif (sistem saja)");
        fallback = display ? @"ON*" : @"ON";
    }

    if (self.assertionError) {
        symbol = @"exclamationmark.triangle";
        label = self.assertionError;
        fallback = @"!";
    }
    button.toolTip = label;
    [button setAccessibilityLabel:label];
    char barBuf[128];
    awake_format_menubar_title(&_awakeState, nowMs,
                               _showCountdownInBar ? true : false,
                               barBuf, sizeof(barBuf));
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
    button.appearsDisabled = NO;
    button.title = barTitle;

    _buttonInitialized = YES;
    self.lastSymbol = symbol;
    self.lastBarTitle = barTitle;
}

- (void)updateMenuItemsAtMs:(int64_t)nowMs {
    if (!self.surface) return;
    BOOL active = _awakeState.active;
    int64_t remaining = awake_remaining_s(&_awakeState, nowMs);
    BOOL timed = active && _awakeState.duration_s > 0;
    BOOL failed = self.assertionError != nil;
    CGFloat progress = timed ? MIN(1.0, MAX(0.0, (double)remaining / _awakeState.duration_s)) : active ? 1 : 0;
    if (self.surface.active != active) fade(self.surface, 0.18);
    else if (self.surface.progress != progress && self.menuOpen) fade(self.surface, 0.2);
    self.surface.active = active;
    self.surface.progress = progress;
    self.power.state = active ? NSControlStateValueOn : NSControlStateValueOff;
    self.ringIcon.contentTintColor = failed ? NSColor.systemRedColor :
        active ? NSColor.systemOrangeColor : NSColor.secondaryLabelColor;
    NSString *icon = failed ? @"exclamationmark.triangle" : !active ? @"moon" :
        !timed ? @"infinity" : _awakeState.mode == AWAKE_MODE_DISPLAY ? @"sun.max.fill" : @"cup.and.saucer.fill";
    self.ringIcon.image = [NSImage imageWithSystemSymbolName:icon accessibilityDescription:nil];
    self.modeTitle.stringValue = active ? (_awakeState.mode == AWAKE_MODE_SYSTEM ?
        tr(@"System only", @"Sistem saja") : tr(@"System & display", @"Sistem & layar")) : @"";
    self.timeTitle.frame = NSMakeRect(126, active ? 90 : 76, NSWidth(self.surface.bounds)-148, 40);
    self.timeTitle.font = [NSFont monospacedDigitSystemFontOfSize:timed ? 31 : 24 weight:NSFontWeightSemibold];
    self.endTitle.frame = NSMakeRect(128, active ? 133 : 119, NSWidth(self.surface.bounds)-153, 17);
    if (timed) {
        self.timeTitle.stringValue = [NSString stringWithFormat:@"%02lld:%02lld:%02lld",
            (long long)(remaining/3600), (long long)(remaining/60%60), (long long)(remaining%60)];
        self.endTitle.stringValue = endLabel(MAX(0, _awakeState.expires_ms - nowMs) / 1000.0);
    } else {
        self.timeTitle.stringValue = active ? tr(@"Always awake", @"Tetap aktif") : tr(@"Inactive", @"Nonaktif");
        self.endTitle.stringValue = active ? durationLabel(0) : tr(@"Your Mac can sleep normally", @"Mac dapat tidur seperti biasa");
    }
    self.durationHint.stringValue = [(active ? tr(@"Duration · ", @"Durasi · ") :
        tr(@"Next start · ", @"Saat diaktifkan · ")) stringByAppendingString:durationLabel(active ? _awakeState.duration_s : self.lastDuration)];
    if (!self.editor.hidden) [self refreshPreview];
    self.surface.needsDisplay = YES;
    self.scope.selectedSegment = _awakeState.mode;
    BOOL matched = NO;
    for (EmberButton *button in self.presets) {
        BOOL chosen = active && (button.tag == _awakeState.duration_s || (button.tag == -1 && !matched));
        matched |= chosen;
        if (button.chosen == chosen) continue;
        button.chosen = chosen;
        button.needsDisplay = YES;
        [button setAccessibilityValue:@(chosen)];
    }
    self.showCountdownItem.state = _showCountdownInBar ? NSControlStateValueOn : NSControlStateValueOff;
    self.endTitle.textColor = self.assertionError ? NSColor.systemRedColor : NSColor.secondaryLabelColor;
    if (self.assertionError) self.endTitle.stringValue = self.assertionError;
    self.endTitle.toolTip = self.endTitle.stringValue;
}

- (void)updateUI {
    int64_t nowMs = monotonic_ms();
    [self updateStatusButtonAtMs:nowMs];
    [self updateMenuItemsAtMs:nowMs];
}

/* Keep the timer off while idle so the app causes zero wakeups when nothing updates. */
- (void)syncTimer {
    BOOL needed = (_awakeState.active && _awakeState.expires_ms > 0);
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

- (void)buildEditor {
    NSView *v = [[NSView alloc] initWithFrame:NSMakeRect(floor((NSWidth(self.surface.bounds)-313)/2), 203, 313, 103)];
    self.editor = v;
    v.hidden = YES;
    [self.surface addSubview:v];
    caption(v, NSMakeRect(0, 84, 313, 18), tr(@"Custom duration · up to 7 days", @"Durasi khusus · maksimal 7 hari"), 12, YES);
    self.input = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 51, 125, 26)];
    self.input.placeholderString = @"1:30 / 90";
    self.input.delegate = self;
    [self.input setAccessibilityLabel:tr(@"Hours and minutes or minutes", @"Jam dan menit atau menit")];
    [v addSubview:self.input];
    NSArray *steps = @[@(-3600), @3600, @(-60), @60];
    for (NSUInteger i = 0; i < steps.count; i++) {
        NSString *unit = i < 2 ? tr(@"hr", @"jam") : tr(@"min", @"mnt");
        NSString *title = [(i % 2 ? @"+" : @"−") stringByAppendingString:unit];
        EmberButton *b = control(v, NSMakeRect(130 + i * 46, 50, 44, 28), title, self, @selector(adjustDuration:));
        b.preset = YES;
        b.tag = [steps[i] integerValue];
        b.font = [NSFont systemFontOfSize:11];
    }
    self.preview = caption(v, NSMakeRect(0, 29, 313, 19), @"", 12, NO);
    NSButton *cancel = [NSButton buttonWithTitle:tr(@"Cancel", @"Batal") target:self action:@selector(cancelEditor:)];
    cancel.frame = NSMakeRect(122, 0, 90, 29);
    cancel.keyEquivalent = @"\033";
    [v addSubview:cancel];
    self.startButton = [NSButton buttonWithTitle:tr(@"Start", @"Mulai") target:self action:@selector(startCustom:)];
    self.startButton.frame = NSMakeRect(212, 0, 100, 29);
    self.startButton.keyEquivalent = @"\r";
    [v addSubview:self.startButton];
}

- (int64_t)inputSeconds {
    return parseInput(self.input.stringValue);
}

- (void)refreshPreview {
    int64_t seconds = self.inputSeconds;
    self.startButton.enabled = seconds > 0;
    self.preview.textColor = seconds > 0 ? NSColor.secondaryLabelColor : NSColor.systemRedColor;
    self.preview.stringValue = seconds > 0 ? endLabel(seconds)
        : tr(@"Use 1:30 or 90 minutes, up to 7 days.", @"Gunakan 1:30 atau 90 menit, maksimal 7 hari.");
}

- (void)controlTextDidChange:(NSNotification *)notification {
    (void)notification;
    [self refreshPreview];
}

- (void)adjustDuration:(NSButton *)sender {
    int64_t current = self.inputSeconds;
    int64_t seconds = MIN(AWAKE_MAX_DURATION_S, MAX(60, MAX(0, current) + sender.tag));
    self.input.stringValue = [NSString stringWithFormat:@"%lld:%02lld", (long long)(seconds/3600), (long long)(seconds/60%60)];
    [self refreshPreview];
}

- (void)setEditingDuration:(BOOL)editing {
    fade(self.surface, 0.2);
    self.editor.hidden = !editing;
    self.durationHint.hidden = editing;
    for (NSButton *button in self.presets) button.hidden = editing;
    self.power.enabled = !editing;
    self.scope.enabled = !editing;
    if (editing) {
        [self refreshPreview];
        [self.input selectText:nil];
    } else {
        if (self.menuOpen) [self.surface.window makeFirstResponder:self.power];
    }
}

- (void)promptCustomDuration:(id)sender {
    (void)sender;
    int64_t seconds = self.lastDuration ?: 3600;
    self.input.stringValue = seconds % 60 ? [NSString stringWithFormat:@"%llds", (long long)seconds]
        : [NSString stringWithFormat:@"%lld:%02lld", (long long)(seconds/3600), (long long)(seconds/60%60)];
    [self setEditingDuration:YES];
}

- (void)cancelEditor:(id)sender {
    (void)sender;
    [self setEditingDuration:NO];
}

- (void)startCustom:(id)sender {
    (void)sender;
    int64_t seconds = self.inputSeconds;
    if (seconds <= 0) { [self refreshPreview]; return; }
    [self activateWithMode:_awakeState.mode durationSeconds:seconds];
    if (!self.assertionError) [self setEditingDuration:NO];
}

- (BOOL)control:(NSControl *)control textView:(NSTextView *)view doCommandBySelector:(SEL)command {
    (void)control;
    (void)view;
    if (command == @selector(cancelOperation:)) { [self cancelEditor:nil]; return YES; }
    if (command == @selector(insertNewline:)) { [self startCustom:nil]; return YES; }
    return NO;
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

- (void)showLaunchError:(NSString *)message {
    dispatch_async(dispatch_get_main_queue(), ^{
        activate_app_for_dialog();
        NSAlert *alert = [NSAlert new];
        alert.messageText = tr(@"Ember could not open the monitor", @"Ember gagal membuka pemantau");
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
        [self showLaunchError:tr(@"Install Nadi.app in Applications alongside Ember, then try again.", @"Pasang Nadi.app di Aplikasi bersama Ember, lalu coba lagi.")];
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
        [self showLaunchError:tr(@"Check that Terminal is available and reinstall Ember with its bundled m4-monitor.", @"Pastikan Terminal tersedia dan pasang ulang Ember beserta m4-monitor.")];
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
    [self syncTimer];
}

- (void)popoverDidClose:(NSNotification *)notification {
    (void)notification;
    _menuOpen = NO;
    if (!self.editor.hidden) [self setEditingDuration:NO];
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
