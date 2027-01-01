// The Taptic Engine on iOS 6, inside mediaserverd: the only program with access to the kernel's audio devices.
// Taps: any program posts the notification com.skeuse.haptic.<name>; the waves are Apple's, from iOS 10.
// Vibration: iOS 6 sends its patterns to a kernel entry named "vibrator". The iPhone 7 has none, so the
// engine plays them, with the 73 Hz tone that iOS 10 uses. A few of iOS 6's sounds get the taps of iOS 10 instead.
#include "Gain.h"
#include "imports.h"
#include <fcntl.h>
extern P dispatch_queue_create(const char *, P);
extern uint64_t dispatch_time(uint64_t, int64_t);
extern void dispatch_after(uint64_t, P, void (^)(void)), dispatch_async(P, void (^)(void));

enum { RATE = 48000, BUFFER = 256, VOICES = 12, STEPS = 66, PLANS = 4, RAMP = RATE / 50, REST = 2000, MS = 24000 /* clock ticks */ };
#define PATH 0.293f // -10.66 dB, from iOS 10's tuning of the engine's audio path, like the filter in soften()
#define FOLDER "/private/var/db/skeuse-d10-camera/Haptics"

enum { MICRO, MINI, FULL };
enum { H80, H100, H125, H150, H200, H230, H270, H300 };
static const char *const shapes[] = {"Micro", "Mini", "Full"};
static const uint16_t hertz[] = {80, 100, 125, 150, 200, 230, 270, 300};
// Apple's gain for each wave (hapticengineconfig.plist)
static const float zone[3][8] = {{.984f, .984f, .984f, .988f, .984f, .984f, .968f, .733f},
                                 {.960f, .960f, .960f, .986f, .984f, .689f, .397f, .280f},
                                 {.989f, .989f, .989f, .984f, .907f, .575f, .375f, .290f}};

typedef struct {
    uint8_t shape, tone;
    uint16_t at; // ms
    float volume;
} Tap;
// The patterns and volumes of UIKit and MediaToolbox for the iPhone 7, from iOS 10.2.1. What it doesn't have yet (the
// keyboard, menus, soft and rigid) is from iOS 15.8.8.
static const struct {
    const char *name;
    Tap tap[4];
} feels[] = {
    {"ready", {{0}}}, // a finger is down: start the engine
    {"ringer", {{FULL, H150, 0, 1}, {FULL, H150, 70, 1}, {FULL, H150, 140, 1}}},
    {"power", {{0}}}, // no tap, but the swell below
    {"siri", {{MINI, H150, 0, 1}, {MINI, H150, 95, 1}}},
    {"passcode", {{FULL, H150, 0, 1}, {FULL, H150, 100, 1}}},
    {"key", {{FULL, H150, 0, .287f}}},
    {"keyup", {{MINI, H230, 0, .378f}}},
    {"selection", {{MICRO, H270, 0, .4f}}},
    {"light", {{MICRO, H150, 0, .7f}}},
    {"medium", {{MINI, H150, 0, .7f}}},
    {"heavy", {{FULL, H200, 0, .8f}}},
    {"soft", {{MINI, H80, 0, .79f}}},
    {"rigid", {{MICRO, H300, 0, .825f}}},
    {"success", {{FULL, H200, 0, .7f}, {MINI, H300, 185, 1}}},
    {"warning", {{FULL, H300, 0, .9f}, {FULL, H270, 215, .9f}}},
    {"error", {{MINI, H300, 0, .85f}, {MINI, H300, 100, .75f}, {FULL, H200, 200, .65f}, {FULL, H150, 300, .75f}}},
    {"grab", {{MINI, H270, 0, 1}}},
    {"slot", {{MICRO, H270, 0, .8f}}},
    {"drop", {{MINI, H270, 0, .6f}}},
    {"edge", {{MICRO, H150, 0, 1}}},
    {"zoom", {{MICRO, H270, 0, .5f}}},
    {"loupe", {{MICRO, H200, 0, .925f}}},
    {"menu", {{MINI, H230, 0, 1}}},
    {"sheet", {{MICRO, H270, 0, .4f}}},
    {"peek", {{MINI, H150, 0, 1}}}, // AudioServicesPlaySystemSound(1519) and the two after it
    {"pop", {{FULL, H150, 0, 1}}},
    {"nope", {{MINI, H150, 0, 1}, {MINI, H150, 70, 1}, {MINI, H150, 140, 1}}},
};
enum { RINGER = 1, POWER, SIRI, PASSCODE, KEY, KEYUP, FEELS = sizeof feels / sizeof *feels };

typedef struct {
    const int16_t *wave;
    int count, position; // a negative position waits
    float gain;
    volatile int live;
} Voice;
typedef struct {
    float level;
    int frames;
} Step;
typedef struct {
    int count, again, fast; // 125 Hz instead of 73
    Step step[STEPS];
} Plan;
// A charger is connected
static const Plan swell = {9, 0, 1, {{.1f, 2400}, {.6f, 2400}, {1, 960}, {1, 480}, {.5f, 960}, {.4f, 480}, {.25f, 1440},
                                     {.1f, 2880}, {0, 7200}}};

static struct {
    int16_t *data;
    int count;
} waves[3][8];
static Voice voices[VOICES];
static Plan plans[PLANS];
static volatile int plan = -1; // the vibration to play, taken over by the audio thread
static volatile int humming;
static volatile U rounds; // of the audio thread
static P queue, proc;
static U actuator, stream, group;
static int running;
static uint64_t until;

#include "device.h"

// 750 Hz low-pass, second-order Butterworth
static float soften(float in) {
    static float s1, s2;
    float out = .00225158f * in + s1;
    s1 = .00450316f * in + 1.861361f * out + s2;
    s2 = .00225158f * in - .870367f * out;
    if (s2 < 1e-6f && s2 > -1e-6f && s1 < 1e-6f && s1 > -1e-6f)
        s1 = s2 = 0;
    return out;
}
// The audio thread: no locks, no allocation
static int render_engine(U device, const void *t, const List *in, const void *it, List *out, const void *ot, P context) {
    static Plan *current;
    static int step, left;
    static float level, slope, x, y = 1;
    rounds++;
    if (!out || !out->count || !out->b[0].data)
        return 0;
    int16_t *d = out->b[0].data;
    int frames = out->b[0].bytes / 2;
    int next = plan;
    if (next >= 0 && __sync_bool_compare_and_swap(&plan, next, -1)) {
        current = &plans[next];
        step = -1;
        left = 0;
    }
    for (int i = 0; i < frames; i++) {
        float v = 0;
        for (Voice *p = voices; p < voices + VOICES; p++) {
            if (!p->live)
                continue;
            if (p->position >= 0)
                v += p->wave[p->position] * p->gain;
            if (++p->position == p->count)
                p->live = 0;
        }
        while (current && !left) {
            if (++step == current->count) {
                step = 0;
                if (!current->again) {
                    current = 0;
                    level = slope = 0;
                    humming = 0;
                    break;
                }
            }
            left = current->step[step].frames;
            slope = left ? (current->step[step].level - level) / left : 0;
        }
        if (current) {
            left--;
            level += slope;
            v += y * level * 32767.f * PATH;
            float c = current->fast ? .99986614f : .99995387f, s = current->fast ? .01636173f : .00960498f; // or 73.38 Hz
            float a = x * c - y * s, b = y * c + x * s;
            float g = 1.5f - .5f * (a * a + b * b);
            x = a * g;
            y = b * g;
        }
        v = soften(v);
        float most = 32767.f * PATH;
        d[i] = v > most ? most : v < -most ? -most : v;
    }
    return 0;
}

static void load(void) {
    for (int s = 0; s < 3; s++)
        for (int h = 0; h < 8; h++) {
            char path[128];
            snprintf(path, sizeof path, FOLDER "/%sTap_%03dHz_Maggie_Ct_48kSPS.wav", shapes[s], hertz[h]);
            int f = open(path, O_RDONLY), got;
            uint8_t head[44];
            U n = 0;
            if (f < 0)
                continue;
            if (read(f, head, 44) == 44 && !memcmp(head, "RIFF", 4) && !memcmp(head + 36, "data", 4) &&
                head[22] == 1 && head[34] == 16)
                memcpy(&n, head + 40, 4);
            if (n && n <= 8192 && (waves[s][h].data = malloc(n)) && (got = read(f, waves[s][h].data, n)) > 0)
                waves[s][h].count = got / 2;
            close(f);
        }
}

static int prepare(void) {
    if (!actuator) {
        U found = open_audio() ? find_device("Actuator") : 0;
        if (!found || !read32(found, 'stm#', 'outp', &stream))
            return 0;
        if (!group && !(group = make_group("Actuator", "com.skeuse.haptics")))
            return 0;
        if (!group_ready(group, RATE, 1))
            return 0;
        write32(group, 'fsiz', BUFFER);
        if (createProc(group, render_engine, 0, &proc))
            return 0;
        load();
        actuator = found;
    }
    own(actuator);
    // After a start of the phone the engine's stream is off, and then the kernel refuses to run the engine. It's no use to
    // ask first: iOS 6 always says that the stream is on.
    write32(stream, 'sact', 1);
    return 1;
}

static void later(U ms, void (^work)(void)) {
    dispatch_after(dispatch_time(0, (int64_t)ms * 1000000), queue, work);
}
static void rest(void) {
    if (!running)
        return;
    uint64_t t = mach_absolute_time();
    if (humming || t < until)
        return later(humming ? 500 : (U)(until - t) / MS + 5, ^{ rest(); });
    stopDevice(group, proc);
    running = 0;
}
// Starting reports success even if the kernel said no. What waits for the engine would then block everything after it.
static void forget(void) {
    stopDevice(group, proc);
    running = humming = 0;
    plan = -1;
    for (Voice *p = voices; p < voices + VOICES; p++)
        p->live = 0;
}
// Keeps the engine awake for this long and a little more: starting takes 70 ms
static int wake(U ms) {
    if (!prepare())
        return 0;
    uint64_t end = mach_absolute_time() + (uint64_t)(ms + REST) * MS;
    if (until < end)
        until = end;
    if (running)
        return 1;
    if (startDevice(group, proc))
        return 0;
    running = 1;
    U before = rounds;
    later(1000, ^{
        if (running && rounds == before)
            forget();
    });
    rest();
    return 1;
}
static void hum(const Plan *p) {
    static int slot;
    slot = (slot + 1) % PLANS;
    plans[slot] = *p;
    humming = 1;
    __sync_synchronize();
    plan = slot;
}
static long (*typeOf)(P);
static P (*valueOf)(P, P);
static int number(P n, int fallback) {
    static int (*value)(P, long, P);
    static long (*numbers)(void), (*booleans)(void);
    static int (*truth)(P);
    if (!value) {
        numbers = dlsym(RTLD_DEFAULT, "CFNumberGetTypeID");
        booleans = dlsym(RTLD_DEFAULT, "CFBooleanGetTypeID");
        truth = dlsym(RTLD_DEFAULT, "CFBooleanGetValue");
        value = dlsym(RTLD_DEFAULT, "CFNumberGetValue");
    }
    int v = fallback;
    if (n && typeOf(n) == booleans())
        return truth(n) != 0;
    if (n && typeOf(n) == numbers())
        value(n, 3, &v);
    return v;
}
// Settings > Sounds. The keyboard and the digits of the passcode have their own switch. Both are on unless switched off.
static int system_on, keys_on;
static int setting(const char *key) {
    P (*copy)(P, P) = dlsym(RTLD_DEFAULT, "CFPreferencesCopyAppValue");
    P k = text(key), domain = text("com.skeuse.enhancements"), value = copy ? copy(k, domain) : 0;
    int on = number(value, 1);
    CFRelease(k);
    CFRelease(domain);
    if (value)
        CFRelease(value);
    return on;
}
static void read_settings(void) {
    int (*refresh)(P) = dlsym(RTLD_DEFAULT, "CFPreferencesAppSynchronize");
    P domain = text("com.skeuse.enhancements");
    if (refresh)
        refresh(domain);
    CFRelease(domain);
    system_on = setting("systemHaptics");
    keys_on = setting("keyboardHaptics");
}
// A recording would have every tap in it, so Apple's engine is still while somebody records. A phone call doesn't count.
// But with the phone at the ear, the app that is still open behind the call has nothing to tap for.
typedef struct {
    const char *name, *key;
    P field;
    volatile int now;
} News;
static News recording = {"kCMSessionGlobalNotification_RecordingStateDidChange",
                         "kCMSessionGlobalNotificationKey_RecordingStateDidChange_RecordingState"};
static News call = {"kCMSessionGlobalNotification_CallIsActiveDidChange",
                    "kCMSessionGlobalNotificationKey_CallIsActiveDidChange_CallActive"};
static int at_ear;
static void changed(P center, News *what, P name, P session, P news) {
    what->now = news && number(valueOf(news, what->field), 0);
}
static void follow(News *what) {
    void (*observe)(P, P, P, P, P, long) = dlsym(RTLD_DEFAULT, "CFNotificationCenterAddObserver");
    P (*center)(void) = dlsym(RTLD_DEFAULT, "CFNotificationCenterGetLocalCenter");
    P *name = dlsym(RTLD_DEFAULT, what->name), *key = dlsym(RTLD_DEFAULT, what->key);
    if (!observe || !center || !name || !key)
        return;
    what->field = *key;
    observe(center(), what, changed, *name, 0, 0);
}

static void play(int i, float strength) {
    static uint64_t last[FEELS];
    if ((i < RINGER || i > SIRI) && (at_ear || (recording.now && !call.now)))
        return;
    uint64_t t = mach_absolute_time();
    // Apple's shortest gap between two is 40 ms. A wrong passcode comes twice: from the lock screen and from its sound.
    if (!(i == KEY || i == KEYUP ? keys_on : system_on) || !wake(300) || t - last[i] < (i == PASSCODE ? 500 : 40) * MS)
        return;
    last[i] = t;
    if (i == POWER && !humming) {
        Plan p = swell;
        for (int n = 0; n < p.count; n++)
            p.step[n].level *= strength;
        hum(&p);
    }
    for (const Tap *a = feels[i].tap; a < feels[i].tap + 4 && a->volume; a++)
        for (Voice *p = voices; p < voices + VOICES; p++)
            if (!p->live && waves[a->shape][a->tone].count) {
                p->wave = waves[a->shape][a->tone].data;
                p->count = waves[a->shape][a->tone].count;
                p->position = -(int)a->at * (RATE / 1000);
                p->gain = a->volume * strength * zone[a->shape][a->tone] * PATH;
                __sync_synchronize();
                p->live = 1;
                break;
            }
}
// Who wants a weaker tap leaves the percentage as the notification's state. It's only good for one.
static U (*get_state)(int, uint64_t *), (*set_state)(int, uint64_t);
static float strength(int token) {
    uint64_t percent = 0;
    if (!get_state || !set_state || get_state(token, &percent) || !percent)
        return 1;
    set_state(token, 0);
    return percent > 100 ? 1 : (int)percent / 100.f;
}

static void add(Plan *p, float level, int ms) {
    int frames = (ms < 1 ? 1 : ms > 60000 ? 60000 : ms) * (RATE / 1000), ramp = frames < RAMP ? frames : RAMP;
    if (p->count + 2 > STEPS)
        return;
    p->step[p->count++] = (Step){level, ramp};
    if (frames > ramp)
        p->step[p->count++] = (Step){level, frames - ramp};
}
// These sounds of iOS 6 vibrate in one piece. Newer versions of iOS tap instead.
static int (*vibrate_for)(U, float, P);
static volatile int sound; // the taps that are right for it
static int sound_vibrates(U which, float seconds, P pattern) {
    sound = which == 1102 ? PASSCODE : which == 1106 ? POWER : which == 1107 ? RINGER : 0;
    int e = vibrate_for(which, seconds, pattern);
    sound = 0;
    return e;
}
// iOS 6's vibration: {hertz_millisecs: [on, ms, off, ms, ...], repeat: yes/no}, or a number of ms (0 stops).
// "On" is yes, or {intensity: 65536 for full}.
static int vibrate(U service, P what) {
    static P pattern, repeat, intensity, (*item)(P, long);
    static long dictionaries, (*items)(P);
    if (!pattern) {
        items = dlsym(RTLD_DEFAULT, "CFArrayGetCount");
        item = dlsym(RTLD_DEFAULT, "CFArrayGetValueAtIndex");
        dictionaries = ((long (*)(void))dlsym(RTLD_DEFAULT, "CFDictionaryGetTypeID"))();
        repeat = text("repeat");
        intensity = text("intensity");
        pattern = text("hertz_millisecs");
    }
    if (!what)
        return 0;
    Plan p = {0};
    int total = 0;
    if (typeOf(what) == dictionaries) {
        P list = valueOf(what, pattern);
        for (long i = 0; list && i + 1 < items(list) && p.count < STEPS - 2; i += 2) {
            P on = item(list, i);
            float level = typeOf(on) == dictionaries ? number(valueOf(on, intensity), 65536) / 65536.f : number(on, 0) != 0;
            int ms = number(item(list, i + 1), 0);
            add(&p, level < 0 ? 0 : level > 1 ? 1 : level, ms);
            total += ms;
        }
        p.again = p.count && number(valueOf(what, repeat), 0);
    } else if ((total = number(what, 0)) > 0) {
        add(&p, 1, total);
    }
    int taps = sound;
    if (taps && total > 0 && !p.again && system_on) {
        float most = 0;
        for (int i = 0; i < p.count; i++)
            most = p.step[i].level > most ? p.step[i].level : most;
        dispatch_async(queue, ^{ play(taps, most); });
        return 0;
    }
    if (!p.again)
        add(&p, 0, 20);
    dispatch_async(queue, ^{
        if ((total > 0 || humming) && wake(total))
            hum(&p);
    });
    return 0;
}
static P vibrator(const char *name) {
    P (*matching)(const char *) = dlsym(RTLD_DEFAULT, strcmp(name, "vibrator") ? "IOServiceNameMatching" : "IOServiceMatching");
    return matching(strcmp(name, "vibrator") ? name : "IOPlatformExpertDevice"); // any entry that exists will do
}
// CoreMedia is the only place that knows the vibrator. mediaserverd itself asks it to vibrate for a sound.
static void stand_in(void) {
    U (*count)(void) = dlsym(RTLD_DEFAULT, "_dyld_image_count");
    const char *(*path)(U) = dlsym(RTLD_DEFAULT, "_dyld_get_image_name");
    const struct mach_header *(*header)(U) = dlsym(RTLD_DEFAULT, "_dyld_get_image_header");
    intptr_t (*slide)(U) = dlsym(RTLD_DEFAULT, "_dyld_get_image_vmaddr_slide");
    vibrate_for = dlsym(RTLD_DEFAULT, "CMSessionMgrVibrateForSystemSoundWithDurationAndPattern");
    if (vibrate_for && header && slide)
        replace(header(0), slide(0), "_CMSessionMgrVibrateForSystemSoundWithDurationAndPattern", sound_vibrates);
    for (U i = 0; count && path && header && slide && i < count(); i++)
        if (!strcmp(path(i), "/System/Library/Frameworks/CoreMedia.framework/CoreMedia")) {
            replace(header(i), slide(i), "_IORegistryEntrySetCFProperties", vibrate);
            replace(header(i), slide(i), "_IOServiceNameMatching", vibrator);
        }
}
// iOS 6 has looked for the vibrator before this library was there. Its code needs a thread with a run loop.
static P vibrator_thread(P unused) {
    int (*initialize)(P) = dlsym(RTLD_DEFAULT, "FigVibratorInitialize");
    P (*loop)(void) = dlsym(RTLD_DEFAULT, "CFRunLoopGetCurrent");
    void (*run)(void) = dlsym(RTLD_DEFAULT, "CFRunLoopRun");
    if (initialize && loop && run && !initialize(loop()))
        run();
    return 0;
}

__attribute__((constructor)) static void begin(void) {
    if (strcmp(getprogname(), "mediaserverd"))
        return;
    queue = dispatch_queue_create("com.skeuse.haptic", 0);
    typeOf = dlsym(RTLD_DEFAULT, "CFGetTypeID");
    valueOf = dlsym(RTLD_DEFAULT, "CFDictionaryGetValue");
    stand_in();
    later(3000, ^{
        static int token[FEELS];
        U (*listen)(const char *, int *, P, void (^)(int)) = dlsym(RTLD_DEFAULT, "notify_register_dispatch");
        get_state = dlsym(RTLD_DEFAULT, "notify_get_state");
        set_state = dlsym(RTLD_DEFAULT, "notify_set_state");
        prepare();
        static int settings, ear;
        read_settings();
        follow(&recording);
        follow(&call);
        if (listen) {
            listen("com.skeuse.haptic.settings", &settings, queue, ^(int t) { read_settings(); });
            listen("com.apple.backboard.proximity.changed", &ear, queue, ^(int t) {
                uint64_t near = 0;
                at_ear = get_state && !get_state(t, &near) && near;
            });
        }
        for (int i = 0; listen && i < FEELS; i++) {
            char name[48];
            snprintf(name, sizeof name, "com.skeuse.haptic.%s", feels[i].name);
            listen(name, &token[i], queue, ^(int t) { play(i, strength(t)); });
        }
        int (*thread)(P *, P, P (*)(P), P) = dlsym(RTLD_DEFAULT, "pthread_create");
        P made;
        if (thread)
            thread(&made, 0, vibrator_thread, 0);
    });
}
