/* Apple binary property list (bplist00) values, encoder and bounded decoder.
 * Port of DiPlay's BplistCodec for the CarPlay control channel. */
#ifndef BPLIST_H
#define BPLIST_H

#include <stddef.h>
#include <stdint.h>

typedef enum { PV_NULL, PV_BOOL, PV_INT, PV_REAL, PV_STR, PV_DATA, PV_ARRAY, PV_DICT } pv_type;

typedef struct pv {
    pv_type t;
    int64_t i;      /* BOOL, INT (bit pattern when u is set) */
    int u;          /* INT above INT64_MAX: encoded as a 16-byte unsigned integer */
    double r;
    char *s;        /* STR (UTF-8, NUL-terminated) */
    uint8_t *d;     /* DATA */
    size_t n;       /* STR/DATA length, ARRAY/DICT count */
    struct pv **items;
    char **keys;    /* DICT */
} pv;

pv *pv_null(void);
pv *pv_bool(int b);
pv *pv_int(int64_t v);
pv *pv_uint(uint64_t v);
pv *pv_str(const char *s);
pv *pv_data(const void *d, size_t n);
pv *pv_array(void);
pv *pv_dict(void);
pv *pv_add(pv *array, pv *item);             /* returns array; takes ownership of item */
pv *pv_set(pv *dict, const char *key, pv *v); /* returns dict; takes ownership of v */
void pv_free(pv *v);

pv *pv_get(const pv *dict, const char *key); /* NULL when absent or not a dict */
int64_t pv_int_or(const pv *v, int64_t fallback);
uint64_t pv_uint_or(const pv *v, uint64_t fallback);
const char *pv_str_or(const pv *v, const char *fallback);

uint8_t *bplist_encode(const pv *v, size_t *len); /* malloc'd */
pv *bplist_decode(const uint8_t *buf, size_t len); /* NULL on malformed input */

#endif
