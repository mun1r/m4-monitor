#define main ember_entry
#import "../src/menubar/awake_app.m"
#undef main
#include <assert.h>

@interface TestDelegate : EmberAppDelegate
@property BOOL failRelease;
@end

@implementation TestDelegate
- (IOReturn)releasePowerID:(IOPMAssertionID)identifier {
    assert(identifier == 42);
    return self.failRelease ? kIOReturnError : kIOReturnSuccess;
}
@end

int main(void) {
    @autoreleasepool {
        TestDelegate *app = [TestDelegate new];
        AwakeState state;
        awake_init(&state, AWAKE_MODE_SYSTEM);
        app.menuOpen = YES;
        app.awakeState = state;
        [app syncTimer];
        assert(!app.timer);
        awake_start(&state, AWAKE_MODE_SYSTEM, 60, monotonic_ms());
        app.awakeState = state;
        [app syncTimer];
        assert(app.timer.valid);
        awake_start(&state, AWAKE_MODE_SYSTEM, 0, monotonic_ms());
        app.awakeState = state;
        [app syncTimer];
        assert(!app.timer);
        app.menuOpen = NO;
        awake_start(&state, AWAKE_MODE_SYSTEM, 60, monotonic_ms());
        app.awakeState = state;
        app.assertionID = 42;
        app.failRelease = YES;
        [app deactivate];
        assert(app.awakeState.active && app.assertionID == 42 && app.assertionError);
        app.failRelease = NO;
        [app deactivate];
        assert(!app.awakeState.active && !app.assertionID && !app.assertionError && !app.timer);
        app.assertionID = 42;
        [app applicationWillTerminate:[NSNotification notificationWithName:NSApplicationWillTerminateNotification object:app]];
        assert(!app.assertionID);
    }
    return 0;
}
