#include "bplist.h"
#include "iap2.h"
#include "pairing.h"
#include "tlv8.h"
#include "usb.h"

#include <assert.h>
#include <stdio.h>

int main(void) {
    /* bplist: round trip of every type, a 16-byte unsigned integer, a non-ASCII string, nesting */
    pv *d = pv_dict();
    pv_set(d, "int", pv_int(-5));
    pv_set(d, "big", pv_int(0x123456789LL));
    pv_set(d, "huge", pv_uint(0xF000000000000001ULL));
    pv_set(d, "name", pv_str("Медия"));
    pv_set(d, "ok", pv_bool(1));
    pv_set(d, "blob", pv_data("\1\2\3", 3));
    pv *a = pv_array();
    for (int i = 0; i < 20; i++) pv_add(a, pv_int(i * 1000));
    pv_set(d, "list", a);
    size_t n;
    uint8_t *b = bplist_encode(d, &n);
    pv *r = bplist_decode(b, n);
    assert(r && r->t == PV_DICT && r->n == 7);
    assert(pv_int_or(pv_get(r, "int"), 0) == -5);
    assert(pv_int_or(pv_get(r, "big"), 0) == 0x123456789LL);
    assert(pv_uint_or(pv_get(r, "huge"), 0) == 0xF000000000000001ULL);
    assert(!strcmp(pv_str_or(pv_get(r, "name"), ""), "Медия"));
    assert(pv_get(r, "ok")->t == PV_BOOL && pv_get(r, "ok")->i == 1);
    assert(pv_get(r, "blob")->n == 3 && pv_get(r, "blob")->d[2] == 3);
    assert(pv_get(r, "list")->n == 20 && pv_int_or(pv_get(r, "list")->items[19], 0) == 19000);
    pv_free(r);
    /* hostile input: every truncation and a self-referencing array must fail cleanly */
    for (size_t cut = 0; cut < n; cut++) pv_free(bplist_decode(b, cut));
    uint8_t loop[] = "bplist00\xa1\x00\x08\0\0\0\0\0\0\1\1\0\0\0\0\0\0\0\1\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\x0a";
    assert(!bplist_decode(loop, sizeof loop - 1));
    free(b);
    pv_free(d);

    /* TLV8: a 600-byte value is split into 255-byte fragments and reassembled */
    uint8_t big[600];
    for (int i = 0; i < 600; i++) big[i] = (uint8_t)i;
    bytes o = {0};
    uint8_t one = 1;
    tlv8_put(&o, 0x06, &one, 1);
    tlv8_put(&o, 0x03, big, sizeof big);
    tlv8 t;
    tlv8_decode(&t, o.b, o.n);
    assert(t.n[0x06] == 1 && t.v[0x06][0] == 1);
    assert(t.n[0x03] == 600 && !memcmp(t.v[0x03], big, 600));
    tlv8_free(&t);
    bytes_free(&o);

    /* framing: both ends agree, split delivery works, tampering is detected */
    uint8_t shared[32] = {7};
    frame_cipher tx, rx;
    frame_cipher_init(&tx, shared, "Control-Salt", "A", "B");
    frame_cipher_init(&rx, shared, "Control-Salt", "B", "A");
    bytes wire = {0}, in = {0}, plain = {0};
    uint8_t msg[40000];
    for (size_t i = 0; i < sizeof msg; i++) msg[i] = (uint8_t)(i * 7);
    assert(!frame_encrypt(&tx, msg, sizeof msg, &wire)); /* three frames: 16 KiB + 16 KiB + rest */
    bytes_put(&in, wire.b, 100);
    assert(!frame_decrypt(&rx, &in, &plain) && plain.n == 0);
    bytes_put(&in, wire.b + 100, wire.n - 100);
    assert(!frame_decrypt(&rx, &in, &plain) && plain.n == sizeof msg && !memcmp(plain.b, msg, sizeof msg));
    wire.n = 0;
    frame_encrypt(&tx, msg, 10, &wire);
    wire.b[5] ^= 1;
    in.n = 0;
    bytes_put(&in, wire.b, wire.n);
    assert(frame_decrypt(&rx, &in, &plain) == -1);
    bytes_free(&wire);
    bytes_free(&in);
    bytes_free(&plain);

    /* iAP2 link: an accessory and a phone in memory, bytes delivered in odd-sized pieces, both modes. */
    for (int zero = 0; zero < 2; zero++) {
        iap2_link *acc = iap2_link_new(!zero ? 0 : 1, zero), *ph = iap2_link_new(0, zero);
        static uint8_t big[60000];
        for (size_t i = 0; i < sizeof big; i++) big[i] = (uint8_t)(i * 13);
        int sent = 0;
        size_t got_acc = 0, got_ph = 0;
        for (int round = 0; round < 2000 && (got_acc < sizeof big || got_ph < sizeof big); round++) {
            iap2_link *from[2] = {acc, ph}, *to[2] = {ph, acc};
            for (int k = 0; k < 2; k++) {
                bytes *o = iap2_link_output(from[k]);
                for (size_t off = 0; off < o->n; off += 37) iap2_link_feed(to[k], o->b + off, o->n - off < 37 ? o->n - off : 37);
                o->n = 0;
            }
            if (!sent && iap2_link_ready(acc) && iap2_link_ready(ph)) {
                for (size_t off = 0; off < sizeof big; off += 4000) { /* the peer's window queues the rest */
                    size_t n = sizeof big - off < 4000 ? sizeof big - off : 4000;
                    iap2_link_send_control(acc, big + off, n);
                    iap2_link_send_control(ph, big + off, n);
                }
                sent = 1;
            }
            bytes *c = iap2_link_control(ph);
            assert(!memcmp(c->b, big + got_ph, c->n));
            got_ph += c->n, c->n = 0;
            c = iap2_link_control(acc);
            assert(!memcmp(c->b, big + got_acc, c->n));
            got_acc += c->n, c->n = 0;
            iap2_link_tick(acc);
            iap2_link_tick(ph);
            assert(!iap2_link_dead(acc) && !iap2_link_dead(ph));
        }
        assert(got_acc == sizeof big && got_ph == sizeof big);
        iap2_link_free(acc);
        iap2_link_free(ph);
    }
    uint8_t hdr[9] = {0xff, 0x5a, 0, 9, 0x40, 1, 2, 10, 0};
    hdr[8] = iap2_checksum(hdr, 8);
    assert(iap2_checksum(hdr, 9) == 0);

    { /* USB descriptors: device, then configurations 4 (mux + Apple Ethernet), 5 (mux + NCM, iOS 17+ outside
         CarPlay mode) and 6 (CarPlay mode: mux + NCM + Apple Ethernet) */
#define CFG(v) 9, 2, 0, 0, 1, v, 0, 0x80, 250
#define IFC(c, s, p) 9, 4, 0, 0, 2, c, s, p, 0
        static const uint8_t d[] = {18, 1, [17] = 0,
                                    CFG(4), IFC(0xff, 0xfe, 2), IFC(0xff, 0xfd, 1),
                                    CFG(5), IFC(0xff, 0xfe, 2), IFC(2, 0x0d, 0), 7, 5, 0x81, 3, 16, 0, 9,
                                    CFG(6), IFC(0xff, 0xfe, 2), IFC(2, 0x0d, 0), IFC(0xff, 0xfd, 1)};
        int full = -1;
        assert(usb_carplay_config(d, sizeof d, &full) == 6 && full == 1);
        size_t without6 = sizeof d - 9 * 4;
        assert(usb_carplay_config(d, without6, &full) == 5 && full == 0);
        assert(usb_carplay_config(d, 18 + 27, &full) == -1);
        uint8_t broken[sizeof d];
        memcpy(broken, d, sizeof d);
        broken[18 + 27] = 0; /* zero bLength must stop the walk, not loop */
        assert(usb_carplay_config(broken, sizeof broken, &full) == -1);
#undef CFG
#undef IFC
    }

    puts("test_proto: ok");
    return 0;
}
