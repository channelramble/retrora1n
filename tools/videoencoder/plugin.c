/* H264H2.videoencoder: iOS 6's H.264 encoder. The driver it used isn't in iOS 10, so a 64-bit helper (helper.c) lets iOS 10's
 * own encoder do the work with the iPhone's video chip. If the chip gives nothing, pictures are stored uncompressed.
 *
 * iOS 6 calls start, then encode for every picture on a queue of its own, complete at the end. A picture is known to it by a
 * number; the finished one may come back later and from another thread, here from hand_out(). */
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include "pictures.h"

#ifndef HELPER
#define HELPER "/usr/libexec/skeuse_videoenc"
#define FRAMEWORKS "/System/Library/Frameworks/"
#define VIDEO_TOOLBOX FRAMEWORKS "VideoToolbox.framework/VideoToolbox"
#define BASE_OBJECTS FRAMEWORKS "CoreMedia.framework/CoreMedia"
#define LOG "/private/var/tmp/skeuse_h264enc.log"
#define SECOND 1000
#endif

typedef const void *CF;
typedef int32_t OSStatus;
typedef struct { int64_t value; int32_t scale; uint32_t flags; int64_t epoch; } Time;
typedef struct { int32_t width, height; } Size;
enum { AVC1 = 0x61766331, BGRA = 0x42475241, VIDEO = 0x34323076, FULL = 0x34323066 };
/* In seconds. iOS 6 ends its media service when something takes 9 of them, so no call may wait that long. Before its first
 * picture a helper may still be starting. */
enum { LONGEST_CALL = 6, LONGEST_SILENCE = 3, LONGEST_START = 15 };
enum { NOT_SUPPORTED = -12900, PARAMETER = -12902, NO_MEMORY = -12904, MALFUNCTION = -12912, DROPPED = 2 };
enum { ROOM = 32 };     /* so many pictures can be on their way */

/* Everything from iOS 6's libraries, looked up by name. */
#define CORE_FOUNDATION(F, V) \
    V(kCFAllocatorDefault) V(kCFAllocatorMalloc) V(kCFBooleanTrue) V(kCFBooleanFalse) \
    F(CF, CFRetain, (CF)) F(void, CFRelease, (CF)) F(unsigned long, CFGetTypeID, (CF)) F(unsigned char, CFEqual, (CF, CF)) \
    F(CF, CFStringCreateWithCString, (CF, const char *, uint32_t)) F(unsigned long, CFStringGetTypeID, (void)) \
    F(unsigned char, CFStringGetCString, (CF, char *, long, uint32_t)) \
    F(CF, CFNumberCreate, (CF, long, const void *)) F(unsigned char, CFNumberGetValue, (CF, long, void *)) \
    F(unsigned long, CFNumberGetTypeID, (void)) F(unsigned long, CFBooleanGetTypeID, (void)) \
    F(CF, CFDataCreate, (CF, const uint8_t *, long)) F(unsigned long, CFArrayGetTypeID, (void)) \
    F(void *, CFArrayCreateMutable, (CF, long, const void *)) F(void, CFArrayAppendValue, (void *, CF)) \
    F(long, CFArrayGetCount, (CF)) F(CF, CFArrayGetValueAtIndex, (CF, long)) \
    F(void *, CFDictionaryCreateMutable, (CF, long, const void *, const void *)) \
    F(void *, CFDictionaryCreateMutableCopy, (CF, long, CF)) F(void, CFDictionaryRemoveValue, (void *, CF)) \
    F(void, CFDictionarySetValue, (void *, CF, CF)) F(CF, CFDictionaryGetValue, (CF, CF)) \
    F(void, CFDictionaryApplyFunction, (CF, void (*)(CF, CF, void *), void *))
#define CORE_MEDIA(F, V) \
    V(kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms) V(kCMFormatDescriptionExtension_FormatName) \
    V(kCMSampleAttachmentKey_NotSync) V(kCMSampleAttachmentKey_DependsOnOthers) \
    F(OSStatus, CMBlockBufferCreateWithMemoryBlock, (CF, void *, size_t, CF, const void *, size_t, size_t, uint32_t, CF *)) \
    F(OSStatus, CMSampleBufferCreate, (CF, CF, uint8_t, void *, void *, CF, long, long, const Time *, long, const size_t *, CF *)) \
    F(CF, CMSampleBufferGetSampleAttachmentsArray, (CF, uint8_t))
#define CORE_VIDEO(F, V) \
    V(kCVPixelBufferPixelFormatTypeKey) V(kCVPixelBufferWidthKey) V(kCVPixelBufferHeightKey) \
    V(kCVImageBufferYCbCrMatrixKey) V(kCVImageBufferColorPrimariesKey) V(kCVImageBufferTransferFunctionKey) \
    F(CF, CVBufferGetAttachment, (CF, CF, uint32_t *)) F(uint32_t, CVPixelBufferGetPixelFormatType, (CF)) \
    F(size_t, CVPixelBufferGetWidth, (CF)) F(size_t, CVPixelBufferGetHeight, (CF)) \
    F(OSStatus, CVPixelBufferLockBaseAddress, (CF, uint32_t)) F(OSStatus, CVPixelBufferUnlockBaseAddress, (CF, uint32_t)) \
    F(void *, CVPixelBufferGetBaseAddress, (CF)) F(size_t, CVPixelBufferGetBytesPerRow, (CF)) \
    F(void *, CVPixelBufferGetBaseAddressOfPlane, (CF, size_t)) F(size_t, CVPixelBufferGetBytesPerRowOfPlane, (CF, size_t))
#define BASE_OBJECT(F, V) \
    F(OSStatus, CMDerivedObjectCreate, (CF, const void *, unsigned long, void **)) F(void *, CMBaseObjectGetDerivedStorage, (void *))
#define ENCODERS(F, V) \
    F(unsigned long, VTVideoEncoderGetClassID, (void)) \
    F(OSStatus, VTRegisterVideoEncoder, (uint32_t, OSStatus (*)(uint32_t, CF, void **))) \
    F(OSStatus, VTEncoderSessionSetPixelBufferAttributes, (void *, CF)) \
    F(OSStatus, VTEncoderSessionCreateVideoFormatDescription, (void *, uint32_t, int32_t, int32_t, CF, CF *)) \
    F(OSStatus, VTEncoderSessionEmitEncodedFrame, (void *, void *, OSStatus, uint32_t, CF))
#define FUNCTION(result, name, arguments) static result (*name) arguments;
#define VALUE(name) static CF *name;
CORE_FOUNDATION(FUNCTION, VALUE)
CORE_MEDIA(FUNCTION, VALUE)
CORE_VIDEO(FUNCTION, VALUE)
BASE_OBJECT(FUNCTION, VALUE)
ENCODERS(FUNCTION, VALUE)
static const void *dictionary_keys, *dictionary_values, *array_values;

static void note(const char *format, ...) {
    char line[200];
    va_list list;
    va_start(list, format);
    int length = vsnprintf(line, sizeof line, format, list), file;
    va_end(list);
    if (length > 0 && (file = open(LOG, O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_NONBLOCK, 0644)) >= 0) {
        if (write(file, line, length < (int)sizeof line ? length : (int)sizeof line - 1) < 0) {}
        close(file);
    }
}

static int look_up(void) {
    void *in;
    int missing = 0;
#define FIND(name) if (!(*(void **)&name = dlsym(in, #name))) note("missing " #name "\n"), missing = 1;
#define FIND_FUNCTION(result, name, arguments) FIND(name)
#define OPEN(path) if (!(in = dlopen(path, RTLD_LAZY))) return -1;
    OPEN("/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation")
    CORE_FOUNDATION(FIND_FUNCTION, FIND)
    dictionary_keys = dlsym(in, "kCFTypeDictionaryKeyCallBacks");
    dictionary_values = dlsym(in, "kCFTypeDictionaryValueCallBacks");
    array_values = dlsym(in, "kCFTypeArrayCallBacks");
    OPEN("/System/Library/Frameworks/CoreMedia.framework/CoreMedia")
    CORE_MEDIA(FIND_FUNCTION, FIND)
    OPEN("/System/Library/Frameworks/CoreVideo.framework/CoreVideo")
    CORE_VIDEO(FIND_FUNCTION, FIND)
    OPEN(BASE_OBJECTS)
    BASE_OBJECT(FIND_FUNCTION, FIND)
    OPEN(VIDEO_TOOLBOX)
    ENCODERS(FIND_FUNCTION, FIND)
    return missing ? -1 : 0;
}

static CF text(const char *s) { return CFStringCreateWithCString(*kCFAllocatorDefault, s, 0x08000100); }
static CF number(int32_t n) { return CFNumberCreate(*kCFAllocatorDefault, 3, &n); }
static void *dictionary(void) { return CFDictionaryCreateMutable(*kCFAllocatorDefault, 0, dictionary_keys, dictionary_values); }
static void *array(void) { return CFArrayCreateMutable(*kCFAllocatorDefault, 0, array_values); }
/* Puts a new object in and gives it up. */
static void put_new(void *into, CF key, CF value) { if (value) CFDictionarySetValue(into, key, value), CFRelease(value); }
static void put_named(void *into, const char *key, CF value) {
    CF name = text(key);
    CFDictionarySetValue(into, name, value);
    CFRelease(name);
}
static void append(void *list, CF value) { CFArrayAppendValue(list, value); CFRelease(value); }

/* What the iPhone 5's encoder understood. Apps read this list and take what isn't in it for a mistake. The helper gets the
 * ones request() reads; the rest is kept and given back, but changes nothing. */
static const char PROFILES[] = "H264_Baseline_1_3 H264_Baseline_3_0 H264_Baseline_3_1 H264_Baseline_4_1 H264_Main_3_0 H264_Main_3_1 "
    "H264_Main_3_2 H264_Main_4_0 H264_Main_4_1 H264_Main_5_0 H264_High_3_0 H264_High_3_1 H264_High_4_0 H264_High_4_1 "
    "H264_High_5_0 H264_Baseline_AutoLevel H264_Main_AutoLevel H264_High_AutoLevel";
static const struct { const char *name; char kind; int32_t usual; const char *choice; } SETTINGS[] = {
    {"AllowFrameReordering", 'b', 0}, {"AllowTemporalCompression", 'b', 1}, {"AverageBitRate", 'n', 0},
    {"AverageDataRate", 'n', 0}, {"BPictures", 'n', 0}, {"ClientPID", 'n', 0},
    {"ColorPrimaries", 's', 0, "ITU_R_709_2 EBU_3213 SMPTE_C"}, {"ConvergenceDurationForAverageDataRate", 'n', 0},
    {"DataRateLimits", 'a', 0}, {"DeblockingFiltering", 'b', 1}, {"DebugMetadataSEI", 'b', 0},
    {"DebugMetadataSEIuseEPB", 'b', 0}, {"EnableUserQPForFacetime", 'b', 0}, {"EnableUserRefForFacetime", 'b', 0},
    {"EncoderUsage", 'n', 0}, {"ExpectedDuration", 'n', 0}, {"ExpectedFrameRate", 'n', 30}, {"FrameLevelRateControl", 'n', 0},
    {"H264EntropyMode", 's', 0, "CAVLC CABAC"}, {"InitialQP", 'n', 0}, {"InputQueueMaxCount", 'n', SLOTS},
    {"MaxKeyFrameInterval", 'n', 30}, {"MaxKeyFrameIntervalDuration", 'n', 0}, {"NegotiationDetails", 's', 0},
    {"NumberOfParallelCores", 'n', 1}, {"NumberOfSlices", 'n', 1}, {"PframesDroppable", 'b', 0}, {"Priority", 'n', 0},
    {"ProfileLevel", 's', 0, PROFILES}, {"RealTime", 'b', 1}, {"SourceFrameCount", 'n', 0}, {"ThrottleForBackground", 'b', 0},
    {"TransferFunction", 's', 0, "ITU_R_709_2 SMPTE_240M_1995 UseGamma"}, {"UserDPBFramesForFaceTime", 'n', 0},
    {"YCbCrMatrix", 's', 0, "ITU_R_709_2 ITU_R_601_4 SMPTE_240M_1995"},
};
enum { HOW_MANY = sizeof SETTINGS / sizeof *SETTINGS };

typedef struct {
    pthread_mutex_t lock;
    pthread_cond_t moved;                       /* first or next went up, way or giving changed */
    void *session, *settings;
    int width, height, hd;
    enum { NEW, CHIP, PLAIN, BROKEN } way;
    int memory, socket, child, reading, given, giving, changed, closing, orphan;
    int restarts, late;                         /* since the last picture; the first helper never answered */
    int silent;                                 /* for how many seconds somebody has waited for the helper */
    pthread_t reader;
    uint8_t *pictures;                          /* SLOTS of them */
    struct { void *frame; Time time, duration; int key, left_out; uint32_t number; } waiting[ROOM];
    uint32_t first, next;                       /* of the pictures waiting to be handed out: the oldest one, and the end */
    uint32_t oldest, number;                    /* the helper's: the oldest number that isn't done, and the next one */
    CF description;
} Encoder;

static uint8_t *slot(Encoder *e, uint32_t picture) { return e->pictures + picture % SLOTS * (size_t)slot_bytes(e->width, e->height); }

static int read_all(int from, void *to, size_t bytes) {
    for (char *p = to; bytes;) {
        long n = read(from, p, bytes);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        p += n, bytes -= n;
    }
    return 0;
}
/* If the helper is gone, hand_out() notices and takes care of it. */
static void tell(Encoder *e, const Request *r) {
    if (e->socket >= 0 && write(e->socket, r, sizeof *r) < 0) {}
}

/* Files 0 and 1 are to be the helper's, but a program that closed its own gets these numbers for new ones. */
static int above(int file) {
    int better = file >= 0 && file < 3 ? fcntl(file, F_DUPFD, 3) : file;
    if (better != file) close(file);
    if (better >= 0) fcntl(better, F_SETFD, FD_CLOEXEC);
    return better;
}
static int start_helper(Encoder *e) {
    int pair[2], on = 1, error = -1;
    if (e->memory < 0 || socketpair(AF_UNIX, SOCK_STREAM, 0, pair)) return -1;
    pair[0] = above(pair[0]), pair[1] = above(pair[1]);
    if (pair[0] >= 0 && pair[1] >= 0) {
        posix_spawn_file_actions_t files;
        setsockopt(pair[0], SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
        posix_spawn_file_actions_init(&files);
        posix_spawn_file_actions_adddup2(&files, pair[1], 0);
        posix_spawn_file_actions_adddup2(&files, e->memory, 1);
        char *arguments[] = {(char *)HELPER, NULL}, *environment[] = {(char *)"HOME=/var/mobile", NULL};
        error = posix_spawn(&e->child, HELPER, &files, NULL, arguments, environment);
        posix_spawn_file_actions_destroy(&files);
    }
    if (pair[1] >= 0) close(pair[1]);
    if (error) {
        note("helper doesn't start: %d\n", error);
        if (pair[0] >= 0) close(pair[0]);
        e->child = 0;
        return -1;
    }
    e->socket = pair[0], e->silent = 0;
    return 0;
}

/* One that is stuck in the kernel can't be waited for. */
static void stop_helper(int socket, int child) {
    if (socket >= 0) shutdown(socket, SHUT_RDWR), close(socket);
    for (int i = 0; child > 0 && i < 100 && !waitpid(child, NULL, WNOHANG); i++, usleep(10000))
        if (i == 50) kill(child, SIGKILL);
}
/* For one that doesn't answer; hand_out() notices and does the rest. With the lock held. */
static void end_helper(Encoder *e) {
    note("no answer from the helper\n");
    e->silent = 0, e->late = !e->given;
    if (e->child > 0) kill(e->child, SIGKILL);
    if (e->socket >= 0) shutdown(e->socket, SHUT_RDWR);
}

static CF setting(Encoder *e, const char *name) {
    CF key = text(name), value = CFDictionaryGetValue(e->settings, key);
    CFRelease(key);
    return value;
}
static double numeric(CF value, double otherwise) {
    double d = otherwise;
    if (value && CFGetTypeID(value) == CFNumberGetTypeID()) CFNumberGetValue(value, 13, &d);
    return d > 0 && d < 1e9 ? d : otherwise;
}

static Request request(Encoder *e, int kind) {
    Request r = {.kind = kind, .width = e->width, .height = e->height, .hd = e->hd};
    r.frame_rate = numeric(setting(e, "ExpectedFrameRate"), 30);
    r.key_pictures = numeric(setting(e, "MaxKeyFrameInterval"), 30);
    r.key_seconds = numeric(setting(e, "MaxKeyFrameIntervalDuration"), 0);
    r.real_time = setting(e, "RealTime") != *kCFBooleanFalse;
    double usual = (double)e->width * e->height * r.frame_rate / 4;     /* 15 Mbit/s for 1080p, 7 for 720p, 2.3 for 640x480 */
    r.bit_rate = numeric(setting(e, "AverageBitRate"), usual < 300000 ? 300000 : usual > 20000000 ? 20000000 : usual);
    CF limits = setting(e, "DataRateLimits"), profile = setting(e, "ProfileLevel");
    if (limits && CFGetTypeID(limits) == CFArrayGetTypeID() && CFArrayGetCount(limits) >= 2) {
        r.limit_bytes = numeric(CFArrayGetValueAtIndex(limits, 0), 0);
        r.limit_seconds = numeric(CFArrayGetValueAtIndex(limits, 1), 0);
    }
    if (setting(e, "AllowTemporalCompression") == *kCFBooleanFalse) r.key_pictures = 1;
    if (profile) CFStringGetCString(profile, r.profile, sizeof r.profile, 0x08000100);
    return r;
}

/* The picture as the helper gets it; with the lock held. */
static void send_picture(Encoder *e, uint32_t place) {
    typeof(e->waiting[0]) w = e->waiting[place % ROOM];
    Request r = {.kind = PICTURE, .number = w.number, .time = w.time.value, .scale = w.time.scale, .key = w.key};
    if (w.duration.flags & 1) r.duration = w.duration.value, r.duration_scale = w.duration.scale;
    if (!w.left_out) tell(e, &r);
}

/* Asks for everything that's on its way: the encoder may hold pictures back until it sees more. With the lock held. */
static void flush(Encoder *e) {
    Request r = {.kind = FINISH, .number = e->number - 1};
    if (e->oldest != e->number && e->way == CHIP) tell(e, &r);
}

static CF describe(Encoder *e, const uint8_t *avcc, uint32_t bytes) {
    CF result = NULL;
    void *atoms = dictionary(), *more = dictionary();
    CF data = CFDataCreate(*kCFAllocatorDefault, avcc, bytes);
    put_named(atoms, "avcC", data);
    CFDictionarySetValue(more, *kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms, atoms);
    put_new(more, *kCMFormatDescriptionExtension_FormatName, text("H.264"));
    pthread_mutex_lock(&e->lock);
    int told = setting(e, "YCbCrMatrix") || setting(e, "ColorPrimaries") || setting(e, "TransferFunction");
    pthread_mutex_unlock(&e->lock);
    if (!told) {                                    /* otherwise iOS 6 adds the colours itself */
        put_new(more, *kCVImageBufferYCbCrMatrixKey, text(e->hd ? "ITU_R_709_2" : "ITU_R_601_4"));
        put_new(more, *kCVImageBufferColorPrimariesKey, text(e->hd ? "ITU_R_709_2" : "SMPTE_C"));
        put_new(more, *kCVImageBufferTransferFunctionKey, text("ITU_R_709_2"));
    }
    OSStatus error = VTEncoderSessionCreateVideoFormatDescription(e->session, AVC1, e->width, e->height, more, &result);
    if (error) note("description: %d\n", (int)error);
    CFRelease(data), CFRelease(atoms), CFRelease(more);
    return error ? NULL : result;
}

/* Hands a finished picture to iOS 6. Takes data over; without any the picture counts as left out and the result is 0. */
static int give(Encoder *e, void *frame, Time time, Time duration, uint8_t *data, uint32_t bytes, int key, OSStatus error) {
    CF block = NULL, sample = NULL;
    size_t size = bytes;
    if (data && !error && e->description) {
        struct { Time duration, time, decode; } timing = {duration, time, {0}};
        error = CMBlockBufferCreateWithMemoryBlock(*kCFAllocatorDefault, data, size, *kCFAllocatorMalloc, NULL, 0, size, 0, &block);
        if (!error) data = NULL;
        if (!error)
            error = CMSampleBufferCreate(*kCFAllocatorDefault, block, 1, NULL, NULL, e->description, 1, 1, &timing.duration, 1, &size, &sample);
        CF list = sample ? CMSampleBufferGetSampleAttachmentsArray(sample, 1) : NULL;
        void *about = list && CFArrayGetCount(list) ? (void *)CFArrayGetValueAtIndex(list, 0) : NULL;
        if (about) {
            if (!key) CFDictionarySetValue(about, *kCMSampleAttachmentKey_NotSync, *kCFBooleanTrue);
            CFDictionarySetValue(about, *kCMSampleAttachmentKey_DependsOnOthers, key ? *kCFBooleanFalse : *kCFBooleanTrue);
        }
    }
    free(data);
    int given = sample != NULL;
    VTEncoderSessionEmitEncodedFrame(e->session, frame, error, given ? 0 : DROPPED, sample);
    if (sample) CFRelease(sample);
    if (block) CFRelease(block);
    return given;
}

/* The same for the first one that waits, with the lock held. Its slot is free before that: iOS 6 may bring the next picture
 * from inside. */
static void give_first(Encoder *e, uint8_t *data, uint32_t bytes, int key, OSStatus error) {
    typeof(e->waiting[0]) w = e->waiting[e->first % ROOM];
    if (!w.left_out) e->oldest++;
    e->first++, e->giving = 1;
    pthread_cond_broadcast(&e->moved);
    pthread_mutex_unlock(&e->lock);
    int given = give(e, w.frame, w.time, w.duration, data, bytes, key, error);
    pthread_mutex_lock(&e->lock);
    if (given) e->given = 1, e->restarts = 0;
    e->giving = 0;
    pthread_cond_broadcast(&e->moved);
}
/* The first one uncompressed, with the lock held. */
static void give_plain(Encoder *e) {
    uint32_t picture = e->oldest;                   /* only this thread changes it */
    pthread_mutex_unlock(&e->lock);
    uint8_t avcc[64], *data = malloc(plain_bytes(e->width, e->height));
    if (!e->description) e->description = describe(e, avcc, plain_description(avcc, e->width, e->height));
    uint32_t bytes = data ? plain_picture(data, slot(e, picture), e->width, e->height, picture) : 0;
    pthread_mutex_lock(&e->lock);
    give_first(e, data, bytes, 1, data ? 0 : NO_MEMORY);
}

/* The helper is gone. A new one gets the pictures that aren't done, up to three times in a row, before the first picture once.
 * Then the video ends, or if there was no picture at all, they are stored uncompressed. */
static void recover(Encoder *e) {
    pthread_mutex_lock(&e->lock);
    int socket = e->socket, child = e->child;
    e->socket = -1, e->child = 0;
    pthread_mutex_unlock(&e->lock);
    stop_helper(socket, child);
    pthread_mutex_lock(&e->lock);
    if (e->way == CHIP && !e->closing) {
        note("helper lost\n");
        if (e->restarts < (e->given ? 3 : !e->late) && !start_helper(e)) {
            e->restarts++;
            Request r = request(e, START);
            tell(e, &r);
            for (uint32_t i = e->first; i != e->next; i++) send_picture(e, i);
            flush(e);
        } else if (e->given)
            e->way = BROKEN;
        else {
            note("no picture from the video chip, storing them uncompressed\n");
            e->way = PLAIN;
            if (e->description) CFRelease(e->description), e->description = NULL;
        }
        pthread_cond_broadcast(&e->moved);
    }
    pthread_mutex_unlock(&e->lock);
}

static void destroy(Encoder *e) {
    stop_helper(e->socket, e->child);
    if (e->description) CFRelease(e->description);
    if (e->settings) CFRelease(e->settings);
    if (e->memory >= 0) munmap(e->pictures, SLOTS * (size_t)slot_bytes(e->width, e->height)), close(e->memory);
    else free(e->pictures);
    pthread_cond_destroy(&e->moved);
    pthread_mutex_destroy(&e->lock);
    free(e);
}

/* Returns 0 if the helper is gone. */
static int read_answer(Encoder *e) {
    Answer a;
    uint8_t avcc[1024], *data = NULL;
    uint32_t most = plain_bytes(e->width, e->height) * 2;
    if (read_all(e->socket, &a, sizeof a) || a.description > sizeof avcc || a.data > most ||
        read_all(e->socket, avcc, a.description) || (a.data && !(data = malloc(a.data))) || read_all(e->socket, data, a.data)) {
        free(data);
        return 0;
    }
    if (a.kind == FAILED) note("video chip: %d for %dx%d\n", (int)a.error, e->width, e->height);
    if (a.description) {
        CF new = describe(e, avcc, a.description), old = e->description;
        if (new) e->description = new;
        if (new && old) CFRelease(old);
    }
    pthread_mutex_lock(&e->lock);
    e->silent = 0;
    while ((a.kind == CODED || a.kind == FINISHED) && e->first != e->next && !e->closing) {
        int out = e->waiting[e->first % ROOM].left_out, this = !out && a.kind == CODED && a.number == e->oldest;
        if (!out && (int32_t)(a.number - e->oldest) < 0) break;
        give_first(e, this ? data : NULL, a.data, a.key, 0);    /* an earlier one was left out by the encoder */
        if (this) data = NULL;
    }
    pthread_mutex_unlock(&e->lock);
    free(data);
    return 1;
}
/* The thread that hands out all pictures. */
static void *hand_out(void *encoder) {
    Encoder *e = encoder;
    pthread_mutex_lock(&e->lock);
    while (e->way == CHIP && !e->closing) {
        pthread_mutex_unlock(&e->lock);
        if (!read_answer(e)) recover(e);
        pthread_mutex_lock(&e->lock);
    }
    while (!e->closing && (e->way == PLAIN || e->first != e->next)) {
        if (e->first == e->next) pthread_cond_wait(&e->moved, &e->lock);
        else if (e->way == PLAIN && !e->waiting[e->first % ROOM].left_out) give_plain(e);
        else give_first(e, NULL, 0, 0, 0);          /* if the helper is lost, the next call to encode tells the error */
    }
    int orphan = e->orphan;
    pthread_mutex_unlock(&e->lock);
    if (orphan) pthread_detach(pthread_self()), destroy(e);
    return NULL;
}

/* Waits for hand_out() to get on, for a second at most, with the lock held. Returns 0 when left has been used up. A second in
 * which iOS 6 is still busy with the last picture costs as much of it as busy says. */
static int wait_for_progress(Encoder *e, int *left, int busy) {
    uint32_t before = e->first;
    struct timespec second = {SECOND / 1000, SECOND % 1000 * 1000000};
    if (!*left || pthread_equal(e->reader, pthread_self())) return 0;
    if (!pthread_cond_timedwait_relative_np(&e->moved, &e->lock, &second) || e->first != before) return 1;
    *left -= e->giving ? busy : 1;
    if (e->giving || e->way != CHIP) return 1;
    if (++e->silent == 1) flush(e);
    if (e->silent >= (e->given ? LONGEST_SILENCE : LONGEST_START)) end_helper(e);
    return 1;
}

static Encoder *of(void *object) { return *(Encoder **)CMBaseObjectGetDerivedStorage(object); }

static void finalize(void *object) {
    Encoder **storage = CMBaseObjectGetDerivedStorage(object), *e = *storage;
    *storage = NULL;
    if (!e) return;
    pthread_mutex_lock(&e->lock);
    int inside = e->reading && pthread_equal(e->reader, pthread_self());
    e->closing = 1, e->orphan = inside;             /* let go inside give(): hand_out() does the rest */
    if (e->socket >= 0) shutdown(e->socket, SHUT_RDWR);
    pthread_cond_broadcast(&e->moved);
    pthread_mutex_unlock(&e->lock);
    if (inside) return;
    if (e->reading) pthread_join(e->reader, NULL);
    destroy(e);
}

static OSStatus start(void *object, void *session, Size size, CF allocator) {
    Encoder *e = of(object);
    if (!e || e->pictures || size.width < 2 || size.height < 2 || size.width > MAX_SIDE || size.height > MAX_SIDE) return PARAMETER;
    size_t bytes = SLOTS * (size_t)slot_bytes(size.width, size.height);
    char name[32];
    snprintf(name, sizeof name, "/skeuse.video.%x", arc4random());
    e->session = session, e->width = size.width, e->height = size.height;
    int memory = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
    if (memory >= 0) shm_unlink(name);
    e->memory = above(memory);
    if (e->memory >= 0) {
        e->pictures = ftruncate(e->memory, bytes) ? MAP_FAILED : mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, e->memory, 0);
        if (e->pictures == MAP_FAILED) close(e->memory), e->memory = -1;
    }
    if (e->memory < 0) e->pictures = malloc(bytes);
    if (!e->pictures) return NO_MEMORY;
    start_helper(e);                                /* now, so that it's ready for the first picture */

    void *wanted = dictionary(), *formats = array();
    append(formats, number(BGRA)), append(formats, number(VIDEO)), append(formats, number(FULL));
    put_new(wanted, *kCVPixelBufferPixelFormatTypeKey, formats);
    put_new(wanted, *kCVPixelBufferWidthKey, number(e->width));
    put_new(wanted, *kCVPixelBufferHeightKey, number(e->height));
    OSStatus error = VTEncoderSessionSetPixelBufferAttributes(session, wanted);
    CFRelease(wanted);
    return error;
}

static int is_hd(Encoder *e, CF pixels, int converted) {
    CF matrix = setting(e, "YCbCrMatrix");
    if (!matrix && !converted) matrix = CVBufferGetAttachment(pixels, *kCVImageBufferYCbCrMatrixKey, NULL);
    CF sd = text("ITU_R_601_4");
    int hd = matrix ? !CFEqual(matrix, sd) : e->height >= 720 || e->width >= 1280;
    CFRelease(sd);
    return hd;
}

/* Fills a slot. A picture that's too small leaves the rest as it was. */
static OSStatus take(Encoder *e, CF pixels, uint8_t *to) {
    uint32_t format = CVPixelBufferGetPixelFormatType(pixels), row = row_bytes(e->width);
    int width = CVPixelBufferGetWidth(pixels), height = CVPixelBufferGetHeight(pixels);
    if (width > e->width) width = e->width;
    if (height > e->height) height = e->height;
    if (format != BGRA && format != VIDEO && format != FULL) return PARAMETER;
    uint16_t *sums = malloc(3 * (width + 1) * sizeof *sums);
    if (!sums || CVPixelBufferLockBaseAddress(pixels, 1)) { free(sums); return NO_MEMORY; }
    uint8_t *colour = to + row * e->height;
    if (format == BGRA) {
        const uint8_t *in = CVPixelBufferGetBaseAddress(pixels);
        size_t step = CVPixelBufferGetBytesPerRow(pixels);
        const Matrix *m = e->hd ? &HD : &SD;
        for (int y = 0; in && y < height; y += 2) {
            const uint8_t *a = in + y * step, *b = y + 1 < height ? a + step : a;
            bgra_luma(to + y * row, a, width, m);
            if (y + 1 < height) bgra_luma(to + (y + 1) * row, b, width, m);
            bgra_chroma(colour + y / 2 * row, a, b, width, m, sums);
        }
    } else {
        const uint8_t *in = CVPixelBufferGetBaseAddressOfPlane(pixels, 0), *second = CVPixelBufferGetBaseAddressOfPlane(pixels, 1);
        size_t step = CVPixelBufferGetBytesPerRowOfPlane(pixels, 0), colour_step = CVPixelBufferGetBytesPerRowOfPlane(pixels, 1);
        for (int y = 0; in && y < height; y++)
            if (format == FULL) full_luma(to + y * row, in + y * step, width);
            else memcpy(to + y * row, in + y * step, width);
        for (int y = 0; second && y < (height + 1) / 2; y++)
            if (format == FULL) full_chroma(colour + y * row, second + y * colour_step, (width + 1) & ~1);
            else memcpy(colour + y * row, second + y * colour_step, (width + 1) & ~1);
    }
    CVPixelBufferUnlockBaseAddress(pixels, 1);
    free(sums);
    return 0;
}

static OSStatus encode(void *object, void *frame, CF pixels, Time time, Time duration, CF options, uint32_t *info) {
    Encoder *e = of(object);
    if (!e || !e->pictures || !pixels) return PARAMETER;
    CF key = text("EncoderForceKeyframe");
    int force = options && CFDictionaryGetValue(options, key) == *kCFBooleanTrue, left = LONGEST_CALL;
    CFRelease(key);
    pthread_mutex_lock(&e->lock);
    if (e->way == NEW) {
        e->hd = is_hd(e, pixels, CVPixelBufferGetPixelFormatType(pixels) == BGRA);
        e->way = e->socket >= 0 ? CHIP : PLAIN, e->changed = 0;
        Request r = request(e, START);
        tell(e, &r);
        if (pthread_create(&e->reader, NULL, hand_out, e)) e->way = BROKEN;
        else e->reading = 1;
    }
    while (e->number - e->oldest >= SLOTS && e->way != BROKEN && wait_for_progress(e, &left, 1)) {}
    uint32_t picture = e->number;
    int way = e->way, full = picture - e->oldest >= SLOTS;      /* then this one is left out */
    pthread_mutex_unlock(&e->lock);
    OSStatus error = way == BROKEN ? MALFUNCTION : full ? 0 : take(e, pixels, slot(e, picture));
    if (error) return error;
    pthread_mutex_lock(&e->lock);
    way = e->next - e->first >= ROOM ? BROKEN : e->way;
    if (way == CHIP && e->changed) {
        Request r = request(e, CHANGE);
        e->changed = 0;
        tell(e, &r);
    }
    if (way != BROKEN) {
        e->waiting[e->next % ROOM] = (typeof(e->waiting[0])){frame, time, duration, force, full, picture};
        if (!full) e->number++;
        if (way == CHIP) send_picture(e, e->next);
        e->next++;
        pthread_cond_broadcast(&e->moved);
        if (info) *info |= 1;                       /* comes later */
    }
    pthread_mutex_unlock(&e->lock);
    return way == BROKEN ? MALFUNCTION : 0;
}

static OSStatus complete(void *object, Time until) {
    Encoder *e = of(object);
    int left = LONGEST_CALL;
    if (!e) return PARAMETER;
    pthread_mutex_lock(&e->lock);
    flush(e);
    if (e->reading && !pthread_equal(e->reader, pthread_self())) {
        while (e->first != e->next && e->way != BROKEN && wait_for_progress(e, &left, 0)) {}
        if (e->first != e->next && e->way == CHIP) {        /* then without the last ones */
            if (e->given) e->way = BROKEN;
            end_helper(e);
        }
        while ((e->first != e->next || e->giving) && !e->closing) pthread_cond_wait(&e->moved, &e->lock);
    }
    pthread_mutex_unlock(&e->lock);
    return 0;
}

static int place(CF key) {
    char name[64];
    if (!key || CFGetTypeID(key) != CFStringGetTypeID() || !CFStringGetCString(key, name, sizeof name, 0x08000100)) return -1;
    for (int i = 0; i < HOW_MANY; i++)
        if (!strcmp(name, SETTINGS[i].name)) return i;
    return -1;
}

static OSStatus set_property(void *object, CF key, CF value) {
    Encoder *e = of(object);
    int i = place(key);
    if (!e) return PARAMETER;
    if (i < 0) return NOT_SUPPORTED;
    char kind = SETTINGS[i].kind;
    if (value && CFGetTypeID(value) != (kind == 'b' ? CFBooleanGetTypeID() : kind == 'n' ? CFNumberGetTypeID() :
                                        kind == 's' ? CFStringGetTypeID() : CFArrayGetTypeID())) return PARAMETER;
    if (value && SETTINGS[i].choice) {
        char name[64] = "";
        if (!CFStringGetCString(value, name, sizeof name, 0x08000100) || !strstr(SETTINGS[i].choice, name)) return NOT_SUPPORTED;
    }
    pthread_mutex_lock(&e->lock);
    if (!strcmp(SETTINGS[i].name, "AverageDataRate")) {     /* the same in bytes */
        CF bits = text("AverageBitRate");
        if (value) put_new(e->settings, bits, number(numeric(value, 0) < 2e8 ? numeric(value, 0) * 8 : 0));
        else CFDictionaryRemoveValue(e->settings, bits);
        CFRelease(bits);
    } else if (value) CFDictionarySetValue(e->settings, key, value);
    else CFDictionaryRemoveValue(e->settings, key);
    e->changed = 1;
    pthread_mutex_unlock(&e->lock);
    return 0;
}

static OSStatus copy_property(void *object, CF key, CF allocator, void *result) {
    Encoder *e = of(object);
    int i = place(key);
    if (!e || !result) return PARAMETER;
    *(CF *)result = NULL;
    if (i < 0) return NOT_SUPPORTED;
    pthread_mutex_lock(&e->lock);
    CF value = CFDictionaryGetValue(e->settings, key);
    int bytes = !strcmp(SETTINGS[i].name, "AverageDataRate");
    if (value) CFRetain(value);
    else if (bytes || !strcmp(SETTINGS[i].name, "AverageBitRate")) value = number(request(e, START).bit_rate / (bytes ? 8 : 1));
    else if (SETTINGS[i].kind == 'n') value = number(SETTINGS[i].usual);
    else if (SETTINGS[i].kind == 'b') value = CFRetain(SETTINGS[i].usual ? *kCFBooleanTrue : *kCFBooleanFalse);
    pthread_mutex_unlock(&e->lock);
    *(CF *)result = value;
    return 0;
}

static OSStatus copy_supported(void *object, CF *result) {
    if (!result) return PARAMETER;
    void *all = dictionary();
    for (int i = 0; i < HOW_MANY; i++) {
        void *one = dictionary();
        const char *kind = SETTINGS[i].kind == 'b' ? "Boolean" : SETTINGS[i].choice ? "Enumeration" : "Number";
        CF names[] = {text("PropertyType"), text(kind), text("ReadWriteStatus"), text("ReadWrite"), text("ShouldBeSerialized")};
        CFDictionarySetValue(one, names[0], names[1]);
        CFDictionarySetValue(one, names[2], names[3]);
        CFDictionarySetValue(one, names[4], *kCFBooleanFalse);
        for (int k = 0; k < 5; k++) CFRelease(names[k]);
        if (SETTINGS[i].choice) {
            void *list = array();
            char words[sizeof PROFILES], *rest = words, *word;
            strcpy(words, SETTINGS[i].choice);
            while ((word = strsep(&rest, " "))) append(list, text(word));
            put_named(one, "SupportedValueList", list);
            CFRelease(list);
        }
        put_named(all, SETTINGS[i].name, one);
        CFRelease(one);
    }
    *result = all;
    return 0;
}

static void set_one(CF key, CF value, void *object) { set_property(object, key, value); }
static OSStatus set_properties(void *object, CF all) { CFDictionaryApplyFunction(all, set_one, object); return 0; }
static OSStatus copy_serializable(void *object, CF allocator, CF *result) { if (result) *result = dictionary(); return 0; }
static CF debug_text(void *object) { return text("retrora1n H.264 encoder"); }

static const struct {
    size_t version, storage;
    void *equal, *invalidate;
    void (*finalize)(void *);
    CF (*debug)(void *);
    OSStatus (*copy)(void *, CF, CF, void *), (*set)(void *, CF, CF);
    void *more;
} BASE = {1, sizeof(Encoder *), NULL, NULL, finalize, debug_text, copy_property, set_property, NULL};
static const struct {
    size_t version;
    OSStatus (*start)(void *, void *, Size, CF), (*encode)(void *, void *, CF, Time, Time, CF, uint32_t *), (*complete)(void *, Time);
    OSStatus (*supported)(void *, CF *), (*set)(void *, CF), (*serializable)(void *, CF, CF *);
    void *more;
} CLASS = {1, start, encode, complete, copy_supported, set_properties, copy_serializable, NULL};
static const struct { size_t version; const void *base, *class; } TABLE = {0, &BASE, &CLASS};

static OSStatus create(uint32_t codec, CF allocator, void **result) {
    if (codec != AVC1 || !result) return PARAMETER;
    Encoder *e = calloc(1, sizeof *e);
    *result = NULL;
    if (!e) return NO_MEMORY;
    pthread_mutex_init(&e->lock, NULL);
    pthread_cond_init(&e->moved, NULL);
    e->memory = e->socket = -1;
    e->settings = dictionary();
    OSStatus error = CMDerivedObjectCreate(allocator, &TABLE, VTVideoEncoderGetClassID(), result);
    if (error || !*result) { destroy(e); return error ? error : NO_MEMORY; }
    *(Encoder **)CMBaseObjectGetDerivedStorage(*result) = e;
    return 0;
}

__attribute__((visibility("default"))) void H264H2EncoderRegister(void) {
    OSStatus error = look_up() ? -1 : VTRegisterVideoEncoder(AVC1, create);
    if (error) note("not registered: %d\n", (int)error);
}
