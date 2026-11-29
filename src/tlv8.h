/* HomeKit/AirPlay TLV8, used by pair-setup and pair-verify. */
#ifndef TLV8_H
#define TLV8_H

#include <stddef.h>
#include <stdint.h>

#include "util.h"

typedef struct {
    uint8_t *v[256];
    size_t n[256];
    int present[256];
} tlv8;

/* Decodes into t (caller frees with tlv8_free). Caps reassembled values at 64 KiB, like DiPlay. */
void tlv8_decode(tlv8 *t, const uint8_t *buf, size_t len);
void tlv8_free(tlv8 *t);

/* Appends one item, fragmenting values over 255 bytes. */
void tlv8_put(bytes *o, uint8_t type, const void *value, size_t len);

#endif
