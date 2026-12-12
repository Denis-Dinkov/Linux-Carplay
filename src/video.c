/* Decode thread -> paced render thread -> /dev/fbN.
 * Port of DiPlay's smooth-video path (AndroidMediaSink + FramePacer + PacingDelay + VideoBacklogRecovery)
 * with libavcodec instead of MediaCodec and the framebuffer instead of a SurfaceView. Like MediaCodec, the
 * GPU decodes when it can (VA-API: Intel, AMD); otherwise the CPU does. */
#include "video.h"
#include "pacer.h"
#include "screen.h"

#include <errno.h>
#include <fcntl.h>
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
#include <linux/fb.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define MS 1000000LL
#define SEC 1000000000LL
#define IN_CAP 64
#define BACKLOG 30 /* ~0.5 s at 60 fps: past this the reference chain is dropped and a keyframe requested */
#define OUT_CAP 6
#define META 64

typedef struct { uint8_t *data; size_t len; int64_t sender, arrival; } packet;
typedef struct { AVFrame *f; int64_t target, delay; } ready;

struct video {
    pthread_t dec_thread, ren_thread;
    pthread_mutex_t mu;
    pthread_cond_t in_cv, out_cv, out_space;
    packet in[IN_CAP];
    int in_head, in_n;
    ready out[OUT_CAP];
    int out_head, out_n;
    int stop, wait_idr;
    void (*request_keyframe)(void *);
    void *ctx;

    frame_pacer pacer;   /* decode thread only */
    pacing_delay delay;  /* decode thread only */
    int64_t local[META]; /* local display time by packet pts */
    AVCodecContext *dec;
    AVBufferRef *hw;     /* VA-API device, or NULL: CPU decoding */
    uint8_t *cfg;        /* the last packet with SPS/PPS (sent once per stream), for a decoder opened later */
    size_t cfg_len;
    int hw_used;         /* frames came from the GPU */
    int64_t dec_ns, dec_n; /* decode time per frame (with the GPU -> memory copy), under mu */

    int fb;
    uint8_t *fbmem;
    size_t fblen, page_bytes;
    struct fb_var_screeninfo var;
    struct fb_fix_screeninfo fix;
    int page, pages;
    enum AVPixelFormat fbfmt;
    struct SwsContext *sws;
    int sws_w, sws_h, sws_fmt;
    AVFrame *page_frame; /* the framebuffer page as a frame, for sws_scale_frame */
    int64_t draw_ns, draw_n; /* render thread only */

    /* stats, under mu */
    int rx, shown, late, dropped;
    int64_t max_gap, last_rx, stats_at;
};

static void sleep_until(int64_t t) {
    struct timespec ts = {.tv_sec = t / SEC, .tv_nsec = t % SEC};
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR) {}
}

static int has_nal(const uint8_t *d, size_t n, int type) {
    for (size_t i = 0; i + 3 < n; i++)
        if (d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1 && (d[i + 3] & 0x1f) == type) return 1;
    return 0;
}

static int has_idr(const uint8_t *d, size_t n) { return has_nal(d, n, 5); }

static int fb_open(video *v, const char *path) {
    v->fb = open(path, O_RDWR);
    if (v->fb < 0) { perror(path); return -1; }
    if (ioctl(v->fb, FBIOGET_VSCREENINFO, &v->var) < 0) { perror("FBIOGET_VSCREENINFO"); return -1; }
    /* Ask for two pages so a frame is drawn off-screen and shown with one pan (no tearing). */
    struct fb_var_screeninfo want = v->var;
    want.yres_virtual = want.yres * 2;
    want.yoffset = 0;
    if (ioctl(v->fb, FBIOPUT_VSCREENINFO, &want) == 0) ioctl(v->fb, FBIOGET_VSCREENINFO, &v->var);
    if (ioctl(v->fb, FBIOGET_FSCREENINFO, &v->fix) < 0) { perror("FBIOGET_FSCREENINFO"); return -1; }
    v->page_bytes = (size_t)v->fix.line_length * v->var.yres;
    v->pages = (v->var.yres_virtual >= v->var.yres * 2 && v->fix.smem_len >= v->page_bytes * 2) ? 2 : 1;
    v->fblen = v->fix.smem_len;
    v->fbmem = mmap(NULL, v->fblen, PROT_READ | PROT_WRITE, MAP_SHARED, v->fb, 0);
    if (v->fbmem == MAP_FAILED) { perror("mmap fb"); v->fbmem = NULL; return -1; }
    if (v->var.bits_per_pixel == 32)
        v->fbfmt = v->var.red.offset == 16 ? AV_PIX_FMT_BGR0 : AV_PIX_FMT_RGB0;
    else if (v->var.bits_per_pixel == 16)
        v->fbfmt = AV_PIX_FMT_RGB565LE;
    else { fprintf(stderr, "fb: unsupported %u bpp\n", v->var.bits_per_pixel); return -1; }
    fprintf(stderr, "fb: %ux%u %ubpp, %d page(s)\n", v->var.xres, v->var.yres, v->var.bits_per_pixel, v->pages);
    return 0;
}

static int cpu_threads(int most) {
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return n < 1 ? 1 : n > most ? most : (int)n;
}

/* Colour conversion and scaling into the framebuffer, in slices on up to 4 cores (one core needs ~4 ms for a
   1080p frame: a quarter of a 60 fps frame time). */
static struct SwsContext *scaler(const AVFrame *f, video *v) {
    struct SwsContext *c = sws_alloc_context();
    if (!c) return NULL;
    av_opt_set_int(c, "srcw", f->width, 0);
    av_opt_set_int(c, "srch", f->height, 0);
    av_opt_set_int(c, "src_format", f->format, 0);
    av_opt_set_int(c, "dstw", v->var.xres, 0);
    av_opt_set_int(c, "dsth", v->var.yres, 0);
    av_opt_set_int(c, "dst_format", v->fbfmt, 0);
    /* bicubic keeps an 800x480 picture sharp when stretched (+0.6 ms a frame on 4 cores); a 2-core Celeron N3050
       needs 14.5 ms bicubic vs 8 ms fast bilinear for 800x480 -> 2560x1440, so it gets the fast one */
    av_opt_set_int(c, "sws_flags", cpu_threads(4) >= 4 ? SWS_BICUBIC : SWS_FAST_BILINEAR, 0);
    av_opt_set_int(c, "threads", cpu_threads(4), 0);
    if (sws_init_context(c, NULL, NULL) < 0) { sws_freeContext(c); return NULL; }
    return c;
}

static void keep_page(void *opaque, uint8_t *data) { (void)opaque, (void)data; }

static void blit(video *v, const AVFrame *f) {
    if (!v->sws || f->width != v->sws_w || f->height != v->sws_h || f->format != v->sws_fmt) {
        sws_freeContext(v->sws);
        v->sws = scaler(f, v);
        v->sws_w = f->width, v->sws_h = f->height, v->sws_fmt = f->format;
        if (!v->sws) { fprintf(stderr, "video: no scaler for %dx%d fmt %d\n", f->width, f->height, f->format); return; }
    }
    int next = v->pages > 1 ? !v->page : 0;
    AVFrame *dst = v->page_frame;
    dst->format = v->fbfmt;
    dst->width = (int)v->var.xres;
    dst->height = (int)v->var.yres;
    dst->data[0] = v->fbmem + (size_t)next * v->page_bytes;
    dst->linesize[0] = (int)v->fix.line_length;
    /* sws_scale_frame writes into a destination only when it has a buffer; without one it allocates its own
       and the screen never changes. Wrap the page (nothing to free: it is the mapped framebuffer). */
    dst->buf[0] = av_buffer_create(dst->data[0], v->page_bytes, keep_page, NULL, 0);
    int r = dst->buf[0] ? sws_scale_frame(v->sws, dst, f) : -1;
    av_buffer_unref(&dst->buf[0]);
    if (r < 0 || dst->data[0] != v->fbmem + (size_t)next * v->page_bytes) {
        dst->data[0] = v->fbmem + (size_t)next * v->page_bytes;
        uint8_t *d[4] = {dst->data[0]};
        int stride[4] = {dst->linesize[0]};
        sws_scale(v->sws, (const uint8_t *const *)f->data, f->linesize, 0, f->height, d, stride);
    }
    if (v->pages > 1) {
        v->var.yoffset = (uint32_t)next * v->var.yres;
        if (ioctl(v->fb, FBIOPAN_DISPLAY, &v->var) == 0) v->page = next;
        else v->pages = 1; /* driver refused panning: draw in place from now on */
    } else {
        /* A pan to the same page is how DRM fbdev learns the frame changed: Intel panels with Panel Self
           Refresh otherwise keep the old picture (black) until the console prints something. */
        v->var.yoffset = 0;
        ioctl(v->fb, FBIOPAN_DISPLAY, &v->var);
    }
}

static void cpu_fallback(video *v);

static void *decode_main(void *arg) {
    video *v = arg;
    AVPacket *pkt = av_packet_alloc();
    AVFrame *fr = av_frame_alloc();
    int64_t seq = 0;
    for (;;) {
        pthread_mutex_lock(&v->mu);
        while (!v->in_n && !v->stop) pthread_cond_wait(&v->in_cv, &v->mu);
        if (v->stop) { pthread_mutex_unlock(&v->mu); break; }
        packet p = v->in[v->in_head];
        v->in_head = (v->in_head + 1) % IN_CAP;
        v->in_n--;
        pthread_mutex_unlock(&v->mu);

        v->local[seq % META] = p.sender ? frame_pacer_local(&v->pacer, p.sender, p.arrival) : 0;
        pkt->data = p.data;
        pkt->size = (int)p.len;
        pkt->pts = seq++;
        int64_t t0 = mono_ns();
        if (has_nal(p.data, p.len, 7)) { /* keep SPS/PPS for a decoder opened later (cpu_fallback) */
            free(v->cfg);
            v->cfg = p.data;
            v->cfg_len = p.len;
            p.data = NULL;
            pkt->data = v->cfg;
        }
        if (avcodec_send_packet(v->dec, pkt) < 0) fprintf(stderr, "video: decoder rejected a frame\n");
        free(p.data);

        while (avcodec_receive_frame(v->dec, fr) == 0) {
            if (fr->format == AV_PIX_FMT_VAAPI) {
                /* The picture is in GPU memory; the framebuffer is drawn by the CPU, so copy it out (NV12). */
                AVFrame *sw = av_frame_alloc();
                if (!sw || av_hwframe_transfer_data(sw, fr, 0) < 0) {
                    av_frame_free(&sw);
                    av_frame_unref(fr);
                    if (!v->hw_used) { cpu_fallback(v); break; } /* never once readable: this GPU cannot */
                    continue;
                }
                av_frame_copy_props(sw, fr);
                av_frame_unref(fr);
                av_frame_move_ref(fr, sw);
                av_frame_free(&sw);
                if (!v->hw_used) fprintf(stderr, "video: decoding on the GPU (VA-API)\n");
                v->hw_used = 1;
            }
            int64_t now = mono_ns(), target = 0;
            int64_t loc = fr->pts == AV_NOPTS_VALUE ? 0 : v->local[fr->pts % META];
            if (loc) {
                pacing_delay_frame(&v->delay, now - loc);
                target = loc + v->delay.nanos;
            }
            AVFrame *c = av_frame_alloc();
            av_frame_move_ref(c, fr);
            pthread_mutex_lock(&v->mu);
            while (v->out_n == OUT_CAP && !v->stop) pthread_cond_wait(&v->out_space, &v->mu);
            if (v->stop) { pthread_mutex_unlock(&v->mu); av_frame_free(&c); goto done; }
            v->out[(v->out_head + v->out_n++) % OUT_CAP] = (ready){c, target, v->delay.nanos};
            v->dec_ns += now - t0;
            v->dec_n++;
            t0 = now;
            pthread_cond_signal(&v->out_cv);
            pthread_mutex_unlock(&v->mu);
        }
    }
done:
    av_frame_free(&fr);
    av_packet_free(&pkt);
    return NULL;
}

/* The car button in CarPlay's dock (requestUI) hides CarPlay: DiPlay's home screen (the UI, or the desktop
   with the DiPlay window) is in front; "Open CarPlay" (SIGUSR1 from the helper, or the UI) shows it again. */
static volatile int screen_hidden;

void video_release_screen(void) { screen_video_ended(); }

void video_hide(void) {
    screen_hidden = 1;
    screen_video_ended();
    fprintf(stderr, "screen: CarPlay hidden; the desktop is back\n");
}

static video *active; /* the open screen stream, for video_show */

void video_show(void) {
    screen_hidden = 0;
    video *v = active;
    if (!v) return;
    screen_set(SCREEN_VIDEO);
    if (v->request_keyframe) v->request_keyframe(v->ctx); /* a still CarPlay screen sends no frame by itself */
    fprintf(stderr, "screen: CarPlay shown again\n");
}

static void *render_main(void *arg) {
    video *v = arg;
    for (;;) {
        pthread_mutex_lock(&v->mu);
        /* No timeout here: CarPlay sends no frames while its screen is still, so a pause is not an end. */
        while (!v->out_n && !v->stop) pthread_cond_wait(&v->out_cv, &v->mu);
        if (v->stop) { pthread_mutex_unlock(&v->mu); break; }
        ready r = v->out[v->out_head];
        v->out_head = (v->out_head + 1) % OUT_CAP;
        v->out_n--;
        pthread_cond_signal(&v->out_space);
        pthread_mutex_unlock(&v->mu);

        int64_t now = mono_ns();
        int late = r.target <= now; /* no usable time, or left the decoder after its time: show at once */
        if (!late) sleep_until(r.target);
        if (!screen_hidden) {
            screen_video_frame(); /* only once a picture exists: never a black console waiting for CarPlay */
            int64_t t0 = mono_ns();
            blit(v, r.f);
            v->draw_ns += mono_ns() - t0;
            v->draw_n++;
        }
        av_frame_free(&r.f);

        pthread_mutex_lock(&v->mu);
        v->shown++;
        v->late += late;
        now = mono_ns();
        if (now - v->stats_at >= 5 * SEC) {
            double secs = (double)(now - v->stats_at) / SEC;
            fprintf(stderr, "video stats rx=%.1ffps shown=%.1ffps late=%d dropped=%d maxGap=%lldms delay=%lldms "
                    "decode=%.1fms(%s) draw=%.1fms\n",
                    v->rx / secs, v->shown / secs, v->late, v->dropped, (long long)(v->max_gap / MS),
                    (long long)(r.delay / MS), v->dec_n ? (double)v->dec_ns / v->dec_n / MS : 0.0,
                    v->hw_used ? "gpu" : "cpu", v->draw_n ? (double)v->draw_ns / v->draw_n / MS : 0.0);
            v->rx = v->shown = v->late = v->dropped = 0;
            v->dec_ns = v->dec_n = v->draw_ns = v->draw_n = 0;
            v->max_gap = 0;
            v->stats_at = now;
        }
        pthread_mutex_unlock(&v->mu);
    }
    return NULL;
}

/* The GPU's format when the decoder offers it, else the first software one (libavcodec then decodes on the
   CPU by itself, e.g. a profile the GPU does not support). */
static enum AVPixelFormat pick_format(AVCodecContext *c, const enum AVPixelFormat *fmts) {
    enum AVPixelFormat sw = AV_PIX_FMT_NONE;
    for (const enum AVPixelFormat *f = fmts; *f != AV_PIX_FMT_NONE; f++) {
        if (*f == AV_PIX_FMT_VAAPI && c->hw_device_ctx) return *f;
        if (sw == AV_PIX_FMT_NONE && *f != AV_PIX_FMT_VAAPI) sw = *f;
    }
    return sw;
}

/* A VA-API device on the first render node whose driver loads (on a laptop with Intel and NVIDIA graphics:
   the Intel one; NVIDIA's own driver has no VA-API). DIPLAY_HWDEC=0 forces the CPU. */
static AVBufferRef *gpu_device(void) {
    const char *env = getenv("DIPLAY_HWDEC");
    if (env && !strcmp(env, "0")) return NULL;
    av_log_set_level(AV_LOG_QUIET); /* libva prints its search for drivers */
    for (int i = 128; i < 136; i++) {
        char node[32];
        AVBufferRef *hw = NULL;
        snprintf(node, sizeof node, "/dev/dri/renderD%d", i);
        if (access(node, R_OK | W_OK)) continue;
        if (av_hwdevice_ctx_create(&hw, AV_HWDEVICE_TYPE_VAAPI, node, NULL, 0) == 0) {
            av_log_set_level(AV_LOG_ERROR);
            fprintf(stderr, "video: GPU decoding available on %s\n", node);
            return hw;
        }
    }
    av_log_set_level(AV_LOG_ERROR);
    fprintf(stderr, "video: no VA-API GPU decoder (install intel-media-va-driver or mesa-va-drivers); "
                    "decoding on the CPU\n");
    return NULL;
}

/* H.264 decoder on the GPU when v->hw is set, else on the CPU. */
static int open_decoder(video *v) {
    const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_H264);
    if (!codec || !(v->dec = avcodec_alloc_context3(codec))) { fprintf(stderr, "video: no H.264 decoder\n"); return -1; }
    v->dec->flags |= AV_CODEC_FLAG_LOW_DELAY; /* the iPhone sends no B-frames; never hold output */
    v->dec->thread_count = cpu_threads(4);    /* all cores up to 4 (2 on a Cortex-A7 car unit) */
    v->dec->thread_type = FF_THREAD_SLICE;    /* frame threads would add a frame of latency each */
    if (v->hw) {
        v->dec->hw_device_ctx = av_buffer_ref(v->hw);
        v->dec->get_format = pick_format;
    }
    if (avcodec_open2(v->dec, codec, NULL) < 0) { fprintf(stderr, "video: decoder open failed\n"); return -1; }
    return 0;
}

/* The GPU decoded a picture that cannot be copied out (Intel i965 on Braswell: "Failed to read image from
   surface"): every frame would be dropped and nothing shown. Decode on the CPU from here on: new decoder, the
   stream's SPS/PPS again, queued frames dropped, and a keyframe asked for. Decode thread only. */
static void cpu_fallback(video *v) {
    fprintf(stderr, "video: the GPU decodes but its pictures cannot be copied out; decoding on the CPU\n");
    avcodec_free_context(&v->dec);
    av_buffer_unref(&v->hw);
    v->hw_used = 0;
    if (open_decoder(v)) return;
    if (v->cfg) { /* prime the new decoder with SPS/PPS; its picture is not shown */
        AVPacket *pk = av_packet_alloc();
        AVFrame *f = av_frame_alloc();
        if (pk && f) {
            pk->data = v->cfg;
            pk->size = (int)v->cfg_len;
            avcodec_send_packet(v->dec, pk);
            while (avcodec_receive_frame(v->dec, f) == 0) av_frame_unref(f);
        }
        av_packet_free(&pk);
        av_frame_free(&f);
    }
    pthread_mutex_lock(&v->mu);
    for (; v->in_n; v->in_n--, v->in_head = (v->in_head + 1) % IN_CAP) free(v->in[v->in_head].data);
    v->wait_idr = 1;
    pthread_mutex_unlock(&v->mu);
    if (v->request_keyframe) v->request_keyframe(v->ctx);
}

video *video_open(const char *fbdev, int fps, void (*request_keyframe)(void *), void *ctx) {
    video *v = calloc(1, sizeof *v);
    if (!v) return NULL;
    v->fb = -1;
    v->request_keyframe = request_keyframe;
    v->ctx = ctx;
    if (fps <= 0) fps = 60;
    frame_pacer_init(&v->pacer);
    pacing_delay_init(&v->delay, 3 * SEC / fps + 40 * MS);
    if (fb_open(v, fbdev) < 0) goto fail;

    v->hw = gpu_device();
    if (open_decoder(v)) goto fail;
    if (!(v->page_frame = av_frame_alloc())) goto fail;

    pthread_mutex_init(&v->mu, NULL);
    pthread_cond_init(&v->in_cv, NULL);
    pthread_cond_init(&v->out_cv, NULL);
    pthread_cond_init(&v->out_space, NULL);
    v->stats_at = mono_ns();
    pthread_create(&v->dec_thread, NULL, decode_main, v);
    pthread_create(&v->ren_thread, NULL, render_main, v);
    active = v;
    return v;
fail:
    avcodec_free_context(&v->dec);
    av_buffer_unref(&v->hw);
    av_frame_free(&v->page_frame);
    if (v->fbmem) munmap(v->fbmem, v->fblen);
    if (v->fb >= 0) close(v->fb);
    free(v);
    screen_video_ended();
    return NULL;
}

void video_frame(video *v, const uint8_t *annexb, size_t len, int64_t sender, int64_t arrival) {
    int idr = has_idr(annexb, len), want_keyframe = 0;
    pthread_mutex_lock(&v->mu);
    v->rx++;
    int64_t gap = arrival - v->last_rx;
    if (v->last_rx && gap < 2 * SEC && gap > v->max_gap) v->max_gap = gap;
    v->last_rx = arrival;
    if (v->in_n >= BACKLOG) {
        /* Sustained backlog: drop the whole chain rather than single reference frames. */
        for (; v->in_n; v->in_n--, v->in_head = (v->in_head + 1) % IN_CAP) free(v->in[v->in_head].data);
        v->dropped += BACKLOG;
        if (!v->wait_idr) want_keyframe = 1;
        v->wait_idr = 1;
    }
    if (v->wait_idr && !idr) {
        v->dropped++;
    } else {
        uint8_t *copy = malloc(len + AV_INPUT_BUFFER_PADDING_SIZE);
        if (copy) {
            memcpy(copy, annexb, len);
            memset(copy + len, 0, AV_INPUT_BUFFER_PADDING_SIZE);
            v->in[(v->in_head + v->in_n++) % IN_CAP] = (packet){copy, len, sender, arrival};
            v->wait_idr = 0;
            pthread_cond_signal(&v->in_cv);
        }
    }
    pthread_mutex_unlock(&v->mu);
    if (want_keyframe && v->request_keyframe) v->request_keyframe(v->ctx);
}

void video_close(video *v) {
    if (!v) return;
    if (active == v) active = NULL;
    pthread_mutex_lock(&v->mu);
    v->stop = 1;
    pthread_cond_broadcast(&v->in_cv);
    pthread_cond_broadcast(&v->out_cv);
    pthread_cond_broadcast(&v->out_space);
    pthread_mutex_unlock(&v->mu);
    pthread_join(v->dec_thread, NULL);
    pthread_join(v->ren_thread, NULL);
    for (; v->in_n; v->in_n--, v->in_head = (v->in_head + 1) % IN_CAP) free(v->in[v->in_head].data);
    for (; v->out_n; v->out_n--, v->out_head = (v->out_head + 1) % OUT_CAP) av_frame_free(&v->out[v->out_head].f);
    avcodec_free_context(&v->dec);
    av_buffer_unref(&v->hw);
    free(v->cfg);
    sws_freeContext(v->sws);
    v->page_frame->data[0] = NULL; /* the framebuffer, not ours to free */
    av_frame_free(&v->page_frame);
    munmap(v->fbmem, v->fblen);
    close(v->fb);
    free(v);
    screen_video_ended();
}
