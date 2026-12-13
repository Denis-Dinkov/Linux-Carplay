/* Software mixer: every CarPlay stream (music, navigation, Siri, calls) gets its own jitter buffer and is
 * mixed into one 48 kHz stereo ALSA output, because a head unit usually has a single hardware PCM.
 * Per stream it keeps DiPlay's behaviour: queue start_ms before playing, rebuffer to that level after
 * running dry, and play silence where Wi-Fi lost packets so music stays on the iPhone's clock. */
#include "audio.h"
#include "pacer.h"
#include "video.h" /* mono_ns */

#include <alsa/asoundlib.h>
#include <libswresample/swresample.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#define RATE 48000
#define PERIOD 480       /* 10 ms */
/* Room above the start level for the burst after a Wi-Fi gap. DiPlay's AudioTrack write blocks and leaves
 * the burst in the socket buffer; this ring holds it instead of dropping it. */
#define HEADROOM_MS 1000
#define MAX_INPUTS 8

struct audio {
    int16_t *ring; /* stereo frames */
    size_t cap, head, count, start;
    int playing;
    rtp_gap gap;
    SwrContext *swr;
    int in_rate, in_ch;
    int packets, lost, filled, underruns, overflow, trimmed, late;
    size_t min_level;      /* lowest fill while playing, this stats period */
    int64_t last_rx, max_gap; /* packet arrivals */
    int16_t *prev;            /* the last packet, replayed quieter where one was lost */
    size_t prev_n;
    int64_t stats_at;
};

static struct {
    pthread_mutex_t mu;
    pthread_t th;
    snd_pcm_t *pcm;
    int running, xruns;
    volatile long queued; /* frames waiting in the sound card after the last write */
    char device[64];   /* the desktop device (PipeWire's "default") */
    int on_console;    /* the device in use is the console one */
    audio *in[MAX_INPUTS];
} mix = {.mu = PTHREAD_MUTEX_INITIALIZER};
/* Serialises opening and closing, so a stream opened while the last one closes gets a running mixer. */
static pthread_mutex_t life = PTHREAD_MUTEX_INITIALIZER;

/* While CarPlay owns a text console the desktop session is inactive: logind takes the sound card from the
   session and PipeWire plays into nothing. Then the mixer (and a new microphone) use the card directly. */
static volatile int console_wanted;
static const char *console_device = "sysdefault";

void audio_set_console_device(const char *device) { if (device && *device) console_device = device; }
void audio_console(int on) { console_wanted = on; }
const char *audio_capture_device(const char *desktop) { return console_wanted ? console_device : desktop; }

static snd_pcm_t *open_playback(const char *device) {
    snd_pcm_t *pcm;
    int err = snd_pcm_open(&pcm, device, SND_PCM_STREAM_PLAYBACK, 0);
    if (err < 0) { fprintf(stderr, "audio: open %s: %s\n", device, snd_strerror(err)); return NULL; }
    /* Short hardware buffer: the jitter buffers live in the per-stream rings. With fewer than 4 cores the video
     * can keep the audio thread off the CPU for longer than 50 ms (xruns on a 2-core Celeron), so 100 ms there. */
    unsigned latency_us = sysconf(_SC_NPROCESSORS_ONLN) < 4 ? 100000 : 50000;
    if ((err = snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 2, RATE, 1, latency_us)) < 0) {
        fprintf(stderr, "audio: %s: %s\n", device, snd_strerror(err));
        snd_pcm_close(pcm);
        return NULL;
    }
    return pcm;
}

/* Mixer thread only: follow console_wanted. The session hands the card over within a moment, so a busy card is
   tried again on the next periods rather than given up. */
static void follow_console(void) {
    static int tries;
    int want = console_wanted;
    if (want == mix.on_console) { tries = 0; return; }
    if (want && tries && tries % 25) { tries++; return; } /* retry about every half second */
    snd_pcm_t *next = open_playback(want ? console_device : mix.device);
    if (!next && want) { tries++; return; } /* keep the desktop device meanwhile */
    if (!next) return;
    if (mix.pcm) snd_pcm_close(mix.pcm);
    mix.pcm = next;
    mix.on_console = want;
    tries = 0;
    fprintf(stderr, "audio: playing on %s (%s)\n", want ? console_device : mix.device,
            want ? "CarPlay console: the desktop session has no sound card" : "desktop");
}

static void *mixer_main(void *arg) {
    (void)arg;
    /* Like DiPlay's audio-priority threads: a busy video decoder must not starve the sound card. */
    struct sched_param sp = {.sched_priority = 10};
    if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp)) fprintf(stderr, "audio: no real-time priority\n");
    int32_t acc[PERIOD * 2];
    int16_t out[PERIOD * 2];
    for (;;) {
        memset(acc, 0, sizeof acc);
        pthread_mutex_lock(&mix.mu);
        if (!mix.running) { pthread_mutex_unlock(&mix.mu); break; }
        for (int i = 0; i < MAX_INPUTS; i++) {
            audio *a = mix.in[i];
            if (!a) continue;
            if (!a->playing && a->count >= a->start && a->count) a->playing = 1;
            if (!a->playing) continue;
            size_t n = a->count < PERIOD ? a->count : PERIOD;
            for (size_t k = 0; k < n; k++) {
                size_t at = (a->head + k) % a->cap;
                acc[2 * k] += a->ring[2 * at];
                acc[2 * k + 1] += a->ring[2 * at + 1];
            }
            a->head = (a->head + n) % a->cap;
            a->count -= n;
            if (a->count < a->min_level) a->min_level = a->count;
            if (n < PERIOD) { a->playing = 0; a->underruns++; } /* ran dry: refill to the start level */
        }
        pthread_mutex_unlock(&mix.mu);
        for (int k = 0; k < PERIOD * 2; k++) out[k] = (int16_t)(acc[k] > 32767 ? 32767 : acc[k] < -32768 ? -32768 : acc[k]);
        follow_console();
        if (!mix.pcm) { usleep(PERIOD * 1000000 / RATE); continue; }
        /* The blocking write paces the mixer on the sound card's clock. */
        for (snd_pcm_uframes_t done = 0; done < PERIOD;) {
            snd_pcm_sframes_t r = snd_pcm_writei(mix.pcm, out + done * 2, PERIOD - done);
            if (r == -EPIPE) mix.xruns++;
            if (r < 0 && snd_pcm_recover(mix.pcm, (int)r, 1) < 0) { fprintf(stderr, "audio: %s\n", snd_strerror((int)r)); break; }
            if (r > 0) done += (snd_pcm_uframes_t)r;
        }
        snd_pcm_sframes_t d;
        if (mix.pcm && snd_pcm_delay(mix.pcm, &d) == 0) mix.queued = d;
    }
    return NULL;
}

static int mixer_open(const char *device) {
    /* Bluetooth speakers stay with the desktop's sound server on the console too (no card for logind to take) */
    const char *env = getenv("DIPLAY_CONSOLE_AUDIO");
    if (env && *env) console_device = env;
    snprintf(mix.device, sizeof mix.device, "%s", device);
    mix.on_console = console_wanted;
    if (!(mix.pcm = open_playback(mix.on_console ? console_device : device)) && mix.on_console) {
        mix.on_console = 0;
        mix.pcm = open_playback(device);
    }
    if (!mix.pcm) return -1;
    mix.running = 1;
    pthread_create(&mix.th, NULL, mixer_main, NULL);
    fprintf(stderr, "audio: mixer on %s, 48000 Hz stereo\n", device);
    return 0;
}

audio *audio_open(const char *device, int rate, int channels, int start_ms) {
    audio *a = calloc(1, sizeof *a);
    if (!a) return NULL;
    a->cap = (size_t)(start_ms + HEADROOM_MS) * RATE / 1000;
    a->start = (size_t)start_ms * RATE / 1000;
    a->ring = malloc(a->cap * 2 * sizeof *a->ring);
    a->in_rate = rate, a->in_ch = channels;
    rtp_gap_init(&a->gap);
    a->stats_at = mono_ns();
    a->min_level = (size_t)-1;
    if (rate != RATE || channels != 2) {
        AVChannelLayout in, out = AV_CHANNEL_LAYOUT_STEREO;
        av_channel_layout_default(&in, channels);
        if (swr_alloc_set_opts2(&a->swr, &out, AV_SAMPLE_FMT_S16, RATE, &in, AV_SAMPLE_FMT_S16, rate, 0, NULL) < 0 ||
            swr_init(a->swr) < 0)
            swr_free(&a->swr);
    }
    if (!a->ring || ((rate != RATE || channels != 2) && !a->swr)) {
        free(a->ring);
        swr_free(&a->swr);
        free(a);
        return NULL;
    }
    pthread_mutex_lock(&life);
    pthread_mutex_lock(&mix.mu);
    int slot = -1;
    for (int i = 0; i < MAX_INPUTS && slot < 0; i++) if (!mix.in[i]) slot = i;
    if (slot < 0 || (!mix.pcm && mixer_open(device))) {
        pthread_mutex_unlock(&mix.mu);
        pthread_mutex_unlock(&life);
        free(a->ring);
        swr_free(&a->swr);
        free(a);
        return NULL;
    }
    mix.in[slot] = a;
    pthread_mutex_unlock(&mix.mu);
    pthread_mutex_unlock(&life);
    fprintf(stderr, "audio: stream %d Hz x%d, start %d ms\n", rate, channels, start_ms);
    return a;
}

/* Caller holds mix.mu. */
static void push(audio *a, const int16_t *p, size_t frames) {
    for (size_t k = 0; k < frames; k++) {
        if (a->count == a->cap) { a->overflow += (int)(frames - k); return; }
        size_t at = (a->head + a->count++) % a->cap;
        a->ring[2 * at] = p ? p[2 * k] : 0;
        a->ring[2 * at + 1] = p ? p[2 * k + 1] : 0;
    }
}

void audio_packet(audio *a, uint16_t seq, const int16_t *pcm, int frames) {
    int16_t *converted = NULL;
    const int16_t *p = pcm;
    size_t n = (size_t)frames;
    if (a->swr) {
        int cap = swr_get_out_samples(a->swr, frames);
        converted = malloc((size_t)cap * 2 * sizeof *converted);
        if (!converted) return;
        uint8_t *outp[1] = {(uint8_t *)converted};
        const uint8_t *inp[1] = {(const uint8_t *)pcm};
        int got = swr_convert(a->swr, outp, cap, inp, frames);
        n = got > 0 ? (size_t)got : 0;
        p = converted;
    }
    int lost = rtp_gap_lost(&a->gap, seq);
    int64_t arrived = mono_ns();
    pthread_mutex_lock(&mix.mu);
    if (a->last_rx && arrived - a->last_rx > a->max_gap) a->max_gap = arrived - a->last_rx;
    a->last_rx = arrived;
    if (lost < 0) { /* duplicate, or late: silence already played in its place */
        a->late++;
        pthread_mutex_unlock(&mix.mu);
        free(converted);
        return;
    }
    a->packets++;
    if (lost > 0) {
        a->lost += lost;
        /* Put back only what Wi-Fi lost, and only while playing; a stream that ran dry already spent it. */
        if (a->playing) {
            size_t fill = (size_t)lost * n;
            if (fill > a->start) fill = a->start;
            /* Repeat the last packet at half volume instead of silence: a lost 21 ms packet is far less audible. */
            for (size_t done = 0; done < fill;) {
                size_t k = a->prev_n && fill - done >= a->prev_n ? a->prev_n : fill - done;
                if (a->prev_n && k == a->prev_n) {
                    for (size_t i = 0; i < k * 2; i++) a->prev[i] /= 2;
                    push(a, a->prev, k);
                } else {
                    push(a, NULL, k);
                }
                done += k;
            }
            a->filled += (int)fill;
        }
    }
    push(a, p, n);
    if (n && n != a->prev_n) { free(a->prev); a->prev = malloc(n * 2 * sizeof *a->prev); a->prev_n = a->prev ? n : 0; }
    if (a->prev) memcpy(a->prev, p, n * 2 * sizeof *p);
    /* Lag guard: a backlog far above the start level (a burst that never drained, or a slow sound card
     * clock) is dropped back to the start level, so latency stays bounded. */
    size_t limit = a->start + RATE / 5; /* DiPlay's MediaAudioBuffer: 200 ms of headroom above the start level */
    if (a->playing && a->count > limit) {
        size_t drop = a->count - a->start;
        a->head = (a->head + drop) % a->cap;
        a->count -= drop;
        a->trimmed += (int)drop;
    }
    int64_t now = mono_ns();
    if (now - a->stats_at >= 5000000000LL) {
        fprintf(stderr, "audio stats %dHz packets=%d lost=%d filled=%dms underruns=%d trimmed=%dms overflow=%d level=%zums min=%zums gap=%lldms late=%d card=%ldms on=%s xruns=%d\n",
                a->in_rate, a->packets, a->lost, a->filled * 1000 / RATE, a->underruns, a->trimmed * 1000 / RATE, a->overflow,
                a->count * 1000 / RATE, (a->min_level == (size_t)-1 ? 0 : a->min_level) * 1000 / RATE,
                (long long)(a->max_gap / 1000000), a->late, mix.queued * 1000 / RATE, mix.on_console ? "console" : "desktop", mix.xruns);
        a->packets = a->lost = a->filled = a->underruns = a->overflow = a->trimmed = a->late = 0;
        a->min_level = (size_t)-1;
        a->max_gap = 0;
        a->stats_at = now;
    }
    pthread_mutex_unlock(&mix.mu);
    free(converted);
}

void audio_close(audio *a) {
    if (!a) return;
    int last = 1;
    pthread_mutex_lock(&life);
    pthread_mutex_lock(&mix.mu);
    for (int i = 0; i < MAX_INPUTS; i++) {
        if (mix.in[i] == a) mix.in[i] = NULL;
        else if (mix.in[i]) last = 0;
    }
    int stop = last && mix.running;
    if (stop) mix.running = 0;
    pthread_mutex_unlock(&mix.mu);
    if (stop) { /* the last stream releases the sound card */
        pthread_join(mix.th, NULL);
        if (mix.pcm) {
            snd_pcm_drain(mix.pcm);
            snd_pcm_close(mix.pcm);
            mix.pcm = NULL;
        }
    }
    pthread_mutex_unlock(&life);
    free(a->ring);
    free(a->prev);
    swr_free(&a->swr);
    free(a);
}
