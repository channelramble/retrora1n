// Runs the Taptic Engine's player on a Mac, with waves that are easy to measure and a clock that only the test moves.
#define dlsym found
#define mach_absolute_time ticks
#define getprogname program
#define dispatch_time moment
#define dispatch_after put_off
#define dispatch_async at_once
#define dispatch_queue_create make_queue
#include "Haptic.c"
#undef dlsym
#include <math.h>
extern P dlsym(P, const char *), _Block_copy(const void *);
extern P CFDictionaryCreate(P, const P *, const P *, long, const void *, const void *), CFNumberCreate(P, long, const void *);
extern P CFArrayCreate(P, const P *, long, const void *), CFNotificationCenterGetLocalCenter(void);
extern void CFNotificationCenterPostNotification(P, P, P, P, int);
extern const P kCFBooleanTrue, kCFBooleanFalse;
extern const char kCFTypeDictionaryKeyCallBacks[], kCFTypeDictionaryValueCallBacks[], kCFTypeArrayCallBacks[];

static int bad;
static void check(const char *what, double got, double low, double high) {
    int ok = got >= low && got <= high;
    printf("%s %-62s %8.2f\n", ok ? "ok  " : "FAIL", what, got);
    bad |= !ok;
}

// ---- iOS 6
static uint64_t now = 1000000000;
static struct {
    uint64_t when;
    void (^work)(void);
} waits[64];
static struct {
    const char *name;
    void (^work)(int);
    uint64_t state;
} heard[64];
static int names, starts, stops, system_wanted = -1, keys_wanted = -1; // -1: not chosen yet
static P news[2], fields[2];
uint64_t ticks(void) { return now; }
uint64_t moment(uint64_t from, int64_t ns) { return now + ns * 24 / 1000; }
static const char *called = "test";
const char *program(void) { return called; }
P make_queue(const char *name, P kind) { return 0; }
void at_once(P on, void (^work)(void)) { work(); }
void put_off(uint64_t when, P on, void (^work)(void)) {
    int i = 0;
    while (waits[i].work)
        i++;
    waits[i].when = when;
    waits[i].work = _Block_copy((const void *)work);
}
static U listen_to(const char *name, int *token, P on, void (^work)(int)) {
    heard[*token = names++].name = strdup(name);
    heard[*token].work = _Block_copy((const void *)work);
    return 0;
}
static U state_of(int token, uint64_t *state) { return *state = heard[token].state, 0; }
static U set_state_of(int token, uint64_t state) { return heard[token].state = state, 0; }
static P preference(P key, P domain) {
    char name[40];
    CFStringGetCString(key, name, sizeof name, 0x08000100);
    int *wanted = strcmp(name, "keyboardHaptics") ? &system_wanted : &keys_wanted;
    return *wanted < 0 ? 0 : CFNumberCreate(0, 3, wanted);
}
static int refresh_preferences(P domain) { return 1; }
static int core_media(U sound, float seconds, P pattern) { return vibrate(0, pattern); }
static int get_property(U o, const U *a, U n, const void *q, U *size, P v) { return *(U *)v = a[0] == 'oink' ? (U)getpid() : 1, 0; }
// The kernel: after a start of the phone the stream is off, and iOS 6 says that it's on. Starting always reports success.
static int stream_on, refuses, moves;
static int set_property(U o, const U *a, U n, const void *q, U size, const void *v) {
    if (a[0] == 'sact' && o == stream)
        stream_on = *(const U *)v;
    return 0;
}
static int start_engine(U g, P p) { return starts++, moves = stream_on && !refuses, 0; }
static int stop_engine(U g, P p) { return stops++, 0; }
P found(P where, const char *name) {
    const struct {
        const char *name;
        P thing;
    } ours[] = {{"notify_register_dispatch", listen_to},
                {"notify_get_state", state_of},
                {"notify_set_state", set_state_of},
                {"CFPreferencesCopyAppValue", preference},
                {"CFPreferencesAppSynchronize", refresh_preferences},
                {"CMSessionMgrVibrateForSystemSoundWithDurationAndPattern", core_media},
                {"kCMSessionGlobalNotification_RecordingStateDidChange", &news[0]},
                {"kCMSessionGlobalNotification_CallIsActiveDidChange", &news[1]},
                {"kCMSessionGlobalNotificationKey_RecordingStateDidChange_RecordingState", &fields[0]},
                {"kCMSessionGlobalNotificationKey_CallIsActiveDidChange_CallActive", &fields[1]},
                {"_dyld_image_count", 0},
                {"_dyld_get_image_header", 0},
                {"pthread_create", 0}};
    for (unsigned i = 0; i < sizeof ours / sizeof *ours; i++)
        if (!strcmp(name, ours[i].name))
            return ours[i].thing;
    return dlsym(where, name);
}

// ---- What the engine gets
static int16_t out[RATE * 8];
static int at;
static void run(int ms) {
    for (int end = at + ms * (RATE / 1000); at < end; at += BUFFER) {
        List l = {1, {{1, BUFFER * 2, out + at}}};
        if (running && moves)
            render_engine(0, 0, 0, 0, &l, 0, 0);
        else
            memset(out + at, 0, BUFFER * 2);
        now += BUFFER * (MS / (RATE / 1000));
        for (int i = 0; i < 64; i++)
            if (waits[i].work && waits[i].when <= now) {
                void (^work)(void) = waits[i].work;
                waits[i].work = 0;
                work();
            }
    }
}
static void settle(void) {
    run(700);
    at = 0;
}
static double value(double ms) { return out[(int)(ms * (RATE / 1000))]; }
static double peak(int from, int to) {
    double most = 0;
    for (int i = from * (RATE / 1000); i < to * (RATE / 1000); i++)
        most = fmax(most, abs(out[i]));
    return most / (32767 * PATH);
}
static int crossings(int from, int to) {
    int n = 0;
    for (int i = from * (RATE / 1000); i < to * (RATE / 1000); i++)
        n += (out[i] < 0) != (out[i + 1] < 0);
    return n;
}
static void post(const char *name, int percent) {
    char full[60];
    snprintf(full, sizeof full, strchr(name, '.') ? "%s" : "com.skeuse.haptic.%s", name);
    for (int i = 0; i < names; i++)
        if (!strcmp(heard[i].name, full)) {
            if (percent >= 0)
                heard[i].state = percent;
            heard[i].work(i);
            return;
        }
    check(full, 0, 1, 1);
}
static void tell(int which, int yes) {
    P value = yes ? kCFBooleanTrue : kCFBooleanFalse, session = text("a session");
    P all = CFDictionaryCreate(0, &fields[which], &value, 1, kCFTypeDictionaryKeyCallBacks, kCFTypeDictionaryValueCallBacks);
    CFNotificationCenterPostNotification(CFNotificationCenterGetLocalCenter(), news[which], session, all, 1);
}
// How many taps the next 400 ms have. The filter swings back a little after each.
static int taps(void) {
    int n = 0, quiet = 1;
    at = 0;
    run(400);
    for (int i = 0; i < 400 * (RATE / 1000); i++) {
        n += quiet && abs(out[i]) > 300;
        quiet = abs(out[i]) <= 300;
    }
    settle();
    return n;
}
static P pattern(float level, int again, int count, const int *ms) {
    P part[8], whole = 0, name = text("intensity");
    int most = level * 65536;
    whole = CFNumberCreate(0, 3, &most);
    for (int i = 0; i < count; i++) {
        part[2 * i] = i & 1 ? kCFBooleanFalse
                            : CFDictionaryCreate(0, &name, &whole, 1, kCFTypeDictionaryKeyCallBacks, kCFTypeDictionaryValueCallBacks);
        part[2 * i + 1] = CFNumberCreate(0, 3, &ms[i]);
    }
    P k[] = {text("hertz_millisecs"), text("repeat")};
    P v[] = {CFArrayCreate(0, part, 2 * count, kCFTypeArrayCallBacks), again ? kCFBooleanTrue : kCFBooleanFalse};
    return CFDictionaryCreate(0, k, v, 2, kCFTypeDictionaryKeyCallBacks, kCFTypeDictionaryValueCallBacks);
}

static const int once[] = {400}, message[] = {200, 75, 400}, ring[] = {400, 100}, nothing = 0;
enum { WAVE = 10 }; // ms
static double height(const Tap *t) { return waves[t->shape][t->tone].data[0] * t->volume * zone[t->shape][t->tone] * PATH; }

static void every_tap(void) {
    char name[80];
    static const char *const own[] = {"ready", "ringer", "power", "siri", "passcode", "key", "keyup"};
    for (int i = 0; i < 7; i++)
        check(own[i], !strcmp(feels[i].name, own[i]), 1, 1);
    for (int i = 1; i < FEELS; i++) {
        if (i == POWER)
            continue;
        settle();
        post(feels[i].name, -1);
        run(400);
        double worst = 0;
        int n = 0;
        for (const Tap *t = feels[i].tap; t < feels[i].tap + 4 && t->volume; t++, n++) {
            worst = fmax(worst, fabs(value(t->at + WAVE / 2) / height(t) - 1));
            worst = fmax(worst, fabs(value(t->at + WAVE + 5)) / height(t));
            if (t->at)
                worst = fmax(worst, fabs(value(t->at - 1)) / height(t));
        }
        snprintf(name, sizeof name, "%s: %d in time and as strong as they should be", feels[i].name, n);
        check(name, n ? worst : 1, 0, .01);
    }
}
static void strengths(void) {
    int edge = 0;
    while (strcmp(feels[edge].name, "edge"))
        edge++;
    static const int percent[] = {50, -1, 1, 0, 100, 250};
    static const double part[] = {.5, 1, .01, 1, 1, 1};
    for (int i = 0; i < 6; i++) {
        settle();
        post("edge", percent[i]);
        run(100);
        char name[60];
        snprintf(name, sizeof name, "edge with the state %d", percent[i]);
        check(name, value(WAVE / 2) / height(feels[edge].tap), part[i] - .01, part[i] + .01);
    }
}
static void gaps(void) {
    settle();
    post("medium", -1), post("medium", -1);
    run(100);
    int medium = 0;
    while (strcmp(feels[medium].name, "medium"))
        medium++;
    check("the same tap twice at once is one, and no stronger", value(WAVE / 2) / height(feels[medium].tap), .99, 1.01);
    for (int i = 0; i < 10; i++)
        post("selection", -1), run(5);
    at = 0, settle();
    post("light", -1), run(48), post("light", -1);
    run(400);
    check("and after 48 ms", value(48 + WAVE / 2 + 5) != 0, 1, 1);
    settle();
    post("passcode", -1), run(200), post("passcode", -1);
    check("a wrong passcode that is reported twice", taps(), 0, 0);
    run(300), at = 0;
    post("passcode", -1);
    check("the next one", taps(), 2, 2);
    for (int i = 1; i < FEELS; i++)
        post(feels[i].name, -1); // more than there are voices
    run(1000);
    int live = 0;
    for (int i = 0; i < VOICES; i++)
        live += voices[i].live;
    check("all at once: voices left over", live, 0, 0);
}
static void switches(void) {
    settle();
    post("key", -1);
    check("nothing chosen yet: a key", taps(), 1, 1);
    post("light", -1);
    check("nothing chosen yet: a switch", taps(), 1, 1);
    keys_wanted = 0;
    post("settings", -1);
    post("key", -1), post("keyup", -1);
    check("keyboard off: a key", taps(), 0, 0);
    post("light", -1);
    check("keyboard off: a switch", taps(), 1, 1);
    system_wanted = 0, keys_wanted = 1;
    post("settings", -1);
    post("light", -1), post("siri", -1), post("passcode", -1);
    check("system off: a switch, Siri, a wrong passcode", taps(), 0, 0);
    post("key", -1);
    check("system off: a key", taps(), 1, 1);
    // Without the switch, these sounds vibrate as in iOS 6
    sound_vibrates(1102, 0, pattern(1, 0, 1, once));
    run(390);
    check("system off: 1102 vibrates", peak(100, 380), .85, 1);
    system_wanted = 1;
    post("settings", -1);
    settle();
}
static void sounds(void) {
    settle();
    post("passcode", -1);
    sound_vibrates(1102, 0, pattern(1, 0, 1, once));
    check("a wrong passcode with its sound: two taps", taps(), 2, 2);
    vibrate(0, pattern(1, 0, 1, once));
    run(390);
    check("what vibrates next isn't replaced", peak(100, 380), .85, 1);
    settle();
    sound_vibrates(1107, 0, pattern(.5f, 0, 1, once));
    run(400);
    check("the ringer switch, at half strength", value(70 + WAVE / 2) / height(feels[RINGER].tap), .49, .51);
    check("the ringer switch doesn't vibrate as well", peak(160, 400), 0, .001);
    settle();
    sound_vibrates(1106, 0, pattern(1, 0, 1, once));
    run(500);
    static const int ms[] = {50, 100, 125, 150, 160, 190, 250};
    static const double level[] = {.1, .6, 1, .5, .4, .25, .1};
    for (int i = 0; i < 7; i++) {
        char name[40];
        snprintf(name, sizeof name, "a charger: after %d ms", ms[i]);
        check(name, peak(ms[i] - 4, ms[i] + 4), level[i] * .85, level[i] * 1.25 + .02);
    }
    check("a charger: ends after 400 ms", peak(410, 500), 0, .001);
    check("a charger: 125 Hz", crossings(50, 250) / .4, 120, 130);
    check("a charger: not humming any more", humming, 0, 0);
    settle();
    sound_vibrates(1000, 0, pattern(1, 0, 3, message));
    run(700);
    check("a message vibrates", peak(50, 190), .85, 1);
    check("a message pauses", peak(240, 270), 0, .1);
    check("a message vibrates again", peak(330, 660), .85, 1);
    check("a message: 73 Hz", crossings(330, 660) / .66, 70, 77);
    settle();
    sound_vibrates(1107, 0, pattern(1, 1, 2, ring));
    run(1000);
    check("a pattern that repeats is never replaced", peak(600, 890), .85, 1);
    vibrate(0, CFNumberCreate(0, 3, &nothing));
    settle();
}
static void ringing(void) {
    settle();
    vibrate(0, pattern(.6f, 1, 2, ring));
    run(1000);
    check("ringing", peak(550, 890), .5, .65);
    check("ringing pauses", peak(930, 990), 0, .1);
    at = 0;
    post("light", -1);
    sound_vibrates(1106, 0, pattern(1, 0, 1, once)); // a charger doesn't end it
    run(4000);
    check("still ringing after a tap and a charger", peak(3000, 3900), .5, .65);
    check("one step at a time (nothing clicks)", peak(1000, 3900), .5, .65);
    vibrate(0, CFNumberCreate(0, 3, &nothing));
    run(100), at = 0;
    run(500);
    check("ringing stops", peak(0, 500), 0, .001);
    check("and isn't humming", humming, 0, 0);
}
static void quiet_times(void) {
    settle();
    tell(0, 1);
    post("light", -1), post("key", -1), post("passcode", -1);
    check("somebody records: a switch, a key, a wrong passcode", taps(), 0, 0);
    post("siri", -1);
    check("somebody records: Siri", taps(), 2, 2);
    tell(1, 1);
    post("light", -1);
    check("a phone call is no recording", taps(), 1, 1);
    post("com.apple.backboard.proximity.changed", 1);
    post("light", -1);
    check("the phone is at the ear", taps(), 0, 0);
    post("ringer", -1);
    check("the ringer switch at the ear", taps(), 3, 3);
    post("com.apple.backboard.proximity.changed", 0);
    post("light", -1);
    check("and not any more", taps(), 1, 1);
    tell(1, 0);
    post("light", -1);
    check("the call is over, the recording isn't", taps(), 0, 0);
    vibrate(0, pattern(1, 0, 1, once));
    run(390);
    check("iOS 6 decides about vibrations by itself", peak(100, 380), .85, 1);
    tell(0, 0);
    settle();
    post("light", -1);
    check("the recording is over", taps(), 1, 1);
}
static void engine(void) {
    run(3000), at = 0;
    check("the engine rests", running, 0, 0);
    int before = starts, ended = stops;
    vibrate(0, CFNumberCreate(0, 3, &nothing));
    check("stopping nothing doesn't start it", starts - before, 0, 0);
    post("ready", -1);
    check("a finger starts it", starts - before, 1, 1);
    run(2000), at = 0;
    check("it waits for two seconds", running, 1, 1);
    post("light", -1);
    run(2000), at = 0;
    check("and after a tap again", running, 1, 1);
    run(700), at = 0;
    check("then it rests", running, 0, 0);
    vibrate(0, pattern(.5f, 1, 2, ring));
    for (int i = 0; i < 6; i++)
        run(1000), at = 0;
    check("never while it rings", running, 1, 1);
    vibrate(0, CFNumberCreate(0, 3, &nothing));
    run(3500), at = 0;
    check("started and stopped twice", (starts - before) * 10 + stops - ended, 22, 22);
}
static void refused(void) {
    settle();
    run(3000), at = 0;
    refuses = 1;
    for (int i = 0; i < 2 * VOICES; i++)
        post(feels[1 + i % (FEELS - 1)].name, -1);
    vibrate(0, pattern(1, 1, 2, ring));
    run(1100), at = 0;
    int live = 0;
    for (int i = 0; i < VOICES; i++)
        live += voices[i].live;
    check("the kernel refuses: nothing is left waiting", live + running + humming, 0, 0);
    refuses = 0;
    post("light", -1);
    check("the next tap comes, and only that one", taps(), 1, 1);
    run(3000), at = 0;
    stream_on = 0;
    post("light", -1);
    check("the stream is off again: a tap switches it on", taps(), 1, 1);
}

int main(void) {
    static int16_t data[3][8][WAVE * RATE / 1000];
    for (int s = 0; s < 3; s++)
        for (int h = 0; h < 8; h++) {
            waves[s][h].data = data[s][h];
            waves[s][h].count = WAVE * RATE / 1000;
            for (int i = 0; i < waves[s][h].count; i++)
                data[s][h][i] = 9000 + 1000 * s + 100 * h;
        }
    for (int i = 0; i < 2; i++)
        news[i] = text(i ? "call" : "recording"), fields[i] = text(i ? "active" : "state");
    get = get_property, set = set_property, startDevice = start_engine, stopDevice = stop_engine;
    actuator = 1, stream = 2, group = 3;
    called = "mediaserverd";
    begin();
    check("it waits until mediaserverd is ready", names, 0, 0);
    run(3010), at = 0;
    check("then it listens to all of them, the settings and the sensor", names, FEELS + 2, FEELS + 2);
    every_tap();
    strengths();
    gaps();
    switches();
    sounds();
    ringing();
    quiet_times();
    engine();
    refused();
    puts(bad ? "FAILED" : "all good");
    return bad;
}
