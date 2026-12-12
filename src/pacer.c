#include "pacer.h"

#include <stdlib.h>
#include <string.h>

#define MS 1000000LL
#define SEC 1000000000LL

static int cmp64(const void *a, const void *b) {
    int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
    return (x > y) - (x < y);
}

static int64_t clamp64(int64_t v, int64_t lo, int64_t hi) { return v < lo ? lo : v > hi ? hi : v; }

void frame_pacer_init(frame_pacer *p) {
    memset(p, 0, sizeof *p);
    p->offset = INT64_MIN;
}

int64_t frame_pacer_local(frame_pacer *p, int64_t sender, int64_t arrival) {
    p->res[p->head] = arrival - sender;
    p->head = (p->head + 1) % PACER_WINDOW;
    if (p->n < PACER_WINDOW) p->n++;
    int warming = p->frames < 30;
    if (warming || p->frames % 30 == 0) {
        int64_t sorted[PACER_WINDOW];
        memcpy(sorted, p->res, (size_t)p->n * sizeof sorted[0]); /* first n slots are the valid ones */
        qsort(sorted, (size_t)p->n, sizeof sorted[0], cmp64);
        p->candidate = sorted[(p->n - 1) * 5 / 100];
    }
    p->frames++;
    if (p->offset == INT64_MIN || warming || p->candidate - p->offset > 500 * MS ||
        p->offset - p->candidate > 100 * MS) {
        p->offset = p->candidate;
    } else {
        int64_t elapsed = arrival - p->last_arrival;
        int64_t step = (int64_t)((elapsed > 0 ? elapsed : 0) * 0.002);
        p->offset += clamp64(p->candidate - p->offset, -step, step);
    }
    p->last_arrival = arrival;
    int64_t local = sender + p->offset;
    int64_t ahead = local - arrival;
    return (ahead >= -SEC && ahead <= 100 * MS) ? local : 0;
}

void pacing_delay_init(pacing_delay *d, int64_t initial) {
    memset(d, 0, sizeof *d);
    d->nanos = d->goal = clamp64(initial, 30 * MS, 200 * MS);
}

void pacing_delay_frame(pacing_delay *d, int64_t needed) {
    d->needs[d->next] = clamp64(needed, 0, 200 * MS);
    d->next = (d->next + 1) % DELAY_WINDOW;
    if (d->count < DELAY_WINDOW) d->count++;
    if (++d->frames % 15 == 0) {
        int64_t sorted[DELAY_WINDOW];
        memcpy(sorted, d->needs, (size_t)d->count * sizeof sorted[0]);
        qsort(sorted, (size_t)d->count, sizeof sorted[0], cmp64);
        d->goal = clamp64(sorted[(d->count - 1) * 90 / 100] + 20 * MS, 30 * MS, 200 * MS);
    }
    d->nanos += clamp64(d->goal - d->nanos, -MS / 2, MS);
}

void rtp_gap_init(rtp_gap *g) {
    g->last = -1;
    g->late_in_row = 0;
}

int rtp_gap_lost(rtp_gap *g, uint16_t seq) {
    if (g->last < 0) {
        g->last = seq;
        return 0;
    }
    int step = (seq - g->last) & 0xffff;
    if (step == 0) return -1; /* duplicate */
    if (step >= 0x8000) {
        /* Reordering makes one or two packets late; a run of them means the sequence restarted. */
        if (++g->late_in_row < 4) return -1;
        g->late_in_row = 0;
        g->last = seq;
        return 0;
    }
    g->late_in_row = 0;
    g->last = seq;
    return step - 1;
}
