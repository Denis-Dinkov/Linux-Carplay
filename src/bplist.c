#include "bplist.h"

#include <stdlib.h>
#include <string.h>

/* ---- values ---- */

static pv *pv_new(pv_type t) {
    pv *v = calloc(1, sizeof *v);
    if (v) v->t = t;
    return v;
}

pv *pv_null(void) { return pv_new(PV_NULL); }
pv *pv_bool(int b) { pv *v = pv_new(PV_BOOL); if (v) v->i = !!b; return v; }
pv *pv_int(int64_t x) { pv *v = pv_new(PV_INT); if (v) v->i = x; return v; }

pv *pv_uint(uint64_t x) {
    pv *v = pv_new(PV_INT);
    if (v) { v->i = (int64_t)x; v->u = x > (uint64_t)INT64_MAX; }
    return v;
}

static pv *pv_strn(const char *s, size_t n) {
    pv *v = pv_new(PV_STR);
    if (!v) return NULL;
    v->s = malloc(n + 1);
    if (!v->s) { free(v); return NULL; }
    memcpy(v->s, s, n);
    v->s[n] = 0;
    v->n = n;
    return v;
}

pv *pv_str(const char *s) { return pv_strn(s, strlen(s)); }

pv *pv_data(const void *d, size_t n) {
    pv *v = pv_new(PV_DATA);
    if (!v) return NULL;
    v->d = malloc(n ? n : 1);
    if (!v->d) { free(v); return NULL; }
    if (n) memcpy(v->d, d, n);
    v->n = n;
    return v;
}

pv *pv_array(void) { return pv_new(PV_ARRAY); }
pv *pv_dict(void) { return pv_new(PV_DICT); }

pv *pv_add(pv *a, pv *item) {
    if (!a || !item) { pv_free(item); return a; }
    pv **items = realloc(a->items, (a->n + 1) * sizeof *items);
    if (!items) { pv_free(item); return a; }
    a->items = items;
    a->items[a->n++] = item;
    return a;
}

pv *pv_set(pv *d, const char *key, pv *v) {
    if (!d || !v) { pv_free(v); return d; }
    for (size_t i = 0; i < d->n; i++)
        if (!strcmp(d->keys[i], key)) { pv_free(d->items[i]); d->items[i] = v; return d; }
    pv **items = realloc(d->items, (d->n + 1) * sizeof *items);
    if (items) d->items = items;
    char **keys = realloc(d->keys, (d->n + 1) * sizeof *keys);
    if (keys) d->keys = keys;
    char *k = strdup(key);
    if (!items || !keys || !k) { free(k); pv_free(v); return d; }
    d->keys[d->n] = k;
    d->items[d->n++] = v;
    return d;
}

void pv_free(pv *v) {
    if (!v) return;
    for (size_t i = 0; (v->t == PV_ARRAY || v->t == PV_DICT) && i < v->n; i++) {
        pv_free(v->items[i]);
        if (v->t == PV_DICT) free(v->keys[i]);
    }
    free(v->items);
    free(v->keys);
    free(v->s);
    free(v->d);
    free(v);
}

pv *pv_get(const pv *d, const char *key) {
    if (!d || d->t != PV_DICT) return NULL;
    for (size_t i = 0; i < d->n; i++)
        if (!strcmp(d->keys[i], key)) return d->items[i];
    return NULL;
}

int64_t pv_int_or(const pv *v, int64_t fallback) {
    if (v && (v->t == PV_INT || v->t == PV_BOOL)) return v->i;
    if (v && v->t == PV_REAL) return (int64_t)v->r;
    return fallback;
}

uint64_t pv_uint_or(const pv *v, uint64_t fallback) {
    return v && v->t == PV_INT ? (uint64_t)v->i : fallback;
}

const char *pv_str_or(const pv *v, const char *fallback) {
    return v && v->t == PV_STR ? v->s : fallback;
}

/* ---- encoder ---- */

typedef struct { uint8_t *b; size_t n, cap; int fail; } buf;

static void put(buf *o, const void *p, size_t n) {
    if (o->fail) return;
    if (o->n + n > o->cap) {
        size_t cap = o->cap ? o->cap : 256;
        while (cap < o->n + n) cap *= 2;
        uint8_t *b = realloc(o->b, cap);
        if (!b) { o->fail = 1; return; }
        o->b = b, o->cap = cap;
    }
    memcpy(o->b + o->n, p, n);
    o->n += n;
}

static void put_be(buf *o, uint64_t v, int size) {
    uint8_t t[8];
    for (int i = 0; i < size; i++) t[i] = (uint8_t)(v >> (8 * (size - 1 - i)));
    put(o, t, (size_t)size);
}

static void put_int(buf *o, int64_t v) {
    uint8_t m;
    int size;
    if (v < 0 || v > 0xffffffffLL) m = 0x13, size = 8; /* 1..4-byte ints are unsigned, 8-byte signed */
    else if (v > 0xffff) m = 0x12, size = 4;
    else if (v > 0xff) m = 0x11, size = 2;
    else m = 0x10, size = 1;
    put(o, &m, 1);
    put_be(o, (uint64_t)v, size);
}

static void put_marker(buf *o, uint8_t kind, size_t count) {
    uint8_t m = (uint8_t)(kind | (count < 15 ? count : 15));
    put(o, &m, 1);
    if (count >= 15) put_int(o, (int64_t)count);
}

typedef struct { const pv *v; const char *key; int *kids; size_t nk; } eobj;
typedef struct { eobj *o; size_t n, cap; int fail; } enc;

static int add_obj(enc *e, const pv *v, const char *key) {
    if (e->n == e->cap) {
        size_t cap = e->cap ? e->cap * 2 : 64;
        eobj *o = realloc(e->o, cap * sizeof *o);
        if (!o) { e->fail = 1; return 0; }
        e->o = o, e->cap = cap;
    }
    e->o[e->n] = (eobj){v, key, NULL, 0};
    return (int)e->n++;
}

static int flatten(enc *e, const pv *v) {
    int idx = add_obj(e, v, NULL);
    if (e->fail || (v->t != PV_ARRAY && v->t != PV_DICT)) return idx;
    size_t nk = v->t == PV_DICT ? v->n * 2 : v->n;
    int *kids = malloc((nk ? nk : 1) * sizeof *kids);
    if (!kids) { e->fail = 1; return idx; }
    if (v->t == PV_DICT) {
        for (size_t i = 0; i < v->n; i++) kids[i] = add_obj(e, NULL, v->keys[i]);
        for (size_t i = 0; i < v->n; i++) kids[v->n + i] = flatten(e, v->items[i]);
    } else {
        for (size_t i = 0; i < v->n; i++) kids[i] = flatten(e, v->items[i]);
    }
    e->o[idx].kids = kids; /* after recursion: e->o may have moved */
    e->o[idx].nk = nk;
    return idx;
}

static void put_string(buf *o, const char *s, size_t n) {
    int ascii = 1;
    for (size_t i = 0; i < n; i++) if ((uint8_t)s[i] >= 0x80) ascii = 0;
    if (ascii) { put_marker(o, 0x50, n); put(o, s, n); return; }
    /* UTF-8 -> UTF-16BE */
    uint16_t *u = malloc(n * 2 * sizeof *u + 2);
    if (!u) { o->fail = 1; return; }
    size_t k = 0;
    for (size_t i = 0; i < n;) {
        uint32_t c = (uint8_t)s[i];
        int extra = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
        c &= extra ? (0x3f >> extra) : 0x7f;
        for (int j = 1; j <= extra && i + (size_t)j < n; j++) c = (c << 6) | ((uint8_t)s[i + j] & 0x3f);
        i += (size_t)extra + 1;
        if (c >= 0x10000) {
            c -= 0x10000;
            u[k++] = (uint16_t)(0xd800 | (c >> 10));
            u[k++] = (uint16_t)(0xdc00 | (c & 0x3ff));
        } else {
            u[k++] = (uint16_t)c;
        }
    }
    put_marker(o, 0x60, k);
    for (size_t i = 0; i < k; i++) put_be(o, u[i], 2);
    free(u);
}

uint8_t *bplist_encode(const pv *v, size_t *len) {
    enc e = {0};
    flatten(&e, v);
    buf o = {0};
    put(&o, "bplist00", 8);
    int ref_size = e.n < 256 ? 1 : e.n < 65536 ? 2 : 4;
    uint64_t *offsets = malloc((e.n ? e.n : 1) * sizeof *offsets);
    if (!offsets) e.fail = 1;
    for (size_t i = 0; !e.fail && i < e.n; i++) {
        offsets[i] = o.n;
        const eobj *x = &e.o[i];
        if (x->key) { put_string(&o, x->key, strlen(x->key)); continue; }
        const pv *p = x->v;
        uint8_t m;
        switch (p->t) {
        case PV_NULL: m = 0x00; put(&o, &m, 1); break;
        case PV_BOOL: m = p->i ? 0x09 : 0x08; put(&o, &m, 1); break;
        case PV_INT:
            if (p->u) { m = 0x14; put(&o, &m, 1); put_be(&o, 0, 8); put_be(&o, (uint64_t)p->i, 8); }
            else put_int(&o, p->i);
            break;
        case PV_REAL: {
            uint64_t bits;
            memcpy(&bits, &p->r, 8);
            m = 0x23;
            put(&o, &m, 1);
            put_be(&o, bits, 8);
            break;
        }
        case PV_STR: put_string(&o, p->s, p->n); break;
        case PV_DATA: put_marker(&o, 0x40, p->n); put(&o, p->d, p->n); break;
        case PV_ARRAY:
        case PV_DICT:
            put_marker(&o, p->t == PV_ARRAY ? 0xa0 : 0xd0, p->n);
            for (size_t k = 0; k < x->nk; k++) put_be(&o, (uint64_t)x->kids[k], ref_size);
            break;
        }
    }
    uint64_t table = o.n;
    int off_size = table < 256 ? 1 : table < 65536 ? 2 : table < 0x100000000ULL ? 4 : 8;
    for (size_t i = 0; !e.fail && i < e.n; i++) put_be(&o, offsets[i], off_size);
    uint8_t trailer[6] = {0};
    put(&o, trailer, 6);
    uint8_t sizes[2] = {(uint8_t)off_size, (uint8_t)ref_size};
    put(&o, sizes, 2);
    put_be(&o, e.n, 8);
    put_be(&o, 0, 8);
    put_be(&o, table, 8);
    for (size_t i = 0; i < e.n; i++) free(e.o[i].kids);
    free(e.o);
    free(offsets);
    if (e.fail || o.fail) { free(o.b); return NULL; }
    *len = o.n;
    return o.b;
}

/* ---- decoder ---- */

typedef struct {
    const uint8_t *b;
    size_t len;
    int off_size, ref_size;
    uint64_t nobj, table;
    long budget;
} dec;

static uint64_t be(const uint8_t *p, int n) {
    uint64_t v = 0;
    for (int i = 0; i < n; i++) v = (v << 8) | p[i];
    return v;
}

static char *utf16_to_utf8(const uint8_t *p, size_t units, size_t *outlen) {
    char *s = malloc(units * 4 + 1);
    if (!s) return NULL;
    size_t k = 0;
    for (size_t i = 0; i < units; i++) {
        uint32_t c = (uint32_t)be(p + 2 * i, 2);
        if (c >= 0xd800 && c < 0xdc00 && i + 1 < units) {
            uint32_t lo = (uint32_t)be(p + 2 * (i + 1), 2);
            if (lo >= 0xdc00 && lo < 0xe000) { c = 0x10000 + ((c - 0xd800) << 10) + (lo - 0xdc00); i++; }
        }
        if (c < 0x80) s[k++] = (char)c;
        else if (c < 0x800) { s[k++] = (char)(0xc0 | (c >> 6)); s[k++] = (char)(0x80 | (c & 0x3f)); }
        else if (c < 0x10000) {
            s[k++] = (char)(0xe0 | (c >> 12)); s[k++] = (char)(0x80 | ((c >> 6) & 0x3f)); s[k++] = (char)(0x80 | (c & 0x3f));
        } else {
            s[k++] = (char)(0xf0 | (c >> 18)); s[k++] = (char)(0x80 | ((c >> 12) & 0x3f));
            s[k++] = (char)(0x80 | ((c >> 6) & 0x3f)); s[k++] = (char)(0x80 | (c & 0x3f));
        }
    }
    s[k] = 0;
    *outlen = k;
    return s;
}

static pv *dobj(dec *d, uint64_t idx, int depth) {
    /* Depth and a node budget bound both deep nesting and shared-reference blow-up. */
    if (depth > 32 || --d->budget < 0 || idx >= d->nobj) return NULL;
    uint64_t off = be(d->b + d->table + idx * (uint64_t)d->off_size, d->off_size);
    if (off < 8 || off >= d->table) return NULL;
    const uint8_t *b = d->b;
    uint8_t m = b[off];
    int hi = m >> 4, lo = m & 15;
    uint64_t p = off + 1, end = d->table;
    switch (hi) {
    case 0x0:
        if (m == 0x00) return pv_null();
        if (m == 0x08 || m == 0x09) return pv_bool(m == 0x09);
        return NULL;
    case 0x1: {
        if (lo > 4) return NULL;
        uint64_t n = 1ULL << lo;
        if (p + n > end) return NULL;
        if (n == 16) return pv_uint(be(b + p + 8, 8));
        uint64_t v = be(b + p, (int)n);
        return n == 8 ? pv_int((int64_t)v) : pv_uint(v);
    }
    case 0x2:
    case 0x3: {
        int n = hi == 3 ? 8 : 1 << lo;
        if ((hi == 3 && m != 0x33) || (n != 4 && n != 8) || p + (uint64_t)n > end) return NULL;
        pv *v = pv_new(PV_REAL);
        if (!v) return NULL;
        uint64_t bits = be(b + p, n);
        if (n == 4) { uint32_t f32 = (uint32_t)bits; float f; memcpy(&f, &f32, 4); v->r = f; }
        else memcpy(&v->r, &bits, 8);
        return v;
    }
    case 0x8: {
        uint64_t n = (uint64_t)lo + 1;
        if (n > 8 || p + n > end) return NULL;
        return pv_uint(be(b + p, (int)n));
    }
    case 0x4: case 0x5: case 0x6: case 0xa: case 0xd: {
        uint64_t count = (uint64_t)lo;
        if (lo == 15) {
            if (p >= end || (b[p] >> 4) != 1 || (b[p] & 15) > 3) return NULL;
            uint64_t n = 1ULL << (b[p] & 15);
            if (p + 1 + n > end) return NULL;
            count = be(b + p + 1, (int)n);
            p += 1 + n;
        }
        uint64_t avail = end - p;
        if (hi == 0x4) { if (count > avail) return NULL; return pv_data(b + p, (size_t)count); }
        if (hi == 0x5) { if (count > avail) return NULL; return pv_strn((const char *)b + p, (size_t)count); }
        if (hi == 0x6) {
            if (count > avail / 2) return NULL;
            size_t n;
            char *s = utf16_to_utf8(b + p, (size_t)count, &n);
            if (!s) return NULL;
            pv *v = pv_new(PV_STR);
            if (!v) { free(s); return NULL; }
            v->s = s, v->n = n;
            return v;
        }
        uint64_t refs = hi == 0xd ? count * 2 : count;
        if (count > avail / (uint64_t)d->ref_size || refs > avail / (uint64_t)d->ref_size) return NULL;
        pv *v = hi == 0xa ? pv_array() : pv_dict();
        if (!v) return NULL;
        for (uint64_t i = 0; i < count; i++) {
            pv *child;
            if (hi == 0xa) {
                child = dobj(d, be(b + p + i * (uint64_t)d->ref_size, d->ref_size), depth + 1);
                if (!child) { pv_free(v); return NULL; }
                pv_add(v, child);
            } else {
                pv *key = dobj(d, be(b + p + i * (uint64_t)d->ref_size, d->ref_size), depth + 1);
                if (!key || key->t != PV_STR) { pv_free(key); pv_free(v); return NULL; }
                child = dobj(d, be(b + p + (count + i) * (uint64_t)d->ref_size, d->ref_size), depth + 1);
                if (!child) { pv_free(key); pv_free(v); return NULL; }
                pv_set(v, key->s, child);
                pv_free(key);
            }
        }
        return v;
    }
    default:
        return NULL;
    }
}

pv *bplist_decode(const uint8_t *b, size_t len) {
    if (!b || len < 8 + 32 || memcmp(b, "bplist00", 8)) return NULL;
    const uint8_t *t = b + len - 32;
    dec d = {b, len, t[6], t[7], be(t + 8, 8), be(t + 24, 8), 100000};
    uint64_t top = be(t + 16, 8);
    if (d.off_size < 1 || d.off_size > 8 || d.ref_size < 1 || d.ref_size > 8) return NULL;
    if (d.table < 8 || d.table > len - 32) return NULL;
    if (d.nobj > (len - 32 - d.table) / (uint64_t)d.off_size) return NULL;
    return dobj(&d, top, 0);
}
