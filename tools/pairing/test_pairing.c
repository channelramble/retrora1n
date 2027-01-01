/* The rules of skeuse_pairing.c, with stand-ins for the phone, for the person in front of it and for the time.
 * And whether the calls where it steps in are where they should be in the given lockdownd.
 * xcrun clang tools/pairing/test_pairing.c -framework CoreFoundation -o /tmp/test_pairing && /tmp/test_pairing LOCKDOWND */
#include <CoreFoundation/CFNotificationCenter.h>
#include <CoreFoundation/CFNumber.h>
#include <CoreFoundation/CFPropertyList.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/time.h>
#include <unistd.h>

/* The test's own time. While a thread is busy it stands still, and once all of them wait it jumps to the next moment that one of
 * them waits for. So the answers are the same on a Mac that is busy or slow. */
enum { SECOND = 1000000 };  /* in microseconds */
static pthread_mutex_t time_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t woken = PTHREAD_COND_INITIALIZER;
static long long time_is, clock_ahead = 1000LL * SECOND;
static int busy = 1;
static bool no_thread;
static double slow;  /* so many seconds until a request that was called goes on */
static struct sleeper { long long end; bool listens, called, awake; struct sleeper *next; } *sleepers;

static void wake(long long moment, bool call) {  /* those whose time has come, or those who listen for a call */
    for (struct sleeper **link = &sleepers, *one; (one = *link);) {
        if (call ? !one->listens : one->end > moment) {
            link = &one->next;
            continue;
        }
        one->called = call, one->awake = true;
        *link = one->next;
        busy++;
    }
    pthread_cond_broadcast(&woken);
}
static void rest(void) {
    if (--busy || !sleepers) return;
    time_is = sleepers->end;
    for (struct sleeper *one = sleepers; one; one = one->next) if (one->end < time_is) time_is = one->end;
    wake(time_is, false);
}
static bool sleep_until(long long end, pthread_mutex_t *listen) {
    struct sleeper me = {.end = end > time_is ? end : time_is, .listens = listen};
    pthread_mutex_lock(&time_lock);
    me.next = sleepers, sleepers = &me;
    if (listen) pthread_mutex_unlock(listen);
    rest();
    while (!me.awake) pthread_cond_wait(&woken, &time_lock);
    pthread_mutex_unlock(&time_lock);
    if (me.called && slow > 0) sleep_until(time_is + (long long)(slow * SECOND), NULL);
    if (listen) pthread_mutex_lock(listen);
    return me.called;
}
static void pass(double seconds) { sleep_until(time_is + (long long)(seconds * SECOND), NULL); }

struct work { void *(*function)(void *), *with; };
static void *work(void *given) {
    struct work mine = *(struct work *)given;
    free(given);
    mine.function(mine.with);
    pthread_mutex_lock(&time_lock);
    rest();
    pthread_mutex_unlock(&time_lock);
    return NULL;
}
static int test_create(pthread_t *thread, const pthread_attr_t *how, void *(*function)(void *), void *with) {
    if (no_thread) return EAGAIN;
    struct work *given = malloc(sizeof *given);
    *given = (struct work){function, with};
    pthread_mutex_lock(&time_lock);
    busy++;
    pthread_mutex_unlock(&time_lock);
    return pthread_create(thread, how, work, given);
}
static int test_wait(pthread_cond_t *condition, pthread_mutex_t *mutex, const struct timespec *end) {
    (void)condition;
    return sleep_until(end->tv_sec * (long long)SECOND + end->tv_nsec / 1000, mutex) ? 0 : ETIMEDOUT;
}
static int test_broadcast(pthread_cond_t *condition) {
    (void)condition;
    pthread_mutex_lock(&time_lock);
    wake(0, true);
    pthread_mutex_unlock(&time_lock);
    return 0;
}
static int test_clock(struct timeval *now, void *zone) {
    (void)zone;
    *now = (struct timeval){time_is / SECOND, time_is % SECOND};
    return 0;
}
static CFAbsoluteTime test_now(void) { return (double)(clock_ahead + time_is) / SECOND; }

static const char *setup_file = "/nowhere";
static int test_open(const char *path, int flags) { (void)path; return open(setup_file, flags); }
#define CFUserNotificationCreate box_create
#define CFUserNotificationReceiveResponse box_receive
#define CFUserNotificationCancel box_cancel
#define CFAbsoluteTimeGetCurrent test_now
#define pthread_cond_timedwait test_wait
#define pthread_cond_broadcast test_broadcast
#define pthread_create test_create
#define gettimeofday test_clock
#define open test_open
#include "skeuse_pairing.c"
#undef open

enum { NOBODY = -1, GONE = 3 };
static int chip, failed;
static bool locks;              /* the phone, right when the question is answered */
static long long asked, ended_at;
static volatile int button, after, boxes, cancelled, seconds, ended;
int MKBGetDeviceLockState(CFDictionaryRef options) { (void)options; return 0; }
int skeuse_sep_lock_state(void) { return chip; }
Box box_create(CFAllocatorRef allocator, CFTimeInterval timeout, CFOptionFlags flags, SInt32 *error, CFDictionaryRef texts) {
    (void)allocator, (void)timeout, (void)flags, (void)error;
    boxes++;
    seconds = 0;
    asked = time_is;
    pass(0.005);  /* so the person never does something in the same moment as the others */
    return (Box)CFRetain(texts);
}
SInt32 box_receive(Box box, CFTimeInterval timeout, CFOptionFlags *answer) {
    (void)box;
    pass(timeout);
    if (button == NOBODY || ++seconds < after) return -1;
    *answer = (CFOptionFlags)button;
    if (locks) chip = 1;
    return 0;
}
SInt32 box_cancel(Box box) { (void)box; cancelled++; return 0; }

static void check(int line, const char *wanted) {
    CFStringRef reason = pairing_refused();
    char text[64] = "paired";
    if (reason) CFStringGetCString(reason, text, sizeof text, kCFStringEncodingUTF8);
    if (strcmp(text, wanted)) failed++, printf("line %d: %s instead of %s\n", line, text, wanted);
}
static void check_count(int line, int count, int wanted) {
    if (count != wanted) failed++, printf("line %d: %d instead of %d\n", line, count, wanted);
}
#define ASK(wanted) check(__LINE__, wanted)
#define COUNT(count, wanted) check_count(__LINE__, (int)(count), wanted)
#define SECONDS(from, to, wanted) COUNT(((to) - (from)) / SECOND, wanted)
static int look(const volatile int *count) {
    pthread_mutex_lock(&time_lock);
    int is = *count;
    pthread_mutex_unlock(&time_lock);
    return is;
}
static void until(const volatile int *count, int wanted) {
    for (int i = 0; i < 20000; i++) {
        pass(0.01);
        if (look(count) == wanted) return;
    }
}
static void person(int state, int presses, int second) {  /* a computer is plugged in anew */
    cable(false);
    pass(4);
    cable(true);
    chip = state, button = presses, after = second, boxes = cancelled = 0;
}
static void *one_of_many(void *paired) {
    bool may = !pairing_refused();
    pthread_mutex_lock(&time_lock);
    *(int *)paired += may;
    ended_at = time_is;
    ended++;
    pthread_mutex_unlock(&time_lock);
    return NULL;
}
static const char *write_setup(const char *text) {
    static char path[] = "/tmp/pairing.XXXXXX";
    static int file = -1;
    if (file < 0) file = mkstemp(path);
    if (ftruncate(file, 0) || pwrite(file, text, strlen(text), 0) != (ssize_t)strlen(text)) failed++;
    return path;
}

int main(int count, char **argument) {
    int lockdownd = count == 2 ? open(argument[1], O_RDONLY) : -1;
    for (int i = 0; i < CALLS; i++) {
        uint8_t code[sizeof CALL[i].code] = {0};
        pread(lockdownd, code, sizeof code, CALL[i].address - 0x1000);
        if (memcmp(code, CALL[i].code, sizeof code))
            return printf("%s has something else at %#x\n", count == 2 ? argument[1] : "no lockdownd", CALL[i].address), 1;
    }

    static const int closed[] = {1, 2, 4, -1};
    for (int i = 0; i < 4; i++) {
        person(closed[i], TRUST, 1);
        ASK("PasswordProtected");
        COUNT(boxes, 0);
    }

    person(UNLOCKED, TRUST, 2);
    ASK("paired");
    ASK("paired");
    COUNT(boxes, 1);
    pass(TRUST_LASTS - 1);
    ASK("paired");
    COUNT(boxes, 1);
    pass(1);
    ASK("paired");
    COUNT(boxes, 2);
    clock_ahead -= 5 * SECOND;  /* somebody set it */
    ASK("paired");
    COUNT(boxes, 3);
    cable(false);
    button = DONT_TRUST;
    ASK("UserDeniedPairing");
    COUNT(boxes, 4);

    person(NO_PASSCODE, DONT_TRUST, 2);
    ASK("UserDeniedPairing");
    button = TRUST;
    ASK("UserDeniedPairing");
    COUNT(boxes, 1);
    pass(REFUSAL_LASTS - 1);
    ASK("UserDeniedPairing");
    COUNT(boxes, 1);
    pass(1);
    ASK("paired");
    COUNT(boxes, 2);
    cable(true);  /* another computer, and the message about the first one's cable got lost */
    button = DONT_TRUST;
    ASK("UserDeniedPairing");
    COUNT(boxes, 3);
    clock_ahead -= 5 * SECOND;
    ASK("UserDeniedPairing");
    COUNT(boxes, 4);

    /* nobody is there */
    person(UNLOCKED, NOBODY, 0);
    ASK("PairingDialogResponsePending");
    SECONDS(asked, time_is, REQUEST_WAITS);
    ASK("PairingDialogResponsePending");
    COUNT(boxes, 1);
    button = TRUST, after = 1;
    ASK("paired");
    COUNT(boxes, 1);
    person(UNLOCKED, NOBODY, 0);
    ASK("PairingDialogResponsePending");
    until(&cancelled, 1);
    COUNT(cancelled, 1);
    SECONDS(asked, time_is, QUESTION_STAYS);
    button = DONT_TRUST, after = 1;
    ASK("UserDeniedPairing");
    COUNT(boxes, 2);

    /* the phone is locked before "Trust" has reached the computer */
    person(UNLOCKED, TRUST, 2);
    locks = true;
    ASK("PasswordProtected");
    COUNT(boxes, 1);
    locks = false;

    /* the box goes away by itself, for example because the phone is locked */
    person(UNLOCKED, GONE, 2);
    ASK("UserDeniedPairing");
    button = TRUST;
    ASK("paired");
    COUNT(boxes, 2);

    /* the cable is pulled while the question is there: it goes away, and "Trust" doesn't count any more */
    int paired = 0;
    pthread_t thread[8];
    for (int late = 0; late < 2; late++) {
        person(UNLOCKED, NOBODY, 0);
        ended = 0;
        pthread_create(thread, NULL, one_of_many, &paired);
        until(&boxes, 1);
        long long pulled = time_is;
        cable(false);
        if (late) button = TRUST, after = 1;
        until(&ended, 1);
        pthread_join(*thread, NULL);
        SECONDS(pulled, ended_at, 0);
        pass(2);
        COUNT(cancelled, !late);
        COUNT(paired, 0);
        COUNT(verdict == NONE, 1);
    }

    /* the next computer already asks when the first one's request notices that its cable was pulled */
    for (int answered = 0; answered < 2; answered++) {
        person(UNLOCKED, NOBODY, 0);
        ended = 0, slow = 2;
        pthread_create(thread, NULL, one_of_many, &paired);
        until(&boxes, 1);
        long long pulled = time_is;
        cable(false);
        cable(true);
        button = TRUST, after = answered ? 1 : 3;
        ASK("paired");
        until(&ended, 1);
        pthread_join(*thread, NULL);
        SECONDS(pulled, ended_at, 2);
        COUNT(paired, 0);
        COUNT(boxes, 2);
        slow = 0;
    }

    /* the message about the cable comes after the question */
    person(UNLOCKED, NOBODY, 0);
    ended = 0;
    pthread_create(thread, NULL, one_of_many, &paired);
    until(&boxes, 1);
    cable(true);
    pass(2);
    COUNT(cancelled, 0);
    button = TRUST, after = 1;
    until(&ended, 1);
    pthread_join(*thread, NULL);
    COUNT(paired, 1);
    COUNT(boxes, 1);
    paired = 0;

    /* many requests at once */
    person(UNLOCKED, NOBODY, 0);
    ended = 0;
    for (int i = 0; i < 8; i++) pthread_create(thread + i, NULL, one_of_many, &paired);
    until(&waiting, MOST_WAITING);
    COUNT(waiting, MOST_WAITING);
    button = TRUST, after = 1;
    until(&ended, 8);
    for (int i = 0; i < 8; i++) pthread_join(thread[i], NULL);
    COUNT(paired, MOST_WAITING);
    COUNT(boxes, 1);

    /* no question without a thread for it, but no pairing either */
    person(UNLOCKED, TRUST, 1);
    no_thread = true;
    ASK("UserDeniedPairing");
    COUNT(boxes, 0);
    no_thread = false;
    ASK("paired");

    /* the first setup */
    setup_file = write_setup("<plist version=\"1.0\"><dict><key>SetupDone</key><false/></dict></plist>");
    person(NO_PASSCODE, DONT_TRUST, 1);
    ASK("paired");
    COUNT(boxes, 0);
    chip = UNLOCKED;
    ASK("UserDeniedPairing");
    static const char *const done[] = {"<plist version=\"1.0\"><dict><key>SetupDone</key><true/></dict></plist>",
                                       "<plist version=\"1.0\"><dict/></plist>", "<plist version=\"1.0\"><array/></plist>", "?", ""};
    for (int i = 0; i < 5; i++) {
        write_setup(done[i]);
        person(NO_PASSCODE, DONT_TRUST, 1);
        ASK("UserDeniedPairing");
        COUNT(boxes, 1);
    }
    unlink(setup_file);

    /* services for a computer that is paired already. emu_test.py does the same with lockdownd itself */
    for (chip = -2; chip < 6; chip++) COUNT(service_refused() != NULL, chip != UNLOCKED && chip != NO_PASSCODE);

    static const struct { CFStringRef request; bool may; } requests[] = {
        {CFSTR("QueryType"), true}, {CFSTR("GetValue"), true}, {CFSTR("ValidatePair"), true}, {CFSTR("StartSession"), true},
        {CFSTR("StopSession"), true}, {CFSTR("Goodbye"), true}, {CFSTR("Pair"), true}, {CFSTR("StartService"), true},
        {CFSTR("SetValue"), false}, {CFSTR("SaveValue"), false}, {CFSTR("RemoveValue"), false}, {CFSTR("Unpair"), false},
        {CFSTR("Activate"), false}, {CFSTR("Deactivate"), false}, {CFSTR("EnterRecovery"), false}, {CFSTR("getvalue"), false},
        {CFSTR("GetValue "), false}, {CFSTR(""), false}};
    for (size_t i = 0; i < sizeof requests / sizeof *requests; i++) COUNT(harmless(requests[i].request), requests[i].may);
    COUNT(harmless(kCFBooleanTrue), false);

    if (failed) return printf("%d checks of the pairing question failed\n", failed), 1;
    return puts("The pairing question works as planned."), 0;
}
