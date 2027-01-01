/*
 * Skeuse - iOS 6.1.4 on iPhone SE (1st gen, A9).
 * Copyright (C) 2026  KiwiOnGit
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
/* h264sw_videodecoder.c: software H.264 VideoToolbox decoder (ffmpeg libavcodec) for iPhone SE under iOS 6.1.4.
 * Replaces /System/Library/VideoDecoders/H264H2.videodecoder, whose stock iPhone 5 AppleVXD390 hardware path cannot open here.
 * Decodes to 420v CVPixelBuffers from the session pool. B-frames are reordered by libavcodec (no LOW_DELAY: it
 * discarded every out-of-order B-frame, so YouTube/TikTok lost ~1 frame in 7 and stuttered). Each picture is emitted
 * with the frameRef of the sample it came from (packet pts = our sequence number); pictures still in the reorder
 * buffer are emitted asynchronously on later calls (kVTDecodeInfo_Asynchronous) or by FinishDelayedFrames.
 *
 * Changed for retrora1n on 2026-12-30 and 31: videos come from strangers, so lengths inside a sample are checked, a picture
 * may not be larger than 4096x2304, the samples kept since the last key frame stay below 24 MB, and pictures that aren't 8 bit
 * 4:2:0 are refused. Nothing is written to the log unless something is missing or the debug file is there. After a jump in a
 * video the pictures go on at once, also if it has long or open groups, and only a few are decoded again for it. And it decodes
 * two older kinds of video as well: MPEG-4 (part 2), which this iPhone has no chip for, and H.263, which had an old decoder of
 * its own (VCH263.videodecoder). */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <fcntl.h>
#include <unistd.h>
#include <dlfcn.h>
#include <pthread.h>
#include <mach/mach_time.h>
#include <libavcodec/avcodec.h>
#include <libavutil/log.h>

typedef const void *CF;
typedef int32_t OSStatus;
typedef struct { int32_t width, height; } Dims;

#define F(ret, name, args) static ret (*p_##name) args
F(void *, CMBaseObjectGetDerivedStorage, (void *));
F(OSStatus, CMDerivedObjectCreate, (CF, const void *, uint32_t, void **));
F(CF, CMFormatDescriptionGetExtension, (CF, CF));
F(Dims, CMVideoFormatDescriptionGetDimensions, (CF));
F(CF, CMSampleBufferGetDataBuffer, (CF));
F(size_t, CMBlockBufferGetDataLength, (CF));
F(OSStatus, CMBlockBufferCopyDataBytes, (CF, size_t, size_t, void *));
F(CF, CMGetAttachment, (CF, CF, uint32_t *));
F(CF, CFDictionaryGetValue, (CF, CF));
F(void *, CFDictionaryCreateMutable, (CF, long, const void *, const void *));
F(void, CFDictionarySetValue, (void *, CF, CF));
F(CF, CFNumberCreate, (CF, long, const void *));
F(CF, CFStringCreateWithCString, (CF, const char *, uint32_t));
F(const uint8_t *, CFDataGetBytePtr, (CF));
F(long, CFDataGetLength, (CF));
F(unsigned long, CFGetTypeID, (CF));
F(unsigned long, CFDataGetTypeID, (void));
F(void, CFRelease, (CF));
F(CF, CFCopyDescription, (CF));
F(int, CFStringGetCString, (CF, char *, long, uint32_t));
F(OSStatus, CVPixelBufferPoolCreatePixelBuffer, (CF, CF, void **));
F(OSStatus, CVPixelBufferLockBaseAddress, (CF, unsigned long));
F(OSStatus, CVPixelBufferUnlockBaseAddress, (CF, unsigned long));
F(void *, CVPixelBufferGetBaseAddressOfPlane, (CF, size_t));
F(size_t, CVPixelBufferGetBytesPerRowOfPlane, (CF, size_t));
F(size_t, CVPixelBufferGetHeightOfPlane, (CF, size_t));
F(size_t, CVPixelBufferGetWidthOfPlane, (CF, size_t));
F(void, CVBufferRelease, (CF));
F(uint32_t, VTVideoDecoderGetClassID, (void));
F(OSStatus, VTRegisterVideoDecoder, (uint32_t, OSStatus (*)(uint32_t, CF, void **)));
F(OSStatus, VTDecoderSessionSetPixelBufferAttributes, (void *, CF));
F(CF, VTDecoderSessionGetPixelBufferPool, (void *));
F(OSStatus, VTDecoderSessionEmitDecodedFrame, (void *, void *, OSStatus, uint32_t, CF));
static CF *p_kCFAllocatorDefault, *p_kCFTypeDictionaryKeyCallBacks, *p_kCFTypeDictionaryValueCallBacks;
static CF *p_kAtoms, *p_kCVPixelBufferPixelFormatTypeKey, *p_kCVPixelBufferWidthKey, *p_kCVPixelBufferHeightKey, *p_kCVPixelBufferIOSurfacePropertiesKey,
          *p_kCMSampleBufferAttachmentKey_ResetDecoderBeforeDecoding;

static void dlog(const char *fmt, ...) {
    char b[200]; va_list ap; va_start(ap, fmt); int n = vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    if (n <= 0) return;
    if (n >= (int)sizeof b) n = sizeof b - 1;
    int fd = open("/private/var/tmp/skeuse_h264dec.log", O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_NONBLOCK, 0644);
    if (fd >= 0) { write(fd, b, n); close(fd); }
}

#define LS(h, n) do { p_##n = dlsym(h, #n); if (!p_##n) { dlog("missing %s\n", #n); return -1; } } while (0)
static int resolve(void) {
    static int done;
    if (done) return 0;
    void *cf = dlopen("/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation", RTLD_LAZY);
    void *cm = dlopen("/System/Library/Frameworks/CoreMedia.framework/CoreMedia", RTLD_LAZY);
    void *cv = dlopen("/System/Library/Frameworks/CoreVideo.framework/CoreVideo", RTLD_LAZY);
    void *vt = dlopen("/System/Library/Frameworks/VideoToolbox.framework/VideoToolbox", RTLD_LAZY);
    if (!cf || !cm || !cv || !vt) return -1;
    LS(cf, kCFAllocatorDefault); LS(cf, kCFTypeDictionaryKeyCallBacks); LS(cf, kCFTypeDictionaryValueCallBacks);
    LS(cf, CFDictionaryGetValue); LS(cf, CFDictionaryCreateMutable); LS(cf, CFDictionarySetValue); LS(cf, CFNumberCreate);
    LS(cf, CFStringCreateWithCString); LS(cf, CFDataGetBytePtr); LS(cf, CFDataGetLength); LS(cf, CFGetTypeID);
    LS(cf, CFDataGetTypeID); LS(cf, CFRelease); LS(cf, CFCopyDescription); LS(cf, CFStringGetCString);
    LS(cm, CMBaseObjectGetDerivedStorage); LS(cm, CMDerivedObjectCreate); LS(cm, CMFormatDescriptionGetExtension);
    LS(cm, CMVideoFormatDescriptionGetDimensions); LS(cm, CMSampleBufferGetDataBuffer); LS(cm, CMBlockBufferGetDataLength);
    LS(cm, CMBlockBufferCopyDataBytes); LS(cm, CMGetAttachment); LS(cm, kCMSampleBufferAttachmentKey_ResetDecoderBeforeDecoding);
    p_kAtoms = dlsym(cm, "kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms");
    LS(cv, CVPixelBufferPoolCreatePixelBuffer); LS(cv, CVPixelBufferLockBaseAddress); LS(cv, CVPixelBufferUnlockBaseAddress);
    LS(cv, CVPixelBufferGetBaseAddressOfPlane); LS(cv, CVPixelBufferGetBytesPerRowOfPlane); LS(cv, CVPixelBufferGetHeightOfPlane);
    LS(cv, CVPixelBufferGetWidthOfPlane); LS(cv, CVBufferRelease);
    LS(cv, kCVPixelBufferPixelFormatTypeKey); LS(cv, kCVPixelBufferWidthKey); LS(cv, kCVPixelBufferHeightKey);
    LS(cv, kCVPixelBufferIOSurfacePropertiesKey);
    LS(vt, VTVideoDecoderGetClassID); LS(vt, VTRegisterVideoDecoder); LS(vt, VTDecoderSessionSetPixelBufferAttributes);
    LS(vt, VTDecoderSessionGetPixelBufferPool); LS(vt, VTDecoderSessionEmitDecodedFrame);
    if (!p_kAtoms) return -1;
    done = 1;
    return 0;
}

#define NPEND 32
#define GOPMAX 1000                                    /* x264 makes groups of 250 pictures, websites longer ones */
#define GOPBYTES (24 << 20)
#define GOPPIXELS (300ll * 1920 * 1088)                /* iOS 6 waits 9 seconds at most while they're decoded again */
#define MAXPIXELS (4096 * 2304)
#define SEQ_REFEED (-2)                                /* decoded again, already shown */
#define NONE (-3)
#define H264 0x61766331                                /* 'avc1' */
#define MPEG4 0x6d703476                               /* 'mp4v' */
#define H263 0x68323633                                /* 'h263' */
static unsigned g_calls, g_emitted, g_dropped, g_flagged, g_nooutput; static uint32_t g_flags_or; static uint64_t g_busy, g_maxbusy;
typedef struct { void *frameRef; int64_t seq; int used; } Pend;
typedef struct { uint32_t type; void *session; AVCodecContext *ctx; AVFrame *frm; AVPacket *pkt; int w, h;
                 Pend pend[NPEND]; int64_t next_seq; pthread_mutex_t mu; int mu_ok;
                 int nal_len;                                  /* avcC NAL length size (1..4) */
                 uint8_t *gop[GOPMAX]; int gop_len[GOPMAX]; int64_t gop_seq[GOPMAX]; int ngop, gop_bytes, gop_ok;   /* packets since the group began */
                 int refeed;                                   /* the reference pictures are gone: replay the group first */
                 int came;                                     /* a picture has come out in its turn: those that follow are complete */
                 int early;                                    /* some were taken out before their turn, and none has come in its turn since */
                 int64_t idr;                                  /* an IDR picture that is still inside: the times behind it begin anew */
                 int fields; } Dec;                            /* interlaced: a sample may be half a picture */

static int g_dbg = -1;
static double nowms(void) { mach_timebase_info_data_t tb; mach_timebase_info(&tb); return (double)mach_absolute_time() * tb.numer / tb.denom / 1e6; }
#define DBG(...) do { if (g_dbg > 0) dlog(__VA_ARGS__); } while (0)
static void lock(Dec *d) { if (d->mu_ok) pthread_mutex_lock(&d->mu); }
static void unlock(Dec *d) { if (d->mu_ok) pthread_mutex_unlock(&d->mu); }

/* Emit (and forget) the pending frameRef for sequence number seq. pb may be NULL (error / dropped). */
static int emit_seq(Dec *d, int64_t seq, OSStatus err, void *pb) {
    for (int i = 0; i < NPEND; i++) if (d->pend[i].used && d->pend[i].seq == seq) {
        void *ref = d->pend[i].frameRef; d->pend[i].used = 0;
        if (err) g_dropped++; else g_emitted++;
        DBG("%.1f emit seq %lld err %d\n", nowms(), (long long)seq, (int)err);
        p_VTDecoderSessionEmitDecodedFrame(d->session, ref, err, err ? 2 /* FrameDropped */ : 0, err == 0 ? pb : NULL);
        return 1;
    }
    return 0;
}
static int64_t oldest_pending(Dec *d) {
    int64_t m = -1;
    for (int i = 0; i < NPEND; i++) if (d->pend[i].used && (m < 0 || d->pend[i].seq < m)) m = d->pend[i].seq;
    return m;
}
static int npending(Dec *d) { int n = 0; for (int i = 0; i < NPEND; i++) n += d->pend[i].used; return n; }

/* Copy one decoded picture into a pool buffer and emit it for the frameRef of its own packet. */
static void output_frame(Dec *d, AVFrame *f) {
    int64_t seq = f->pts;
    if (seq == SEQ_REFEED) return;
    if (seq == AV_NOPTS_VALUE || seq < 0) seq = oldest_pending(d);
    void *pb = NULL; OSStatus err = -12909;
    int plain = f->format == AV_PIX_FMT_YUV420P || f->format == AV_PIX_FMT_YUVJ420P;
    CF pool = p_VTDecoderSessionGetPixelBufferPool(d->session);
    if (plain && pool && p_CVPixelBufferPoolCreatePixelBuffer(*p_kCFAllocatorDefault, pool, &pb) == 0 &&
        p_CVPixelBufferLockBaseAddress(pb, 0) == 0) {
        size_t pw = p_CVPixelBufferGetWidthOfPlane(pb, 0), ph = p_CVPixelBufferGetHeightOfPlane(pb, 0);
        size_t sy = p_CVPixelBufferGetBytesPerRowOfPlane(pb, 0), sc = p_CVPixelBufferGetBytesPerRowOfPlane(pb, 1);
        uint8_t *Y = p_CVPixelBufferGetBaseAddressOfPlane(pb, 0), *C = p_CVPixelBufferGetBaseAddressOfPlane(pb, 1);
        size_t w = pw < (size_t)f->width ? pw : (size_t)f->width, h = ph < (size_t)f->height ? ph : (size_t)f->height;
        for (size_t y = 0; y < h; y++) memcpy(Y + y * sy, f->data[0] + y * f->linesize[0], w);
        for (size_t y = 0; y < h / 2; y++) {
            uint8_t *dst = C + y * sc; const uint8_t *u = f->data[1] + y * f->linesize[1], *v = f->data[2] + y * f->linesize[2];
            for (size_t x = 0; x < w / 2; x++) { dst[2 * x] = u[x]; dst[2 * x + 1] = v[x]; }
        }
        p_CVPixelBufferUnlockBaseAddress(pb, 0);
        err = 0;
    }
    if (!emit_seq(d, seq, err, pb)) dlog("no pending frameRef for seq %lld\n", (long long)seq);
    if (pb) p_CVBufferRelease(pb);
}

/* The next byte of a message without the 3 that H.264 puts in after two zeros, or -1 at the end. */
static int message_byte(const uint8_t *p, int n, int *i, int *zeros) {
    if (*i < n && *zeros >= 2 && p[*i] == 3) { ++*i; *zeros = 0; }
    if (*i >= n) return -1;
    *zeros = p[*i] ? 0 : *zeros + 1;
    return p[(*i)++];
}
/* An SEI message "recovery point" with recovery_frame_cnt 0: from this picture on, everything that is shown later can be
   decoded. Videos with open groups have it instead of an IDR picture. */
static int has_recovery(const uint8_t *p, int n) {
    for (int i = 0, zeros = 0;;) {
        int type = 0, size = 0, v;
        do { if ((v = message_byte(p, n, &i, &zeros)) < 0) return 0; type += v; } while (v == 0xff);
        do { if ((v = message_byte(p, n, &i, &zeros)) < 0) return 0; size += v; } while (v == 0xff);
        if (type == 6) return size && (v = message_byte(p, n, &i, &zeros)) >= 0 && v & 0x80;
        while (size--) if (message_byte(p, n, &i, &zeros) < 0) return 0;
    }
}
static unsigned bits(const uint8_t *b, int at, int n) {
    unsigned v = 0; for (; n--; at++) v = v << 1 | (b[at >> 3] >> (7 - (at & 7)) & 1);
    return v;
}

enum { IN_GROUP, OPEN_GROUP, IDR };
/* Whether a group of pictures begins with this sample, and which kind. */
static int group_start(Dec *d, const uint8_t *b, int n) {
    int L = d->nal_len, i = 0, open = 0;
    if (d->type == H263) {                             /* start code 22 bits, time 8, then the type: size at 35, 7 = a longer one */
        if (n < 8 || bits(b, 0, 22) != 0x20) return IN_GROUP;
        return bits(b, 35, 3) != 7 ? bits(b, 38, 1) ? IN_GROUP : IDR : bits(b, bits(b, 38, 3) ? 59 : 41, 3) ? IN_GROUP : IDR;
    }
    if (d->type == MPEG4) {                            /* the first picture in it, complete by itself */
        while (i + 4 < n && !(b[i] == 0 && b[i + 1] == 0 && b[i + 2] == 1 && b[i + 3] == 0xb6)) i++;
        return i + 4 < n && b[i + 4] >> 6 == 0 ? OPEN_GROUP : IN_GROUP;
    }
    while (i + L <= n) {
        uint32_t sz = 0; for (int k = 0; k < L; k++) sz = (sz << 8) | b[i + k];
        i += L; if (i >= n) break;
        if ((b[i] & 0x1f) == 5) return IDR;
        int left = sz > (uint32_t)(n - i) ? n - i : (int)sz;
        if ((b[i] & 0x1f) == 6 && has_recovery(b + i + 1, left - 1)) open = 1;
        if (sz > (uint32_t)(n - i)) break;
        i += (int)sz;
    }
    return open ? OPEN_GROUP : IN_GROUP;
}
static void gop_clear(Dec *d) { for (int i = 0; i < d->ngop; i++) av_free(d->gop[i]); d->ngop = d->gop_bytes = 0; }
static void gop_add(Dec *d, const uint8_t *b, int n, int start, int64_t seq) {
    if (start) { gop_clear(d); d->gop_ok = 1; }
    if (!d->gop_ok) return;
    int64_t said = (int64_t)d->w * d->h, real = (int64_t)d->ctx->width * d->ctx->height;
    if (d->ngop >= GOPMAX || n > GOPBYTES - d->gop_bytes || (d->ngop + 1) * (real > said ? real : said) > GOPPIXELS) { gop_clear(d); d->gop_ok = 0; return; }   /* too long: give up until the next group */
    uint8_t *c = av_malloc(n + AV_INPUT_BUFFER_PADDING_SIZE); if (!c) { gop_clear(d); d->gop_ok = 0; return; }
    memcpy(c, b, n); memset(c + n, 0, AV_INPUT_BUFFER_PADDING_SIZE);
    d->gop[d->ngop] = c; d->gop_len[d->ngop] = n; d->gop_seq[d->ngop] = seq; d->ngop++; d->gop_bytes += n;
}

static void drain_output(Dec *d);
/* After avcodec_flush_buffers the reference pictures are gone; replay this GOP to rebuild them, silently unless one is still waited for. */
static void gop_refeed(Dec *d) {
    for (int i = 0; i < d->ngop; i++) {
        int64_t seq = SEQ_REFEED;
        for (int k = 0; k < NPEND; k++) if (d->pend[k].used && d->pend[k].seq == d->gop_seq[i]) seq = d->gop_seq[i];
        av_packet_unref(d->pkt);
        d->pkt->data = d->gop[i]; d->pkt->size = d->gop_len[i]; d->pkt->pts = seq; d->pkt->dts = seq;
        int r = avcodec_send_packet(d->ctx, d->pkt);
        if (r == AVERROR(EAGAIN)) { drain_output(d); r = avcodec_send_packet(d->ctx, d->pkt); }
        d->pkt->data = NULL; d->pkt->size = 0;
        drain_output(d);
    }
    DBG("%.1f refed %d packets\n", nowms(), d->ngop);
}

static int receive(Dec *d) {
    int n = 0;
    for (; avcodec_receive_frame(d->ctx, d->frm) >= 0; n++) {
        if (d->frm->pts == d->idr) d->idr = NONE;
        if (d->frm->interlaced_frame) d->fields = 1;
        output_frame(d, d->frm); av_frame_unref(d->frm);
    }
    return n;
}
static void drain_output(Dec *d) { if (receive(d)) { d->came = 1; d->early = 0; } }
static void forget(Dec *d) { avcodec_flush_buffers(d->ctx); d->came = d->early = 0; d->idr = NONE; }
/* H.264: a packet with nothing but a remark in it makes libavcodec give the next picture though its turn hasn't come, and forget
   nothing. By itself it keeps those that need pictures from before a jump. Behind the first complete one all are complete, but
   then it isn't sure about them and has to be told. */
static void take_out(Dec *d) {
    int complete = d->came;
    for (int i = 0; i < NPEND; i++) {
        av_packet_unref(d->pkt);
        if (complete) d->ctx->flags |= AV_CODEC_FLAG_OUTPUT_CORRUPT;
        if (!av_packet_new_side_data(d->pkt, AV_PKT_DATA_MPEGTS_STREAM_ID, 1) || avcodec_send_packet(d->ctx, d->pkt) < 0) break;
        if (receive(d)) complete = 1; else if (complete) break;
    }
    d->ctx->flags &= ~AV_CODEC_FLAG_OUTPUT_CORRUPT;
    av_packet_unref(d->pkt);
}

static void dec_finalize(void *o) {
    Dec *d = p_CMBaseObjectGetDerivedStorage(o);
    if (d->frm) av_frame_free(&d->frm);
    if (d->pkt) av_packet_free(&d->pkt);
    if (d->ctx) avcodec_free_context(&d->ctx);
    gop_clear(d);
    if (d->mu_ok) { pthread_mutex_destroy(&d->mu); d->mu_ok = 0; }
}
/* Everything that is still inside comes out now, and the next sample may go on from here. Only where that wouldn't work the decoder
   begins anew, and the group is replayed: for the older kinds, for half pictures, and near the beginning of a group. */
static void finish(Dec *d) {
    int go_on = d->type == H264 && d->came && d->idr == NONE && !d->fields;
    if (d->ctx && d->type == H264) take_out(d);
    else if (d->ctx && avcodec_send_packet(d->ctx, NULL) >= 0) receive(d);
    /* if the times began anew without an IDR picture, libavcodec has thrown away what came since: decode the group again */
    if (go_on && d->early && d->gop_ok && npending(d)) { forget(d); gop_refeed(d); take_out(d); go_on = d->came; }
    while (npending(d)) emit_seq(d, oldest_pending(d), -12909, NULL);
    if (go_on) d->early = 1; else if (d->ctx) { forget(d); d->refeed = 1; }
}

static CF dec_debug(void *o) { (void)o; return NULL; }
static OSStatus dec_copy_prop(void *o, CF k, CF a, void *out) { (void)o; (void)k; (void)a; (void)out; return -12784; }
static void desc(CF x, char *b, long n) {
    b[0] = 0; if (!x) { snprintf(b, n, "(null)"); return; }
    CF dsc = p_CFCopyDescription(x); if (dsc) { p_CFStringGetCString(dsc, b, n, 0x08000100); p_CFRelease(dsc); }
}
static OSStatus dec_set_prop(void *o, CF k, CF v) {
    (void)o;
    if (access("/private/var/tmp/skeuse_h264dec_debug", F_OK) == 0) { char a[64], b[120]; desc(k, a, sizeof a); desc(v, b, sizeof b); dlog("set_prop %s = %s\n", a, b); }
    return 0;
}

/* What the decoder has to know is inside the esds atom: a stream (3) has a decoder (4), and that has its data (5).
   Returns where that is, or -1 if it isn't MPEG-4 video. */
static long esds_data(const uint8_t *p, long n, long *size) {
    long i = n > 4 && p[0] == 0 ? 4 : 0;               /* version and flags */
    int video = 0;
    while (i + 2 <= n) {
        int tag = p[i++], k = 0; long len = 0;
        do { if (i >= n) return -1; len = len << 7 | (p[i] & 0x7f); } while ((p[i++] & 0x80) && ++k < 4);
        if (tag == 3) {
            if (i + 3 > n) return -1;
            int flags = p[i + 2]; i += 3;
            if (flags & 0x80) i += 2;
            if (flags & 0x40) { if (i >= n) return -1; i += 1 + p[i]; }
            if (flags & 0x20) i += 2;
        } else if (tag == 4) {
            if (i + 13 > n || p[i] != 0x20) return -1; /* another kind of video */
            video = 1; i += 13;
        } else if (tag == 5 && video) { *size = len > n - i ? n - i : len; return i; }
        else i += len;
    }
    *size = 0;
    return video ? 0 : -1;                             /* then the samples have it */
}

static OSStatus dec_start(void *o, void *session, CF fd) {
    Dec *d = p_CMBaseObjectGetDerivedStorage(o);
    d->session = session;
    Dims dm = p_CMVideoFormatDescriptionGetDimensions(fd);
    d->w = dm.width; d->h = dm.height;
    const uint8_t *info = NULL; long n = 0;
    if (d->type != H263) {
        CF key = p_CFStringCreateWithCString(*p_kCFAllocatorDefault, d->type == MPEG4 ? "esds" : "avcC", 0x08000100);
        CF atoms = p_CMFormatDescriptionGetExtension(fd, *p_kAtoms);
        CF atom = atoms ? p_CFDictionaryGetValue(atoms, key) : NULL;
        p_CFRelease(key);
        if (!atom || p_CFGetTypeID(atom) != p_CFDataGetTypeID()) { dlog("no information about the video\n"); return -12911; }
        info = p_CFDataGetBytePtr(atom); n = p_CFDataGetLength(atom);
        if (d->type == MPEG4) { long at = esds_data(info, n, &n); if (at < 0) return -12911; info += at; }
    }
    const AVCodec *c = avcodec_find_decoder(d->type == H263 ? AV_CODEC_ID_H263 : d->type == MPEG4 ? AV_CODEC_ID_MPEG4 : AV_CODEC_ID_H264);
    if (!c || !(d->ctx = avcodec_alloc_context3(c))) return -12911;
    if (n > 0) {
        d->ctx->extradata = av_mallocz(n + AV_INPUT_BUFFER_PADDING_SIZE);
        if (!d->ctx->extradata) return -12911;
        memcpy(d->ctx->extradata, info, n);
        d->ctx->extradata_size = (int)n;
    }
    if (d->type != H264) { d->ctx->width = d->w; d->ctx->height = d->h; }
    d->nal_len = d->type == H264 && n > 4 ? (info[4] & 3) + 1 : 4;
    d->ctx->max_pixels = MAXPIXELS;
    d->idr = NONE; d->gop_ok = 1;
    d->ctx->thread_count = 2;                       /* A9: 2 cores, NEON build */
    d->ctx->thread_type = FF_THREAD_SLICE;          /* frame threads hold an extra frame; some players wait for output */
    pthread_mutexattr_t ma; pthread_mutexattr_init(&ma); pthread_mutexattr_settype(&ma, PTHREAD_MUTEX_RECURSIVE);
    d->mu_ok = pthread_mutex_init(&d->mu, &ma) == 0;
    int r = avcodec_open2(d->ctx, c, NULL);
    d->frm = av_frame_alloc(); d->pkt = av_packet_alloc();
    if (r < 0 || !d->frm || !d->pkt) { dlog("open %d\n", r); return -12911; }
    int32_t v;
    void *at = p_CFDictionaryCreateMutable(*p_kCFAllocatorDefault, 0, p_kCFTypeDictionaryKeyCallBacks, p_kCFTypeDictionaryValueCallBacks);
    void *io = p_CFDictionaryCreateMutable(*p_kCFAllocatorDefault, 0, p_kCFTypeDictionaryKeyCallBacks, p_kCFTypeDictionaryValueCallBacks);
    CF nw, nh, nf;
    v = d->w; nw = p_CFNumberCreate(*p_kCFAllocatorDefault, 3, &v);
    v = d->h; nh = p_CFNumberCreate(*p_kCFAllocatorDefault, 3, &v);
    v = 0x34323076; nf = p_CFNumberCreate(*p_kCFAllocatorDefault, 3, &v);   /* '420v' */
    p_CFDictionarySetValue(at, *p_kCVPixelBufferWidthKey, nw); p_CFDictionarySetValue(at, *p_kCVPixelBufferHeightKey, nh);
    p_CFDictionarySetValue(at, *p_kCVPixelBufferPixelFormatTypeKey, nf); p_CFDictionarySetValue(at, *p_kCVPixelBufferIOSurfacePropertiesKey, io);
    OSStatus s = p_VTDecoderSessionSetPixelBufferAttributes(session, at);
    p_CFRelease(nw); p_CFRelease(nh); p_CFRelease(nf); p_CFRelease(io); p_CFRelease(at);
    if (s) dlog("attributes %dx%d: %d\n", d->w, d->h, (int)s);
    return s;
}

static OSStatus dec_decode(void *o, void *frameRef, CF sbuf, uint32_t flags, uint32_t *infoOut) {
    Dec *d = p_CMBaseObjectGetDerivedStorage(o);
    uint64_t t0 = mach_absolute_time();
    if (g_dbg < 0) g_dbg = access("/private/var/tmp/skeuse_h264dec_debug", F_OK) == 0;
    g_calls++; g_flags_or |= flags; if (flags) g_flagged++; if (flags & 2) g_nooutput++;
    if (g_calls % 150 == 0 && access("/private/var/tmp/skeuse_h264dec_debug", F_OK) == 0) {
        mach_timebase_info_data_t tb; mach_timebase_info(&tb);
        dlog("decode calls %u emitted %u dropped %u DoNotOutput %u  avg %.1f ms max %.1f ms per call\n", g_calls, g_emitted, g_dropped, g_nooutput,
             (double)g_busy * tb.numer / tb.denom / 1e6 / 150, (double)g_maxbusy * tb.numer / tb.denom / 1e6);
        g_busy = g_maxbusy = 0;
    }
    if (infoOut) *infoOut = 0;
    lock(d);
    /* iOS 6 marks the first sample after a jump: nothing from before counts any more */
    if (p_CMGetAttachment(sbuf, *p_kCMSampleBufferAttachmentKey_ResetDecoderBeforeDecoding, NULL)) { finish(d); forget(d); gop_clear(d); d->refeed = 0; d->gop_ok = 1; }
    int64_t seq = d->next_seq++;
    int empty = !npending(d);
    /* keep at most NPEND - 1 outstanding: the oldest one is lost, report it dropped */
    while (npending(d) >= NPEND - 1) emit_seq(d, oldest_pending(d), -12909, NULL);
    for (int i = 0; i < NPEND; i++) if (!d->pend[i].used) { d->pend[i].used = 1; d->pend[i].seq = seq; d->pend[i].frameRef = frameRef; break; }
    CF bb = p_CMSampleBufferGetDataBuffer(sbuf);
    size_t len = bb ? p_CMBlockBufferGetDataLength(bb) : 0;
    uint8_t *buf = len ? av_malloc(len + AV_INPUT_BUFFER_PADDING_SIZE) : NULL;
    int sent = 0;
    if (buf && p_CMBlockBufferCopyDataBytes(bb, 0, len, buf) == 0) {
        memset(buf + len, 0, AV_INPUT_BUFFER_PADDING_SIZE);
        int start = group_start(d, buf, (int)len);
        if (d->refeed && start != IDR) gop_refeed(d);
        d->refeed = 0;
        if (d->type == H264 && start == IDR) {
            if (d->early && empty) forget(d);          /* libavcodec only notices that the times begin anew if a picture is still inside */
            d->idr = seq;
        }
        av_packet_unref(d->pkt);
        gop_add(d, buf, (int)len, start, seq);
        d->pkt->data = buf; d->pkt->size = (int)len; d->pkt->pts = seq; d->pkt->dts = seq;
        int r = avcodec_send_packet(d->ctx, d->pkt);
        if (r == AVERROR(EAGAIN)) { drain_output(d); r = avcodec_send_packet(d->ctx, d->pkt); }
        d->pkt->data = NULL; d->pkt->size = 0;
        sent = r >= 0;
    }
    av_free(buf);
    if (!sent) emit_seq(d, seq, -12909, NULL);
    drain_output(d);
    /* the times began anew without an IDR picture, and libavcodec waits for one that has passed */
    if (d->early && npending(d) > (d->ctx->has_b_frames < 14 ? d->ctx->has_b_frames + 2 : 16)) { forget(d); gop_refeed(d); }
    /* pictures libavcodec never returns (e.g. discarded) would stay pending forever: bound the reorder window */
    while (npending(d) > 16) emit_seq(d, oldest_pending(d), -12909, NULL);
    int still = 0;
    for (int i = 0; i < NPEND; i++) if (d->pend[i].used && d->pend[i].seq == seq) still = 1;
    if (still && infoOut) *infoOut |= 1;   /* kVTDecodeInfo_Asynchronous */
    DBG("%.1f decode seq %lld flags %#x len %zu pending %d async %d\n", nowms(), (long long)seq, flags, len, npending(d), still);
    unlock(d);
    uint64_t dt = mach_absolute_time() - t0; g_busy += dt; if (dt > g_maxbusy) g_maxbusy = dt;
    return 0;
}

/* VTVideoDecoderClass v2 slot 0x1c: flush the reorder buffer (end of stream, seek). */
static OSStatus dec_finish(void *o) {
    Dec *d = p_CMBaseObjectGetDerivedStorage(o);
    lock(d);
    DBG("%.1f finish, pending %d\n", nowms(), npending(d));
    finish(d);
    unlock(d);
    return 0;
}

static OSStatus dec_copy_supported(void *o, CF *out) {
    (void)o;
    if (out) *out = p_CFDictionaryCreateMutable(*p_kCFAllocatorDefault, 0, p_kCFTypeDictionaryKeyCallBacks, p_kCFTypeDictionaryValueCallBacks);
    return 0;
}

static const struct { size_t version, storage; void *eq, *fmt; void (*fin)(void *); CF (*dbg)(void *);
    OSStatus (*cp)(void *, CF, CF, void *); OSStatus (*sp)(void *, CF, CF); void *rsv; } kBase = {
    1, sizeof(Dec), 0, 0, dec_finalize, dec_debug, dec_copy_prop, dec_set_prop, 0 };
static const struct { size_t version; OSStatus (*start)(void *, void *, CF); OSStatus (*decode)(void *, void *, CF, uint32_t, uint32_t *);
    OSStatus (*supported)(void *, CF *); void *rsv[3]; OSStatus (*finish)(void *); } kDecClass =
    { 2, dec_start, dec_decode, dec_copy_supported, { 0, 0, 0 }, dec_finish };
static const struct { size_t version; const void *base, *dec; } kVTable = { 0, &kBase, &kDecClass };

static OSStatus dec_create(uint32_t type, CF alloc, void **out) {
    if (!out) return -12902;
    *out = NULL;
    OSStatus s = p_CMDerivedObjectCreate(alloc, &kVTable, p_VTVideoDecoderGetClassID(), out);
    if (!s) ((Dec *)p_CMBaseObjectGetDerivedStorage(*out))->type = type;
    return s;
}

__attribute__((visibility("default")))
void H264H2Register(void) {
    if (resolve() != 0) { dlog("resolve failed\n"); return; }
    av_log_set_level(AV_LOG_QUIET);
    static const uint32_t types[] = { H264, MPEG4, H263 };
    for (int i = 0; i < 3; i++) {
        OSStatus s = p_VTRegisterVideoDecoder(types[i], dec_create);
        if (s) dlog("register %#x: %d\n", types[i], (int)s);
    }
}
