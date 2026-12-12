#include "airplay.h"
#include "mic.h"
#include "ui.h"
#include "audio.h"
#include "bplist.h"
#include "crypto.h"
#include "video.h"
#ifdef HAVE_BT
#include "bt.h"
#include <unistd.h>

/* disableBluetooth: the session runs over Wi-Fi now, so end the Bluetooth bootstrap link, as DiPlay's
   wireless handoff does; on 2.4 GHz the iPhone otherwise shares its radio between both. A moment later, so
   iAP2 is up in the AirPlay tunnel first. Reconnecting is allowed again when the session ends. */
static volatile int bt_handed_off;
static void *bt_handoff(void *arg) {
    (void)arg;
    sleep(3);
    if (bt_handed_off) { bt_set_enabled(0); LOG("bt: wireless CarPlay is up; Bluetooth link to the iPhone closed"); }
    return NULL;
}
#endif

#include <arpa/inet.h>
#include <errno.h>
#include <libavcodec/avcodec.h>
#include <libswresample/swresample.h>
#include <math.h>
#include <poll.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define SEC 1000000000LL
#define PLIST "application/x-apple-binary-plist"
#define MAIN_UUID "b7e6c5a0-1111-4000-8000-000000000001"
#define FEATURES 0x615653aee2LL
#define TOUCH_UID 0x2a2a2a2a
#define KNOB_UID 0x2a2a2a2b
#define MEDIA_UID 0x2a2a2a2c
#define TELEPHONY_UID 0x2a2a2a2d
#define MAX_AUDIO 8

enum { ST_MAIN_AUDIO = 100, ST_ALT_AUDIO = 101, ST_MAIN_HIGH_AUDIO = 102, ST_BUFFERED = 103,
       ST_MAIN_SCREEN = 110, ST_ALT_SCREEN = 111, ST_DATA = 130 };
enum { C_PCM, C_AAC, C_OPUS };

typedef struct session session;

typedef struct {
    int fd, run;
    pthread_t rx, tx;
    int tx_started;
    struct sockaddr_in6 peer;
    pthread_mutex_t mu;
    int64_t offset_ns;
    uint64_t pending_t1;
    double delays[8], pick_rtt, pick_off;
    int di, pick_count, synced;
} ntp_clock;

typedef struct {
    session *s;
    int used, type, codec, rate, channels, start_ms;
    char audio_type[32];
    int fd, ctl_fd, stop;
    pthread_t th;
    uint8_t key[32];
    uint64_t conn_id;
    int started;
    uint32_t first_sample;
    int64_t origin_ns;
    /* microphone uplink (DiPlay's MicrophoneStart): at the first downlink packet, or 500 ms after SETUP when the
       iPhone asks for input but plays nothing (not for calls: their capture waits for the far end) */
    int want_mic, mic_silent;
    int64_t setup_ns;
    mic_config mc;
    mic *mic;
} audio_stream;

struct session {
    int fd;
    struct sockaddr_in6 peer;
    const ap_config *cfg;
    pairing *pair;
    frame_cipher ctl;
    int ctl_on;
    pthread_mutex_t mu; /* streams */

    pthread_mutex_t ev_mu;
    int ev_listen, ev_fd, ev_ready, ev_cseq;
    frame_cipher ev;
    pthread_t ev_th;
    int ev_started;

    ntp_clock ntp;
    int keepalive_fd;

    int scr_listen, scr_fd, scr_stop, scr_used;
    pthread_t scr_th;
    uint8_t scr_key[32];
    video *v;

    int data_listen, data_fd, data_used, data_stop;
    uint8_t data_key[32];
    pthread_t data_th;

    audio_stream audio[MAX_AUDIO];
};

static pthread_mutex_t current_mu = PTHREAD_MUTEX_INITIALIZER;
static session *current;

/* ---- sockets ---- */

static int listen_any(int type, int *port) {
    int fd = socket(AF_INET6, type, 0), off = 0, on = 1;
    if (fd < 0) return -1;
    setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &off, sizeof off); /* dual stack: IPv4 arrives v4-mapped */
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    struct sockaddr_in6 a = {.sin6_family = AF_INET6, .sin6_port = htons((uint16_t)*port), .sin6_addr = in6addr_any};
    socklen_t len = sizeof a;
    if (bind(fd, (struct sockaddr *)&a, sizeof a) < 0 || (type == SOCK_STREAM && listen(fd, 4) < 0) ||
        getsockname(fd, (struct sockaddr *)&a, &len) < 0) {
        close(fd);
        return -1;
    }
    *port = ntohs(a.sin6_port);
    return fd;
}

/* Media and event connections must come from the same host as the control connection. */
static int accept_peer(int lfd, const struct sockaddr_in6 *expected) {
    for (;;) {
        struct sockaddr_in6 a;
        socklen_t len = sizeof a;
        int fd = accept(lfd, (struct sockaddr *)&a, &len);
        if (fd < 0) return -1;
        if (!memcmp(&a.sin6_addr, &expected->sin6_addr, sizeof a.sin6_addr)) {
            int on = 1;
            setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
            return fd;
        }
        LOG("airplay: rejected a connection from outside the control session");
        close(fd);
    }
}

static int recv_all(int fd, void *buf, size_t n) {
    uint8_t *p = buf;
    while (n) {
        ssize_t r = recv(fd, p, n, 0);
        if (r <= 0) return -1;
        p += r, n -= (size_t)r;
    }
    return 0;
}

static int send_all(int fd, const void *buf, size_t n) {
    const uint8_t *p = buf;
    while (n) {
        ssize_t r = send(fd, p, n, MSG_NOSIGNAL);
        if (r <= 0) return -1;
        p += r, n -= (size_t)r;
    }
    return 0;
}

static void kill_fd(int *fd) {
    if (*fd >= 0) { shutdown(*fd, SHUT_RDWR); close(*fd); }
    *fd = -1;
}

/* ---- RTSP framing ---- */

typedef struct {
    char method[24], path[256], proto[24], cseq[32], streamid[32];
    const uint8_t *body;
    size_t blen, total;
} rtsp_req;

/* 1: one message parsed, 0: need more bytes, -1: over the 16 KiB header / 1 MiB body caps. */
static int rtsp_parse(const uint8_t *b, size_t n, rtsp_req *r) {
    size_t lim = n < 16 * 1024 + 4 ? n : 16 * 1024 + 4, end = 0;
    for (size_t i = 0; i + 4 <= lim; i++)
        if (!memcmp(b + i, "\r\n\r\n", 4)) { end = i; goto found; }
    return n > 16 * 1024 ? -1 : 0;
found:;
    char *head = malloc(end + 1);
    if (!head) return -1;
    memcpy(head, b, end);
    head[end] = 0;
    memset(r, 0, sizeof *r);
    sscanf(head, "%23s %255s %23s", r->method, r->path, r->proto);
    if (!r->proto[0]) strcpy(r->proto, "RTSP/1.0");
    long clen = 0;
    for (char *line = strstr(head, "\r\n"); line; line = strstr(line, "\r\n")) {
        line += 2;
        if (!strncasecmp(line, "Content-Length:", 15)) clen = strtol(line + 15, NULL, 10);
        else if (!strncasecmp(line, "CSeq:", 5)) sscanf(line + 5, " %31[^\r]", r->cseq);
        else if (!strncasecmp(line, "X-Apple-StreamID:", 17)) sscanf(line + 17, " %31[^\r]", r->streamid);
    }
    free(head);
    if (clen < 0 || clen > 1024 * 1024) return -1;
    r->total = end + 4 + (size_t)clen;
    if (n < r->total) return 0;
    r->body = b + end + 4;
    r->blen = (size_t)clen;
    return 1;
}

static void rtsp_reply(bytes *out, const rtsp_req *r, int status, const char *ctype, const uint8_t *body, size_t n) {
    char head[512];
    int k = snprintf(head, sizeof head, "%s %d %s\r\n", r->proto, status,
                     status == 200 ? "OK" : status == 400 ? "Bad Request" : "Internal Server Error");
    if (ctype) k += snprintf(head + k, sizeof head - (size_t)k, "Content-Type: %s\r\n", ctype);
    if (r->cseq[0]) k += snprintf(head + k, sizeof head - (size_t)k, "CSeq: %s\r\n", r->cseq);
    k += snprintf(head + k, sizeof head - (size_t)k, "Content-Length: %zu\r\n\r\n", n);
    bytes_put(out, head, (size_t)k);
    bytes_put(out, body, n);
}

static void reply_plist(bytes *out, const rtsp_req *r, pv *v) {
    size_t n = 0;
    uint8_t *b = v ? bplist_encode(v, &n) : NULL;
    if (b) rtsp_reply(out, r, 200, PLIST, b, n);
    else rtsp_reply(out, r, 500, NULL, NULL, 0);
    free(b);
    pv_free(v);
}

/* ---- NTP timing (port of NtpClock) ---- */

static uint64_t ntp_from_ns(int64_t ns) {
    uint64_t s = (uint64_t)(ns / SEC), f = (uint64_t)(ns % SEC);
    return s << 32 | ((f << 32) / SEC);
}

static uint64_t ntp_now(ntp_clock *c) {
    pthread_mutex_lock(&c->mu);
    int64_t off = c->offset_ns;
    pthread_mutex_unlock(&c->mu);
    return ntp_from_ns(mono_ns() + off);
}

static void put_ntp(uint8_t *p, uint64_t v) { for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (56 - 8 * i)); }
static uint64_t get_ntp(const uint8_t *p) { uint64_t v = 0; for (int i = 0; i < 8; i++) v = v << 8 | p[i]; return v; }

static void *ntp_rx(void *arg) {
    ntp_clock *c = arg;
    uint8_t m[2048];
    while (c->run) {
        struct sockaddr_in6 from;
        socklen_t flen = sizeof from;
        ssize_t n = recvfrom(c->fd, m, sizeof m, 0, (struct sockaddr *)&from, &flen);
        if (n < 32) { if (n < 0 && errno != EAGAIN && errno != EINTR) break; continue; }
        if (m[1] == 210) { /* request from the iPhone: answer with our time */
            uint8_t r[32] = {0x80, 211, 0, 7};
            memcpy(r + 8, m + 24, 8);
            put_ntp(r + 16, ntp_now(c));
            put_ntp(r + 24, ntp_now(c));
            sendto(c->fd, r, 32, 0, (struct sockaddr *)&from, flen);
        } else if (m[1] == 211 && !memcmp(&from.sin6_addr, &c->peer.sin6_addr, 16)) {
            uint64_t t4 = ntp_now(c), t1 = get_ntp(m + 8), t2 = get_ntp(m + 16), t3 = get_ntp(m + 24);
            pthread_mutex_lock(&c->mu);
            if (c->pending_t1 != t1) { pthread_mutex_unlock(&c->mu); continue; }
            c->pending_t1 = 0;
            double offset = ((double)(int64_t)(t2 - t1) + (double)(int64_t)(t3 - t4)) * 0.5 / 4294967296.0;
            double rtt = ((double)(int64_t)(t4 - t1) - (double)(int64_t)(t3 - t2)) / 4294967296.0;
            if (rtt >= 0) {
                if (rtt < c->pick_rtt) c->pick_rtt = rtt, c->pick_off = offset;
                if (--c->pick_count <= 0) {
                    double sel = c->pick_rtt, off = c->pick_off;
                    c->pick_count = 2;
                    c->pick_rtt = INFINITY;
                    int use = 1;
                    for (int i = 0; i < 8; i++) if (sel > c->delays[i]) use = 0;
                    c->delays[c->di] = sel;
                    c->di = (c->di + 1) % 8;
                    if (use) {
                        int step = !c->synced || fabs(off) > 0.128; /* step once, then slew by 1/8 */
                        c->offset_ns += (int64_t)llround((step ? off : off / 8) * 1e9);
                        if (step) {
                            for (int i = 0; i < 8; i++) c->delays[i] = INFINITY;
                            c->di = 0;
                            c->synced = 1;
                        }
                    }
                }
            }
            pthread_mutex_unlock(&c->mu);
        }
    }
    return NULL;
}

static void *ntp_tx(void *arg) {
    ntp_clock *c = arg;
    while (c->run) {
        uint8_t q[32] = {0x80, 210, 0, 7};
        uint64_t t1 = ntp_now(c);
        pthread_mutex_lock(&c->mu);
        c->pending_t1 = t1;
        pthread_mutex_unlock(&c->mu);
        put_ntp(q + 24, t1);
        sendto(c->fd, q, 32, 0, (struct sockaddr *)&c->peer, sizeof c->peer);
        for (int i = 0; i < 10 && c->run; i++) usleep(100000);
    }
    return NULL;
}

static int ntp_start(ntp_clock *c, const struct sockaddr_in6 *peer, int peer_port) {
    int port = 0;
    pthread_mutex_init(&c->mu, NULL);
    struct timespec rt;
    clock_gettime(CLOCK_REALTIME, &rt);
    c->offset_ns = (rt.tv_sec + 2208988800LL) * SEC + rt.tv_nsec - mono_ns(); /* NTP epoch is 1900 */
    for (int i = 0; i < 8; i++) c->delays[i] = INFINITY;
    c->pick_count = 2;
    c->pick_rtt = INFINITY;
    if ((c->fd = listen_any(SOCK_DGRAM, &port)) < 0) return -1;
    struct timeval tv = {0, 500000};
    setsockopt(c->fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    c->run = 1;
    pthread_create(&c->rx, NULL, ntp_rx, c);
    if (peer_port > 0) {
        c->peer = *peer;
        c->peer.sin6_port = htons((uint16_t)peer_port);
        pthread_create(&c->tx, NULL, ntp_tx, c);
        c->tx_started = 1;
    }
    return port;
}

static void ntp_stop(ntp_clock *c) {
    if (!c->run) return;
    c->run = 0;
    pthread_join(c->rx, NULL);
    if (c->tx_started) pthread_join(c->tx, NULL);
    close(c->fd);
}

/* ---- event channel and commands ---- */

static int send_command(session *s, pv *cmd, const char *extra) {
    size_t n = 0;
    uint8_t *body = bplist_encode(cmd, &n);
    pv_free(cmd);
    if (!body) return -1;
    int r = -1;
    pthread_mutex_lock(&s->ev_mu);
    if (s->ev_ready) {
        char head[256];
        int k = snprintf(head, sizeof head,
                         "POST /command RTSP/1.0\r\n%sContent-Type: " PLIST "\r\nContent-Length: %zu\r\nCSeq: %d\r\n\r\n",
                         extra ? extra : "", n, ++s->ev_cseq);
        bytes plain = {0}, wire = {0};
        bytes_put(&plain, head, (size_t)k);
        bytes_put(&plain, body, n);
        if (!frame_encrypt(&s->ev, plain.b, plain.n, &wire)) r = send_all(s->ev_fd, wire.b, wire.n);
        bytes_free(&plain);
        bytes_free(&wire);
    }
    pthread_mutex_unlock(&s->ev_mu);
    free(body);
    return r;
}

static int send_hid(session *s, int uid, const uint8_t *report, size_t n) {
    char uuid[16];
    snprintf(uuid, sizeof uuid, "%x", uid);
    pv *cmd = pv_set(pv_set(pv_set(pv_dict(), "type", pv_str("hidSendReport")), "uuid", pv_str(uuid)),
                     "hidReport", pv_data(report, n));
    return send_command(s, cmd, NULL);
}

static void *event_main(void *arg) {
    session *s = arg;
    int fd = accept_peer(s->ev_listen, &s->peer);
    if (fd < 0) return NULL;
    const uint8_t *shared = pairing_shared(s->pair);
    if (!shared) { close(fd); return NULL; }
    pthread_mutex_lock(&s->ev_mu);
    s->ev_fd = fd;
    frame_cipher_init(&s->ev, shared, "Events-Salt", "Events-Read-Encryption-Key", "Events-Write-Encryption-Key");
    s->ev_ready = 1;
    pthread_mutex_unlock(&s->ev_mu);
    LOG("airplay: event channel ready");

    bytes enc = {0}, plain = {0};
    uint8_t buf[16384];
    for (;;) {
        ssize_t n = recv(fd, buf, sizeof buf, 0);
        if (n <= 0) break;
        bytes_put(&enc, buf, (size_t)n);
        pthread_mutex_lock(&s->ev_mu);
        int bad = frame_decrypt(&s->ev, &enc, &plain);
        pthread_mutex_unlock(&s->ev_mu);
        if (bad) { LOG("airplay: event channel decrypt failed"); break; }
        rtsp_req r;
        int k;
        while ((k = rtsp_parse(plain.b, plain.n, &r)) == 1) {
            if (strncmp(r.method, "RTSP/", 5) && strncmp(r.method, "HTTP/", 5)) { /* a request, not a reply */
                bytes resp = {0}, wire = {0};
                rtsp_reply(&resp, &r, 200, NULL, NULL, 0);
                pthread_mutex_lock(&s->ev_mu);
                if (!frame_encrypt(&s->ev, resp.b, resp.n, &wire)) send_all(fd, wire.b, wire.n);
                pthread_mutex_unlock(&s->ev_mu);
                bytes_free(&resp);
                bytes_free(&wire);
            }
            bytes_consume(&plain, r.total);
        }
        if (k < 0) break;
    }
    pthread_mutex_lock(&s->ev_mu);
    s->ev_ready = 0;
    pthread_mutex_unlock(&s->ev_mu);
    bytes_free(&enc);
    bytes_free(&plain);
    shutdown(s->fd, SHUT_RDWR); /* losing the event channel ends the session, as in DiPlay */
    return NULL;
}

/* ---- screen stream (type 110) ---- */

static void request_keyframe(void *ctx) {
    session *s = ctx;
    int r = send_command(s, pv_set(pv_dict(), "type", pv_str("forceKeyFrame")), NULL);
    LOG("airplay: keyframe requested (sent=%d)", r == 0);
}

/* avcC -> Annex B SPS/PPS, so the decoder gets its configuration in-band. */
static void avcc_to_annexb(const uint8_t *p, size_t n, bytes *out) {
    size_t at = 0;
    for (size_t i = 4; i + 4 <= n; i++)
        if (!memcmp(p + i, "avcC", 4)) { at = i + 4; break; }
    p += at, n -= at;
    if (n < 7) return;
    size_t off = 6;
    for (int pass = 0, count = p[5] & 0x1f; pass < 2; pass++) {
        for (int k = 0; k < count && off + 2 <= n; k++) {
            size_t len = (size_t)p[off] << 8 | p[off + 1];
            off += 2;
            if (off + len > n) return;
            bytes_put(out, "\0\0\0\1", 4);
            bytes_put(out, p + off, len);
            off += len;
        }
        if (off >= n) return;
        count = p[off++];
    }
}

/* 4-byte NAL lengths -> start codes, in place, only when every length is valid. */
static void length_to_annexb(uint8_t *p, size_t n) {
    if (n < 4 || (p[0] == 0 && p[1] == 0 && p[2] == 0 && p[3] == 1)) return;
    size_t off = 0;
    while (off + 4 <= n) {
        size_t len = (size_t)p[off] << 24 | (size_t)p[off + 1] << 16 | (size_t)p[off + 2] << 8 | p[off + 3];
        if (!len || len > n - off - 4) return;
        off += 4 + len;
    }
    if (off != n) return;
    for (off = 0; off + 4 <= n;) {
        size_t len = (size_t)p[off] << 24 | (size_t)p[off + 1] << 16 | (size_t)p[off + 2] << 8 | p[off + 3];
        p[off] = p[off + 1] = p[off + 2] = 0;
        p[off + 3] = 1;
        off += 4 + len;
    }
}

static void *screen_main(void *arg) {
    session *s = arg;
    int fd = accept_peer(s->scr_listen, &s->peer);
    if (fd < 0) return NULL;
    s->scr_fd = fd;
    uint64_t counter = 0, frames = 0;
    uint8_t header[128], nonce[12];
    bytes config = {0}; /* SPS/PPS, sent with the next frame: a lone config unit has no picture to decode */
    while (!s->scr_stop) {
        if (recv_all(fd, header, 128)) break;
        uint32_t size = (uint32_t)header[0] | (uint32_t)header[1] << 8 | (uint32_t)header[2] << 16 | (uint32_t)header[3] << 24;
        if (size > 8 * 1024 * 1024) break;
        uint8_t *body = malloc(size ? size : 1);
        if (!body || recv_all(fd, body, size)) { free(body); break; }
        int64_t arrival = mono_ns();
        if (header[4] == 0 && size >= 16) { /* encrypted video frame */
            nonce64(nonce, counter++);
            if (chacha_open(s->scr_key, nonce, header, 128, body, size, body)) {
                LOG("airplay: video frame failed to decrypt");
                free(body);
                break;
            }
            size_t n = size - 16;
            length_to_annexb(body, n);
            /* Bytes 8..15: the iPhone's frame time, little-endian NTP 32.32. */
            uint64_t raw = 0;
            for (int i = 7; i >= 0; i--) raw = raw << 8 | header[8 + i];
            int64_t sender = (int64_t)(raw >> 32) * SEC + (int64_t)(((raw & 0xffffffffULL) * SEC) >> 32);
            if (s->v && config.n) {
                bytes_put(&config, body, n);
                video_frame(s->v, config.b, config.n, sender, arrival);
                config.n = 0;
            } else if (s->v) {
                video_frame(s->v, body, n, sender, arrival);
            }
            if (++frames == 1) LOG("airplay: first video frame (%zu bytes)", n);
        } else if (header[4] == 1) { /* codec configuration (avcC) */
            config.n = 0;
            avcc_to_annexb(body, size, &config);
            LOG("airplay: video config %u bytes -> %zu bytes SPS/PPS", size, config.n);
        }
        free(body);
    }
    bytes_free(&config);
    LOG("airplay: screen stream ended");
    if (!s->scr_stop) shutdown(s->fd, SHUT_RDWR); /* lost without TEARDOWN: DiPlay ends the session too */
    return NULL;
}

static void screen_stop(session *s) {
    if (!s->scr_used) return;
    s->scr_stop = 1;
    shutdown(s->scr_listen, SHUT_RDWR);
    if (s->scr_fd >= 0) shutdown(s->scr_fd, SHUT_RDWR);
    pthread_join(s->scr_th, NULL);
    close(s->scr_listen);
    if (s->scr_fd >= 0) close(s->scr_fd);
    s->scr_fd = s->scr_listen = -1;
    video_close(s->v);
    s->v = NULL;
    s->scr_used = 0;
}

/* ---- audio streams (types 100, 101, 102) ---- */

typedef struct {
    AVCodecContext *dec;
    SwrContext *swr;
    AVPacket *pkt;
    AVFrame *fr;
} decoder;

static int decoder_open(decoder *d, int codec, int rate, int channels) {
    memset(d, 0, sizeof *d);
    if (codec == C_PCM) return 0;
    const AVCodec *c = avcodec_find_decoder(codec == C_AAC ? AV_CODEC_ID_AAC : AV_CODEC_ID_OPUS);
    if (!c || !(d->dec = avcodec_alloc_context3(c))) return -1;
    d->dec->sample_rate = rate;
    av_channel_layout_default(&d->dec->ch_layout, channels);
    if (codec == C_AAC) { /* AAC-LC AudioSpecificConfig: object type 2, rate index, channels */
        int idx = rate == 48000 ? 3 : 4;
        d->dec->extradata = av_mallocz(2 + AV_INPUT_BUFFER_PADDING_SIZE);
        d->dec->extradata[0] = (uint8_t)(2 << 3 | idx >> 1);
        d->dec->extradata[1] = (uint8_t)((idx & 1) << 7 | channels << 3);
        d->dec->extradata_size = 2;
    }
    if (avcodec_open2(d->dec, c, NULL) < 0) return -1;
    d->pkt = av_packet_alloc();
    d->fr = av_frame_alloc();
    return 0;
}

static void decoder_close(decoder *d) {
    avcodec_free_context(&d->dec);
    swr_free(&d->swr);
    av_packet_free(&d->pkt);
    av_frame_free(&d->fr);
}

/* Decodes one RTP payload to S16 interleaved and hands it to the jitter buffer. */
static void play_payload(audio_stream *a, decoder *d, audio **out, uint16_t seq, uint8_t *p, size_t n) {
    if (!*out) { /* opened lazily, so an idle stream does not hold the sound card */
        *out = audio_open(a->s->cfg->pcm, a->rate, a->channels, a->start_ms);
        if (!*out) return;
    }
    if (a->codec == C_PCM) {
        for (size_t i = 0; i + 1 < n; i += 2) { uint8_t t = p[i]; p[i] = p[i + 1]; p[i + 1] = t; } /* big-endian */
        audio_packet(*out, seq, (int16_t *)p, (int)(n / (2 * (size_t)a->channels)));
        return;
    }
    d->pkt->data = p;
    d->pkt->size = (int)n;
    if (avcodec_send_packet(d->dec, d->pkt) < 0) return;
    while (avcodec_receive_frame(d->dec, d->fr) == 0) {
        if (!d->swr) {
            AVChannelLayout layout;
            av_channel_layout_default(&layout, a->channels);
            if (swr_alloc_set_opts2(&d->swr, &layout, AV_SAMPLE_FMT_S16, a->rate, &d->fr->ch_layout,
                                    (enum AVSampleFormat)d->fr->format, d->fr->sample_rate, 0, NULL) < 0 ||
                swr_init(d->swr) < 0) {
                LOG("airplay: no resampler for audio type %d", a->type);
                return;
            }
        }
        int cap = swr_get_out_samples(d->swr, d->fr->nb_samples);
        int16_t *pcm = malloc((size_t)cap * (size_t)a->channels * sizeof *pcm);
        if (!pcm) return;
        uint8_t *outp[1] = {(uint8_t *)pcm};
        int got = swr_convert(d->swr, outp, cap, (const uint8_t **)d->fr->extended_data, d->fr->nb_samples);
        if (got > 0) audio_packet(*out, seq, pcm, got);
        free(pcm);
    }
}

static void *audio_main(void *arg) {
    audio_stream *a = arg;
    decoder d;
    if (decoder_open(&d, a->codec, a->rate, a->channels)) {
        LOG("airplay: no decoder for audio type %d", a->type);
        return NULL;
    }
    audio *out = NULL;
    uint8_t wire[4096], nonce[12];
    int64_t last = mono_ns();
    /* When the kernel got each packet off the Wi-Fi card vs when this thread read it: tells a network gap from
       this program stalling. */
    int on = 1;
    setsockopt(a->fd, SOL_SOCKET, SO_TIMESTAMPNS, &on, sizeof on);
    int64_t k_prev = 0, u_prev = 0, k_gap = 0, u_gap = 0, report_at = mono_ns() + 5 * SEC;
    while (!a->stop) {
        char cbuf[CMSG_SPACE(sizeof(struct timespec))];
        struct iovec iov = {wire, sizeof wire};
        struct msghdr mh = {.msg_iov = &iov, .msg_iovlen = 1, .msg_control = cbuf, .msg_controllen = sizeof cbuf};
        ssize_t n = recvmsg(a->fd, &mh, 0);
        int64_t now = mono_ns();
        if (n > 0) {
            for (struct cmsghdr *c = CMSG_FIRSTHDR(&mh); c; c = CMSG_NXTHDR(&mh, c))
                if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SO_TIMESTAMPNS) {
                    struct timespec ts;
                    memcpy(&ts, CMSG_DATA(c), sizeof ts);
                    int64_t k = ts.tv_sec * SEC + ts.tv_nsec;
                    if (k_prev && k - k_prev > k_gap) k_gap = k - k_prev;
                    k_prev = k;
                }
            if (u_prev && now - u_prev > u_gap) u_gap = now - u_prev;
            u_prev = now;
            if (now >= report_at) {
                LOG("audio net type=%d: longest gap on the network %lld ms, in this program %lld ms", a->type,
                    (long long)(k_gap / 1000000), (long long)(u_gap / 1000000));
                k_gap = u_gap = 0;
                report_at = now + 5 * SEC;
            }
        }
        if (a->want_mic && !a->mic && (n > 0 || (a->mic_silent && now - a->setup_ns >= 500000000LL))) {
            if (n <= 0) LOG("airplay: microphone started without downlink audio type=%d audioType=%s", a->type, a->audio_type);
            a->mic = mic_start(&a->mc);
            a->want_mic = 0;
        }
        if (n < 0) {
            if (errno != EAGAIN && errno != EINTR) break;
            if (out && now - last > 2 * SEC) { audio_close(out); out = NULL; } /* free the card for other streams */
            continue;
        }
        /* [12-byte RTP header][ciphertext][16-byte tag][8-byte nonce]; AAD = header bytes 4..11 */
        if (n < 12 + 16 + 8) continue;
        size_t sealed = (size_t)n - 12 - 8;
        memset(nonce, 0, 4);
        memcpy(nonce + 4, wire + n - 8, 8);
        if (chacha_open(a->key, nonce, wire + 4, 8, wire + 12, sealed, wire + 12)) {
            static int bad;
            if (bad++ < 5) LOG("airplay: audio type %d packet of %zd bytes failed to decrypt", a->type, n);
            continue;
        }
        last = now;
        uint32_t sample = (uint32_t)wire[4] << 24 | (uint32_t)wire[5] << 16 | (uint32_t)wire[6] << 8 | wire[7];
        if (!a->started) {
            a->first_sample = sample;
            a->origin_ns = now;
            a->started = 1;
            LOG("airplay: audio type %d (%s) started", a->type, a->audio_type);
        }
        play_payload(a, &d, &out, (uint16_t)(wire[2] << 8 | wire[3]), wire + 12, sealed - 16);
    }
    audio_close(out);
    decoder_close(&d);
    return NULL;
}

static void audio_stop(audio_stream *a) {
    if (!a->used) return;
    a->stop = 1;
    pthread_join(a->th, NULL);
    mic_stop(a->mic);
    a->mic = NULL;
    close(a->fd);
    close(a->ctl_fd);
    a->used = 0;
}

static int stream_key(session *s, uint64_t conn, uint8_t key[32]) {
    const uint8_t *shared = pairing_shared(s->pair);
    char salt[64];
    snprintf(salt, sizeof salt, "DataStream-Salt%llu", (unsigned long long)conn);
    return shared ? hkdf_sha512(key, 32, shared, 32, salt, "DataStream-Output-Encryption-Key") : -1;
}

/* Calls and Siri always record; app audio ("default", e.g. a voice message) only when the iPhone asks for input:
   an explicit input flag or, without one, an uplink dataPort (DiPlay's CarPlayMediaEngine.wantsMicrophone). */
static int wants_mic(const char *atype, const pv *st) {
    if (!strcasecmp(atype, "telephony") || !strcasecmp(atype, "speechRecognition")) return 1;
    if (strcasecmp(atype, "default") && strcasecmp(atype, "compatibility")) return 0;
    const pv *in = pv_get(st, "input");
    if (in && (in->t == PV_BOOL || in->t == PV_INT)) return pv_int_or(in, 0) != 0;
    int64_t port = pv_int_or(pv_get(st, "dataPort"), 0);
    return port > 0 && port < 65536;
}

static void setup_mic(session *s, audio_stream *a, const pv *st, int64_t bits) {
    const uint8_t *shared = pairing_shared(s->pair);
    int64_t port = pv_int_or(pv_get(st, "dataPort"), 0);
    if (!s->cfg->mic || a->type != 100 || !shared || port <= 0 || port > 65535 || !wants_mic(a->audio_type, st)) return;
    mic_config *m = &a->mc;
    memset(m, 0, sizeof *m);
    char salt[64];
    snprintf(salt, sizeof salt, "DataStream-Salt%llu", (unsigned long long)a->conn_id);
    if (hkdf_sha512(m->key, 32, shared, 32, salt, "DataStream-Input-Encryption-Key")) return;
    m->device = audio_capture_device(s->cfg->mic); /* the card itself while CarPlay owns the console */
    m->opus = a->codec == C_OPUS;
    m->rate = a->rate, m->channels = a->channels;
    int64_t fpp = pv_int_or(pv_get(st, "framesPerPacket"), 0);
    m->frame_ms = fpp > 0 ? (int)((fpp * 1000 + a->rate / 2) / a->rate) : mic_pcm_frame_ms(a->rate, a->channels);
    if (m->frame_ms < 5) m->frame_ms = 5;
    if (m->frame_ms > 60) m->frame_ms = 60;
    m->clock_rate = m->opus ? (bits & 0x40000000 ? 48000 : bits & 0x20000000 ? 24000 : bits & 0x10000000 ? 16000 : 48000) : a->rate;
    m->bitrate = bits & 0x40000000 ? 96000 : bits & 0x20000000 ? 64000 : 48000;
    m->payload_type = a->type;
    m->dst = s->peer;
    m->dst.sin6_port = htons((uint16_t)port);
    m->label = a->audio_type;
    a->want_mic = 1;
    a->mic_silent = strcasecmp(a->audio_type, "telephony") != 0;
    a->setup_ns = mono_ns();
    LOG("airplay: microphone for audioType=%s on uplink port %lld (%s)", a->audio_type, (long long)port,
        m->opus ? "Opus" : "PCM");
}

static pv *setup_audio(session *s, int type, const pv *st) {
    const char *atype = pv_str_or(pv_get(st, "audioType"), "default");
    uint64_t conn = pv_uint_or(pv_get(st, "streamConnectionID"), 0);
    int64_t bits = pv_int_or(pv_get(st, "audioFormat"), 0);
    pthread_mutex_lock(&s->mu);
    audio_stream *a = NULL;
    for (int i = 0; i < MAX_AUDIO; i++) /* the same (type, audioType) replaces the previous stream */
        if (s->audio[i].used && s->audio[i].type == type && !strcasecmp(s->audio[i].audio_type, atype)) audio_stop(&s->audio[i]);
    for (int i = 0; i < MAX_AUDIO && !a; i++) if (!s->audio[i].used) a = &s->audio[i];
    pthread_mutex_unlock(&s->mu);
    if (!a) return NULL;
    memset(a, 0, sizeof *a);
    a->s = s;
    a->type = type;
    a->conn_id = conn;
    snprintf(a->audio_type, sizeof a->audio_type, "%s", atype);
    static const struct { int64_t bit; int rate, ch; } pcm[] = {
        {0x4, 8000, 1}, {0x8, 8000, 2}, {0x10, 16000, 1}, {0x20, 16000, 2}, {0x40, 24000, 1}, {0x80, 24000, 2},
        {0x100, 32000, 1}, {0x200, 32000, 2}, {0x400, 44100, 1}, {0x800, 44100, 2}, {0x4000, 48000, 1}, {0x8000, 48000, 2}};
    a->codec = C_PCM, a->rate = 44100, a->channels = 2;
    if (bits & 0x70000000) a->codec = C_OPUS, a->rate = 48000, a->channels = 1;
    else if (bits & 0xc00000) a->codec = C_AAC, a->rate = bits & 0x800000 ? 48000 : 44100, a->channels = 2;
    else for (size_t i = 0; i < sizeof pcm / sizeof pcm[0]; i++) if (bits == pcm[i].bit) a->rate = pcm[i].rate, a->channels = pcm[i].ch;
    /* DiPlay's buffers: music outlasts Wi-Fi gaps; calls start a little later over Wi-Fi; prompts stay short. */
    int media = type == ST_MAIN_HIGH_AUDIO || !strcasecmp(atype, "media");
    /* 500 ms: DiPlay's "more stable" wireless preset; the iPhone pauses its music packets for up to ~460 ms */
    a->start_ms = media ? (s->cfg->wireless ? 500 : 150) : !strcasecmp(atype, "telephony") && s->cfg->wireless ? 120 : 40;
    setup_mic(s, a, st, bits);
    int dport = 0, cport = 0;
    if (stream_key(s, conn, a->key) || (a->fd = listen_any(SOCK_DGRAM, &dport)) < 0) return NULL;
    if ((a->ctl_fd = listen_any(SOCK_DGRAM, &cport)) < 0) { close(a->fd); return NULL; }
    int rcvbuf = 512 * 1024; /* keep Wi-Fi bursts in the kernel while decoding */
    setsockopt(a->fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof rcvbuf);
    struct timeval tv = {0, 500000};
    setsockopt(a->fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    a->used = 1;
    pthread_create(&a->th, NULL, audio_main, a);
    LOG("airplay: audio stream type=%d audioType=%s codec=%s %d Hz x%d buffer=%d ms", type, atype,
        a->codec == C_AAC ? "AAC" : a->codec == C_OPUS ? "Opus" : "PCM", a->rate, a->channels, a->start_ms);
    return pv_set(pv_set(pv_set(pv_set(pv_dict(), "type", pv_int(type)), "dataPort", pv_int(dport)), "controlPort",
                         pv_int(cport)), "streamConnectionID", pv_uint(conn));
}

/* iAP2 inside the AirPlay data stream (type 130, DiPlay's IapTunnel + AirPlayIapTunnelStream).
 * In: [2-byte LE length][ChaCha20-Poly1305 frame] carrying 32-byte-header packages; "comm" packages hold
 * iAP2 link bytes. Out: iAP2 link bytes go back as iAPSendMessage commands on the event channel. */
typedef struct {
    session *s;
    int fd;
    frame_cipher in;
    bytes enc, plain, iap;
} tunnel;

static long tunnel_read(void *ctx, uint8_t *buf, size_t n, int timeout_ms) {
    tunnel *t = ctx;
    while (!t->iap.n) {
        struct pollfd pfd = {t->fd, POLLIN, 0};
        int r = poll(&pfd, 1, timeout_ms);
        if (r == 0) return 0;
        uint8_t chunk[16384];
        ssize_t got = r > 0 ? recv(t->fd, chunk, sizeof chunk, 0) : -1;
        if (got <= 0 || t->s->data_stop) return -1;
        bytes_put(&t->enc, chunk, (size_t)got);
        if (frame_decrypt(&t->in, &t->enc, &t->plain)) { LOG("airplay: iAP tunnel decrypt failed"); return -1; }
        while (t->plain.n >= 32) {
            uint32_t size = (uint32_t)t->plain.b[0] << 24 | (uint32_t)t->plain.b[1] << 16 | (uint32_t)t->plain.b[2] << 8 | t->plain.b[3];
            if (size < 32 || size > 4 * 1024 * 1024) { LOG("airplay: bad iAP tunnel package"); return -1; }
            if (t->plain.n < size) break;
            if (!memcmp(t->plain.b + 16, "comm", 4)) bytes_put(&t->iap, t->plain.b + 32, size - 32);
            bytes_consume(&t->plain, size);
        }
    }
    size_t k = t->iap.n < n ? t->iap.n : n;
    memcpy(buf, t->iap.b, k);
    bytes_consume(&t->iap, k);
    return (long)k;
}

static int tunnel_write(void *ctx, const uint8_t *buf, size_t n) {
    tunnel *t = ctx;
    for (int tries = 0; tries < 100; tries++) { /* the event channel may still be connecting */
        pv *cmd = pv_set(pv_set(pv_dict(), "type", pv_str("iAPSendMessage")), "params",
                         pv_set(pv_dict(), "data", pv_data(buf, n)));
        if (!send_command(t->s, cmd, NULL)) return 0;
        if (t->s->data_stop) return -1;
        usleep(100000);
    }
    return -1;
}

static void *data_main(void *arg) {
    session *s = arg;
    int fd = accept_peer(s->data_listen, &s->peer);
    if (fd < 0) return NULL;
    s->data_fd = fd;
    if (!s->cfg->iap2) {
        uint8_t buf[4096]; /* no iAP2 configured (tests, wired without iAP2): drain */
        while (!s->data_stop && recv(fd, buf, sizeof buf, 0) > 0) {}
        return NULL;
    }
    tunnel t = {.s = s, .fd = fd};
    memset(&t.in, 0, sizeof t.in);
    memcpy(t.in.rk, s->data_key, 32);
    /* The accessory starts the tunnel link, without acknowledgements, like USB. */
    iap2_run(s->cfg->iap2, "tunnel", 1, 1, tunnel_read, tunnel_write, &t);
    bytes_free(&t.enc);
    bytes_free(&t.plain);
    bytes_free(&t.iap);
    return NULL;
}

static void data_stop(session *s) {
    if (!s->data_used) return;
    s->data_stop = 1;
    shutdown(s->data_listen, SHUT_RDWR);
    if (s->data_fd >= 0) shutdown(s->data_fd, SHUT_RDWR);
    pthread_join(s->data_th, NULL);
    close(s->data_listen);
    if (s->data_fd >= 0) close(s->data_fd);
    s->data_fd = s->data_listen = -1;
    s->data_used = 0;
}

/* ---- /info ---- */

static const uint8_t KNOB_DESC[] = {
    0x05, 0x01, 0x09, 0x08, 0xa1, 0x01, 0x05, 0x09, 0x09, 0x01, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81,
    0x02, 0x05, 0x0c, 0x0a, 0x23, 0x02, 0x0a, 0x24, 0x02, 0x95, 0x02, 0x81, 0x02, 0x95, 0x05, 0x81, 0x01, 0x05, 0x01,
    0x09, 0x01, 0xa1, 0x00, 0x09, 0x30, 0x09, 0x31, 0x15, 0x81, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x02, 0x81, 0x02, 0xc0,
    0x09, 0x38, 0x15, 0x81, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x01, 0x81, 0x06, 0xc0};
static const uint8_t MEDIA_DESC[] = {
    0x05, 0x0c, 0x09, 0x01, 0xa1, 0x01, 0x15, 0x00, 0x25, 0x06, 0x05, 0x0c, 0x0a, 0x00, 0x00, 0x0a, 0xb0, 0x00, 0x0a,
    0xb1, 0x00, 0x0a, 0xcd, 0x00, 0x0a, 0xb5, 0x00, 0x0a, 0xb6, 0x00, 0x0a, 0x9e, 0x02, 0x75, 0x08, 0x95, 0x01, 0x81,
    0x00, 0xc0};
static const uint8_t TELEPHONY_DESC[] = {
    0x05, 0x0b, 0x09, 0x07, 0xa1, 0x01, 0x15, 0x00, 0x25, 0x11, 0x05, 0x0b, 0x09, 0x00, 0x09, 0x20, 0x09, 0x21, 0x09,
    0x26, 0x09, 0x2f, 0x09, 0xb0, 0x09, 0xb1, 0x09, 0xb2, 0x09, 0xb3, 0x09, 0xb4, 0x09, 0xb5, 0x09, 0xb6, 0x09, 0xb7,
    0x09, 0xb8, 0x09, 0xb9, 0x09, 0xba, 0x09, 0xbb, 0x05, 0x07, 0x09, 0x2a, 0x75, 0x08, 0x95, 0x01, 0x81, 0x00, 0xc0};

static pv *hid_device(int uid, const char *name, const uint8_t *desc, size_t n) {
    char uuid[16];
    snprintf(uuid, sizeof uuid, "%x", uid);
    pv *d = pv_dict();
    pv_set(d, "hidProductID", pv_int(1));
    pv_set(d, "hidVendorID", pv_int(2));
    pv_set(d, "hidCountryCode", pv_int(0));
    pv_set(d, "uuid", pv_str(uuid));
    pv_set(d, "name", pv_str(name));
    pv_set(d, "displayUUID", pv_str(MAIN_UUID));
    pv_set(d, "hidDescriptor", pv_data(desc, n));
    return d;
}

static pv *touch_device(int w, int h) {
    uint8_t d[6 + 2 * 54 + 1];
    static const uint8_t head[] = {0x05, 0x0d, 0x09, 0x04, 0xa1, 0x01};
    size_t k = 0;
    memcpy(d, head, 6);
    k = 6;
    for (int finger = 0; finger < 2; finger++) {
        const uint8_t f[] = {0x05, 0x0d, 0x09, 0x22, 0xa1, 0x02, 0x09, 0x38, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02,
                             0x15, 0x00, 0x25, 0x01, 0x09, 0x33, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02, 0x95, 0x07,
                             0x81, 0x03, 0x05, 0x01, 0x26, (uint8_t)w, (uint8_t)(w >> 8), 0x09, 0x30, 0x75, 0x10,
                             0x95, 0x01, 0x81, 0x02, 0x26, (uint8_t)h, (uint8_t)(h >> 8), 0x09, 0x31, 0x81, 0x02, 0xc0};
        memcpy(d + k, f, sizeof f);
        k += sizeof f;
    }
    d[k++] = 0xc0;
    return hid_device(TOUCH_UID, "xcertplay Touchscreen", d, k);
}

static pv *resource(int id) {
    pv *r = pv_dict();
    pv_set(r, "resourceID", pv_int(id));
    pv_set(r, "transferType", pv_int(1));
    pv_set(r, "transferPriority", pv_int(100));
    pv_set(r, "takeConstraint", pv_int(100));
    pv_set(r, "borrowConstraint", pv_int(100));
    pv_set(r, "unborrowConstraint", pv_int(100));
    return r;
}

static pv *fmt(int type, const char *atype, int out) {
    return pv_set(pv_set(pv_set(pv_dict(), "type", pv_int(type)), "audioType", pv_str(atype)), "audioOutputFormats",
                  pv_int(out));
}

static pv *build_info(const ap_config *c) {
    pv *info = pv_dict();
    pv_set(info, "sourceVersion", pv_str(c->source_version));
    pv_set(info, "features", pv_int(FEATURES));
    pv_set(info, "statusFlags", pv_int(4));
    pv_set(info, "model", pv_str(c->model));
    pv_set(info, "manufacturer", pv_str(c->manufacturer));
    pv_set(info, "deviceID", pv_str(c->device_id));
    pv_set(info, "bluetoothIDs", pv_add(pv_array(), pv_str(c->bt_mac)));
    pv_set(info, "name", pv_str(c->name));
    /* The car button in CarPlay's dock (DiPlay: oemIcons, a square PNG of at most 192 pixels); tapping it sends
       requestUI. */
    if (c->oem_icon && c->oem_icon_len) {
        pv_set(info, "oemIconVisible", pv_bool(1));
        pv_set(info, "oemIconLabel", pv_str(c->oem_label ? c->oem_label : c->name));
        pv *icon = pv_dict();
        pv_set(icon, "imageData", pv_data(c->oem_icon, c->oem_icon_len));
        pv_set(icon, "widthPixels", pv_int(c->oem_icon_px));
        pv_set(icon, "heightPixels", pv_int(c->oem_icon_px));
        pv_set(icon, "prerendered", pv_bool(1));
        pv_set(info, "oemIcons", pv_add(pv_array(), icon));
    }
    pv_set(info, "rightHandDrive", pv_bool(c->right_hand_drive));
    pv_set(info, "keepAliveLowPower", pv_bool(0));
    pv_set(info, "keepAliveSendStatsAsBody", pv_bool(0));

    pv *modes = pv_dict(), *states = pv_array();
    pv_set(modes, "resources", pv_add(pv_add(pv_array(), resource(1)), resource(2)));
    pv_add(states, pv_set(pv_set(pv_dict(), "appStateID", pv_int(2)), "state", pv_bool(0)));
    pv_add(states, pv_set(pv_set(pv_dict(), "appStateID", pv_int(1)), "speechMode", pv_int(-1)));
    pv_add(states, pv_set(pv_set(pv_dict(), "appStateID", pv_int(3)), "state", pv_bool(0)));
    pv_set(modes, "appStates", states);
    pv_set(info, "modes", modes);

    pv *lat = pv_array();
    static const struct { int type; const char *atype; } lats[] = {
        {100, NULL}, {100, "default"}, {100, "media"}, {100, "telephony"}, {100, "speechRecognition"},
        {100, "alert"}, {101, NULL}, {101, "default"}, {102, "default"}};
    for (size_t i = 0; i < sizeof lats / sizeof lats[0]; i++) {
        pv *e = pv_set(pv_set(pv_set(pv_dict(), "type", pv_int(lats[i].type)), "inputLatencyMicros", pv_int(0)),
                       "outputLatencyMicros", pv_int(0));
        if (lats[i].atype) pv_set(e, "audioType", pv_str(lats[i].atype));
        pv_add(lat, e);
    }
    pv_set(info, "audioLatencies", lat);

    /* 48 kHz entertainment; with a microphone, input formats as DiPlay's AirPlayInfoPlist.audioFormats: PCM mono
       (plus Opus when it can be encoded) on the streams that record. */
    int pcm = 0x3fc | 0xc000, pcm_mono = 0x154 | 0x4000, opus = 0x70000000, aac = 0x800000;
    int mic_on = c->mic != NULL, in_pcm = pcm_mono, in_wireless = pcm_mono | (mic_opus_available() ? opus : 0);
    pv *f = pv_array();
    pv_add(f, mic_on ? pv_set(fmt(100, "compatibility", pcm), "audioInputFormats", pv_int(in_pcm)) : fmt(100, "compatibility", pcm));
    pv_add(f, fmt(101, "compatibility", pcm));
    pv_add(f, mic_on ? pv_set(fmt(100, "default", pcm | opus), "audioInputFormats", pv_int(in_wireless)) : fmt(100, "default", pcm | opus));
    pv_add(f, fmt(100, "alert", pcm | opus));
    pv_add(f, fmt(100, "media", pcm));
    pv_add(f, mic_on ? pv_set(fmt(100, "telephony", pcm_mono | opus), "audioInputFormats", pv_int(in_wireless)) : fmt(100, "telephony", pcm_mono | opus));
    pv_add(f, mic_on ? pv_set(fmt(100, "speechRecognition", pcm_mono | opus), "audioInputFormats", pv_int(in_wireless)) : fmt(100, "speechRecognition", pcm_mono | opus));
    pv_add(f, fmt(101, "default", pcm | opus));
    pv_add(f, fmt(102, "media", aac));
    pv_set(info, "audioFormats", f);
    pv_set(info, "extendedFeatures", pv_add(pv_add(pv_array(), pv_str("vocoderInfo")), pv_str("enhancedRequestCarUI")));

    pv *disp = pv_dict();
    pv_set(disp, "uuid", pv_str(MAIN_UUID));
    pv_set(disp, "type", pv_int(ST_MAIN_SCREEN));
    pv_set(disp, "maxFPS", pv_int(c->fps));
    pv_set(disp, "widthPixels", pv_int(c->width));
    pv_set(disp, "heightPixels", pv_int(c->height));
    pv_set(disp, "widthPhysical", pv_int(c->width_mm));
    pv_set(disp, "heightPhysical", pv_int(c->height_mm));
    pv_set(disp, "features", pv_int(0x08 | 0x02)); /* high-fidelity touch, knobs */
    pv_set(disp, "primaryInputDevice", pv_int(1));
    static const char *appearance[] = {"uiAppearanceMode", "uiAppearanceSetting", "mapAppearanceMode", "mapAppearanceSetting"};
    for (int i = 0; i < 4; i++) pv_set(disp, appearance[i], pv_int(0));
    pv *safe = pv_dict();
    pv_set(safe, "widthPixels", pv_int(c->width));
    pv_set(safe, "heightPixels", pv_int(c->height));
    pv_set(safe, "originXPixels", pv_int(0));
    pv_set(safe, "originYPixels", pv_int(0));
    pv_set(safe, "drawUIOutsideSafeArea", pv_bool(1));
    pv *area = pv_dict();
    pv_set(area, "widthPixels", pv_int(c->width));
    pv_set(area, "heightPixels", pv_int(c->height));
    pv_set(area, "originXPixels", pv_int(0));
    pv_set(area, "originYPixels", pv_int(0));
    pv_set(area, "safeArea", safe);
    pv_set(disp, "viewAreas", pv_add(pv_array(), area));
    pv_set(disp, "initialViewArea", pv_int(0));
    pv_set(info, "displays", pv_add(pv_array(), disp));

    pv *hid = pv_array();
    pv_add(hid, touch_device(c->width, c->height));
    pv_add(hid, hid_device(KNOB_UID, "xcertplay Knob", KNOB_DESC, sizeof KNOB_DESC));
    pv_add(hid, hid_device(MEDIA_UID, "xcertplay Media", MEDIA_DESC, sizeof MEDIA_DESC));
    pv_add(hid, hid_device(TELEPHONY_UID, "xcertplay Telephony", TELEPHONY_DESC, sizeof TELEPHONY_DESC));
    pv_set(info, "hidDevices", hid);
    return info;
}

/* ---- request handlers ---- */

static pv *setup_streams(session *s, const pv *streams) {
    pv *result = pv_array();
    for (size_t i = 0; streams->t == PV_ARRAY && i < streams->n; i++) {
        const pv *st = streams->items[i];
        int type = (int)pv_int_or(pv_get(st, "type"), -1);
        if (type == ST_MAIN_SCREEN) {
            screen_stop(s);
            int port = 0;
            uint64_t conn = pv_uint_or(pv_get(st, "streamConnectionID"), 0);
            if (stream_key(s, conn, s->scr_key) || (s->scr_listen = listen_any(SOCK_STREAM, &port)) < 0) continue;
            s->v = video_open(s->cfg->fbdev, s->cfg->fps, request_keyframe, s);
            if (!s->v) LOG("airplay: no video output; frames will be dropped");
            s->scr_fd = -1;
            s->scr_stop = 0;
            s->scr_used = 1;
            pthread_create(&s->scr_th, NULL, screen_main, s);
            LOG("airplay: screen stream on port %d", port);
            ui_status_running(s->cfg->wireless ? "wireless" : "USB");
            pv_add(result, pv_set(pv_set(pv_dict(), "type", pv_int(type)), "dataPort", pv_int(port)));
        } else if (type == ST_MAIN_AUDIO || type == ST_ALT_AUDIO || type == ST_MAIN_HIGH_AUDIO) {
            pv *r = setup_audio(s, type, st);
            if (r) pv_add(result, r);
        } else if (type == ST_DATA) {
            const char *uuid = pv_str_or(pv_get(st, "clientTypeUUID"), "");
            LOG("airplay: data stream uuid=%s", uuid);
            if (strcasecmp(uuid, "E9459FD0-BCAD-4C45-820F-1E72447EF2F2")) continue; /* only the iAP2 tunnel */
            int port = 0;
            data_stop(s);
            /* The tunnel key is salted with the stream's seed, not its connection ID. */
            const uint8_t *shared = pairing_shared(s->pair);
            char salt[64];
            snprintf(salt, sizeof salt, "DataStream-Salt%llu", (unsigned long long)pv_uint_or(pv_get(st, "seed"), 0));
            if (!shared || hkdf_sha512(s->data_key, 32, shared, 32, salt, "DataStream-Output-Encryption-Key")) continue;
            if ((s->data_listen = listen_any(SOCK_STREAM, &port)) < 0) continue;
            s->data_fd = -1;
            s->data_stop = 0;
            s->data_used = 1;
            pthread_create(&s->data_th, NULL, data_main, s);
            pv *r = pv_set(pv_set(pv_set(pv_dict(), "type", pv_int(ST_DATA)), "streamID", pv_int(1)), "dataPort", pv_int(port));
            const pv *conn = pv_get(st, "streamConnectionID");
            if (conn) pv_set(r, "streamConnectionID", pv_uint(pv_uint_or(conn, 0)));
            pv_add(result, r);
        } else {
            LOG("airplay: declined stream type %d", type); /* alt screen and buffered audio are not offered */
        }
    }
    return pv_set(pv_dict(), "streams", result);
}

static pv *setup_session(session *s, const pv *body) {
    LOG("airplay: iPhone '%s' model %s iOS %s", pv_str_or(pv_get(body, "name"), "?"),
        pv_str_or(pv_get(body, "model"), "?"), pv_str_or(pv_get(body, "osVersion"), "?"));
    int timing = (int)pv_int_or(pv_get(body, "timingPort"), 0), ev_port = 0;
    pv *r = pv_dict();
    if (!s->ntp.run) {
        int port = ntp_start(&s->ntp, &s->peer, timing);
        if (port > 0) pv_set(r, "timingPort", pv_int(port));
    }
    if (!s->ev_started && (s->ev_listen = listen_any(SOCK_STREAM, &ev_port)) >= 0) {
        s->ev_started = 1;
        pthread_create(&s->ev_th, NULL, event_main, s);
        pv_set(r, "eventPort", pv_int(ev_port));
    }
    if (pv_int_or(pv_get(body, "keepAliveLowPower"), 0) && s->keepalive_fd < 0) {
        int port = 0; /* the iPhone only needs somewhere to send keep-alives; the kernel drops them */
        if ((s->keepalive_fd = listen_any(SOCK_DGRAM, &port)) >= 0) pv_set(r, "keepAlivePort", pv_int(port));
    }
    pv_set(r, "enabledFeatures", pv_add(pv_add(pv_array(), pv_str("iAPChannel")), pv_str("viewAreas")));
    return r;
}

static pv *feedback(session *s) {
    pv *streams = pv_array();
    int64_t now = mono_ns();
    pthread_mutex_lock(&s->mu);
    for (int i = 0; i < MAX_AUDIO; i++) {
        audio_stream *a = &s->audio[i];
        if (!a->used) continue;
        pv *e = pv_set(pv_set(pv_dict(), "type", pv_int(a->type)), "sampleRate", pv_int(a->rate));
        if (a->started) {
            double elapsed = (double)(now - a->origin_ns) / 1e9;
            uint32_t sample_time = a->first_sample + (uint32_t)llround(elapsed * a->rate);
            pv_set(e, "streamConnectionID", pv_uint(a->conn_id));
            pv_set(e, "timestamp", pv_uint(ntp_now(&s->ntp)));
            pv_set(e, "timestampRawNs", pv_int(now));
            pv_set(e, "sampleTime", pv_int(sample_time));
        }
        pv_add(streams, e);
    }
    pthread_mutex_unlock(&s->mu);
    if (!streams->n) { pv_free(streams); return NULL; }
    return pv_set(pv_dict(), "streams", streams);
}

static void teardown(session *s, const pv *body) {
    const pv *streams = pv_get(body, "streams");
    int all = !streams || streams->t != PV_ARRAY || !streams->n;
    for (size_t i = 0; !all && i < streams->n; i++) {
        int type = (int)pv_int_or(pv_get(streams->items[i], "type"), -1);
        LOG("airplay: TEARDOWN type %d", type);
        if (type == ST_MAIN_SCREEN) screen_stop(s);
        else if (type == ST_DATA) data_stop(s);
        else {
            pthread_mutex_lock(&s->mu); /* feedback reads the audio table */
            for (int k = 0; k < MAX_AUDIO; k++)
                if (s->audio[k].used && s->audio[k].type == type) audio_stop(&s->audio[k]);
            pthread_mutex_unlock(&s->mu);
        }
    }
    if (all) {
        LOG("airplay: TEARDOWN all streams");
        screen_stop(s);
        data_stop(s);
        pthread_mutex_lock(&s->mu);
        for (int k = 0; k < MAX_AUDIO; k++) audio_stop(&s->audio[k]);
        pthread_mutex_unlock(&s->mu);
    }
}

static void handle(session *s, const rtsp_req *r, bytes *out) {
    const char *path = r->path, *m = r->method;
    size_t plen = strlen(path);
#define ENDS(x) (plen >= sizeof(x) - 1 && !strcasecmp(path + plen - (sizeof(x) - 1), x))
    if (!strcmp(m, "SETUP")) {
        pv *body = bplist_decode(r->body, r->blen);
        if (!body || body->t != PV_DICT) { pv_free(body); rtsp_reply(out, r, 400, NULL, NULL, 0); return; }
        const pv *streams = pv_get(body, "streams");
        reply_plist(out, r, streams ? setup_streams(s, streams) : setup_session(s, body));
        pv_free(body);
    } else if (!strcmp(m, "TEARDOWN")) {
        pv *body = bplist_decode(r->body, r->blen);
        teardown(s, body);
        pv_free(body);
        rtsp_reply(out, r, 200, NULL, NULL, 0);
    } else if (!strcmp(m, "RECORD")) {
        LOG("airplay: session active");
        rtsp_reply(out, r, 200, NULL, NULL, 0);
    } else if (ENDS("/pair-setup") || ENDS("/pair-verify")) {
        bytes resp = {0};
        if (ENDS("/pair-setup")) pairing_setup(s->pair, r->body, r->blen, &resp);
        else pairing_verify(s->pair, r->body, r->blen, &resp);
        rtsp_reply(out, r, 200, "application/pairing+tlv8", resp.b, resp.n);
        bytes_free(&resp);
    } else if (ENDS("/auth-setup")) {
        bytes resp = {0};
        if (!mfi_auth_setup(s->cfg->mfi, r->body, r->blen, &resp)) {
            rtsp_reply(out, r, 200, "application/octet-stream", resp.b, resp.n);
            LOG("airplay: MFi auth-setup answered");
        } else {
            rtsp_reply(out, r, 400, NULL, NULL, 0);
            LOG("airplay: MFi auth-setup failed (%s)", s->cfg->mfi ? "signing failed" : "no MFi source configured");
        }
        bytes_free(&resp);
    } else if (ENDS("/info")) {
        reply_plist(out, r, build_info(s->cfg));
    } else if (!strcmp(m, "POST") && ENDS("/command")) {
        pv *body = bplist_decode(r->body, r->blen);
        const char *type = pv_str_or(pv_get(body, "type"), "?");
        LOG("airplay: command %s", type);
        /* The car button in CarPlay's dock: back to the head unit's own screen (DiPlay's onHostUiRequested). */
        if (!strcmp(type, "requestUI")) video_hide();
#ifdef HAVE_BT
        if (!strcasecmp(type, "disableBluetooth") && s->cfg->wireless && !bt_handed_off) {
            bt_handed_off = 1;
            pthread_t th;
            if (!pthread_create(&th, NULL, bt_handoff, NULL)) pthread_detach(th);
        }
#endif
        pv_free(body);
        rtsp_reply(out, r, 200, NULL, NULL, 0);
    } else if (!strcmp(m, "POST") && ENDS("/feedback")) {
        pv *fb = feedback(s);
        if (fb) reply_plist(out, r, fb);
        else rtsp_reply(out, r, 200, NULL, NULL, 0);
    } else {
        rtsp_reply(out, r, 200, NULL, NULL, 0);
    }
#undef ENDS
}

/* ---- session ---- */

static void session_run(session *s) {
    bytes enc = {0}, plain = {0};
    uint8_t buf[16384];
    for (;;) {
        ssize_t n = recv(s->fd, buf, sizeof buf, 0);
        if (n <= 0) break;
        if (s->ctl_on) {
            bytes_put(&enc, buf, (size_t)n);
            if (frame_decrypt(&s->ctl, &enc, &plain)) { LOG("airplay: control decrypt failed"); break; }
        } else {
            bytes_put(&plain, buf, (size_t)n);
        }
        rtsp_req r;
        int k;
        while ((k = rtsp_parse(plain.b, plain.n, &r)) == 1) {
            if (strcasecmp(r.path + (strlen(r.path) > 9 ? strlen(r.path) - 9 : 0), "/feedback"))
                LOG("airplay: %s %s (%zu bytes)", r.method, r.path, r.blen);
            bytes resp = {0}, wire = {0};
            handle(s, &r, &resp);
            bytes_consume(&plain, r.total); /* after handle: r.body points into plain */
            int bad = s->ctl_on ? frame_encrypt(&s->ctl, resp.b, resp.n, &wire) || send_all(s->fd, wire.b, wire.n)
                                : send_all(s->fd, resp.b, resp.n);
            bytes_free(&resp);
            bytes_free(&wire);
            if (bad) goto done;
            if (!s->ctl_on && pairing_verified(s->pair)) {
                /* Our read key is the iPhone's write key and vice versa. */
                frame_cipher_init(&s->ctl, pairing_shared(s->pair), "Control-Salt", "Control-Write-Encryption-Key",
                                  "Control-Read-Encryption-Key");
                s->ctl_on = 1;
                LOG("airplay: control channel encrypted");
            }
        }
        if (k < 0) { LOG("airplay: oversized control message"); break; }
    }
done:
    bytes_free(&enc);
    bytes_free(&plain);
}

static void session_close(session *s) {
    pthread_mutex_lock(&current_mu);
    if (current == s) current = NULL;
    pthread_mutex_unlock(&current_mu);
    screen_stop(s);
    data_stop(s);
    for (int k = 0; k < MAX_AUDIO; k++) audio_stop(&s->audio[k]);
    if (s->ev_started) {
        shutdown(s->ev_listen, SHUT_RDWR);
        pthread_mutex_lock(&s->ev_mu);
        if (s->ev_fd >= 0) shutdown(s->ev_fd, SHUT_RDWR);
        pthread_mutex_unlock(&s->ev_mu);
        pthread_join(s->ev_th, NULL);
        close(s->ev_listen);
        if (s->ev_fd >= 0) close(s->ev_fd);
    }
    ntp_stop(&s->ntp);
    if (s->keepalive_fd >= 0) close(s->keepalive_fd);
    kill_fd(&s->fd);
    pairing_free(s->pair);
    free(s);
}

static void *session_main(void *arg) {
    session *s = arg;
    char host[INET6_ADDRSTRLEN];
    inet_ntop(AF_INET6, &s->peer.sin6_addr, host, sizeof host);
    LOG("airplay: control connection from %s", host);
    session_run(s);
    LOG("airplay: session from %s ended", host);
#ifdef HAVE_BT
    if (bt_handed_off) { bt_handed_off = 0; bt_set_enabled(1); } /* the next connection bootstraps over Bluetooth */
#endif
    session_close(s);
    ui_status_ready();
    return NULL;
}

int airplay_serve(const ap_config *cfg, int port) {
    int lfd = listen_any(SOCK_STREAM, &port);
    if (lfd < 0) { LOG("airplay: cannot listen on port %d: %s", port, strerror(errno)); return -1; }
    LOG("airplay: listening on port %d as '%s' (%s), %dx%d@%d", port, cfg->name, cfg->device_id, cfg->width,
        cfg->height, cfg->fps);
    for (;;) {
        session *s = calloc(1, sizeof *s);
        if (!s) return -1;
        socklen_t len = sizeof s->peer;
        s->fd = accept(lfd, (struct sockaddr *)&s->peer, &len);
        if (s->fd < 0) { free(s); if (errno == EINTR) continue; return -1; }
        int on = 1;
        setsockopt(s->fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
        /* A pulled cable or a phone out of Wi-Fi range sends no FIN: without these the session (decoder,
           buffers, the screen) would wait forever. Idle 5 s, then 3 probes 2 s apart; unacked data 10 s. */
        int idle = 5, intvl = 2, cnt = 3;
        unsigned user_timeout = 10000;
        setsockopt(s->fd, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof on);
#ifdef TCP_KEEPIDLE
        setsockopt(s->fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof idle);
        setsockopt(s->fd, IPPROTO_TCP, TCP_KEEPINTVL, &intvl, sizeof intvl);
        setsockopt(s->fd, IPPROTO_TCP, TCP_KEEPCNT, &cnt, sizeof cnt);
#endif
#ifdef TCP_USER_TIMEOUT
        setsockopt(s->fd, IPPROTO_TCP, TCP_USER_TIMEOUT, &user_timeout, sizeof user_timeout);
#endif
        (void)idle, (void)intvl, (void)cnt, (void)user_timeout;
        s->cfg = cfg;
        s->pair = pairing_new(&cfg->id, cfg->state_dir);
        s->ev_fd = s->scr_fd = s->scr_listen = s->data_fd = s->data_listen = s->keepalive_fd = -1;
        pthread_mutex_init(&s->mu, NULL);
        pthread_mutex_init(&s->ev_mu, NULL);
        pthread_mutex_lock(&current_mu);
        session *old = current;
        current = s;
        pthread_mutex_unlock(&current_mu);
        if (old) shutdown(old->fd, SHUT_RDWR); /* one iPhone at a time: the newest wins */
        pthread_t th;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        pthread_create(&th, &attr, session_main, s);
        pthread_attr_destroy(&attr);
    }
}

void airplay_disconnect(void) {
    pthread_mutex_lock(&current_mu);
    if (current) shutdown(current->fd, SHUT_RDWR);
    pthread_mutex_unlock(&current_mu);
}

int airplay_touch(int slot, int down, double x, double y) {
    static uint8_t report[12] = {0, 0, 0, 0, 0, 0, 1};
    if (slot < 0 || slot > 1) return -1;
    pthread_mutex_lock(&current_mu);
    session *s = current;
    int r = -1;
    if (s) {
        int px = (int)lround((x < 0 ? 0 : x > 1 ? 1 : x) * s->cfg->width);
        int py = (int)lround((y < 0 ? 0 : y > 1 ? 1 : y) * s->cfg->height);
        uint8_t *f = report + slot * 6; /* [slot][down][x LE16][y LE16] per finger */
        f[0] = (uint8_t)slot;
        f[1] = (uint8_t)!!down;
        f[2] = (uint8_t)px, f[3] = (uint8_t)(px >> 8);
        f[4] = (uint8_t)py, f[5] = (uint8_t)(py >> 8);
        r = send_hid(s, TOUCH_UID, report, sizeof report);
    }
    pthread_mutex_unlock(&current_mu);
    return r;
}

void airplay_device_id(ap_config *cfg) {
    const uint8_t *p = cfg->id.pub;
    snprintf(cfg->device_id, sizeof cfg->device_id, "%02X:%02X:%02X:%02X:%02X:%02X", (p[0] | 0x02) & 0xfe, p[1], p[2],
             p[3], p[4], p[5]);
}
