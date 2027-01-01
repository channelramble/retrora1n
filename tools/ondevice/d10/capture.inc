/* The iPhone 7's camera. h9stream runs it with iOS 10's camera library (camera.h says how they talk), this side hands the
 * pictures to iOS 6. */
typedef struct {
    int fd;
    short events, revents;
} WaitFD;
extern int poll(WaitFD *, unsigned, int);
extern int socketpair(int, int, int, int *);
extern int setsockopt(int, int, int, const void *, unsigned);
extern int posix_spawn_file_actions_init(void **);
extern int posix_spawn_file_actions_adddup2(void **, int, int);
extern int posix_spawn_file_actions_destroy(void **);
extern int posix_spawn(int *, const char *, void **, void *, char *const *, char *const *);
extern int waitpid(int, int *, int);
extern int shutdown(int, int);
extern int kill(int, int);
extern int fcntl(int, int, ...);
extern int shm_open(const char *, int, ...);
extern int shm_unlink(const char *);
extern int ftruncate(int, int64_t);
extern void *mmap(void *, size_t, int, int, int, int64_t);
extern int munmap(void *, size_t);
extern uint32_t arc4random(void);
#ifndef CAMERA_HELPER
#define CAMERA_HELPER "/private/var/db/skeuse-d10-camera/h9stream"
#define CAMERA_LOG "/private/var/tmp/skeuse_camera.log"
#endif
enum { DO_TORCH = 1, DO_SPOT = 2, DO_METER = 4, DO_HOLD = 8, DO_RATE = 16 };

static int is_running(H6Stream *st) {
    return __atomic_load_n(&st->running, __ATOMIC_ACQUIRE);
}
/* Only when something goes wrong. */
static void trouble(const char *format, ...) {
    char line[160];
    va_list list;
    va_start(list, format);
    int length = vsnprintf(line, sizeof line, format, list), file;
    va_end(list);
    if (length > 0 && (file = open(CAMERA_LOG, O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_NONBLOCK, 0644)) >= 0) {
        if (write(file, line, length < (int)sizeof line ? length : (int)sizeof line - 1) < 0) {}
        close(file);
    }
}
/* h9stream ends by itself when the camera gives no pictures, so a long silence means that it hangs. */
static int read_data(int fd, void *dst, unsigned count) {
    unsigned char *p = dst;
    while (count) {
        WaitFD w = {fd, 1, 0};
        if (poll(&w, 1, 8000) != 1)
            return -1;
        long n = read(fd, p, count);
        if (n < 1)
            return -1;
        count -= n;
        p += n;
    }
    return 0;
}
static int write_data(int fd, const void *src, unsigned count) {
    const unsigned char *p = src;
    while (count) {
        long n = write(fd, p, count);
        if (n < 1)
            return -1;
        count -= n;
        p += n;
    }
    return 0;
}
static int spawn_h9(int *child, int *socket_fd, char *const *arguments, int memory) {
    int fd[2], one = 1, err = -1;
    void *act = NULL;
    *child = 0;
    *socket_fd = -1;
    if (socketpair(1, 1, 0, fd))
        return -1;
    fcntl(fd[0], 2, 1);                                      /* F_SETFD, FD_CLOEXEC */
    if (fd[0] > 2 && fd[1] > 2 && !setsockopt(fd[0], 0xffff, 0x1022, &one, 4) && !posix_spawn_file_actions_init(&act)) {
        char *env[] = {"PATH=/bin:/usr/bin:/usr/sbin:/sbin", "HOME=/var/mobile", NULL};
        if (!posix_spawn_file_actions_adddup2(&act, fd[1], 0) &&
            !posix_spawn_file_actions_adddup2(&act, memory > 2 ? memory : fd[1], 1))
            err = posix_spawn(child, CAMERA_HELPER, &act, NULL, arguments, env);
        posix_spawn_file_actions_destroy(&act);
    }
    close(fd[1]);
    if (err) {
        close(fd[0]);
        *child = 0;
        trouble("camera helper doesn't start: %d\n", err);
    } else {
        *socket_fd = fd[0];
    }
    return err;
}
static void reap_child(int *child, int *socket_fd, unsigned polls) {
    if (*socket_fd >= 3) {
        shutdown(*socket_fd, 2);
        close(*socket_fd);
    }
    *socket_fd = -1;
    if (*child <= 1)
        return;
    int *(*error_code)(void) = dlsym(RTLD_DEFAULT, "__error");
    for (unsigned i = 0; i <= polls + 50; i++) {
        int result = waitpid(*child, NULL, 1);
        /* Darwin: EINTR=4, ECHILD=10. Other errors retain the PID for retry. */
        int error = result < 0 && error_code ? *error_code() : 0;
        if (result == *child || (result < 0 && error == 10)) {
            *child = 0;
            return;
        }
        if (result < 0 && error != 4)
            return;
        if (i == polls)
            kill(*child, 15);
        if (i == polls + 25)
            kill(*child, 9);
        if (i < polls + 50)
            usleep(20000);
    }
}

/* The light without pictures. Its helper takes new levels, and stays for a moment after the light went off: a flashlight that blinks
 * switches it on again at once, but the camera needs a while to start. */
enum { DARK_SECONDS = 3 };
static void d10_stop_torch_child(H6Stream *st) {
    reap_child(&st->torch_child, &st->torch_fd, 10);
}
static void still_dark(void *stream) {
    H6Stream *st = p_CMBaseObjectGetDerivedStorage(stream);
    pthread_mutex_lock(&st->lock);
    if (!--st->light_ends && !st->torch_milli)
        d10_stop_torch_child(st);
    pthread_mutex_unlock(&st->lock);
    p_CFRelease(stream);
}
static int look_again_later(H6Stream *st) {
    void (*after)(uint64_t, void *, void *, void (*)(void *)) = dlsym(RTLD_DEFAULT, "dispatch_after_f");
    uint64_t (*in)(uint64_t, int64_t) = dlsym(RTLD_DEFAULT, "dispatch_time");
    void *(*queue)(long, unsigned long) = dlsym(RTLD_DEFAULT, "dispatch_get_global_queue");
    if (!after || !in || !queue)
        return -1;
    st->light_ends++;
    after(in(0, DARK_SECONDS * 1000000000ll), queue(0, 0), (void *)p_CFRetain(st->self_ref), still_dark);
    return 0;
}
static void d10_set_standalone_torch(H6Stream *st, unsigned milli) {
    uint32_t level = milli;
    WaitFD w = {st->torch_fd, 4, 0};                         /* POLLOUT */
    if (st->channel || st->gone)
        return;
    /* A helper that doesn't take it at once has ended or hangs. */
    if (st->torch_child > 1 && poll(&w, 1, 0) == 1 && w.revents == 4 && !write_data(st->torch_fd, &level, sizeof level) &&
        (milli || !look_again_later(st)))
        return;
    d10_stop_torch_child(st);
    if (st->child > 1)
        reap_child(&st->child, &st->fd, 0);
    H6Stream *front = p_CMBaseObjectGetDerivedStorage(st->dev->streams[1]);
    if (!milli || st->torch_child > 1 || st->child > 1 || is_running(front))     /* only one camera at a time */
        return;
    char number[16];
    snprintf(number, sizeof number, "%u", milli);
    char *arguments[] = {CAMERA_HELPER, "t", number, NULL};
    spawn_h9(&st->torch_child, &st->torch_fd, arguments, -1);
}

/* Tells iOS 6 that the focus run is over. Not on this thread: the listeners may set properties, and
   h6_stream_stop() holds the lock while it waits for pump(). */
static void tell_focus_done(void *stream) {
    p_CMNotificationCenterPostNotification(p_FigCaptureDeviceGetNotificationCenter(),
                                           *p_kFigCaptureStreamNotification_AFOperationCompleted,
                                           stream, NULL);
    p_CFRelease(stream);
}
static void finish_focus(H6Stream *st) {
    void (*later)(void *, void *, void (*)(void *)) = dlsym(RTLD_DEFAULT, "dispatch_async_f");
    void *(*queue)(long, unsigned long) = dlsym(RTLD_DEFAULT, "dispatch_get_global_queue");
    st->af_running = 0;
    if (!later || !queue || !p_kFigCaptureStreamNotification_AFOperationCompleted || __atomic_load_n(&st->gone, __ATOMIC_ACQUIRE))
        return;
    later(queue(0, 0), (void *)p_CFRetain(st->self_ref), tell_focus_done);
}

/* What iOS 6 set since the last picture; everything after a start of h9stream. */
static void d10_changed(H6Stream *st, unsigned what) {
    __atomic_fetch_or(&st->pending, what, __ATOMIC_ACQ_REL);
}
static int tell(H6Stream *st, uint32_t what, uint32_t a, uint32_t b) {
    CameraRequest r = {what, a, b}, back;
    return write_data(st->fd, &r, sizeof r) || read_data(st->fd, &back, sizeof back) || back.what != what || back.a != a || back.b != b;
}
static int tell_window(H6Stream *st, uint32_t what, const uint32_t *window) {
    uint32_t w = __atomic_load_n(window, __ATOMIC_ACQUIRE);  /* x, y, width, height; a byte each, 250 = all */
    return w && tell(st, what, (w >> 24) * 4 << 16 | (w >> 16 & 255) * 4, (w >> 8 & 255) * 4 << 16 | (w & 255) * 4);
}
static int tell_changes(H6Stream *st) {
    unsigned what = __atomic_exchange_n(&st->pending, 0, __ATOMIC_ACQ_REL);
    /* The full-size photos' own limit is 20 pictures per second, for the sake of the iPhone 5. */
    return (what & DO_RATE && tell(st, CAMERA_RATE, st->min_fps, st->photo_w && st->min_fps < 20 && st->max_fps == 20 ? 30 : st->max_fps)) ||
           (what & DO_HOLD && tell(st, CAMERA_HOLD, __atomic_load_n(&st->hold, __ATOMIC_ACQUIRE), 0)) ||
           (what & DO_TORCH && !st->channel && tell(st, CAMERA_TORCH, __atomic_load_n(&st->torch_milli, __ATOMIC_ACQUIRE), 0)) ||
           (what & DO_SPOT && !st->channel && tell_window(st, CAMERA_SPOT, &st->spot)) ||
           (what & DO_METER && tell_window(st, CAMERA_METER, &st->meter));
}

/* A picture for iOS 6, filled from the shared memory or the socket. */
static CVPixelBufferRef take_picture(H6Stream *st, CFDictionaryRef attrs, unsigned w, unsigned h, const uint8_t *from) {
    CVPixelBufferRef pb = NULL;
    if (p_CVPixelBufferCreate(NULL, w, h, 0x42475241, attrs, &pb) || !pb)
        return NULL;
    IOSurfaceRef surf = p_CVPixelBufferGetIOSurface(pb);
    if (!surf || p_IOSurfaceLock(surf, 0, NULL)) {
        p_CFRelease(pb);
        return NULL;
    }
    size_t stride = p_IOSurfaceGetBytesPerRow(surf), row = 4 * w, rows = h;
    unsigned char *to = p_IOSurfaceGetBaseAddress(surf);
    int bad = !to || stride < row;
    if (stride == row)
        row *= h, rows = 1;
    for (size_t y = 0; !bad && y < rows; y++)
        if (from)
            memcpy(to + y * stride, from + y * row, row);
        else
            bad = read_data(st->fd, to + y * stride, row);
    p_IOSurfaceUnlock(surf, 0, NULL);
    if (bad) {
        p_CFRelease(pb);
        return NULL;
    }
    return pb;
}
static int give_picture(CMBufferQueueRef queue, CVPixelBufferRef pb, CMVideoFormatDescriptionRef desc, const CMSampleTimingInfo *timing,
                        CFDictionaryRef meta) {
    CMSampleBufferRef sbuf = NULL;
    OSStatus err = p_CMSampleBufferCreateForImageBuffer(NULL, pb, true, NULL, NULL, desc, timing, &sbuf);
    if (err || !sbuf)
        return -1;
    if (meta && p_kFigCaptureSampleBufferAttachmentKey_MetadataDictionary)
        p_CMSetAttachment(sbuf, *p_kFigCaptureSampleBufferAttachmentKey_MetadataDictionary, meta, kCMAttachmentMode_ShouldPropagate);
    err = p_CMBufferQueueEnqueue(queue, sbuf);
    p_CFRelease(sbuf);
    return err;
}
/* One question to h9stream and its answer. */
static int pass_picture(H6Stream *st, CFDictionaryRef attrs) {
    unsigned shot = __atomic_exchange_n(&st->pending_still, 0, __ATOMIC_ACQ_REL);   /* 1 without flash, 2 with, 3 if it is dark */
    CameraRequest ask = {CAMERA_PICTURE, st->out_w, st->out_h};
    CameraAnswer got;
    CVPixelBufferRef pb = NULL, photo = NULL;
    CMVideoFormatDescriptionRef photo_desc = NULL;
    CFMutableDictionaryRef meta = NULL;
    int64_t now = p_FigHostTimeToNanoseconds(mach_absolute_time());
    int err = -1;
    if (shot)
        ask.what = shot == 2 ? CAMERA_FLASH : shot == 3 ? CAMERA_AUTO : CAMERA_PHOTO;
    else if (__atomic_exchange_n(&st->pending_af, 0, __ATOMIC_ACQ_REL)) {
        ask.what = CAMERA_FOCUS;
        st->af_running = 1;
        st->af_since = now;
    }
    if (write_data(st->fd, &ask, sizeof ask) || read_data(st->fd, &got, sizeof got) || got.what != ask.what || got.width != st->out_w ||
        got.height != st->out_h || (got.photo_width && (got.photo_width != st->photo_w || got.photo_height != st->photo_h)) ||
        (got.shared && !st->memory))
        goto done;
    st->report = got.report;
    now = p_FigHostTimeToNanoseconds(mach_absolute_time());
    pb = take_picture(st, attrs, st->out_w, st->out_h, got.shared ? st->memory : NULL);
    if (!pb)
        goto done;
    if (got.photo_width) {
        photo = take_picture(st, attrs, st->photo_w, st->photo_h,
                             got.shared ? st->memory + camera_preview_bytes(st->out_w, st->out_h) : NULL);
        if (!photo || p_CMVideoFormatDescriptionCreateForImageBuffer(NULL, photo, &photo_desc))
            goto done;
    }
    if (!st->active_fmt_desc && p_CMVideoFormatDescriptionCreateForImageBuffer(NULL, pb, &st->active_fmt_desc))
        goto done;
    err = 0;
    if (!is_running(st))
        goto done;

    st->frame_count++;
    int64_t taken = now - st->report.age_us * 1000ll;
    if (taken <= st->last_taken)
        taken = st->last_taken + 1;
    st->last_taken = taken;
    CMSampleTimingInfo timing;
    timing.duration = *p_kCMTimeInvalid;
    timing.presentationTimeStamp = p_CMTimeMake(taken, 1000000000);
    timing.decodeTimeStamp = *p_kCMTimeInvalid;
    meta = build_frame_metadata(st);
    if (st->af_running) {
        int64_t waited = (now - st->af_since) / 1000000;
        if (st->report.focus_status == 2)
            st->af_running = 2;
        if (st->af_running == 2 ? st->report.focus_status != 2 || waited > 6000 : waited > 750)
            finish_focus(st);
    }
    if (p_CMBufferQueueGetBufferCount(st->preview_queue) < 5)
        give_picture(st->preview_queue, pb, st->active_fmt_desc, &timing, meta);
    if (shot) {
        st->still_count++;
        if (give_picture(st->still_queue, photo ? photo : pb, photo ? photo_desc : st->active_fmt_desc, &timing, meta))
            trouble("a photo got lost\n");
        shot = 0;
    }
done:
    if (shot) {                                              /* the next h9stream takes it */
        unsigned none = 0;
        __atomic_compare_exchange_n(&st->pending_still, &none, shot, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    }
    if (meta)
        p_CFRelease(meta);
    if (photo_desc)
        p_CFRelease(photo_desc);
    if (photo)
        p_CFRelease(photo);
    if (pb)
        p_CFRelease(pb);
    return err;
}

/* st->running must be set only when nobody else could start or stop h9stream: wire guards running, fd and child. */
static int run_h9(H6Stream *st) {
    char number[7][12], *arguments[9] = {CAMERA_HELPER};
    unsigned values[7] = {st->channel, st->care[st->format_used], st->out_w, st->out_h, st->photo_w, st->photo_h, st->memory ? st->memory_bytes : 0};
    for (int i = 0; i < 7; i++) {
        snprintf(number[i], sizeof number[i], "%u", values[i]);
        arguments[i + 1] = number[i];
    }
    d10_changed(st, DO_RATE | DO_HOLD | DO_SPOT | DO_METER | (__atomic_load_n(&st->torch_milli, __ATOMIC_ACQUIRE) ? DO_TORCH : 0));
    return spawn_h9(&st->child, &st->fd, arguments, st->memory ? st->memory_fd : -1);
}
static int run_h9_again(H6Stream *st) {
    int fd, err = -1;
    pthread_mutex_lock(&st->wire);
    fd = st->fd;
    st->fd = -1;
    pthread_mutex_unlock(&st->wire);
    reap_child(&st->child, &fd, 25);
    pthread_mutex_lock(&st->wire);
    if (is_running(st) && st->child <= 1)
        err = run_h9(st);
    pthread_mutex_unlock(&st->wire);
    return err;
}
static void *pump(void *arg) {
    H6Stream *st = arg;
    CFMutableDictionaryRef attrs = dict_create(), props = dict_create();
    uint8_t *care = &st->care[st->format_used];
    if (attrs && props)
        p_CFDictionarySetValue(attrs, *p_kCVPixelBufferIOSurfacePropertiesKey, props);
    for (unsigned lost = 0, before = 0; attrs && props && is_running(st); before = st->frame_count) {
        while (is_running(st) && !tell_changes(st)) {
            if (p_CMBufferQueueGetBufferCount(st->preview_queue) >= 4 && !__atomic_load_n(&st->pending_still, __ATOMIC_ACQUIRE))
                usleep(5000);
            else if (pass_picture(st, attrs))
                break;
        }
        if (!is_running(st))
            break;
        /* h9stream ended, or doesn't answer. Without a single picture it has to be more careful next time. */
        trouble("camera %u, format %u, care %u: ended after %u pictures\n", st->channel, st->format_used, *care, st->frame_count - before);
        if (st->frame_count == before || ++lost > 3) {
            if (*care == CAMERA_PLAIN)
                break;
            ++*care;
            lost = 0;
        }
        if (run_h9_again(st))
            break;
    }
    if (st->af_running || __atomic_exchange_n(&st->pending_af, 0, __ATOMIC_ACQ_REL))
        finish_focus(st);
    if (props)
        p_CFRelease(props);
    if (attrs)
        p_CFRelease(attrs);
    pthread_mutex_lock(&st->wire);
    if (st->fd >= 3)
        shutdown(st->fd, 2);
    pthread_mutex_unlock(&st->wire);
    return NULL;
}

static void forget_memory(H6Stream *st) {
    if (!st->memory)
        return;
    munmap(st->memory, st->memory_bytes);
    close(st->memory_fd);
    st->memory = NULL;
}
static void share_memory(H6Stream *st) {
    size_t bytes = camera_preview_bytes(st->out_w, st->out_h) + camera_preview_bytes(st->photo_w, st->photo_h);
    char name[32];
    forget_memory(st);
    snprintf(name, sizeof name, "/skeuse.camera.%x", (unsigned)arc4random());
    int fd = shm_open(name, 0xa02, 0600);                    /* O_RDWR | O_CREAT | O_EXCL */
    if (fd < 0)
        return;
    shm_unlink(name);
    void *memory = fd < 3 || ftruncate(fd, bytes) ? (void *)-1 : mmap(NULL, bytes, 3, 1, fd, 0);
    if (memory == (void *)-1) {
        close(fd);
        return;
    }
    st->memory = memory;
    st->memory_bytes = bytes;
    st->memory_fd = fd;
}
static OSStatus h6_stream_stop(FigCaptureStreamRef);
static OSStatus h6_stream_start(FigCaptureStreamRef ref) {
    H6Stream *st = p_CMBaseObjectGetDerivedStorage(ref);
    if (!st || st->channel > 1)
        return -1;
    if (__atomic_load_n(&st->gone, __ATOMIC_ACQUIRE))
        return kFigBaseObjectError_Invalidated;
    /* Only one camera at a time. iOS 6 stops the other one itself, but not a light that is on without pictures. */
    h6_stream_stop(st->dev->streams[!st->channel]);
    pthread_mutex_lock(&st->lock);
    if (st->gone || is_running(st)) {
        int answer = st->gone ? kFigBaseObjectError_Invalidated : 0;
        pthread_mutex_unlock(&st->lock);
        return answer;
    }
    int i = st->format_index;
    if (i < 0 || i >= st->num_formats)
        i = 0;
    const H6FormatDesc *format = &st->formats[i];
    unsigned w = st->alt_w && st->alt_h ? st->alt_w : format->width;
    unsigned h = st->alt_w && st->alt_h ? st->alt_h : format->height;
    if (w > 2592 || h > 1936) {                              /* that large only as a photo */
        w = 1024;
        h = 768;
    }
    if (w < 32 || h < 32) {
        pthread_mutex_unlock(&st->lock);
        return -1;
    }
    st->out_w = (w + 1) & ~1u;
    st->out_h = (h + 1) & ~1u;
    st->out_pixfmt = 0x42475241;
    /* A photo has the size of its format, the pictures before it only that of the screen. */
    bool photo = format->width > st->out_w || format->height > st->out_h;
    st->photo_w = photo ? format->width : 0;
    st->photo_h = photo ? format->height : 0;
    st->format_used = i;
    st->hold = 0;
    if (st->active_fmt_desc) {
        p_CFRelease(st->active_fmt_desc);
        st->active_fmt_desc = NULL;
    }
    st->frame_count = 0;
    __atomic_store_n(&st->pending_still, 0, __ATOMIC_RELEASE);
    /* No focus run yet: iOS 6 shows nothing until it's over, and starts one itself as soon as it has seen pictures. */
    __atomic_store_n(&st->pending_af, 0, __ATOMIC_RELEASE);
    st->af_running = 0;
    memset(&st->report, 0, sizeof st->report);
    st->report.focus_status = 4;
    st->report.focus_stable = 1;
    st->report.focus_position = -1;
    d10_stop_torch_child(st);
    if (st->child > 1)
        reap_child(&st->child, &st->fd, 0);
    if (st->child > 1 || st->torch_child > 1) {
        pthread_mutex_unlock(&st->lock);
        return -1;
    }
    share_memory(st);
    int err = run_h9(st);
    if (!err) {
        __atomic_store_n(&st->running, 1, __ATOMIC_RELEASE);
        if (pthread_create(&st->thread, NULL, pump, st)) {
            __atomic_store_n(&st->running, 0, __ATOMIC_RELEASE);
            reap_child(&st->child, &st->fd, 50);
            err = -1;
        }
    }
    if (err)
        forget_memory(st);
    pthread_mutex_unlock(&st->lock);
    if (err)
        return -1;
    if (p_kFigCaptureStreamNotification_StreamStarted)
        p_CMNotificationCenterPostNotification(p_FigCaptureDeviceGetNotificationCenter(),
                                               *p_kFigCaptureStreamNotification_StreamStarted, ref,
                                               NULL);
    return 0;
}
static OSStatus h6_stream_stop(FigCaptureStreamRef ref) {
    H6Stream *st = p_CMBaseObjectGetDerivedStorage(ref);
    if (!st)
        return 0;
    pthread_mutex_lock(&st->lock);
    if (!is_running(st)) {
        reap_child(&st->child, &st->fd, 0);
        d10_stop_torch_child(st);
        pthread_mutex_unlock(&st->lock);
        return 0;
    }
    pthread_mutex_lock(&st->wire);
    __atomic_store_n(&st->running, 0, __ATOMIC_RELEASE);
    if (st->fd >= 3)
        shutdown(st->fd, 2);
    pthread_mutex_unlock(&st->wire);
    pthread_join(st->thread, NULL);
    reap_child(&st->child, &st->fd, 50);
    forget_memory(st);
    p_CMBufferQueueReset(st->preview_queue);
    p_CMBufferQueueReset(st->still_queue);
    pthread_mutex_unlock(&st->lock);
    if (p_kFigCaptureStreamNotification_StreamStopped)
        p_CMNotificationCenterPostNotification(p_FigCaptureDeviceGetNotificationCenter(),
                                               *p_kFigCaptureStreamNotification_StreamStopped, ref,
                                               NULL);
    return 0;
}
