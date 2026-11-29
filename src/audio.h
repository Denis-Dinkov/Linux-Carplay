/* CarPlay audio streams mixed into one ALSA output, each with DiPlay's jitter buffer and lost-packet fill. */
#ifndef AUDIO_H
#define AUDIO_H

#include <stdint.h>

typedef struct audio audio;

/* start_ms: how much to queue before playback starts (and again after an underrun).
 * DiPlay uses 300 / 500 / 1000 ms over Wi-Fi, 50..300 ms over USB, low latency for Siri/navigation. */
audio *audio_open(const char *device, int rate, int channels, int start_ms); /* device opened by the first stream */
/* One RTP packet's S16 interleaved samples at the stream's rate; resampled to 48 kHz stereo. Never blocks. */
void audio_packet(audio *a, uint16_t seq, const int16_t *pcm, int frames);
void audio_close(audio *a);

#endif
