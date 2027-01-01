// Closes four gaps in the lock screen. Apple closed the first two in later versions of iOS, the third comes with iOS 10's programs.
//
// SpringBoard puts the lock aside for a call and waits until the Phone app says that it's over. If no call comes up at all, or
// FaceTime fails, nobody says so, and the Phone app stays open with everybody's numbers. Here the lock comes back by itself.
//
// Where an app asks for the code, like Contacts does during a call, a wrong one didn't count: it could be tried without end.
//
// iOS 10's programs give a message box extra texts for the lock screen. iOS 6 doesn't know those: the box would be empty there, and
// its buttons work without the code. So it waits until the phone is unlocked.
//
// How long the phone stays open without the code is in a file that every program on the phone can write. So it's four hours at most,
// the longest time that Settings offers.
//
// It's built without an iOS SDK, so this declares what it uses.
#include "lock_logic.h"
typedef signed char BOOL;
typedef struct objc_method *Method;
typedef void (*IMP)(void);

extern Class objc_getClass(const char *);
extern Method class_getInstanceMethod(Class, SEL);
extern const char *method_getTypeEncoding(Method);
extern IMP method_setImplementation(Method, IMP);
extern int strcmp(const char *, const char *);
extern unsigned notify_register_check(const char *, int *), notify_get_state(int, unsigned long long *);
extern void *CFNotificationCenterGetDarwinNotifyCenter(void);
extern void CFNotificationCenterAddObserver(void *, const void *, void (*)(void), id, const void *, long);
extern char _dispatch_main_q;
extern unsigned long long dispatch_time(unsigned long long, long long);
extern void dispatch_after_f(unsigned long long, void *, void *, void (*)(void *));
extern void NSLog(id, ...);

@interface NSObject
+ (id)sharedApplication;
+ (id)sharedAwayController;
+ (id)sharedController;
+ (id)sharedInstance;
+ (id)sharedTelephonyManager;
+ (id)dictionaryWithDictionary:(id)other;
- (id)objectForKey:(id)key;
- (void)removeObjectForKey:(id)key;
- (int)callCount;
- (BOOL)isInEmergencyCallbackMode;
- (BOOL)isMakingEmergencyCall;
- (BOOL)inFaceTime;
- (BOOL)isDeviceLocked;
- (BOOL)isLocked;
- (BOOL)isBlocked;
- (void)lockAfterCall;
- (int)_getGracePeriod;
@end

#define PUT_ASIDE "com.apple.springboard.lockinterrupted"
static int token, watching;
static Watch watch;

static void look(void *nothing) {
    unsigned long long put_aside = 0;
    notify_get_state(token, &put_aside);
    watching = put_aside != 0;
    if (!watching)
        return;
    id screen = [objc_getClass("SBAwayController") sharedAwayController];
    id phone = [objc_getClass("SBTelephonyManager") sharedTelephonyManager];
    int call = [phone callCount] > 0 || [phone isInEmergencyCallbackMode] || [screen isMakingEmergencyCall]
        || [[objc_getClass("SBConferenceManager") sharedInstance] inFaceTime];
    int open = [[objc_getClass("SBDeviceLockController") sharedController] isDeviceLocked] && ![screen isLocked];
    if (lock_again(&watch, open, call)) {
        NSLog(@"No call any more, locking again");
        [[objc_getClass("UIApplication") sharedApplication] lockAfterCall];
    }
    dispatch_after_f(dispatch_time(0, 1000000000), &_dispatch_main_q, 0, look);
}

static void changed(void) {
    watch = (Watch){0, 0};
    if (!watching)
        look(0);
}

static BOOL (*try_code)(id, SEL, id, BOOL);
static BOOL count_every_code(id lock, SEL command, id code, BOOL for_app) {
    return ![lock isBlocked] && try_code(lock, command, code, 0);
}

static void (*fill_box)(id, SEL, id, int);
static void keep_below_lock(id box, SEL command, id content, int flags) {
    if ([content objectForKey:@"SBUserNotificationLockScreenAlertHeader"] || [content objectForKey:@"SBUserNotificationLockScreenAlertMessage"]) {
        content = [objc_getClass("NSMutableDictionary") dictionaryWithDictionary:content];
        [content removeObjectForKey:@"AlertTopMost"];
    }
    fill_box(box, command, content, flags);
}

static int (*without_code)(id, SEL);
static int not_for_ever(id lock, SEL command) {
    enum { FOUR_HOURS = 4 * 60 * 60 };
    int seconds = without_code(lock, command);
    return seconds < FOUR_HOURS ? seconds : FOUR_HOURS;
}

static void replace(const char *class, SEL selector, const char *types, void *with, void *original) {
    Method method = class_getInstanceMethod(objc_getClass(class), selector);
    if (method && !strcmp(method_getTypeEncoding(method), types))
        *(IMP *)original = method_setImplementation(method, (IMP)with);
}

__attribute__((constructor)) static void start(void) {
    replace("SBDeviceLockController", @selector(attemptDeviceUnlockWithPassword:appRequested:), "c16@0:4@8c12", count_every_code, &try_code);
    replace("SBUserNotificationAlert", @selector(updateWithMessage:requestFlags:), "v16@0:4@8i12", keep_below_lock, &fill_box);
    replace("SBDeviceLockController", @selector(_getGracePeriod), "i8@0:4", not_for_ever, &without_code);
    if (!notify_register_check(PUT_ASIDE, &token))
        CFNotificationCenterAddObserver(CFNotificationCenterGetDarwinNotifyCenter(), 0, changed, @PUT_ASIDE, 0, 4);
}
