#include "tlv8.h"

#include <stdlib.h>
#include <string.h>

#define MAX_VALUE (64 * 1024)
#define MAX_FRAGMENTS 1024

void tlv8_decode(tlv8 *t, const uint8_t *b, size_t len) {
    memset(t, 0, sizeof *t);
    size_t pos = 0;
    int last_type = -1, fragments = 0;
    size_t last_len = 0;
    while (pos + 2 <= len) {
        uint8_t type = b[pos], n = b[pos + 1];
        if (pos + 2 + n > len) break;
        const uint8_t *val = b + pos + 2;
        pos += 2 + (size_t)n;
        int continuation = type == last_type && last_len == 255;
        if (n == 255 || continuation) if (++fragments > MAX_FRAGMENTS) break;
        if (continuation) {
            if (t->n[type] + n > MAX_VALUE) break;
        } else {
            free(t->v[type]); /* a fresh item: last value wins */
            t->v[type] = NULL;
            t->n[type] = 0;
        }
        uint8_t *grown = realloc(t->v[type], t->n[type] + n + 1);
        if (!grown) break;
        memcpy(grown + t->n[type], val, n);
        t->v[type] = grown;
        t->n[type] += n;
        t->present[type] = 1;
        last_type = type;
        last_len = n;
    }
}

void tlv8_free(tlv8 *t) {
    for (int i = 0; i < 256; i++) free(t->v[i]);
    memset(t, 0, sizeof *t);
}

void tlv8_put(bytes *o, uint8_t type, const void *value, size_t len) {
    const uint8_t *v = value;
    size_t off = 0;
    do {
        size_t n = len - off > 255 ? 255 : len - off;
        uint8_t head[2] = {type, (uint8_t)n};
        bytes_put(o, head, 2);
        bytes_put(o, v + off, n);
        off += n;
    } while (off < len);
}
