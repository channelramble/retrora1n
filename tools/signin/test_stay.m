// What SkeuseStaySignedIn.m changes, with a model of iOS 6's message service and of Apple's server. The model does what iOS 6's own
// code does, and without the library it loses the Apple ID as the phone did.
// xcrun clang -w tools/signin/test_stay.m -framework Foundation -o /tmp/test_stay && /tmp/test_stay
#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
static double now;
static char log_file[1024];
Class test_class(const char *name);
int test_notice(double timeout, unsigned long flags, id icon, id sound, id texts, id title, id text, id button);
#define dlopen(path, how) 0
#define constructor used
#define LOG log_file
#define time(where) (1798779600 + (time_t)now)
#define objc_getClass test_class
#define CFUserNotificationDisplayNotice test_notice
#include "SkeuseStaySignedIn.m"
#undef time
#undef objc_getClass

extern Class objc_getClass(const char *);
Class test_class(const char *name) { return objc_getClass(strcmp(name, "NSDate") ? name : "When"); }

@interface NSObject (Test)
+ (id)alloc;
+ (id)new;
+ (id)arrayWithObjects:(id)first, ...;
- (id)init;
- (const char *)UTF8String;
@end
#define TRUE_THAT(what) do { if (!(what)) { wrong++; printf("line %d: %s\n", __LINE__, #what); } } while (0)
static int wrong;
enum { HOUR = 3600, DAY = 24 * HOUR, FAILED = -1, UNKNOWN = 3, ASKING = 4, KNOWN = 6, BUSY = 7 };
enum { NOBODY, CANCELS, TYPES };                   // what happens to the box for the password
enum { FINE, OLD_TOKEN = 5000, OLD_LINK = 5099 };  // Apple's answers
enum { WRONG_PASSWORD = 18 };
static int user, boxes, texts, requests, linked, asked, notices, notice_for_messages;
static int answer_to_an_old_link, lasts, certificate_lasts, refuses_the_number, number_has_an_old_signature;

int test_notice(double timeout, unsigned long flags, id icon, id sound, id names, id title, id text, id button) {
    notices++;
    notice_for_messages = strstr([title UTF8String], "iMessage") && strstr([text UTF8String], "Settings > Messages > Send & Receive");
    TRUE_THAT(notice_for_messages || (strstr([title UTF8String], "FaceTime") && strstr([text UTF8String], "Settings > FaceTime.")));
    TRUE_THAT(!timeout && !flags);
    return 0;
}

@interface When : NSObject { @public double at; } @end
@implementation When
+ (id)date { When *date = [When new]; date->at = now; return date; }
- (double)timeIntervalSinceNow { return at - now; }
@end
static id when(double at) { When *date = [When new]; date->at = at; return date; }

@interface Name : NSObject { @public const char *is; } @end
@implementation Name
- (unsigned)length { return strlen(is); }
- (signed char)isEqualToIgnoringCase:(Name *)other { return other && !strcasecmp(is, other->is); }
@end
static id name(const char *is) { Name *n = [Name new]; n->is = is; return n; }

// --- A registration, and what's saved of it ---

@interface Registration : NSObject {
@public
    int type, service, status, retries, addresses;
    id date, next, cert, bindings, other;  // other: what it's linked with
    double token;                          // since when it has one, 0 for none
    int waits, is_saved, on, requests;
}
@end
static Registration *let_go;  // iOS 6 may have freed it, so nobody looks at it again
@implementation Registration
- (int)registrationType { TRUE_THAT(self != let_go); return type; }
- (int)serviceType { TRUE_THAT(self != let_go); return service; }
- (int)registrationStatus { return status; }
- (void)setRegistrationStatus:(int)to { status = to; }
- (id)registrationDate { return date; }
- (id)nextRegistrationDate { return next; }
- (id)cert { return cert; }
- (id)bindings { return bindings; }
- (id)userID { return name(type == APPLE_ID ? "D:1000000001" : "P:+15550100"); }
- (id)profileID { return name(type == APPLE_ID ? "D:1000000001" : "+15550100"); }
@end
static Registration *number, *apple_id;
static id both, sign_in, others;

// --- iOS 6 ---

@interface IMDAppleRegistrationController : NSObject @end
@interface IMDAppleIDRegistrationCenter : NSObject @end
@interface IMDAppleServiceSession : NSObject { @public Registration *mine; } @end
static IMDAppleServiceSession *sessions[2];
@interface NSObject (Service)
- (id)potentialLinkForRegistration:(id)registration;
- (void)checkPhoneNumberLinkingForRegistration:(id)registration againstRegistrations:(id)others requiredRegistrationStatus:(int)status;
- (void)_notifyRegistrationFailure:(id)registration error:(int)error info:(id)info;
- (void)_notifyAuthenticationFailure:(id)registration error:(int)error info:(id)info;
- (void)handler:(id)handler reregisterUserID:(id)who style:(id)how service:(id)service;
- (void)_updateHandles;
@end

static void provision(Registration *), enroll(Registration *);

static void save(Registration *r) { r->is_saved = r->cert && r->bindings && r->date; }

static void sign_out(Registration *r, int error) {
    [both _notifyRegistrationFailure:r error:error info:0];
    let_go = 0;
}

static void ask_for_password(Registration *r) {
    if (r->waits)
        return;
    boxes++;
    if (r->status <= UNKNOWN)
        r->status = ASKING;
    if (user == NOBODY)
        r->waits = 1;
    else if (user == CANCELS)
        [sign_in _notifyAuthenticationFailure:r error:0 info:0];
    else {
        r->token = now;
        r->retries = 0;
        if (r->status < REGISTERED) {
            r->status = KNOWN;
            [both checkPhoneNumberLinkingForRegistration:r againstRegistrations:others requiredRegistrationStatus:KNOWN];
            if (!r->cert)
                provision(r);
        }
    }
}

static void has_registered(Registration *r) {
    r->date = when(now);
    r->next = when(now + (r->type == APPLE_ID ? 28 * DAY : DAY));
    r->status = REGISTERED;
    save(r);
    [both checkPhoneNumberLinkingForRegistration:r againstRegistrations:others requiredRegistrationStatus:REGISTERED];
}

static void send_text(Registration *r) {
    texts++;
    r->token = now;
    r->status = KNOWN;
    number_has_an_old_signature = 0;
    provision(r);
}

static void provisioning_failed(Registration *r) {
    r->other = 0;
    if (r->type == APPLE_ID) {
        r->token = 0;
        if (r->retries++ > 2)
            sign_out(r, WRONG_PASSWORD);
        else {
            r->status = UNKNOWN;
            ask_for_password(r);
        }
        return;
    }
    Registration *link = [both potentialLinkForRegistration:r];
    if (!link) {
        send_text(r);
        return;
    }
    if (link->retries++ > 4) {
        sign_out(r, WRONG_PASSWORD);
        return;
    }
    link->token = 0;
    link->status = UNKNOWN;
    provision(r);
    ask_for_password(link);
}

static void provision(Registration *r) {
    if (r->status <= 5 || !r->token)
        return;
    TRUE_THAT(++requests < 1000);
    if (requests > 1000)
        return;
    r->requests++;
    Registration *link = [both potentialLinkForRegistration:r];
    if (link && !link->token)
        link = 0;
    if (r->type == APPLE_ID) {
        // The number can be among the addresses of the Apple ID, and iOS 6 only takes it out if it goes along as a link.
        TRUE_THAT(link || !number->on || !number->token);
        if (!r->addresses && !link) {
            provisioning_failed(r);
            return;
        }
    }
    if (r->status < BUSY)
        r->status = BUSY;
    if (r->type == APPLE_ID ? now - r->token > lasts : refuses_the_number && refuses_the_number--) {
        provisioning_failed(r);
        return;
    }
    if (link && (link->type == APPLE_ID ? now - link->token > lasts : number_has_an_old_signature)) {
        if (link->type == APPLE_ID && answer_to_an_old_link == OLD_TOKEN) {
            provisioning_failed(r);
            return;
        }
        link->token = 0;
        enroll(link);
        provision(r);
        return;
    }
    r->other = link;
    linked += link != 0;
    r->cert = r->bindings = [objc_getClass("NSMutableArray") arrayWithObjects:@"something", (id)0];
    has_registered(r);
}

// With the certificate. At the end of the day the number needs a text message, and the Apple ID the password if Apple wants it.
static void enroll(Registration *r) {
    int in_time = r->cert && [r->next timeIntervalSinceNow] > 0;
    if (in_time || (r->type == APPLE_ID && r->cert && certificate_lasts)) {
        if (r->type != APPLE_ID) {
            r->token = now;
            number_has_an_old_signature = 0;
        }
        has_registered(r);
    } else if (r->type != APPLE_ID)
        send_text(r);
    else {
        r->cert = r->bindings = 0;
        r->token = 0;
        save(r);
        r->status = UNKNOWN;
        ask_for_password(r);
    }
}

@implementation IMDAppleRegistrationController
- (id)potentialLinkForRegistration:(Registration *)r {
    Registration *link = r == number ? apple_id : number;
    return link->on ? link : 0;
}
- (void)checkPhoneNumberLinkingForRegistration:(Registration *)r againstRegistrations:(id)list requiredRegistrationStatus:(int)status {
    for (unsigned i = 0; r->status >= status && i < [list count]; i++) {
        Registration *r2 = [list objectAtIndex:i];
        if (r2->type == r->type || !r2->on)
            continue;
        if (number->other != apple_id && number->token && apple_id->token)
            provision(number);
        if (apple_id->other != number && number->token && apple_id->token)
            provision(apple_id);
    }
}
- (void)_notifyRegistrationFailure:(Registration *)r error:(int)error info:(id)info {
    r->status = FAILED;
    r->on = r->is_saved = 0;
    let_go = r;
}
@end
@implementation IMDAppleIDRegistrationCenter
- (void)_notifyAuthenticationFailure:(Registration *)r error:(int)error info:(id)info {
    r->waits = 0;
    r->token = 0;
    if (r->status <= KNOWN)
        r->status = FAILED;
    if (r->status < REGISTERED)
        sign_out(r, error);
}
@end
@implementation IMDAppleServiceSession
- (id)registration { return mine; }
- (void)handler:(id)handler reregisterUserID:(id)who style:(id)how service:(id)service {
    int style = [how length];
    if (style == 0) {
        mine->status = 0;
        save(mine);
    } else if (style == 1)
        mine->cert = 0;
    if ([who length] && ![who isEqualToIgnoringCase:[mine userID]] && ![who isEqualToIgnoringCase:[mine profileID]])
        return;
    if (style == 0) {
        mine->cert = 0;
        mine->token = 0;
        save(mine);
    }
    enroll(mine);
}
- (void)_updateHandles {
    if (mine->status != REGISTERED || mine->type != APPLE_ID)
        return;
    asked++;
    if (!mine->token || now - mine->token > lasts) {
        mine->token = 0;
        ask_for_password(mine);
    }
}
@end

// --- Days on the phone ---

static Registration *make(int type) {
    Registration *r = [Registration new];
    r->type = type;
    r->service = IMESSAGE;
    r->addresses = 3;
    r->on = 1;
    return r;
}

static void sign_in_to(Registration *r) {
    r->status = UNKNOWN;
    if (r->type == APPLE_ID)
        ask_for_password(r);
    else
        enroll(r);
}

// What iOS 6 has in memory is gone, and with it what came with the password.
static void restart(void) {
    Registration **all[] = {&number, &apple_id};
    for (int i = 0; i < 2; i++) {
        Registration *old = *all[i], *r = *all[i] = make(old->type);
        sessions[i]->mine = r;
        r->service = old->service;
        r->on = old->on;
        if (!old->on)
            continue;
        if (!old->is_saved) {
            sign_in_to(r);
            continue;
        }
        r->date = old->date, r->next = old->next, r->cert = old->cert, r->bindings = old->bindings, r->other = old->other;
        r->is_saved = 1;
        r->token = r == number ? old->token : 0;
        r->status = REGISTERED;
    }
    others = [objc_getClass("NSMutableArray") arrayWithObjects:number, apple_id, (id)0];
    [both checkPhoneNumberLinkingForRegistration:apple_id againstRegistrations:others requiredRegistrationStatus:REGISTERED];
}

static void wait_for(double seconds) {
    for (double end = now + seconds; now < end; now += 60) {
        if (number->on && [number->next timeIntervalSinceNow] <= 0)
            enroll(number);
        if (apple_id->on && apple_id->next && !apple_id->waits && [apple_id->next timeIntervalSinceNow] <= 0)
            enroll(apple_id);
    }
}

static void new_phone(void) {
    now += 1000 * DAY;
    boxes = texts = requests = linked = asked = notices = refuses_the_number = number_has_an_old_signature = 0;
    number = make(0);
    apple_id = make(APPLE_ID);
    for (int i = 0; i < 2; i++) {
        sessions[i] = [IMDAppleServiceSession new];
        sessions[i]->mine = i ? apple_id : number;
    }
    others = [objc_getClass("NSMutableArray") arrayWithObjects:number, apple_id, (id)0];
    user = TYPES;
    sign_in_to(number);
}

static void new_phone_with_apple_id(int seconds_later) {
    new_phone();
    wait_for(seconds_later);
    sign_in_to(apple_id);
    TRUE_THAT(number->status == REGISTERED && apple_id->status == REGISTERED);
    TRUE_THAT(boxes == 1 && texts == 1 && apple_id->other == number);
}

static void apple_wants(const char *who, int style) {
    for (int i = 0; i < 2; i++)
        [sessions[i] handler:0 reregisterUserID:who ? name(who) : 0 style:name("--" + 2 - style) service:0];
}

static void addresses_changed(void) {
    for (int i = 0; i < 2; i++)
        [sessions[i] _updateHandles];
}

static long log_size(void) {
    struct stat file;
    return stat(log_file, &file) ? -1 : (long)file.st_size;
}

static int log_has(const char *text) {
    static char all[70000];
    FILE *file = fopen(log_file, "r");
    unsigned long size = file ? fread(all, 1, sizeof all - 1, file) : 0;
    all[size] = 0;
    if (file)
        fclose(file);
    return strstr(all, text) != 0;
}

// As iOS 6 is, it loses the Apple ID.
static void without(void) {
    answer_to_an_old_link = OLD_TOKEN;
    lasts = 12 * HOUR;
    new_phone_with_apple_id(5 * 60);
    user = NOBODY;
    wait_for(DAY + HOUR);
    TRUE_THAT(number->status == REGISTERED && texts == 2);
    TRUE_THAT(apple_id->status == ASKING && boxes == 2);  // as on 2026-12-31
    user = CANCELS;
    [sign_in _notifyAuthenticationFailure:apple_id error:0 info:0];
    restart();
    TRUE_THAT(!apple_id->on && !notices);

    new_phone_with_apple_id(5 * 60);
    user = NOBODY;
    now += HOUR;
    apple_wants("P:+15550100", 0);
    TRUE_THAT(apple_id->status == 0);
    lasts = DAY;
    new_phone_with_apple_id(5 * 60);
    user = NOBODY;
    now += 2 * DAY;
    addresses_changed();
    TRUE_THAT(asked == 1 && boxes == 2);
}

int main(void) {
    snprintf(log_file, sizeof log_file, "%s/test_stay.%d.log", getenv("TMPDIR") ?: "/tmp", getpid());
    unlink(log_file);
    both = [IMDAppleRegistrationController new];
    sign_in = [IMDAppleIDRegistrationCenter new];
    without();
    start();
    for (int variant = 0; variant < 8; variant++) {
        answer_to_an_old_link = variant & 1 ? OLD_TOKEN : OLD_LINK;
        lasts = variant & 2 ? 12 * HOUR : 2 * HOUR;
        certificate_lasts = variant & 4;

        // Both new: they're linked, as iOS 6 does it.
        new_phone_with_apple_id(5 * 60);
        TRUE_THAT(number->other == apple_id);

        // The next day the number renews, nobody is at the phone, and it restarts.
        user = NOBODY;
        wait_for(DAY + HOUR);
        TRUE_THAT(number->status == REGISTERED && texts == 2);
        restart();
        TRUE_THAT(apple_id->status == REGISTERED && apple_id->on && apple_id->cert && boxes == 1);

        // Three more weeks with a restart every other day and nobody who types anything
        for (int i = 2; i < 23; i++) {
            wait_for(DAY);
            if (i % 2)
                restart();
            TRUE_THAT(apple_id->status == REGISTERED && apple_id->on && number->status == REGISTERED);
        }
        TRUE_THAT(boxes == 1 && texts == 23 && !number->other && !notices);
        // After four weeks Apple takes the certificate again, or it wants the password. Without that the Apple ID is gone.
        wait_for(6 * DAY);
        if (certificate_lasts)
            TRUE_THAT(apple_id->status == REGISTERED && boxes == 1);
        else {
            TRUE_THAT(apple_id->status == ASKING && boxes == 2 && !notices);
            [sign_in _notifyAuthenticationFailure:apple_id error:0 info:0];
            TRUE_THAT(!apple_id->on && log_has("iMessage, Apple ID: signed out (0)"));
            TRUE_THAT(notices == 1 && notice_for_messages);
        }
        TRUE_THAT(number->status == REGISTERED);

        // Four weeks without a restart, and both renew within minutes: the password is still the old one.
        new_phone_with_apple_id(5 * 60);
        certificate_lasts = 1;
        user = NOBODY;
        wait_for(28 * DAY - HOUR);
        number->next = when(now + HOUR);
        wait_for(2 * HOUR);
        TRUE_THAT([apple_id->date timeIntervalSinceNow] > -2 * HOUR && boxes == 1 && !number->other && apple_id->status == REGISTERED);
        // Nor does the number register once more because the Apple ID has, or the Apple ID's password count as new because it asks.
        number->date = when(now);
        int before = number->requests;
        enroll(apple_id);
        TRUE_THAT(number->requests == before && boxes == 1);
        TRUE_THAT([both potentialLinkForRegistration:apple_id] == number && ![both potentialLinkForRegistration:number]);
        certificate_lasts = variant & 4;

        // The password is typed hours after the number has registered. The number goes along with the Apple ID, but it isn't touched.
        new_phone_with_apple_id(15 * HOUR);
        TRUE_THAT(linked == 1 && number->requests == 1 && apple_id->requests == 1);
        restart();
        TRUE_THAT(apple_id->status == REGISTERED && boxes == 1 && linked == 1);
        // Apple wants the number's signature anew: it registers again without a text message, and then both are linked.
        new_phone();
        number_has_an_old_signature = 1;
        wait_for(15 * HOUR);
        sign_in_to(apple_id);
        TRUE_THAT(apple_id->other == number && number->other == apple_id && boxes == 1 && texts == 1);
        // The box was on the screen for a day before somebody typed the password.
        new_phone();
        user = NOBODY;
        sign_in_to(apple_id);
        wait_for(DAY + HOUR);
        TRUE_THAT(boxes == 1 && texts == 2 && number->status == REGISTERED);
        apple_id->waits = boxes = 0;
        user = TYPES;
        ask_for_password(apple_id);
        TRUE_THAT(apple_id->status == REGISTERED && apple_id->other == number && boxes == 1 && texts == 2);

        // No address is switched on: only the number leads to it.
        new_phone();
        apple_id->addresses = 0;
        wait_for(lasts / 2);
        sign_in_to(apple_id);
        TRUE_THAT(apple_id->other == number && apple_id->status == REGISTERED);

        // Apple doesn't take what the number sends: another text message, and the Apple ID has nothing to do with it.
        new_phone_with_apple_id(5 * 60);
        user = NOBODY;
        now += DAY;
        refuses_the_number = 3;
        enroll(number);
        TRUE_THAT(texts == 5 && number->status == REGISTERED && apple_id->status == REGISTERED && boxes == 1);

        // Apple wants one of them to register again, and the other one stays as it is.
        for (int style = 0; style < 3; style++) {
            static const char *numbers[] = {"P:+15550100", "p:+15550100", "+15550100"};
            for (int i = 0; i < 3; i++) {
                new_phone_with_apple_id(5 * 60);
                user = NOBODY;
                now += HOUR;
                id was = apple_id->date;
                apple_wants(numbers[i], style);
                TRUE_THAT(apple_id->status == REGISTERED && apple_id->cert && apple_id->date == was && boxes == 1);
                TRUE_THAT(number->status == REGISTERED && [number->date timeIntervalSinceNow] == 0);
            }
            new_phone_with_apple_id(5 * 60);
            user = NOBODY;
            now += HOUR;
            id was = number->date;
            apple_wants("d:1000000001", style);
            TRUE_THAT(number->status == REGISTERED && number->cert && number->date == was && texts == 1);
            TRUE_THAT(style == 2 ? apple_id->status == REGISTERED && boxes == 1 : apple_id->status == ASKING && boxes == 2);
            new_phone_with_apple_id(5 * 60);
            user = NOBODY;
            now += HOUR;
            apple_wants("D:1000000002", style);
            TRUE_THAT(number->status == REGISTERED && apple_id->status == REGISTERED && boxes == 1 && texts == 1 && number->cert && apple_id->cert);
            // everybody
            apple_wants(style % 2 ? 0 : "", style);
            TRUE_THAT([number->date timeIntervalSinceNow] == 0);
            TRUE_THAT(style == 2 ? [apple_id->date timeIntervalSinceNow] == 0 : boxes == 2);
        }

        // The Apple ID has other addresses: iOS 6 asks which ones, but not if it needs the password for it.
        new_phone_with_apple_id(5 * 60);
        user = NOBODY;
        addresses_changed();
        TRUE_THAT(asked == 1 && boxes == 1);
        now += DAY;
        addresses_changed();
        restart();
        addresses_changed();
        TRUE_THAT(asked == 1 && boxes == 1 && apple_id->status == REGISTERED);

        // Something asks for the password while all is well, and iOS 6 has already put the status back.
        for (int error = 0; error < 32; error++) {
            if (error == WRONG_PASSWORD)  // can't come: accountsd asks until it's right, and there iOS 6 throws the rest away first
                continue;
            new_phone_with_apple_id(5 * 60);
            apple_id->status = error % 2 ? ASKING : UNKNOWN;
            [sign_in _notifyAuthenticationFailure:apple_id error:error info:0];
            TRUE_THAT(apple_id->on && apple_id->status == REGISTERED && !notices);
        }
        TRUE_THAT(log_has("iMessage, Apple ID: no password, stays as it is (31)"));
        // Not if it's over, or if there's nothing to keep
        for (int what = 0; what < 4; what++) {
            new_phone_with_apple_id(5 * 60);
            apple_id->status = ASKING;
            apple_id->service = what % 2;
            if (what == 0) apple_id->next = when(now - 1);
            if (what == 1) apple_id->cert = 0;
            if (what == 2) apple_id->bindings = [objc_getClass("NSMutableArray") array];
            if (what == 3) apple_id->next = 0;
            [sign_in _notifyAuthenticationFailure:apple_id error:0 info:0];
            TRUE_THAT(!apple_id->on && apple_id->status == FAILED);
            TRUE_THAT(notices == (what != 3) && (what == 3 || notice_for_messages == what % 2));
        }
        // Somebody signs in for the first time and taps Cancel: Settings shows that.
        new_phone();
        user = CANCELS;
        sign_in_to(apple_id);
        TRUE_THAT(!apple_id->on && !notices);
        // A number is never kept this way.
        new_phone();
        number->status = ASKING;
        [sign_in _notifyAuthenticationFailure:number error:0 info:0];
        TRUE_THAT(!number->on && !notices);

        // The clock was wrong: a time that's far ahead isn't new.
        new_phone_with_apple_id(5 * 60);
        now -= 400 * DAY;
        TRUE_THAT(!is_new(number) && !is_new(apple_id) && ![both potentialLinkForRegistration:number]);
        // The moment in between
        new_phone_with_apple_id(5 * 60);
        now += 15 * 60 - 1;
        TRUE_THAT([both potentialLinkForRegistration:number] == apple_id);
        now += 1;
        TRUE_THAT(![both potentialLinkForRegistration:number] && [both potentialLinkForRegistration:apple_id] == number);
        // Both sign in at the same time: the one that comes first has no date yet.
        apple_id->date = 0;
        TRUE_THAT([both potentialLinkForRegistration:number] == apple_id);

        // The number has just renewed when the phone starts again.
        new_phone_with_apple_id(15 * HOUR);
        now += HOUR;
        number->date = when(now);
        before = requests;
        restart();
        TRUE_THAT(requests == before);
    }
    TRUE_THAT(log_has("iMessage, number: renews by itself (0)\n") && log_has("iMessage, Apple ID: stays as it is, Apple meant another one (0)\n"));
    TRUE_THAT(log_has("iMessage, Apple ID: doesn't ask for its addresses (0)\n") && !log_has("1555") && !log_has("10000"));
    for (int i = 0; i < 3000; i++)
        note(number, "renews by itself", 0);
    TRUE_THAT(log_size() > 0 && log_size() < 65 * 1024);
    // Something else in the log's place stays as it is: a file that's also somewhere else, and what a link leads to.
    char elsewhere[1100];
    snprintf(elsewhere, sizeof elsewhere, "%s.2", log_file);
    FILE *big = fopen(log_file, "w");
    fprintf(big, "%*s", 70000, "");
    fclose(big);
    link(log_file, elsewhere);
    note(number, "renews by itself", 0);
    TRUE_THAT(log_size() == 70000);
    unlink(log_file);
    symlink(elsewhere, log_file);
    note(number, "renews by itself", 0);
    TRUE_THAT(log_size() == 70000);
    unlink(log_file);
    unlink(elsewhere);
    // and nobody waits for a pipe
    mkfifo(log_file, 0600);
    alarm(20);
    note(number, "renews by itself", 0);
    alarm(0);
    unlink(log_file);
    printf(wrong ? "staying signed in: %d wrong\n" : "The tests for staying signed in are fine.\n", wrong);
    return wrong != 0;
}
