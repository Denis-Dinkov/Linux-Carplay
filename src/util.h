/* Growable byte buffer and logging shared by the protocol code. */
#ifndef UTIL_H
#define UTIL_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct { uint8_t *b; size_t n, cap; } bytes;

static inline int bytes_put(bytes *o, const void *p, size_t n) {
    if (o->n + n > o->cap) {
        size_t cap = o->cap ? o->cap : 256;
        while (cap < o->n + n) cap *= 2;
        uint8_t *b = realloc(o->b, cap);
        if (!b) return -1;
        o->b = b, o->cap = cap;
    }
    if (n) memcpy(o->b + o->n, p, n);
    o->n += n;
    return 0;
}

/* Drops the first n bytes. */
static inline void bytes_consume(bytes *o, size_t n) {
    if (n >= o->n) { o->n = 0; return; }
    memmove(o->b, o->b + n, o->n - n);
    o->n -= n;
}

static inline void bytes_free(bytes *o) { free(o->b); o->b = NULL; o->n = o->cap = 0; }

static inline int64_t mono_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

#define LOG(...) do { fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } while (0)

#endif
