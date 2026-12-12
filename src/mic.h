/* Microphone uplink for Siri, calls and voice messages. Port of DiPlay's MicrophoneUplink, MicrophonePacketizer
 * and MicrophoneConfig: ALSA capture -> PCM (big-endian) or Opus -> sealed RTP over UDP to the iPhone. */
#ifndef MIC_H
#define MIC_H

#include <netinet/in.h>
#include <stdint.h>

typedef struct mic mic;

typedef struct {
    const char *device;       /* ALSA capture device ("default") */
    int opus;                 /* 0: PCM, 1: Opus (captured at 48 kHz mono, 20 ms) */
    int rate, channels;       /* PCM format; ignored for Opus */
    int frame_ms;             /* PCM milliseconds per packet */
    int clock_rate;           /* RTP clock: PCM rate, or the Opus format's rate (48, 24 or 16 kHz) */
    int payload_type;         /* the stream type (100) */
    int bitrate;              /* Opus bits per second */
    struct sockaddr_in6 dst;  /* the iPhone and its uplink dataPort */
    uint8_t key[32];          /* DataStream-Input-Encryption-Key */
    const char *label;        /* audioType, for the log */
} mic_config;

/* Whether this build can encode Opus for the uplink (libavcodec has an Opus encoder). */
int mic_opus_available(void);

/* PCM milliseconds per packet when the iPhone names none: the longest of 20, 10, 5 ms whose sealed packet fits
   one 1,500-byte MTU with IPv6 and UDP headers (DiPlay's pcmFrameMillis). */
int mic_pcm_frame_ms(int rate, int channels);

mic *mic_start(const mic_config *cfg);
void mic_stop(mic *m);

#endif
