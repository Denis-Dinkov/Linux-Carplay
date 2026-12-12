/* Frame pacing and RTP loss accounting, ported from DiPlay (shared/.../media/FramePacer.kt,
 * PacingDelay.kt, LostMusicFill.kt RtpSequenceGap). GPL-3.0, see LICENSE. */
#ifndef PACER_H
#define PACER_H

#include <stdint.h>

#define PACER_WINDOW 240
#define DELAY_WINDOW 120

/* Maps the iPhone's frame time onto CLOCK_MONOTONIC: sender time plus the link's base delay
 * (5th percentile of arrival - sender over the last 240 frames, slewed at 0.2%). */
typedef struct {
    int64_t res[PACER_WINDOW];
    int n, head, frames;
    int64_t candidate, offset, last_arrival;
} frame_pacer;

void frame_pacer_init(frame_pacer *p);
/* Local display time of a frame, or 0 when implausible (show it as soon as it is decoded). */
int64_t frame_pacer_local(frame_pacer *p, int64_t sender_ns, int64_t arrival_ns);

/* Self-adjusting display delay: p90 of recent decoder "needs" + 20 ms, within 30..200 ms,
 * moving at most +1 ms / -0.5 ms per frame. */
typedef struct {
    int64_t needs[DELAY_WINDOW];
    int count, next, frames;
    int64_t nanos, goal;
} pacing_delay;

void pacing_delay_init(pacing_delay *d, int64_t initial_ns);
void pacing_delay_frame(pacing_delay *d, int64_t needed_ns);

/* Packets lost before each RTP sequence number, or -1 for a duplicate or late packet (its place was already filled
   with silence: drop it); follows a restart after 4 late packets in a row. */
typedef struct {
    int last, late_in_row;
} rtp_gap;

void rtp_gap_init(rtp_gap *g);
int rtp_gap_lost(rtp_gap *g, uint16_t seq);

#endif
