// iMessage and FaceTime stay signed in with the Apple ID.
//
// From time to time iOS 6 has to show Apple again that the phone number belongs to this phone, for some numbers every day. That's
// when it also links the number with the Apple ID, and for this it sends along what it got from Apple when the password was typed.
// Apple only takes that while it's new. If it isn't, iOS 6 throws away the Apple ID's own registration, which was good for weeks,
// and asks for the password. After "Cancel" or a restart iMessage went on without the Apple ID and nothing said so: what was sent
// to it, or from the user's other devices, was missing.
//
// So the number is only linked with an Apple ID whose password was just typed. Otherwise it renews by itself. While the Apple ID's
// registration is good, it isn't thrown away because nobody typed the password, or because of something that Apple wants from the
// number. And if iOS 6 has to sign it out, it says so.
//
// It's built without an iOS SDK, so this declares what it uses.
#include <dlfcn.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef LOG
#define LOG "/private/var/mobile/Library/Logs/skeuse_imessage.log"
#endif
typedef struct objc_method *Method;
typedef void (*IMP)(void);
extern Class objc_getClass(const char *);
extern Method class_getInstanceMethod(Class, SEL);
extern IMP method_setImplementation(Method, IMP);
extern id objc_getAssociatedObject(id, const void *);
extern void objc_setAssociatedObject(id, const void *, id, unsigned long how);
extern int CFUserNotificationDisplayNotice(double timeout, unsigned long flags, id icon, id sound, id texts, id title, id text, id button);

@interface NSObject {
    Class isa;
}
+ (id)array;
+ (id)date;
- (unsigned)count;
- (id)objectAtIndex:(unsigned)index;
- (void)addObject:(id)object;
- (double)timeIntervalSinceNow;
- (unsigned)length;
- (signed char)isEqualToIgnoringCase:(id)text;
// Apple's IMDAppleRegistration: the phone number or the Apple ID, for iMessage or for FaceTime
- (int)registrationType;
- (int)serviceType;
- (int)registrationStatus;
- (void)setRegistrationStatus:(int)status;
- (id)registrationDate;
- (id)nextRegistrationDate;
- (id)cert;
- (id)bindings;
- (id)userID;
- (id)profileID;
- (id)registration;  // what one of the two has with one of the two services
@end

enum { APPLE_ID = 1, IMESSAGE = 1, REGISTERED = 8, NEW = 15 * 60, KEEP = 01401 };

// No names, numbers or addresses.
static void note(id registration, const char *what, int error) {
    int file = open(LOG, O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_NONBLOCK, 0600);
    if (file < 0)
        return;
    struct stat is;
    if (fstat(file, &is) || !S_ISREG(is.st_mode) || is.st_nlink != 1) {
        close(file);
        return;
    }
    if (is.st_size > 64 * 1024)
        ftruncate(file, 0);
    char line[160];
    time_t when = time(NULL);
    unsigned long length = strftime(line, 40, "%Y-%m-%d %H:%M:%S ", localtime(&when));
    length += snprintf(line + length, sizeof line - length, "%s, %s: %s (%d)\n",
                       [registration serviceType] == IMESSAGE ? "iMessage" : "FaceTime",
                       [registration registrationType] == APPLE_ID ? "Apple ID" : "number", what, error);
    write(file, line, length);
    close(file);
}

// The number is new when it has just registered. An Apple ID does that without its password too, so what counts is when that was typed.
static char typed;
static int is_new(id registration) {
    id when = [registration registrationDate];
    if (!when)
        return 1;  // it's signing in
    if ([registration registrationType] == APPLE_ID)
        when = objc_getAssociatedObject(registration, &typed);
    double since = when ? [when timeIntervalSinceNow] : NEW;
    return since > -NEW && since < NEW;
}

// One of them is about to register. What is it to be linked with?
static id (*link_for)(id, SEL, id);
static id new_link_for(id self, SEL command, id registration) {
    id other = link_for(self, command, registration);
    if ([registration registrationType] == APPLE_ID) {
        if (![registration registrationDate])  // for the first time, so the password was just typed
            objc_setAssociatedObject(registration, &typed, [objc_getClass("NSDate") date], KEEP);
        return other;
    }
    if (!other || is_new(other))
        return other;
    note(registration, "renews by itself", 0);
    return 0;
}

// iOS 6 makes up for a missing link: after a start, and whenever one of the two has registered.
static void (*check_links)(id, SEL, id, id, int);
static void check_new_links(id self, SEL command, id registration, id others, int status) {
    id list = [objc_getClass("NSMutableArray") array];
    for (unsigned i = 0; is_new(registration) && i < [others count]; i++)
        if (is_new([others objectAtIndex:i]))
            [list addObject:[others objectAtIndex:i]];
    check_links(self, command, registration, list, status);
}

// Somebody tapped Cancel, or there's no answer. iOS 6 leaves a registration alone that's good, but it has lost count by now.
static void (*failed)(id, SEL, id, int, id);
static void failed_to_sign_in(id self, SEL command, id registration, int error, id info) {
    int good = [registration registrationType] == APPLE_ID && [registration cert] && [[registration bindings] count] &&
                [[registration nextRegistrationDate] timeIntervalSinceNow] > 0;
    note(registration, good ? "no password, stays as it is" : "no password", error);
    if (good && [registration registrationStatus] < REGISTERED)
        [registration setRegistrationStatus:REGISTERED];
    failed(self, command, registration, error, info);
}

// After this iOS 6 switches the account off. If somebody was signing in just now, Settings shows what's wrong.
static void (*gone)(id, SEL, id, int, id);
static void is_gone(id self, SEL command, id registration, int error, id info) {
    int was_signed_in = [registration registrationType] == APPLE_ID && [registration nextRegistrationDate],
        messages = [registration serviceType] == IMESSAGE;
    note(registration, "signed out", error);
    gone(self, command, registration, error, info);  // it may have been the last one that held on to the registration
    if (!was_signed_in)
        return;
    CFUserNotificationDisplayNotice(0, 0, 0, 0, 0, messages ? @"iMessage Signed Out" : @"FaceTime Signed Out",
        messages ? @"iMessage is no longer signed in to your Apple ID. To sign in again, go to Settings > Messages > Send & Receive."
                 : @"FaceTime is no longer signed in to your Apple ID. To sign in again, go to Settings > FaceTime.", 0);
}

// Apple wants one of them to register again. iOS 6 tells all of them, and each throws its own registration away before it looks
// whether it was meant.
static void (*again)(id, SEL, id, id, id, id);
static void register_again(id self, SEL command, id handler, id who, id how, id service) {
    id mine = [self registration];
    if (![who length] || [who isEqualToIgnoringCase:[mine userID]] || [who isEqualToIgnoringCase:[mine profileID]])
        again(self, command, handler, who, how, service);
    else
        note(mine, "stays as it is, Apple meant another one", 0);
}

// Apple says that the Apple ID has other addresses now. iOS 6 can only ask which ones with a password that was just typed, so the box
// for it would come up out of nowhere. In Settings an address can still be added.
static void (*ask)(id, SEL);
static void ask_for_addresses(id self, SEL command) {
    id mine = [self registration];
    if ([mine registrationType] == APPLE_ID && !is_new(mine))
        note(mine, "doesn't ask for its addresses", 0);
    else
        ask(self, command);
}

__attribute__((constructor)) static void start(void) {
    dlopen("/System/Library/PrivateFrameworks/IMDAppleServices.framework/IMDAppleServices", RTLD_LAZY);
    Class both = objc_getClass("IMDAppleRegistrationController"), sign_in = objc_getClass("IMDAppleIDRegistrationCenter"),
          session = objc_getClass("IMDAppleServiceSession");
    Method links = class_getInstanceMethod(both, @selector(potentialLinkForRegistration:)),
           checks = class_getInstanceMethod(both, @selector(checkPhoneNumberLinkingForRegistration:againstRegistrations:requiredRegistrationStatus:)),
           ends = class_getInstanceMethod(both, @selector(_notifyRegistrationFailure:error:info:)),
           fails = class_getInstanceMethod(sign_in, @selector(_notifyAuthenticationFailure:error:info:)),
           orders = class_getInstanceMethod(session, @selector(handler:reregisterUserID:style:service:)),
           asks = class_getInstanceMethod(session, @selector(_updateHandles));
    // All or nothing: without the second one iOS 6 would ask for the link that the first one refuses, again and again.
    if (!links || !checks || !ends || !fails || !orders || !asks)
        return;
    link_for = (id (*)(id, SEL, id))method_setImplementation(links, (IMP)new_link_for);
    check_links = (void (*)(id, SEL, id, id, int))method_setImplementation(checks, (IMP)check_new_links);
    gone = (void (*)(id, SEL, id, int, id))method_setImplementation(ends, (IMP)is_gone);
    failed = (void (*)(id, SEL, id, int, id))method_setImplementation(fails, (IMP)failed_to_sign_in);
    again = (void (*)(id, SEL, id, id, id, id))method_setImplementation(orders, (IMP)register_again);
    ask = (void (*)(id, SEL))method_setImplementation(asks, (IMP)ask_for_addresses);
}
