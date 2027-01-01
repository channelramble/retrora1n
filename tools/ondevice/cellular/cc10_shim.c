/*
 * Skeuse - iOS 6.1.4 on iPhone SE (1st gen, A9).
 * Copyright (C) 2026  KiwiOnGit
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 2 of the License, or
 * (at your option) any later version.
 */

/* libSkeuSECC10Shim: loaded into the iOS 10.2.1 CommCenter (skeuse_commcenter10, dyld64).
 * os_log goes nowhere under iOS 6, and the 32-bit ReportCrash can't read arm64 crashes:
 * this decodes os_log calls to /var/tmp/cc10.log and writes a backtrace there on a fatal signal. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <signal.h>
#include <fcntl.h>
#include <unistd.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/ucontext.h>
#include <arpa/inet.h>
#include <mach/mach.h>
#include <mach/ndr.h>
#include <mach/mig_errors.h>

#define LOG_PATH "/private/var/tmp/cc10.log"
#define DYLD_INTERPOSE(_r, _e) \
    __attribute__((used)) static struct { const void *r; const void *e; } _interpose_##_e \
    __attribute__((section("__DATA,__interpose"))) = { (const void *)&_r, (const void *)&_e };

static int g_fd = -1, g_all;

static int log_open(const char *path) {     /* only for the modem service itself and root */
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_NONBLOCK, 0600);
    if (fd >= 0) fchmod(fd, 0600);
    return fd;
}

/* iOS 10 keeps private things out of its log, and this one sees them all: phone numbers, the numbers of the phone and
 * its SIM, the text of messages (in hex). So of a number with 7 or more digits only the last two stay, and nothing of hex
 * that is too long for an address. With SKEUSE_SHIM_LOG=path in its environment the service writes everything. */
static int is_digit(char c) { return c >= '0' && c <= '9'; }
static int is_hex(char c) { return is_digit(c) || ((c | 32) >= 'a' && (c | 32) <= 'f'); }
static void hide(char *s, size_t n) {
    for (size_t i = 0; i < n; i++) {
        size_t a = i, digits = 0;
        while (i < n && is_hex(s[i])) digits += is_digit(s[i++]);
        int prefix = a > 1 && s[a - 1] == 'x' && s[a - 2] == '0';
        if (i - a > 12 && (prefix || digits < i - a)) { memset(s + a, '#', i - a); continue; }
        if (prefix) continue;
        for (size_t k = a; k < i; k++) {
            size_t b = k;
            while (k < i && is_digit(s[k])) k++;
            if (k - b >= 7) memset(s + b, '#', k - b - 2);
        }
    }
}

static void out(char *s, size_t n) {
    if (g_fd < 0) return;
    if (!g_all) hide(s, n);
    if (write(g_fd, s, n) > 0 && lseek(g_fd, 0, SEEK_CUR) > (16 << 20)) {  /* keep <= 2 x 16 MB */
        rename(LOG_PATH, LOG_PATH ".old");
        int fd = log_open(LOG_PATH), old = g_fd;
        g_fd = fd;
        close(old);
    }
}

static void outf(const char *fmt, ...) {
    char b[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (n > 0) out(b, (size_t)n < sizeof b ? (size_t)n : sizeof b - 1);
}

/* --- os_log --- */
typedef const void *CFTypeRef;
extern void _os_log_impl(void *dso, void *log, uint8_t type, const char *fmt, uint8_t *buf, uint32_t size);

static void obj_desc(const void *o, char *d, size_t cap) {
    static CFTypeRef (*copyDesc)(CFTypeRef);
    static int (*getC)(CFTypeRef, char *, long, uint32_t);
    static void (*rel)(CFTypeRef);
    if (!copyDesc) {
        copyDesc = (CFTypeRef (*)(CFTypeRef))dlsym(RTLD_DEFAULT, "CFCopyDescription");
        getC = (int (*)(CFTypeRef, char *, long, uint32_t))dlsym(RTLD_DEFAULT, "CFStringGetCString");
        rel = (void (*)(CFTypeRef))dlsym(RTLD_DEFAULT, "CFRelease");
    }
    snprintf(d, cap, "%p", o);
    if (!o || !copyDesc || !getC || !rel) return;
    CFTypeRef s = copyDesc(o);
    if (s) { if (!getC(s, d, (long)cap, 0x08000100)) snprintf(d, cap, "%p", o); rel(s); }
}

/* buf: [flags][count] then per arg [desc: type<<4 | flags][size][data] */
static void render(const char *tag, const char *fmt, const uint8_t *buf, uint32_t size) {
    char line[4096];
    size_t L = 0;
    const uint8_t *p = buf ? buf + 2 : 0, *end = buf ? buf + size : 0;
    int n = (buf && size >= 2) ? buf[1] : 0;
    L += (size_t)snprintf(line, sizeof line, "%s ", tag);
    for (const char *f = fmt ? fmt : "(null)"; *f && L < sizeof line - 64; f++) {
        if (*f != '%') { line[L++] = *f; continue; }
        if (f[1] == '%') { line[L++] = '%'; f++; continue; }
        f++;
        if (*f == '{') { while (*f && *f != '}') f++; if (*f) f++; }
        while (*f && strchr("-+ #0123456789.*hlqjztL", *f)) f++;
        char conv = *f ? *f : 's';
        if (!*f) f--;
        if (n <= 0 || !p || p + 2 > end) { L += (size_t)snprintf(line + L, sizeof line - L, "<?>"); continue; }
        uint8_t desc = p[0], sz = p[1];
        const uint8_t *d = p + 2;
        p += 2 + sz; n--;
        if (p > end) break;
        uint64_t v = 0;
        memcpy(&v, d, sz > 8 ? 8 : sz);
        char tmp[3000];
        int type = desc >> 4;
        if (type == 2 && v)               snprintf(tmp, sizeof tmp, "%s", (const char *)(uintptr_t)v);
        else if (type == 4)               obj_desc((const void *)(uintptr_t)v, tmp, sizeof tmp);
        else if (conv == 'x' || conv == 'X' || conv == 'p') snprintf(tmp, sizeof tmp, "0x%llx", (unsigned long long)v);
        else if (conv == 'u')             snprintf(tmp, sizeof tmp, "%llu", (unsigned long long)v);
        else if (sz == 4)                 snprintf(tmp, sizeof tmp, "%d", (int32_t)v);
        else                              snprintf(tmp, sizeof tmp, "%lld", (long long)v);
        L += (size_t)snprintf(line + L, sizeof line - L, "%s", tmp);
        if (L >= sizeof line - 2) L = sizeof line - 2;
    }
    line[L++] = '\n';
    out(line, L);
}

#ifndef LOG_ONLY
static void init_complete(void);
#endif
static __thread int g_in_log;  /* CF description calls can log themselves */
static void my_os_log_impl(void *dso, void *log, uint8_t type, const char *fmt, uint8_t *buf, uint32_t size) {
    (void)dso; (void)log;
    if (g_in_log) return;
    g_in_log = 1;
    render(type == 0x10 ? "E" : type == 0x11 ? "F" : type == 2 ? "D" : type == 1 ? "i" : "I", fmt, buf, size);
    g_in_log = 0;
#ifndef LOG_ONLY
    if (fmt && !strcmp(fmt, "#N CommCenter Init: complete")) init_complete();
#endif
}
/* info/debug are off without logd: enable everything so ABM/baseband logging shows up */
extern _Bool os_log_type_enabled(void *log, uint8_t type);
static _Bool my_os_log_type_enabled(void *log, uint8_t type) { (void)log; (void)type; return 1; }
DYLD_INTERPOSE(my_os_log_type_enabled, os_log_type_enabled)

/* --- notify: log each result; a failed registration gets a placeholder token (no deliveries) --- */
typedef void *dispatch_queue_t;
extern uint32_t notify_register_dispatch(const char *name, int *tok, dispatch_queue_t q, void *handler);
extern uint32_t notify_register_check(const char *name, int *tok);
extern uint32_t notify_register_mach_port(const char *name, uint32_t *port, int flags, int *tok);
extern uint32_t notify_post(const char *name);
static int g_fake_tok = 0x7f000000;

static uint32_t my_notify_register_dispatch(const char *name, int *tok, dispatch_queue_t q, void *h) {
    uint32_t st = notify_register_dispatch(name, tok, q, h);
    outf("N register_dispatch %s -> %u%s\n", name, st, st ? " FALLBACK" : "");
    if (st && tok) { *tok = __sync_add_and_fetch(&g_fake_tok, 1); st = 0; }
    return st;
}
static uint32_t my_notify_register_check(const char *name, int *tok) {
    uint32_t st = notify_register_check(name, tok);
    outf("N register_check %s -> %u%s\n", name, st, st ? " FALLBACK" : "");
    if (st && tok) { *tok = __sync_add_and_fetch(&g_fake_tok, 1); st = 0; }
    return st;
}
static uint32_t my_notify_register_mach_port(const char *name, uint32_t *port, int flags, int *tok) {
    uint32_t st = notify_register_mach_port(name, port, flags, tok);
    outf("N register_mach_port %s -> %u\n", name, st);
    return st;
}
static uint32_t my_notify_post(const char *name) {
    uint32_t st = notify_post(name);
    outf("N post %s -> %u\n", name, st);
    return st;
}
DYLD_INTERPOSE(my_notify_register_dispatch, notify_register_dispatch)
DYLD_INTERPOSE(my_notify_register_check, notify_register_check)
DYLD_INTERPOSE(my_notify_register_mach_port, notify_register_mach_port)
DYLD_INTERPOSE(my_notify_post, notify_post)

#ifndef LOG_ONLY  /* -DLOG_ONLY (libSkeuSELog10): just the os_log capture, for other iOS 10 daemons */
/* --- carrier bundle signature check: log what CarrierBundleUtilities reports --- */
typedef void (*cb_log_fn)(const char *);
extern void _ZN19CBSignUtilityLogger14setLogFunctionEPFvPKcE(void *self, cb_log_fn fn);
extern int SecKeyRawVerify(const void *key, uint32_t pad, const uint8_t *signed_data, size_t signed_len,
                           const uint8_t *sig, size_t sig_len);
static void cb_log(const char *m) { outf("CB %s\n", m ? m : "(null)"); }
static void my_cb_set_log(void *self, cb_log_fn fn) {
    (void)fn;
    _ZN19CBSignUtilityLogger14setLogFunctionEPFvPKcE(self, cb_log);
}
static int my_SecKeyRawVerify(const void *key, uint32_t pad, const uint8_t *d, size_t dl, const uint8_t *sg, size_t sl) {
    int st = SecKeyRawVerify(key, pad, d, dl, sg, sl);
    outf("CB SecKeyRawVerify pad=%u dlen=%zu siglen=%zu -> %d\n", pad, dl, sl, st);
    return st;
}
DYLD_INTERPOSE(my_cb_set_log, _ZN19CBSignUtilityLogger14setLogFunctionEPFvPKcE)
DYLD_INTERPOSE(my_SecKeyRawVerify, SecKeyRawVerify)

/* --- calls for iOS 6 programs ---
 * iOS 10 renumbered the events and the call states, packs call events differently, wants a call id for hold
 * and swap, and reports every call to CallKit's daemon, which iOS 6 doesn't have. */
typedef void *xpc_t;
extern const struct xpc_type _xpc_type_dictionary;
extern const struct xpc_type *xpc_get_type(xpc_t o);
extern xpc_t xpc_dictionary_get_value(xpc_t d, const char *k);
extern const char *xpc_dictionary_get_string(xpc_t d, const char *k);
extern int64_t xpc_dictionary_get_int64(xpc_t d, const char *k);
extern _Bool xpc_dictionary_get_bool(xpc_t d, const char *k);
extern void xpc_dictionary_set_value(xpc_t d, const char *k, xpc_t v);
extern void xpc_dictionary_set_string(xpc_t d, const char *k, const char *v);
extern void xpc_dictionary_set_int64(xpc_t d, const char *k, int64_t v);
extern void xpc_dictionary_set_bool(xpc_t d, const char *k, _Bool v);
extern void xpc_dictionary_set_data(xpc_t d, const char *k, const void *p, size_t n);
extern xpc_t xpc_array_create(const xpc_t *o, size_t n);
extern void xpc_array_set_int64(xpc_t a, size_t i, int64_t v);
extern void xpc_release(xpc_t o);
extern void xpc_connection_send_message(xpc_t c, xpc_t m);

/* Call state (bits 0-3 of kCallFlags): iOS 10 added "waiting to dial" as 2, so dialing, ringing, ended, ...
 * moved up by one. iOS 6 would take an outgoing call for an incoming one. */
static uint32_t ios6_state(uint32_t f) { return (f & 0xf) >= 3 ? f - 1 : f; }
/* The caller's number (bits 16-17): iOS 10 has 0 for known, 1 for withheld and 2 for none, also for outgoing calls.
 * iOS 6 has 1, 2 and 3, and 1 for outgoing calls: with a 2 they would be listed as "Blocked". Bit 31: incoming. */
static uint32_t ios6_number(uint32_t f) {
    uint32_t n = f >> 31 ? (f >> 16 & 3) + 1 : 1;
    return (f & ~0x30000u) | (n < 3 ? n : 3) << 16;
}
extern uint32_t _ZNK8CallInfo14getLegacyFlagsEv(const void *self);
static uint32_t my_call_flags(const void *self) { return ios6_number(ios6_state(_ZNK8CallInfo14getLegacyFlagsEv(self))); }
DYLD_INTERPOSE(my_call_flags, _ZNK8CallInfo14getLegacyFlagsEv)

/* Ids of the active (0) and the held (1) call, for requests that name no call. */
static struct { uint8_t id[16]; int state; } g_calls[8] = { [0 ... 7] = { { 0 }, -1 } };
static pthread_mutex_t g_calls_lock = PTHREAD_MUTEX_INITIALIZER;

static void remember_call(const uint8_t *id, int state) {
    int at = -1;
    pthread_mutex_lock(&g_calls_lock);
    for (int i = 0; i < 8; i++) {
        if (g_calls[i].state < 0) { if (at < 0) at = i; }
        else if (!memcmp(g_calls[i].id, id, 16)) { at = i; break; }
    }
    if (at >= 0) {
        memcpy(g_calls[at].id, id, 16);
        g_calls[at].state = state == 0 || state == 1 ? state : -1;
    }
    pthread_mutex_unlock(&g_calls_lock);
}

static int find_call(int state, uint8_t *id) {
    int found = 0;
    pthread_mutex_lock(&g_calls_lock);
    for (int i = 0; i < 8 && !found; i++)
        if (g_calls[i].state == state) { if (id) memcpy(id, g_calls[i].id, 16); found = 1; }
    pthread_mutex_unlock(&g_calls_lock);
    return found;
}

static int parse_uuid(const char *s, uint8_t *u) {
    int n = 0;
    for (; s && *s; s++) {
        int c = *s | 0x20, v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (*s == '-') continue;
        if (v < 0 || n == 32) return 0;
        u[n / 2] = (uint8_t)(n & 1 ? u[n / 2] | v : v << 4);
        n++;
    }
    return n == 32;
}

static xpc_t sub(xpc_t d, const char *k) {
    xpc_t v = d ? xpc_dictionary_get_value(d, k) : 0;
    return v && xpc_get_type(v) == &_xpc_type_dictionary ? v : 0;
}
static int64_t num(xpc_t d, const char *k) {
    int64_t v = d ? xpc_dictionary_get_int64(d, k) : 0;
    return v ? v : d && xpc_dictionary_get_bool(d, k);
}
static void copy_str(xpc_t m, const char *to, xpc_t d, const char *k) {
    const char *s = d ? xpc_dictionary_get_string(d, k) : 0;
    if (s && *s) xpc_dictionary_set_string(m, to, s);
}

#include "call_history.h"

/* iOS 6 reads kEvent/kUuid/kArgs/kStr1/kStr2/kLStr when kNotificationFlag is there. The iOS 10 keys stay. */
static void event_for_ios6(xpc_t m) {
    static const char *const mgmt[] = { "IsSwappable", "IsMergeable", "IsAmbiguousMultiParty", "MaxMultiPartyCallCount",
        "MaxSupportedCallCount", "IsHoldAllowed", "IsAmbiguousCallList", "IsAddCallAllowed", "IsEndAndAnswerAllowed" };
    if (!m || xpc_get_type(m) != &_xpc_type_dictionary) return;
    int ev = (int)xpc_dictionary_get_int64(m, "kNotificationEvent"), to = 0, n = 0;
    if (!ev && xpc_dictionary_get_value(m, "kNotificationFlag")) {
        /* Already packed the old way, but with iOS 10's number, which is another event on iOS 6:
         * 60 (SMS center number saved) would be "SIM network lock error" there. */
        static const uint8_t old[][2] = { { 40, 34 }, { 58, 51 }, { 59, 52 }, { 60, 53 }, { 61, 54 }, { 91, 86 }, { 92, 88 }, { 110, 106 } };
        for (unsigned i = 0; i < sizeof old / sizeof old[0]; i++)
            if (xpc_dictionary_get_int64(m, "kEvent") == old[i][0]) { xpc_dictionary_set_int64(m, "kEvent", old[i][1]); break; }
        return;
    }
    if (!ev || xpc_dictionary_get_value(m, "kNotificationFlag")) return;
    /* The two answers when iMessage and FaceTime are activated with the phone's number: "the text message is on its way" and
     * Apple's reply to it. Only their numbers differ, and here 103 and 110 are something else: a message can go to several programs. */
    if (xpc_dictionary_get_bool(m, "kSkeuseRenumbered")) return;
    if (ev == 107 || ev == 115) {
        xpc_dictionary_set_int64(m, "kNotificationEvent", ev == 107 ? 103 : 110);
        xpc_dictionary_set_bool(m, "kSkeuseRenumbered", 1);
        outf("--- activation by text message: event %d\n", ev);
        return;
    }
    xpc_t info = sub(m, "kNotificationDict"), call = 0;
    int64_t a[9] = { 0 };
    switch (ev) {
        case 1: to = 1; break;       /* call status */
        case 4: to = 2; break;       /* caller id */
        case 5: to = 3; break;       /* forwarded */
        case 6: to = 4; break;       /* hold, swap, ... failed */
        case 7: to = 5; break;       /* why a call failed */
        case 99: to = 95; break;     /* deflected */
        case 100: to = 96; break;    /* barred */
        case 116: to = 111; break;   /* status of a call from another service */
        case 103: to = 100; a[n++] = num(info, "kCTEmergencyCallStatus"); break;
        case 123:
            to = 118;
            for (; n < 9; n++) {
                char k[64];
                snprintf(k, sizeof k, "kCTCallManagement%s", mgmt[n]);
                a[n] = num(info, k);
            }
            break;
        /* These numbers mean something else on iOS 6 (22: government alert). Event 0 is ignored there. */
        case 22: case 110: case 133: case 139: case 140: case 141: case 142: case 143: break;
        default: return;
    }
    if (to && !n) {
        call = sub(sub(m, "kNotificationAdditional"), "kCTCallProcessing");
        if (call) {
            int st = (int)num(call, "kCallStatus");
            uint32_t f = ((uint32_t)num(call, "kCallFlags") & ~0xfu) | (ios6_state((uint32_t)st & 0xf));
            uint8_t id[16];
            if (parse_uuid(xpc_dictionary_get_string(call, "kUuid"), id)) {
                xpc_dictionary_set_data(m, "kUuid", id, sizeof id);
                remember_call(id, st);
                if (st != 5) call_seen(id);
            }
            a[0] = num(call, "kCallStartTime");
            a[1] = num(call, "kCallDuration");
            a[2] = -1;                       /* no row in the list of calls yet */
            a[3] = (int32_t)f;
            a[4] = num(call, "kExternalId");
            a[5] = num(call, "kBBCallDisconnectCause");
            a[6] = num(call, "kCallSessionStart");
            n = 7;
            copy_str(m, "kStr1", call, "kPhoneNumber");
            copy_str(m, "kStr2", call, "kCallName");
            copy_str(m, "kLStr", info, "kCTCallSource");
            outf("CALL event %d -> %d state %d cause %d\n", ev, to, st, (int)(f >> 8 & 0xff));
        } else if (ev == 6) {
            a[n++] = num(info, "kCTCallControlErrorCode");
        } else {
            return;
        }
    }
    xpc_t args = xpc_array_create(0, 0);
    for (int i = 0; i < n; i++) xpc_array_set_int64(args, (size_t)-1, a[i]);
    xpc_dictionary_set_value(m, "kArgs", args);
    xpc_release(args);
    xpc_dictionary_set_int64(m, "kEvent", to);
    xpc_dictionary_set_bool(m, "kNotificationFlag", 1);
}
static void my_xpc_connection_send_message(xpc_t c, xpc_t m) {
    event_for_ios6(m);
    xpc_connection_send_message(c, m);
    call_ended(c, m);
}
DYLD_INTERPOSE(my_xpc_connection_send_message, xpc_connection_send_message)

/* To activate iMessage and FaceTime with the phone's number, iOS 10 first asks a server of the carrier (attempts 0 to 2). That can't
 * work here, and iOS 6 would wait for nothing. From attempt 3 on, up to 4, it sends Apple's text message, which iOS 6 is waiting for. */
static void activate_by_text(xpc_t d, const char *k) {
    const char *rq;
    if (strcmp(k, "kSmsPhoneNumberRegistrationAttemptCount") || xpc_get_type(d) != &_xpc_type_dictionary) return;
    if (!(rq = xpc_dictionary_get_string(d, "kRequest")) || strcmp(rq, "kSendPhoneNumberRegistrationRequest")) return;
    if (xpc_dictionary_get_int64(d, k) < 3) xpc_dictionary_set_int64(d, k, 3);
}

/* iOS 6 sends hold and swap without a call id, iOS 10 then ignores them. CommCenter also looks for "kUuid" in
 * objects that aren't dictionaries during a call: that gives nothing, but reading a string from them aborts. */
static xpc_t my_xpc_dictionary_get_value(xpc_t d, const char *k) {
    if (d && k) activate_by_text(d, k);
    xpc_t v = xpc_dictionary_get_value(d, k);
    if (v || !d || !k || strcmp(k, "kUuid") || xpc_get_type(d) != &_xpc_type_dictionary) return v;
    const char *rq = xpc_dictionary_get_string(d, "kRequest");
    int held = rq && !strcmp(rq, "kCallSwap");
    uint8_t id[16];
    if (!rq || (!held && strcmp(rq, "kCallHoldActive")) || (!find_call(held, id) && !find_call(!held, id))) return v;
    xpc_dictionary_set_data(d, "kUuid", id, sizeof id);
    outf("R %s: added the call id\n", rq);
    return xpc_dictionary_get_value(d, k);
}
DYLD_INTERPOSE(my_xpc_dictionary_get_value, xpc_dictionary_get_value)

/* iOS 6 programs connect again only on this notification. CommCenter posts it before its service can be
 * reached, so programs started earlier (SpringBoard) would stay without call events until a restart. */
static void *ready_again(void *x) { sleep(1); my_notify_post("kCTDaemonReadyNotification"); return x; }
static void init_complete(void) {
    static int once;
    pthread_t t;
    if (!__sync_lock_test_and_set(&once, 1) && !pthread_create(&t, 0, ready_again, 0)) pthread_detach(t);
}

/* CallKit's daemon isn't there: each lost connection "resets" the provider, and a reset ends all calls. */
static void *ret_nil(void) { return 0; }
static void no_callkit(void) {
    static const char *const m[][2] = { { "CXXPCProvider", "hostProtocolDelegate" },
                                        { "TelephonyProviderDelegate", "providerDidReset:" } };
    void *(*cls)(const char *) = (void *(*)(const char *))dlsym(RTLD_DEFAULT, "objc_getClass");
    void *(*sel)(const char *) = (void *(*)(const char *))dlsym(RTLD_DEFAULT, "sel_registerName");
    void *(*get)(void *, void *) = (void *(*)(void *, void *))dlsym(RTLD_DEFAULT, "class_getInstanceMethod");
    void *(*set)(void *, void *) = (void *(*)(void *, void *))dlsym(RTLD_DEFAULT, "method_setImplementation");
    for (unsigned i = 0; i < sizeof m / sizeof m[0]; i++) {
        void *c = cls && sel && get && set ? cls(m[i][0]) : 0, *me = c ? get(c, sel(m[i][1])) : 0;
        if (me) set(me, (void *)(uintptr_t)&ret_nil);
        outf("CALL no CallKit: -[%s %s] %s\n", m[i][0], m[i][1], me ? "off" : "NOT FOUND");
    }
}

/* --- iOS 6 CoreTelephony -> iOS 10 CommCenter request names (kRequest values) --- */
extern const char *xpc_string_get_string_ptr(void *str);
static const char *req_map[][2] = {
    { "kPostponemenGetStatus",    "kPostponementGetStatus" },   /* iOS 6 typo */
    { "kPostponementIssueTicket", "kPostponementSetTicket" },
};
static const char *my_xpc_string_get_string_ptr(void *str) {
    const char *v = xpc_string_get_string_ptr(str);
    if (!v || v[0] != 'k') return v;
    /* iOS 6 also "swaps" to take a single call off hold, iOS 10 has its own request for that. */
    if (!strcmp(v, "kCallSwap") && find_call(1, 0) && !find_call(0, 0)) return "kCallResumeHeld";
    for (unsigned i = 0; i < sizeof req_map / sizeof req_map[0]; i++)
        if (!strcmp(v, req_map[i][0])) { outf("R %s -> %s\n", v, req_map[i][1]); return req_map[i][1]; }
    return v;
}
DYLD_INTERPOSE(my_xpc_string_get_string_ptr, xpc_string_get_string_ptr)

/* --- network time: iOS 6's timed aborts on a TMSetSourceTime message without TMRtcTime, which iOS 10's CoreTime
 * no longer sends. Send iOS 6's message; TMRtcTime is the clock timed reads itself. --- */
extern void TMSetSourceTime(CFTypeRef source, double time, double error);
extern void *_TMCopyConnection(void);
extern void _TMReleaseConnection(void *conn);
extern int sysctlbyname(const char *name, void *old, size_t *old_len, void *new_, size_t new_len);
extern void *xpc_dictionary_create(const char *const *keys, void *const *values, size_t n);
extern void xpc_dictionary_set_string(void *d, const char *key, const char *v);
extern void xpc_dictionary_set_double(void *d, const char *key, double v);
extern void xpc_connection_send_message(void *conn, void *d);
extern void xpc_release(void *o);
static void my_TMSetSourceTime(CFTypeRef source, double time, double error) {
    int (*getC)(CFTypeRef, char *, long, uint32_t) =
        (int (*)(CFTypeRef, char *, long, uint32_t))dlsym(RTLD_DEFAULT, "CFStringGetCString");
    char name[64];
    uint32_t rtc = 0;
    size_t n = sizeof rtc;
    if (!source || !getC || !getC(source, name, sizeof name, 0x08000100)) return;
    if (sysctlbyname("kern.monotonicclock", &rtc, &n, 0, 0)) { outf("--- network time: no clock\n"); return; }
    void *conn = _TMCopyConnection(), *d = xpc_dictionary_create(0, 0, 0);
    if (conn && d) {
        xpc_dictionary_set_string(d, "TMCommand", "TMSetSourceTime");
        xpc_dictionary_set_string(d, "TMSource", name);
        xpc_dictionary_set_double(d, "TMCurrentTime", time);
        xpc_dictionary_set_double(d, "TMTimeError", error);
        xpc_dictionary_set_double(d, "TMRtcTime", rtc + 0.5);
        xpc_connection_send_message(conn, d);
        outf("--- network time sent to timed\n");
    }
    if (d) xpc_release(d);
    if (conn) _TMReleaseConnection(conn);
}
DYLD_INTERPOSE(my_TMSetSourceTime, TMSetSourceTime)

#endif

/* --- crash --- */
static void sym(const char *what, uint64_t a) {
    Dl_info i;
    if (a && dladdr((const void *)(uintptr_t)a, &i) && i.dli_fname) {
        const char *b = strrchr(i.dli_fname, '/');
        outf("  %s 0x%llx %s`%s+0x%llx (base 0x%llx)\n", what, (unsigned long long)a, b ? b + 1 : i.dli_fname,
             i.dli_sname ? i.dli_sname : "?", (unsigned long long)(a - (uint64_t)(uintptr_t)(i.dli_saddr ? i.dli_saddr : i.dli_fbase)),
             (unsigned long long)(uintptr_t)i.dli_fbase);
    } else {
        outf("  %s 0x%llx\n", what, (unsigned long long)a);
    }
}

static void crash(int sig, siginfo_t *si, void *ctx) {
    ucontext_t *uc = (ucontext_t *)ctx;
    outf("CRASH sig=%d addr=%p thread=%p\n", sig, si ? si->si_addr : 0, (void *)pthread_self());
    if (uc && uc->uc_mcontext) {
        struct __darwin_arm_thread_state64 *ts = &uc->uc_mcontext->__ss;
        sym("pc", ts->__pc);
        sym("lr", ts->__lr);
        for (int r = 0; r < 4; r++) outf("  x%d=0x%llx\n", r, (unsigned long long)ts->__x[r]);
        uint64_t *fp = (uint64_t *)(uintptr_t)ts->__fp;
        for (int k = 0; k < 40 && fp && ((uintptr_t)fp & 7) == 0; k++) {
            sym("bt", fp[1]);
            uint64_t *nx = (uint64_t *)(uintptr_t)fp[0];
            if (nx <= fp) break;
            fp = nx;
        }
    }
    signal(sig, SIG_DFL);
    raise(sig);
}

/* Write code in a shared-cache page (private copy of the page). */
extern void sys_icache_invalidate(void *start, size_t len);
static int poke(uint8_t *f, const void *bytes, size_t n) {
    uint64_t pg = (uint64_t)(uintptr_t)f & ~0x3fffULL;
    size_t len = ((uint64_t)(uintptr_t)f + n > pg + 0x4000) ? 0x8000 : 0x4000;
    int kr = vm_protect(mach_task_self_, pg, len, 0, 0x1 | 0x2 | 0x10 /* R|W|COPY */);
    if (kr) return kr;
    memcpy(f, bytes, n);
    vm_protect(mach_task_self_, pg, len, 0, 0x1 | 0x4 /* R|X */);
    sys_icache_invalidate(f, n);
    return 0;
}

#ifndef LOG_ONLY
/* A request to one of iOS 6's services, written by hand: iOS 10 expects a different answer. */
static int ios6_call(mach_msg_header_t *h, uint32_t size, uint32_t room, uint32_t remote, int id,
                     uint32_t bits) {
    uint32_t rp = mig_get_reply_port();
    h->msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE) | bits;
    h->msgh_size = size;
    h->msgh_remote_port = remote;
    h->msgh_local_port = rp;
    h->msgh_voucher_port = 0;
    h->msgh_id = id;
    int kr = mach_msg(h, MACH_SEND_MSG | MACH_RCV_MSG, size, room, rp, 0, 0);
    if (kr) { mig_dealloc_reply_port(rp); return kr; }
    if (h->msgh_id != id + 100 || (h->msgh_bits & MACH_MSGH_BITS_COMPLEX) || h->msgh_size < 0x24) return -300;
    int ret;
    memcpy(&ret, (uint8_t *)h + 0x20, 4);
    return ret;
}

/* --- IPv6 for carrier connections (calls over LTE need it) ---
 * iOS 10 chooses the id of its IPConfiguration service itself. iOS 6's configd ignores that, returns its own id and
 * publishes the address under it, so the address was never seen. Keep configd's id. It can't remove a service by
 * interface and id either (request 20013), only by id (20008). */
typedef struct { uint8_t bytes[128]; uint32_t len; } service_id;
static __thread service_id g_service;    /* id of the last service this thread added */

static int my_ipconfig_add(uint32_t server, const char *ifname, const void *xml, uint32_t xml_len,
                           uint8_t *sid, uint32_t *sid_len, uint32_t *status) {
    union {
        mach_msg_header_t h;
        uint8_t b[2100];
        struct __attribute__((packed, aligned(4))) {
            mach_msg_header_t h; uint32_t count; uint64_t addr; uint32_t kind, size; NDR_record_t ndr; char name[32]; uint32_t len;
        } q;
    } m;
    memset(&m, 0, sizeof m);
    m.q.count = 1;
    m.q.addr = (uint64_t)(uintptr_t)xml;
    m.q.kind = 0x01000100;               /* out of line, virtual copy */
    m.q.size = m.q.len = xml_len;
    m.q.ndr = NDR_record;
    memcpy(m.q.name, ifname, 32);
    int kr = ios6_call(&m.h, sizeof m.q, sizeof m.b, server, 20007, MACH_MSGH_BITS_COMPLEX);
    uint32_t n = 0, pad;
    g_service.len = 0;
    if (!kr) {
        memcpy(&n, m.b + 0x24, 4);
        pad = (n + 3) & ~3u;
        if (n > 2048 || m.h.msgh_size != 0x2c + pad) kr = -300;
    }
    if (!kr) {
        memcpy(sid, m.b + 0x28, n);
        *sid_len = n;
        memcpy(status, m.b + 0x28 + pad, 4);
        if (!*status && n && n <= sizeof g_service.bytes) { memcpy(g_service.bytes, sid, n); g_service.len = n; }
    }
    outf("--- ipconfig add %.32s -> %d status %u id %.*s\n", ifname, kr, kr ? 0 : *status, kr ? 0 : (int)n, (const char *)sid);
    return kr;
}

static int my_ipconfig_remove(uint32_t server, const char *ifname, const void *sid, uint32_t sid_len, uint32_t *status) {
    union { mach_msg_header_t h; uint8_t b[256]; } m;
    if (sid_len > 128) return -307;
    memset(&m, 0, sizeof m);
    memcpy(m.b + 0x18, &NDR_record, 8);
    memcpy(m.b + 0x20, &sid_len, 4);
    memcpy(m.b + 0x24, sid, sid_len);
    int kr = ios6_call(&m.h, (sid_len + 0x27) & ~3u, sizeof m.b, server, 20008, 0);
    if (!kr) memcpy(status, m.b + 0x24, 4);
    outf("--- ipconfig remove %.32s -> %d status %u\n", ifname, kr, kr ? 0 : *status);
    return kr;
}

extern void *IPConfigurationServiceCreate(void *iface, void *options);
static int g_ipconfig;                   /* both requests are replaced */
static void *my_service_create(void *iface, void *options) {
    void *(*data)(void *, const void *, long) = (void *(*)(void *, const void *, long))dlsym(RTLD_DEFAULT, "CFDataCreate");
    void *(*str)(void *, const char *, uint32_t) =
        (void *(*)(void *, const char *, uint32_t))dlsym(RTLD_DEFAULT, "CFStringCreateWithCString");
    void (*rel)(void *) = (void (*)(void *))dlsym(RTLD_DEFAULT, "CFRelease");
    g_service.len = 0;
    uint8_t *o = (uint8_t *)IPConfigurationServiceCreate(iface, options);
    if (!o || !g_ipconfig || !g_service.len || !data || !str || !rel) {
        outf("--- ipconfig service %p unchanged\n", (void *)o);
        return o;
    }
    char key[200];
    snprintf(key, sizeof key, "Plugin:IPConfigurationService:%.*s", (int)g_service.len, (const char *)g_service.bytes);
    void *d = data(0, g_service.bytes, (long)g_service.len), *k = str(0, key, 0x08000100);
    void **id = (void **)(void *)(o + 0x48), **name = (void **)(void *)(o + 0x50);
    if (d && k) {
        void *old_id = *id, *old_name = *name;
        *id = d; *name = k;
        if (old_id) rel(old_id);
        if (old_name) rel(old_name);
    }
    outf("--- ipconfig service key %s\n", key);
    return o;
}
DYLD_INTERPOSE(my_service_create, IPConfigurationServiceCreate)

/* The calling connection waits until the modem has seen the check for duplicates of its address. iOS 6 makes the
 * lasting address from the same interface id as the link-local one, and the modem never reports that. The temporary
 * address has its own id and is reported, so offer only that one. */
extern void *IPConfigurationServiceCopyInformation(void *service);
static int hardware_id(void *str) {      /* 1: made from the interface id (ff:fe in the middle), 0: not, -1: no address */
    int (*getC)(void *, char *, long, uint32_t) = (int (*)(void *, char *, long, uint32_t))dlsym(RTLD_DEFAULT, "CFStringGetCString");
    char s[64];
    uint8_t a[16];
    if (!str || !getC || !getC(str, s, sizeof s, 0x08000100) || inet_pton(AF_INET6, s, a) != 1) return -1;
    return a[11] == 0xff && a[12] == 0xfe;
}
static void *my_copy_information(void *service) {
    void *(*get)(void *, const void *) = (void *(*)(void *, const void *))dlsym(RTLD_DEFAULT, "CFDictionaryGetValue");
    void *(*copy)(void *, long, void *) = (void *(*)(void *, long, void *))dlsym(RTLD_DEFAULT, "CFDictionaryCreateMutableCopy");
    void (*set)(void *, const void *, const void *) =
        (void (*)(void *, const void *, const void *))dlsym(RTLD_DEFAULT, "CFDictionarySetValue");
    long (*count)(void *) = (long (*)(void *))dlsym(RTLD_DEFAULT, "CFArrayGetCount");
    void *(*at)(void *, long) = (void *(*)(void *, long))dlsym(RTLD_DEFAULT, "CFArrayGetValueAtIndex");
    void *(*array)(void *, const void **, long, const void *) =
        (void *(*)(void *, const void **, long, const void *))dlsym(RTLD_DEFAULT, "CFArrayCreate");
    void (*rel)(void *) = (void (*)(void *))dlsym(RTLD_DEFAULT, "CFRelease");
    const void *calls = dlsym(RTLD_DEFAULT, "kCFTypeArrayCallBacks");
    void **k_ipv6 = (void **)dlsym(RTLD_DEFAULT, "kSCEntNetIPv6"), **k_addr = (void **)dlsym(RTLD_DEFAULT, "kSCPropNetIPv6Addresses"),
         **k_len = (void **)dlsym(RTLD_DEFAULT, "kSCPropNetIPv6PrefixLength");
    void *info = IPConfigurationServiceCopyInformation(service);
    if (!info || !g_ipconfig || !strncmp((const char *)service + 0x10, "pdp_ip0", 32)) return info;
    if (!get || !copy || !set || !count || !at || !array || !rel || !calls || !k_ipv6 || !k_addr || !k_len) return info;
    void *v6 = get(info, *k_ipv6), *addrs = v6 ? get(v6, *k_addr) : 0, *lens = v6 ? get(v6, *k_len) : 0;
    long n = addrs ? count(addrs) : 0, pick = -1;
    for (long i = 0; i < n && pick < 0; i++) if (!hardware_id(at(addrs, i))) pick = i;
    if (n && pick < 0) { rel(info); return 0; }    /* not there yet, another notification follows */
    if (n < 2) return info;
    const void *one = at(addrs, pick);
    void *in = copy(0, 0, v6), *all = copy(0, 0, info), *list = array(0, &one, 1, calls);
    if (in && all && list) {
        set(in, *k_addr, list);
        if (lens && count(lens) == n) {
            one = at(lens, pick);
            void *l = array(0, &one, 1, calls);
            if (l) { set(in, *k_len, l); rel(l); }
        }
        set(all, *k_ipv6, in);
        rel(info);
        info = all;
        all = 0;
    }
    if (in) rel(in);
    if (all) rel(all);
    if (list) rel(list);
    return info;
}
DYLD_INTERPOSE(my_copy_information, IPConfigurationServiceCopyInformation)

/* A connection with only a temporary address isn't reported as ready, so leave that mark out too. */
extern int ioctl(int fd, unsigned long request, ...);
static int my_ioctl(int fd, unsigned long request, ...) {
    va_list ap;
    va_start(ap, request);
    void *arg = va_arg(ap, void *);
    va_end(ap);
    int r = ioctl(fd, request, arg);
    if (!r && (uint32_t)request == 0xc1206949u /* SIOCGIFAFLAG_IN6 */ && g_ipconfig &&
        !strncmp((const char *)arg, "pdp_ip", 6) && strncmp((const char *)arg, "pdp_ip0", 16)) {
        uint32_t f;
        memcpy(&f, (uint8_t *)arg + 16, 4);
        f &= ~0x80u;                     /* IN6_IFF_TEMPORARY */
        memcpy((uint8_t *)arg + 16, &f, 4);
    }
    return r;
}
DYLD_INTERPOSE(my_ioctl, ioctl)

static void redirect(uint8_t *f, void *to, int *ok) {
    uint32_t t[4] = { 0x58000050 /* ldr x16, #8 */, 0xd61f0200 /* br x16 */ };
    uint64_t a = (uint64_t)(uintptr_t)to;
    memcpy(&t[2], &a, 8);
    if (poke(f, t, 16)) *ok = 0;
}
/* The two requests are private functions of the same library in the shared cache. */
static void ipconfig_ios6(void) {
    static const uint8_t add_old[16] = { 0xfc, 0x6f, 0xbb, 0xa9, 0xf8, 0x5f, 0x01, 0xa9, 0xf6, 0x57, 0x02, 0xa9, 0xf4, 0x4f, 0x03, 0xa9 };
    static const uint8_t rem_old[16] = { 0xfc, 0x6f, 0xbc, 0xa9, 0xf6, 0x57, 0x01, 0xa9, 0xf4, 0x4f, 0x02, 0xa9, 0xfd, 0x7b, 0x03, 0xa9 };
    uint8_t *ref = (uint8_t *)dlsym(RTLD_DEFAULT, "IPConfigurationServiceGetNotificationKey");  /* 0x19adde7e0 unslid */
    int ok = ref != 0;
    if (ok) {
        uint8_t *add = ref - 0x19adde7e0ULL + 0x19addd2a0ULL, *rem = ref - 0x19adde7e0ULL + 0x19addd638ULL;
        ok = !memcmp(add, add_old, 16) && !memcmp(rem, rem_old, 16);
        if (ok) { redirect(add, (void *)my_ipconfig_add, &ok); redirect(rem, (void *)my_ipconfig_remove, &ok); }
    }
    g_ipconfig = ok;
    outf("--- ipconfig for iOS 6 -> %d\n", ok);
}

/* --- "don't sleep now" ---
 * The modem service asks for that while it signs in to the network and while a call or a text comes in. In iOS 10 the
 * message for it is "the system is active". In iOS 6 the same number means "the user is active", and that doesn't keep
 * the phone awake. iOS 6 also answers all these requests with fewer values than iOS 10 expects, which then reports an
 * error and forgets the number of its request, so it can't change the request or take it back. */
typedef union {
    mach_msg_header_t h;
    uint8_t b[96];
    struct __attribute__((packed, aligned(4))) {
        mach_msg_header_t h; uint32_t count; uint64_t addr; uint32_t kind, size; NDR_record_t ndr; uint32_t v[2];
    } q;
} power_msg;

static void power_data(power_msg *m, const void *data, uint32_t len) {
    memset(m, 0, sizeof *m);
    m->q.count = 1;
    m->q.addr = (uint64_t)(uintptr_t)data;
    m->q.kind = 0x01000100;              /* out of line, virtual copy */
    m->q.size = len;
    m->q.ndr = NDR_record;
}

static int power_call(power_msg *m, uint32_t size, uint32_t server, int id, uint32_t bits, uint32_t answer, int *status) {
    int kr = ios6_call(&m->h, size, sizeof *m, server, id, bits);
    if (!kr && m->h.msgh_size != answer) kr = -300;
    if (!kr) memcpy(status, m->b + answer - 4, 4);
    return kr;
}

/* The values iOS 6 doesn't have: whether apps may nap, whether to trace the request. 0 is no. */
static int my_power_create(uint32_t server, const void *data, uint32_t len, uint32_t *number, int *nap, int *trace, int *status) {
    power_msg m;
    power_data(&m, data, len);
    m.q.v[0] = len;
    int kr = power_call(&m, 0x38, server, 73007, MACH_MSGH_BITS_COMPLEX, 0x2c, status);
    if (!kr) { memcpy(number, m.b + 0x24, 4); *nap = *trace = 0; }
    return kr;
}

#define CF(type, name, ...) ((type (*)(__VA_ARGS__))dlsym(RTLD_DEFAULT, #name))
static void *cf_string(const char *s) {
    return CF(void *, CFStringCreateWithCString, void *, const char *, uint32_t)(0, s, 0x08000100);
}

/* iOS 6 has a mistake here: it takes the bytes of a changed time limit, a floating-point number, for a whole number of
 * seconds, and the request never ends. So this gives it a floating-point number with the bytes of the whole number. */
static void *power_limit(const void *data, uint32_t len) {
    void (*rel)(void *) = CF(void, CFRelease, void *);
    void *in = CF(void *, CFDataCreate, void *, const void *, long)(0, data, len), *out = 0;
    void *d = in ? CF(void *, CFPropertyListCreateWithData, void *, void *, uint64_t, void *, void *)(0, in, 1, 0, 0) : 0;
    void *key = cf_string("TimeoutSeconds"), *limit = d ? CF(void *, CFDictionaryGetValue, void *, void *)(d, key) : 0;
    double s = 0;
    if (limit && CF(uint8_t, CFNumberGetValue, void *, long, void *)(limit, 13 /* double */, &s) && s > 0) {
        uint64_t whole = (uint64_t)s;
        whole += (double)whole < s;
        void *n = CF(void *, CFNumberCreate, void *, long, const void *)(0, 13, &whole);
        CF(void, CFDictionarySetValue, void *, void *, void *)(d, key, n);
        out = CF(void *, CFPropertyListCreateData, void *, void *, long, uint64_t, void *)(0, d, 200 /* binary */, 0, 0);
        rel(n);
    }
    rel(key);
    if (d) rel(d);
    if (in) rel(in);
    return out;
}

static int my_power_change(uint32_t server, uint32_t number, const void *data, uint32_t len, int *nap, int *more, int *trace, int *status) {
    power_msg m;
    void *changed = power_limit(data, len);
    if (changed) {
        data = CF(void *, CFDataGetBytePtr, void *)(changed);
        len = (uint32_t)CF(long, CFDataGetLength, void *)(changed);
    }
    power_data(&m, data, len);
    m.q.v[0] = number;
    m.q.v[1] = len;
    int kr = power_call(&m, 0x3c, server, 73008, MACH_MSGH_BITS_COMPLEX, 0x28, status);
    if (!kr) *nap = *more = *trace = 0;
    if (changed) CF(void, CFRelease, void *)(changed);
    return kr;
}

static int my_power_count(uint32_t server, uint32_t number, int by, int *count, int *nap, int *more, int *status) {
    power_msg m;
    memset(&m, 0, sizeof m);
    memcpy(m.b + 0x18, &NDR_record, 8);
    memcpy(m.b + 0x20, &number, 4);
    memcpy(m.b + 0x24, &by, 4);          /* 1: one more user, -1: one less */
    int kr = power_call(&m, 0x28, server, 73009, 0, 0x28, status);
    if (!kr) *count = *nap = *more = 0;
    return kr;
}

/* The callers set their own time limit right after this. */
static int my_system_active(const void *name, uint32_t *number, uint32_t *state) {
    if (!name || !number || !state) return (int)0xe00002c2;      /* kIOReturnBadArgument */
    static void *type, *action;
    if (!type) type = cf_string("PreventUserIdleSystemSleep");
    if (!action) action = cf_string("TimeoutActionRelease");
    uint32_t n = 0;
    int r = CF(int, IOPMAssertionCreateWithDescription, void *, const void *, void *, void *, void *, double, void *, uint32_t *)
        (type, name, 0, 0, 0, 60, action, &n);
    if (r) return r;
    if (*number) CF(int, IOPMAssertionRelease, uint32_t)(*number);   /* iOS 10 goes on using an earlier request instead */
    *number = n;
    *state = 0;                          /* awake, not on the way to sleep */
    return 0;
}

/* The first three are private functions in the shared cache, told apart by the number of their message. */
static void power_ios6(void) {
    static const struct { uint64_t at; uint32_t where, what; void *to; } f[] = {
        { 0x1818e9d4c, 0x70, 0x7283a5e9 /* movk w9, #0x1d2f */, (void *)my_power_create },
        { 0x1818e9ee4, 0x70, 0x7283a609 /* movk w9, #0x1d30 */, (void *)my_power_change },
        { 0x1818ea07c, 0x58, 0x7283a629 /* movk w9, #0x1d31 */, (void *)my_power_count },
    };
    uint8_t *ref = (uint8_t *)dlsym(RTLD_DEFAULT, "IOPMAssertionDeclareSystemActivity");    /* 0x1819331c0 unslid */
    int ok = ref != 0;
    for (int i = 0; i < 3; i++) ok = ok && !memcmp(ref - 0x1819331c0ULL + f[i].at + f[i].where, &f[i].what, 4);
    for (int i = 0; i < 3 && ok; i++) redirect(ref - 0x1819331c0ULL + f[i].at, f[i].to, &ok);
    if (ok) redirect(ref, (void *)my_system_active, &ok);
    outf("--- power requests for iOS 6 -> %d\n", ok);
}

extern const void *_dyld_get_image_header(uint32_t image_index);

static void patch_main(uint64_t offset, const char *name,
                       const uint8_t *old, const uint8_t *new_, size_t n) {
    uint8_t *f = (uint8_t *)(uintptr_t)_dyld_get_image_header(0) + offset;
    if (memcmp(f, old, n)) {
        outf("GATE %s: original bytes mismatch\n", name);
        return;
    }
    outf("GATE %s: poke -> %d\n", name, poke(f, new_, n));
}

/* iOS 6 has no identityservicesd. IDS (calls on other devices, watch, nearby devices) asks for it again right after
 * each failure, for ever, and callers wait 120 s for it. This is IDS's own switch for a system without it. */
static signed char no_ids(void *self, void *sel) { (void)self; (void)sel; return 1; }
static void ids_off(void) {
    void *(*cls)(const char *) = (void *(*)(const char *))dlsym(RTLD_DEFAULT, "objc_getClass");
    void *(*sel)(const char *) = (void *(*)(const char *))dlsym(RTLD_DEFAULT, "sel_registerName");
    void *(*method)(void *, void *) = (void *(*)(void *, void *))dlsym(RTLD_DEFAULT, "class_getInstanceMethod");
    void *(*set)(void *, void *) = (void *(*)(void *, void *))dlsym(RTLD_DEFAULT, "method_setImplementation");
    void *c = cls && sel && method && set ? cls("IMLockdownManager") : 0;
    void *m = c ? method(c, sel("isNonUIInstall")) : 0;
    if (m) set(m, (void *)no_ids);
    outf("--- ids off -> %d\n", m != 0);
}

/* iOS 10's audio sessions don't work with iOS 6's mediaserverd. AudioToolbox then checks ten times a second whether the
 * server is back, for ever. Nothing here needs a session, SpringBoard sets up the sound of calls. */
static void no_audio_session(void) {
    static const uint8_t old[8] = { 0xf6, 0x57, 0xbd, 0xa9, 0xf4, 0x4f, 0x01, 0xa9 }, ret[4] = { 0xc0, 0x03, 0x5f, 0xd6 };
    uint8_t *ref = (uint8_t *)dlsym(RTLD_DEFAULT, "AudioServicesStartSystemSound");  /* 0x18468370c unslid */
    uint8_t *f = ref ? ref - 0x18468370cULL + 0x18465793cULL : 0;
    outf("--- no audio session -> %d\n", f && !memcmp(f, old, 8) ? poke(f, ret, 4) : -1);
}

static void radio_stability(void) {
    static const uint8_t bt1_old[] = { 0x00, 0xf1, 0x44, 0xf9 };
    static const uint8_t bt2_old[] = { 0x20, 0xf3, 0x44, 0xf9 };
    static const uint8_t bt_new[] = { 0xe0, 0x03, 0x1f, 0xaa };
    static const uint8_t rat_old[] = { 0x42, 0x40, 0x36, 0x91 };
    static const uint8_t rat_new[] = { 0x42, 0x40, 0x34, 0x91 };
    static const uint8_t wd_old[] = { 0xfd, 0x7b, 0xbf, 0xa9 };
    static const uint8_t wd_new[] = { 0xc0, 0x03, 0x5f, 0xd6 };
    patch_main(0x5c1ebc, "bluetooth-1", bt1_old, bt_new, 4);
    patch_main(0x5c3c60, "bluetooth-2", bt2_old, bt_new, 4);
    patch_main(0x5c3c88, "bluetooth-3", bt2_old, bt_new, 4);
    patch_main(0x7de478, "rat-1", rat_old, rat_new, 4);
    patch_main(0x7e261c, "rat-2", rat_old, rat_new, 4);
    patch_main(0x26750c, "watchdog", wd_old, wd_new, 4);
}
#endif

/* Interposing misses calls made inside the shared cache (ABM, ctu loggers). Redirect _os_log_impl itself:
 * "ldr x16, #8; br x16; .quad my_os_log_impl" over its entry. */
static void hook_os_log_impl(void) {
    void *h = dlopen("/usr/lib/system/libsystem_trace.dylib", RTLD_NOW | RTLD_NOLOAD);
    uint8_t *f = h ? (uint8_t *)dlsym(h, "_os_log_impl") : 0;
    uint32_t tramp[4] = { 0x58000050 /* ldr x16, #8 */, 0xd61f0200 /* br x16 */ };
    uint64_t tgt = (uint64_t)(uintptr_t)&my_os_log_impl;
    memcpy(&tramp[2], &tgt, 8);
    outf("--- os_log hook: %p -> %d\n", f, f ? poke(f, tramp, 16) : -1);
}

/* Until the boot maps a cache patched by tools/patch_dsc64_xpc6.py: same libxpc wire-version fix in memory. */
static void xpc_accept_v3(void) {
    void *h = dlopen("/usr/lib/system/libxpc.dylib", RTLD_NOW | RTLD_NOLOAD);
    uint8_t *ref = h ? (uint8_t *)dlsym(h, "xpc_dictionary_set_date") : 0;  /* 0x18075200c unslid */
    if (!ref) return;
    uint8_t *f = ref - 0x18075200cULL + 0x1807469b4ULL;
    static const uint8_t old[4] = { 0x80, 0x09, 0x45, 0x7a }, new_[4] = { 0x80, 0x01, 0x4c, 0x7a };
    if (memcmp(f, old, 4)) return;
    outf("--- xpc wire v3: poke -> %d\n", poke(f, new_, 4));
}

__attribute__((constructor)) static void cc10_init(void) {
    const char *lp = getenv("SKEUSE_SHIM_LOG");
    g_all = lp != 0;
    g_fd = log_open(lp ? lp : LOG_PATH);
    outf("--- cc10 start pid=%d\n", getpid());
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = crash;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    int sigs[] = { SIGSEGV, SIGBUS, SIGABRT, SIGILL, SIGTRAP, SIGFPE };
    for (unsigned i = 0; i < sizeof sigs / sizeof sigs[0]; i++) sigaction(sigs[i], &sa, 0);
    hook_os_log_impl();
    xpc_accept_v3();
#ifndef LOG_ONLY
    list_init();
    ids_off();
    radio_stability();
    no_callkit();
    no_audio_session();
    ipconfig_ios6();
    power_ios6();
#endif
}
