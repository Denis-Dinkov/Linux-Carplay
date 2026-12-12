#include "pacer.h"

#include <assert.h>
#include <stdio.h>

#define MS 1000000LL

int main(void) {
    /* Steady 60 fps over a 20 ms link: local time is sender time + 20 ms, i.e. 0 ms after arrival. */
    frame_pacer p;
    frame_pacer_init(&p);
    int64_t base = 5000 * MS, period = 16666667;
    for (int i = 0; i < 300; i++) {
        int64_t sender = i * period, arrival = base + sender + 20 * MS;
        assert(frame_pacer_local(&p, sender, arrival) == arrival);
    }
    /* A 300 ms Wi-Fi stall must not move the base delay: late frames keep their original time. */
    int64_t sender = 300 * period, arrival = base + sender + 320 * MS;
    assert(frame_pacer_local(&p, sender, arrival) == base + sender + 20 * MS);
    /* An implausible timestamp (far in the future) is shown at once. */
    assert(frame_pacer_local(&p, 301 * period + 5000 * MS, base + 301 * period + 20 * MS) == 0);

    /* Delay starts at its initial value and converges to p90 + 20 ms, slewing 1 ms per frame. */
    pacing_delay d;
    pacing_delay_init(&d, 90 * MS);
    assert(d.nanos == 90 * MS);
    for (int i = 0; i < 400; i++) pacing_delay_frame(&d, (i % 10 == 0) ? 60 * MS : 30 * MS);
    assert(d.nanos == 50 * MS); /* p90 of {30 x9, 60 x1} is 30 -> 50 */
    for (int i = 0; i < 400; i++) pacing_delay_frame(&d, 500 * MS);
    assert(d.nanos == 200 * MS); /* clamped to the maximum */
    pacing_delay_init(&d, 1);
    assert(d.nanos == 30 * MS); /* clamped to the minimum */

    /* RTP loss: gaps, duplicates, wrap-around, reordering and restart. */
    rtp_gap g;
    rtp_gap_init(&g);
    assert(rtp_gap_lost(&g, 65534) == 0);
    assert(rtp_gap_lost(&g, 65535) == 0);
    assert(rtp_gap_lost(&g, 2) == 2); /* lost 0 and 1 across the wrap */
    assert(rtp_gap_lost(&g, 2) == -1); /* duplicate */
    assert(rtp_gap_lost(&g, 1) == -1); /* late */
    /* 40000 is more than half the space after 2, so it reads as "behind": a restart. */
    for (int i = 0; i < 2; i++) assert(rtp_gap_lost(&g, (uint16_t)(40000 + i)) == -1);
    assert(rtp_gap_lost(&g, 40002) == 0); /* 4th late in a row (with 1 above): restart followed */
    assert(rtp_gap_lost(&g, 40004) == 1);

    puts("test_pacer: ok");
    return 0;
}
