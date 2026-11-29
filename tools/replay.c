/* Feeds a recorded H.264 file and a test tone through the video/audio pipeline the way wireless
 * CarPlay delivers them: small jitter, periodic Wi-Fi stalls released as one burst, and lost audio
 * packets. Prints the same stats lines DiPlay logs, so smoothness can be measured without an iPhone. */
#include "audio.h"
#include "video.h"

#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define MS 1000000LL
#define SEC 1000000000LL

static struct {
    const char *h264, *fb, *pcm;
    int fps, loss_pct, stall_every_s, stall_ms, seconds, buffer_ms;
} opt = {NULL, "/dev/fb0", "default", 30, 2, 10, 300, 30, 300};

static int64_t start_at;
static volatile int running = 1;

static void sleep_until(int64_t t) {
    struct timespec ts = {.tv_sec = t / SEC, .tv_nsec = t % SEC};
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR) {}
}

/* When a packet sent at media time t (ns) arrives: on time with up to 4 ms jitter, or held until the end
 * of a stall window and then delivered in a burst. */
static int64_t arrival_for(int64_t t) {
    int64_t jitter = (rand() % 4000) * 1000LL;
    if (opt.stall_every_s > 0) {
        int64_t every = opt.stall_every_s * SEC, phase = t % every;
        if (phase < opt.stall_ms * MS) return start_at + t - phase + opt.stall_ms * MS + jitter / 4;
    }
    return start_at + t + jitter;
}

typedef struct { size_t off, len; } au;

static int is_vcl(int type) { return type == 1 || type == 5; }

/* Splits an Annex-B stream into access units: a new one starts at an AUD/SPS/PPS/SEI or at a slice with
 * first_mb_in_slice == 0, once the current unit already holds a slice. */
static au *split_units(const uint8_t *d, size_t n, size_t *count) {
    size_t cap = 1024, cnt = 0, cur = 0;
    au *units = malloc(cap * sizeof *units);
    int have_vcl = 0;
    for (size_t i = 0; i + 4 < n; i++) {
        if (!(d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1)) continue;
        size_t nal = (i > 0 && d[i - 1] == 0) ? i - 1 : i; /* include a 4-byte start code */
        int type = d[i + 3] & 0x1f;
        int boundary = have_vcl && (type == 9 || type == 7 || type == 8 || type == 6 ||
                                    (is_vcl(type) && (d[i + 4] & 0x80)));
        if (boundary) {
            if (cnt == cap) units = realloc(units, (cap *= 2) * sizeof *units);
            units[cnt++] = (au){cur, nal - cur};
            cur = nal;
            have_vcl = 0;
        }
        if (is_vcl(type)) have_vcl = 1;
        i += 3;
    }
    if (have_vcl) {
        if (cnt == cap) units = realloc(units, (cap + 1) * sizeof *units);
        units[cnt++] = (au){cur, n - cur};
    }
    *count = cnt;
    return units;
}

static void keyframe_requested(void *ctx) {
    (void)ctx;
    fprintf(stderr, "replay: keyframe requested (backlog)\n");
}

static void *video_main(void *arg) {
    (void)arg;
    FILE *f = fopen(opt.h264, "rb");
    if (!f) { perror(opt.h264); return NULL; }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    rewind(f);
    uint8_t *data = malloc((size_t)size);
    if (!data || fread(data, 1, (size_t)size, f) != (size_t)size) { fprintf(stderr, "replay: read failed\n"); fclose(f); return NULL; }
    fclose(f);
    size_t n;
    au *units = split_units(data, (size_t)size, &n);
    fprintf(stderr, "replay: %zu frames in %s\n", n, opt.h264);
    if (!n) return NULL;

    video *v = video_open(opt.fb, opt.fps, keyframe_requested, NULL);
    if (!v) return NULL;
    int64_t period = SEC / opt.fps;
    const int64_t sender_epoch = 123 * SEC; /* the iPhone's clock is unrelated to ours */
    for (int64_t i = 0; running; i++) {
        int64_t t = i * period;
        sleep_until(arrival_for(t));
        au u = units[i % (int64_t)n];
        video_frame(v, data + u.off, u.len, sender_epoch + t, mono_ns());
    }
    video_close(v);
    free(units);
    free(data);
    return NULL;
}

static void *audio_main(void *arg) {
    (void)arg;
    enum { RATE = 48000, FRAMES = 480 }; /* 10 ms packets */
    audio *a = audio_open(opt.pcm, RATE, 2, opt.buffer_ms);
    if (!a) return NULL;
    int16_t pcm[FRAMES * 2];
    uint16_t seq = 0;
    for (int64_t i = 0; running; i++, seq++) {
        int64_t t = i * FRAMES * SEC / RATE;
        for (int k = 0; k < FRAMES; k++) {
            int16_t s = (int16_t)(8000 * sin(2 * M_PI * 440.0 * (double)(i * FRAMES + k) / RATE));
            pcm[2 * k] = pcm[2 * k + 1] = s;
        }
        if (rand() % 100 < opt.loss_pct) continue; /* lost on Wi-Fi */
        sleep_until(arrival_for(t));
        audio_packet(a, seq, pcm, FRAMES);
    }
    audio_close(a);
    return NULL;
}

static void usage(void) {
    fprintf(stderr,
            "usage: replay [-v file.h264] [-f fps] [-a] [-l loss%%] [-s stall_every_s] [-S stall_ms]\n"
            "              [-t seconds] [-d /dev/fb0] [-p alsa_device] [-b buffer_ms]\n");
}

int main(int argc, char **argv) {
    int with_audio = 0, c;
    while ((c = getopt(argc, argv, "v:f:al:s:S:t:d:p:b:h")) != -1) {
        switch (c) {
        case 'v': opt.h264 = optarg; break;
        case 'f': opt.fps = atoi(optarg); break;
        case 'a': with_audio = 1; break;
        case 'l': opt.loss_pct = atoi(optarg); break;
        case 's': opt.stall_every_s = atoi(optarg); break;
        case 'S': opt.stall_ms = atoi(optarg); break;
        case 't': opt.seconds = atoi(optarg); break;
        case 'd': opt.fb = optarg; break;
        case 'p': opt.pcm = optarg; break;
        case 'b': opt.buffer_ms = atoi(optarg); break;
        default: usage(); return 2;
        }
    }
    if ((!opt.h264 && !with_audio) || opt.fps <= 0) { usage(); return 2; }
    srand(1);
    start_at = mono_ns() + 100 * MS;
    pthread_t vt, at;
    if (opt.h264) pthread_create(&vt, NULL, video_main, NULL);
    if (with_audio) pthread_create(&at, NULL, audio_main, NULL);
    sleep((unsigned)opt.seconds);
    running = 0;
    if (opt.h264) pthread_join(vt, NULL);
    if (with_audio) pthread_join(at, NULL);
    return 0;
}
