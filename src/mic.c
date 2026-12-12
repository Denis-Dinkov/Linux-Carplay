#include "mic.h"
#include "crypto.h"
#include "util.h"

#include <alsa/asoundlib.h>
#include <libavcodec/avcodec.h>
#include <pthread.h>
#include <sys/socket.h>
#include <unistd.h>

#define RTP_HEADER 12
#define TAG 16
#define NONCE 8
#define OPUS_RATE 48000
#define OPUS_SAMPLES 960 /* 20 ms at 48 kHz */

struct mic {
    mic_config c;
    pthread_t th;
    volatile int stop;
    int fd;
    uint16_t seq;
    uint32_t ts;
    uint64_t nonce;
    int sent, failed;
};

static const AVCodec *opus_encoder(void) {
    const AVCodec *c = avcodec_find_encoder_by_name("libopus");
    return c ? c : avcodec_find_encoder(AV_CODEC_ID_OPUS);
}

int mic_opus_available(void) { return opus_encoder() != NULL; }

int mic_pcm_frame_ms(int rate, int channels) {
    static const int ms[] = {20, 10, 5};
    for (int i = 0; i < 3; i++)
        if (RTP_HEADER + TAG + NONCE + rate * ms[i] / 1000 * channels * 2 <= 1500 - 40 - 8) return ms[i];
    return 5;
}

/* The 12-byte RTP header is clear; bytes 4..11 (timestamp, SSRC) are the AAD. The tail repeats the 8-byte
   little-endian nonce counter after the Poly1305 tag (DiPlay's MicrophonePacketizer.sealPacket). */
static void send_packet(mic *m, const uint8_t *body, size_t n, int samples) {
    uint8_t pkt[RTP_HEADER + 4096 + TAG + NONCE], nonce[12] = {0};
    if (n > 4096) return;
    pkt[0] = 0x80;
    pkt[1] = (uint8_t)(m->c.payload_type & 0x7f);
    pkt[2] = (uint8_t)(m->seq >> 8), pkt[3] = (uint8_t)m->seq;
    pkt[4] = (uint8_t)(m->ts >> 24), pkt[5] = (uint8_t)(m->ts >> 16), pkt[6] = (uint8_t)(m->ts >> 8), pkt[7] = (uint8_t)m->ts;
    memset(pkt + 8, 0, 4); /* SSRC 0, as DiPlay */
    for (int i = 0; i < 8; i++) nonce[4 + i] = (uint8_t)(m->nonce >> (8 * i));
    if (chacha_seal(m->c.key, nonce, pkt + 4, 8, body, n, pkt + RTP_HEADER)) return;
    memcpy(pkt + RTP_HEADER + n + TAG, nonce + 4, 8);
    if (sendto(m->fd, pkt, RTP_HEADER + n + TAG + NONCE, 0, (struct sockaddr *)&m->c.dst, sizeof m->c.dst) < 0)
        m->failed++;
    else
        m->sent++;
    m->seq++;
    m->ts += (uint32_t)samples;
    m->nonce++;
}

static snd_pcm_t *open_capture(const char *dev, int rate, int channels, int period) {
    snd_pcm_t *pcm;
    if (snd_pcm_open(&pcm, dev, SND_PCM_STREAM_CAPTURE, 0) < 0) return NULL;
    /* 100 ms of buffer: Siri wants words, not latency records, and a laptop stalls now and then */
    if (snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, (unsigned)channels,
                           (unsigned)rate, 1, 100000) < 0) {
        snd_pcm_close(pcm);
        return NULL;
    }
    (void)period;
    return pcm;
}

static void *mic_main(void *arg) {
    mic *m = arg;
    int opus = m->c.opus;
    int rate = opus ? OPUS_RATE : m->c.rate, ch = opus ? 1 : m->c.channels;
    int samples = opus ? OPUS_SAMPLES : rate * m->c.frame_ms / 1000;
    int rtp_step = opus ? m->c.clock_rate * 20 / 1000 : samples;
    snd_pcm_t *pcm = open_capture(m->c.device, rate, ch, samples);
    if (!pcm) {
        LOG("mic: cannot open capture device '%s' at %d Hz x%d", m->c.device, rate, ch);
        return NULL;
    }
    AVCodecContext *enc = NULL;
    AVFrame *fr = NULL;
    AVPacket *pkt = NULL;
    if (opus) {
        const AVCodec *codec = opus_encoder();
        if (!codec || !(enc = avcodec_alloc_context3(codec))) goto done;
        enc->sample_rate = OPUS_RATE;
        enc->sample_fmt = AV_SAMPLE_FMT_S16;
        enc->bit_rate = m->c.bitrate;
        enc->frame_size = OPUS_SAMPLES;
        enc->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL; /* the native encoder is marked experimental */
        av_channel_layout_default(&enc->ch_layout, 1);
        AVDictionary *o = NULL;
        av_dict_set(&o, "application", "voip", 0);
        av_dict_set(&o, "frame_duration", "20", 0);
        if (avcodec_open2(enc, codec, &o) < 0) {
            av_dict_free(&o);
            LOG("mic: Opus encoder failed to open");
            goto done;
        }
        av_dict_free(&o);
        fr = av_frame_alloc();
        pkt = av_packet_alloc();
        fr->nb_samples = OPUS_SAMPLES;
        fr->format = AV_SAMPLE_FMT_S16;
        av_channel_layout_default(&fr->ch_layout, 1);
        fr->sample_rate = OPUS_RATE;
        if (av_frame_get_buffer(fr, 0) < 0) goto done;
    }
    LOG("mic: %s uplink started (%s, %d Hz x%d, %d samples/packet, RTP clock %d Hz)", m->c.label,
        opus ? "Opus" : "PCM", rate, ch, samples, m->c.clock_rate);
    int16_t *buf = malloc((size_t)samples * (size_t)ch * 2);
    int64_t stats_at = mono_ns();
    while (buf && !m->stop) {
        snd_pcm_sframes_t got = 0;
        while (got < samples && !m->stop) {
            snd_pcm_sframes_t r = snd_pcm_readi(pcm, buf + got * ch, (snd_pcm_uframes_t)(samples - got));
            if (r < 0) {
                if (snd_pcm_recover(pcm, (int)r, 1) < 0) { LOG("mic: capture failed: %s", snd_strerror((int)r)); goto out; }
                continue;
            }
            got += r;
        }
        if (m->stop) break;
        if (!opus) {
            uint8_t *b = (uint8_t *)buf; /* captured little-endian; CarPlay's PCM payload is big-endian */
            for (int i = 0; i + 1 < samples * ch * 2; i += 2) { uint8_t t = b[i]; b[i] = b[i + 1]; b[i + 1] = t; }
            send_packet(m, b, (size_t)samples * (size_t)ch * 2, rtp_step);
        } else {
            if (av_frame_make_writable(fr) < 0) break;
            memcpy(fr->data[0], buf, (size_t)samples * 2);
            if (avcodec_send_frame(enc, fr) < 0) continue;
            while (avcodec_receive_packet(enc, pkt) == 0) {
                send_packet(m, pkt->data, (size_t)pkt->size, rtp_step);
                av_packet_unref(pkt);
            }
        }
        if (mono_ns() - stats_at >= 5000000000LL) {
            LOG("mic stats packets=%d failed=%d", m->sent, m->failed);
            m->sent = m->failed = 0;
            stats_at = mono_ns();
        }
    }
out:
    free(buf);
    LOG("mic: %s uplink stopped", m->c.label);
done:
    av_packet_free(&pkt);
    av_frame_free(&fr);
    avcodec_free_context(&enc);
    snd_pcm_close(pcm);
    return NULL;
}

mic *mic_start(const mic_config *cfg) {
    mic *m = calloc(1, sizeof *m);
    if (!m) return NULL;
    m->c = *cfg;
    m->fd = socket(AF_INET6, SOCK_DGRAM, 0);
    if (m->fd < 0) { free(m); return NULL; }
    int off = 0;
    setsockopt(m->fd, IPPROTO_IPV6, IPV6_V6ONLY, &off, sizeof off);
    if (pthread_create(&m->th, NULL, mic_main, m)) { close(m->fd); free(m); return NULL; }
    return m;
}

void mic_stop(mic *m) {
    if (!m) return;
    m->stop = 1;
    pthread_join(m->th, NULL);
    close(m->fd);
    free(m);
}
