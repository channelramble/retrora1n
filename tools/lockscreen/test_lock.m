// Runs the library on a Mac, with small stand-ins for the parts of SpringBoard it sits on. A second passes when the test says so.
// xcrun clang -fno-objc-arc -w tools/lockscreen/test_lock.m -framework Foundation -o /tmp/test_lock && /tmp/test_lock
#define strcmp types_differ
#define notify_register_check registered
#define notify_get_state state_now
#define CFNotificationCenterAddObserver observe
#define dispatch_after_f after
#define NSLog quietly
#include "SkeuseLockScreen.m"
#undef strcmp
#undef NSLog
extern int printf(const char *, ...);

@interface NSObject (More)
+ (id)new;
+ (id)dictionaryWithObjectsAndKeys:(id)first, ...;
@end

// The same types have other places on a Mac
int types_differ(const char *a, const char *b) {
    for (;; a++, b++) {
        for (; *a >= '0' && *a <= '9'; a++)
            ;
        for (; *b >= '0' && *b <= '9'; b++)
            ;
        if (*a != *b)
            return 1;
        if (!*a)
            return 0;
    }
}

static int faults, put_aside, locked = 1, screen, calls, callback, emergency, video, came_back, blocked;
static void (*told)(void), (*waiting)(void *);
unsigned registered(const char *name, int *number) { *number = 7; return 0; }
unsigned state_now(int number, unsigned long long *state) { *state = number == 7 ? put_aside : 0; return 0; }
void observe(void *center, const void *who, void (*what)(void), id name, const void *object, long behavior) { told = what; }
void after(unsigned long long when, void *queue, void *with, void (*work)(void *)) { waiting = work; }
void quietly(id format, ...) {}

static void set_aside(int value) {
    if (put_aside != value) {
        put_aside = value;
        told();
    }
}

// ---- iOS 6
@interface SBAwayController : NSObject @end
@implementation SBAwayController
+ (id)sharedAwayController { static id one; return one = one ?: [self new]; }
- (BOOL)isLocked { return screen; }
- (BOOL)isMakingEmergencyCall { return emergency; }
@end
@interface SBTelephonyManager : NSObject @end
@implementation SBTelephonyManager
+ (id)sharedTelephonyManager { static id one; return one = one ?: [self new]; }
- (int)callCount { return calls; }
- (BOOL)isInEmergencyCallbackMode { return callback; }
@end
@interface SBConferenceManager : NSObject @end
@implementation SBConferenceManager
+ (id)sharedInstance { static id one; return one = one ?: [self new]; }
- (BOOL)inFaceTime { return video; }
@end
@interface UIApplication : NSObject @end
@implementation UIApplication
+ (id)sharedApplication { static id one; return one = one ?: [self new]; }
- (void)lockAfterCall { came_back++; screen = 1; set_aside(0); }
@end

static int tried, uncounted, grace;
@interface SBDeviceLockController : NSObject @end
@implementation SBDeviceLockController
+ (id)sharedController { static id one; return one = one ?: [self new]; }
- (BOOL)isDeviceLocked { return locked; }
- (BOOL)isBlocked { return blocked; }
- (int)_getGracePeriod { return grace; }
- (BOOL)attemptDeviceUnlockWithPassword:(id)code appRequested:(BOOL)for_app { tried++; uncounted += for_app; return code == @"right"; }
@end

static id shown;
static int shown_flags;
@interface SBUserNotificationAlert : NSObject @end
@implementation SBUserNotificationAlert
- (void)updateWithMessage:(id)content requestFlags:(int)flags { shown = content; shown_flags = flags; }
@end

// ---- The test
#define CHECK(what) do { if (!(what)) { faults++; printf("line %d: %s\n", __LINE__, #what); } } while (0)
static int seconds(int count) {
    int before = came_back;
    while (count-- && waiting) {
        void (*work)(void *) = waiting;
        waiting = 0;
        work(0);
    }
    return came_back - before;
}
// The Phone app is in front instead of the lock screen
static void call_from_lock_screen(void) {
    screen = 0;
    set_aside(1);
}
static void nothing_left(void) {
    set_aside(0);
    CHECK(!seconds(2) && !waiting);
    screen = locked = 1;
    calls = callback = emergency = video = 0;
}

int main(void) {
    CHECK(told && try_code && fill_box && without_code && !waiting);

    // A call that the Phone app ends properly
    call_from_lock_screen();
    CHECK(!seconds(2));
    calls = 1;
    CHECK(!seconds(3600));
    calls = 0;
    CHECK(!seconds(1));
    nothing_left();

    // The Phone app says nothing after the call
    call_from_lock_screen();
    calls = 1;
    seconds(10);
    calls = 0;
    CHECK(!seconds(2) && seconds(1) == 1 && screen && !put_aside);
    nothing_left();

    // No call comes up, and then the next one does
    call_from_lock_screen();
    CHECK(!seconds(WAIT_FOR_CALL - 2) && seconds(1) == 1 && screen);
    CHECK(!seconds(5) && !waiting);
    call_from_lock_screen();
    CHECK(!seconds(2));
    calls = 1;
    CHECK(!seconds(60));
    nothing_left();

    // The change is noticed as well if the last look is still to come
    call_from_lock_screen();
    calls = 1;
    seconds(5);
    calls = 0;
    set_aside(0);
    set_aside(1);
    CHECK(!seconds(WAIT_FOR_CALL - 1) && seconds(1) == 1);
    nothing_left();

    // The lock screen is still there, or the code was entered during the call
    set_aside(1);
    CHECK(!seconds(60));
    screen = locked = 0;
    CHECK(!seconds(60));
    locked = 1;
    CHECK(seconds(WAIT_FOR_CALL) == 1);
    nothing_left();

    // FaceTime, the emergency dialer and the time after an emergency call
    int *const busy[] = {&video, &emergency, &callback};
    for (int i = 0; i < 3; i++) {
        call_from_lock_screen();
        *busy[i] = 1;
        CHECK(!seconds(600));
        *busy[i] = 0;
        CHECK(seconds(3) == 1);
        nothing_left();
    }

    id lock = [SBDeviceLockController sharedController];
    CHECK([lock attemptDeviceUnlockWithPassword:@"right" appRequested:0] && [lock attemptDeviceUnlockWithPassword:@"right" appRequested:1]);
    CHECK(![lock attemptDeviceUnlockWithPassword:@"wrong" appRequested:1] && tried == 3 && !uncounted);
    blocked = 1;
    CHECK(![lock attemptDeviceUnlockWithPassword:@"right" appRequested:0] && ![lock attemptDeviceUnlockWithPassword:@"right" appRequested:1]);
    CHECK(tried == 3);

    // What Settings offers stays as it is
    int const times[][2] = {{0, 0}, {60, 60}, {300, 300}, {900, 900}, {3600, 3600}, {14400, 14400}, {14401, 14400}, {2147483647, 14400}, {-1, -1}};
    for (int i = 0; i < 9; i++) {
        grace = times[i][0];
        CHECK([lock _getGracePeriod] == times[i][1]);
    }

    id box = [SBUserNotificationAlert new], names = objc_getClass("NSDictionary");
    id own = [names dictionaryWithObjectsAndKeys:@"yes", @"AlertTopMost", @"Text", @"AlertHeader", (id)0];
    [box updateWithMessage:own requestFlags:3];
    CHECK(shown == own && shown_flags == 3);
    id const keys[] = {@"SBUserNotificationLockScreenAlertHeader", @"SBUserNotificationLockScreenAlertMessage"};
    for (int i = 0; i < 2; i++) {
        id later = [names dictionaryWithObjectsAndKeys:@"yes", @"AlertTopMost", @"Text", keys[i], @"OK", @"DefaultButtonTitle", (id)0];
        [box updateWithMessage:later requestFlags:i];
        CHECK(![shown objectForKey:@"AlertTopMost"] && [shown objectForKey:@"DefaultButtonTitle"] && [shown objectForKey:keys[i]]);
        CHECK([later objectForKey:@"AlertTopMost"] && shown_flags == i);
    }

    printf(faults ? "%d faults\n" : "The lock screen's tests are fine\n", faults);
    return faults != 0;
}
