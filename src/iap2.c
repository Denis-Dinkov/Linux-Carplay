#include "iap2.h"
#include "util.h"

#include <poll.h>
#include <unistd.h>

#define MAX_FRAME 0xffff
#define HDR 9
#define C_SYN 0x80
#define C_ACK 0x40
#define C_EAK 0x20
#define C_RST 0x10
#define CONTROL_SESSION 10
#define QCAP 64
#define ACK_SLACK 10

/* ======================= link layer (port of Iap2LinkEngine) ======================= */

typedef struct { int seq, session; uint8_t *p; size_t n; int retrans; int64_t deadline; } pkt;
typedef struct { int max_out, max_len, rto, ato, max_retrans, max_acks; } syncp;
enum { L_IDLE, L_DETECTING, L_NEGOTIATING, L_NORMAL, L_DEAD };

typedef struct {
    int state, zero_acks;
    syncp local, peer;
    int peer_sync_rx, peer_sync_seq;
    int sent_seq, last_sent_acked, last_rx, last_acked_rx, acc_acks;
    pkt unacked[QCAP], queued[QCAP], ooo[QCAP];
    int n_unacked, n_queued, n_ooo;
    uint8_t rx[MAX_FRAME];
    size_t rx_n;
    int awaiting, aw_len, aw_ctrl, aw_seq, aw_ack, aw_sess;
    int64_t marker_dl, sync_dl, sack_dl, rack_dl;
    bytes out, control;
    const char *dead_reason;
} ilink;

struct iap2_link { ilink l; };

static const uint8_t MARKER[6] = {0xff, 0x55, 0x02, 0x00, 0xee, 0x10};

uint8_t iap2_checksum(const uint8_t *b, size_t n) {
    unsigned sum = 0;
    for (size_t i = 0; i < n; i++) sum += b[i];
    return (uint8_t)(-(int)sum);
}

static int dist(int seq, int prev) { return prev < 0 ? 0 : (seq - prev) & 0xff; }

static void die(ilink *l, const char *reason) {
    if (l->state == L_DEAD) return;
    l->state = L_DEAD;
    l->dead_reason = reason;
    l->marker_dl = l->sync_dl = l->sack_dl = l->rack_dl = -1;
}

static void write_packet(ilink *l, const uint8_t *p, size_t n, int seq, int control, int session) {
    if (l->state == L_DEAD) return;
    l->acc_acks = 0;
    size_t len = p ? n + HDR + 1 : HDR;
    if (l->out.n + len > 1024 * 1024) { die(l, "pending output limit"); return; }
    uint8_t h[HDR] = {0xff, 0x5a, (uint8_t)(len >> 8), (uint8_t)len, (uint8_t)control, (uint8_t)seq, (uint8_t)l->last_rx,
                      (uint8_t)session, 0};
    h[8] = iap2_checksum(h, 8);
    bytes_put(&l->out, h, HDR);
    if (p) {
        uint8_t c = iap2_checksum(p, n);
        bytes_put(&l->out, p, n);
        bytes_put(&l->out, &c, 1);
    }
}

static void send_sync(ilink *l) {
    const syncp *s = &l->local;
    uint8_t b[10 + 9] = {1, (uint8_t)s->max_out, (uint8_t)(s->max_len >> 8), (uint8_t)s->max_len, (uint8_t)(s->rto >> 8),
                         (uint8_t)s->rto, (uint8_t)(s->ato >> 8), (uint8_t)s->ato, (uint8_t)s->max_retrans,
                         (uint8_t)s->max_acks,
                         /* sessions: control (kind 0, version 2), external accessory, file transfer */
                         CONTROL_SESSION, 0, 2, 11, 2, 1, 12, 1, 2};
    write_packet(l, b, sizeof b, l->sent_seq, C_SYN, 0);
}

static void send_ack(ilink *l) { write_packet(l, NULL, 0, l->sent_seq, C_ACK, 0); }

static void enter_negotiating(ilink *l, int64_t now) {
    l->state = L_NEGOTIATING;
    l->marker_dl = -1;
    send_sync(l);
    if (l->state != L_DEAD) l->sync_dl = now + 500;
}

static void link_init(ilink *l, int zero_acks) {
    memset(l, 0, sizeof *l);
    l->zero_acks = zero_acks;
    l->local = (syncp){4, MAX_FRAME, zero_acks ? 0 : 4000, zero_acks ? 0 : 500, zero_acks ? 0 : 4, zero_acks ? 0 : 3};
    l->peer = l->local;
    l->peer_sync_seq = -1;
    l->sent_seq = 99;
    l->last_sent_acked = l->last_acked_rx = -1;
    l->marker_dl = l->sync_dl = l->sack_dl = l->rack_dl = -1;
}

static void link_free(ilink *l) {
    for (int i = 0; i < l->n_unacked; i++) free(l->unacked[i].p);
    for (int i = 0; i < l->n_queued; i++) free(l->queued[i].p);
    for (int i = 0; i < l->n_ooo; i++) free(l->ooo[i].p);
    bytes_free(&l->out);
    bytes_free(&l->control);
}

static void link_start(ilink *l, int initiator, int64_t now) {
    l->state = L_DETECTING;
    bytes_put(&l->out, MARKER, sizeof MARKER);
    l->marker_dl = now + 1000;
    if (initiator) enter_negotiating(l, now);
}

static int peer_usable(ilink *l) { return l->peer.max_len > HDR + 1; }

static void send_packet(ilink *l, pkt p, int64_t now) {
    if (l->state != L_NORMAL || dist(l->sent_seq, l->last_sent_acked) > l->peer.max_out) {
        if (l->n_queued >= QCAP) { free(p.p); die(l, "outbound queue limit"); return; }
        l->queued[l->n_queued++] = p;
        return;
    }
    l->sent_seq = (l->sent_seq + 1) & 0xff;
    p.seq = l->sent_seq;
    p.retrans = 0;
    p.deadline = now + l->peer.rto;
    l->sack_dl = -1;
    write_packet(l, p.p, p.n, p.seq, C_ACK, p.session);
    l->last_acked_rx = l->last_rx;
    if (l->peer.max_retrans > 0 && l->n_unacked < QCAP) {
        l->unacked[l->n_unacked++] = p;
        l->rack_dl = p.deadline;
    } else {
        l->last_sent_acked = l->sent_seq;
        free(p.p);
    }
}

static void link_send(ilink *l, int session, const uint8_t *b, size_t n, int64_t now) {
    pkt p = {0, session, malloc(n ? n : 1), n, 0, 0};
    if (!p.p) return;
    memcpy(p.p, b, n);
    send_packet(l, p, now);
}

static void handle_sync(ilink *l, const uint8_t *b, size_t n, int seq, int acks) {
    if (n < 10 || b[0] != 1) return;
    syncp s = {b[1], b[2] << 8 | b[3], b[4] << 8 | b[5], b[6] << 8 | b[7], b[8], b[9]};
    if (l->state == L_NORMAL) {
        /* The peer repeats SYN+ACK until it sees our ACK: answer an exact repeat, never renegotiate. */
        if (acks && seq == l->peer_sync_seq && !memcmp(&s, &l->peer, sizeof s)) send_ack(l);
        return;
    }
    if (l->state != L_NEGOTIATING) return;
    l->peer = s;
    l->peer_sync_rx = 1;
    l->peer_sync_seq = seq;
    l->last_rx = l->last_acked_rx = seq;
    send_ack(l);
}

static void handle_ack(ilink *l, int ack, int64_t now) {
    if (l->state == L_NEGOTIATING) {
        if (!l->peer_sync_rx || !peer_usable(l)) { die(l, "peer maxLength too small"); return; }
        l->state = L_NORMAL;
        l->sync_dl = -1;
    }
    l->last_sent_acked = ack;
    int rearmed = 0;
    while (l->n_unacked) {
        int d = dist(l->unacked[0].seq, l->last_sent_acked);
        if (d > 0 && d <= l->peer.max_acks + ACK_SLACK) { l->rack_dl = l->unacked[0].deadline; rearmed = 1; break; }
        free(l->unacked[0].p);
        memmove(l->unacked, l->unacked + 1, (size_t)--l->n_unacked * sizeof(pkt));
    }
    if (!rearmed) l->rack_dl = -1;
    while (l->n_queued && dist(l->sent_seq, l->last_sent_acked) < l->peer.max_out) {
        pkt p = l->queued[0];
        memmove(l->queued, l->queued + 1, (size_t)--l->n_queued * sizeof(pkt));
        send_packet(l, p, now);
    }
}

static void handle_eak(ilink *l, const uint8_t *missing, size_t n) {
    if (l->state != L_NORMAL) return;
    for (int i = 0; i < l->n_unacked; i++) {
        pkt *p = &l->unacked[i];
        if (!memchr(missing, p->seq, n)) continue;
        if (++p->retrans == l->peer.max_retrans) { die(l, "packet not acknowledged"); return; }
        write_packet(l, p->p, p->n, p->seq, C_ACK, p->session);
        l->sack_dl = -1;
        l->rack_dl = p->deadline;
    }
}

static void handle_data(ilink *l, pkt p, int64_t now) {
    int d = dist(p.seq, l->last_rx);
    if (d == 0 || d > l->peer.max_out + ACK_SLACK) { free(p.p); send_ack(l); return; }
    for (int i = 0; i < l->n_ooo; i++) if (l->ooo[i].seq == p.seq) { free(p.p); return; }
    if (l->n_ooo >= QCAP) { free(p.p); die(l, "out-of-order limit"); return; }
    l->ooo[l->n_ooo++] = p;
    if (d > 1) {
        if (d >= l->peer.max_out) { /* extended ACK: list what is missing */
            uint8_t missing[256];
            size_t k = 0;
            for (int s = l->last_rx; dist(p.seq, s) > 1 && k < sizeof missing;) { s = (s + 1) & 0xff; missing[k++] = (uint8_t)s; }
            l->sack_dl = -1;
            write_packet(l, missing, k, l->sent_seq, C_EAK, 0);
        }
        return;
    }
    for (int progress = 1; progress;) { /* deliver every packet that is now in order */
        progress = 0;
        for (int i = 0; i < l->n_ooo; i++) {
            if (dist(l->ooo[i].seq, l->last_rx) != 1) continue;
            pkt q = l->ooo[i];
            l->ooo[i] = l->ooo[--l->n_ooo];
            l->last_rx = q.seq;
            l->peer_sync_seq = -1;
            if (q.session == CONTROL_SESSION) bytes_put(&l->control, q.p, q.n);
            free(q.p);
            progress = 1;
            break;
        }
    }
    if (l->peer.max_acks == 0) return;
    int window = l->peer.max_out > 1 ? l->peer.max_out : 1;
    if (dist(l->last_rx, l->last_acked_rx) >= window) {
        l->sack_dl = -1;
        l->last_acked_rx = l->last_rx;
        send_ack(l);
    } else {
        l->sack_dl = now + l->peer.ato;
    }
}

static void process_frame(ilink *l, int control, int seq, int ack, int session, const uint8_t *p, size_t n, int64_t now) {
    if (control & C_RST) { die(l, "peer sent reset"); return; }
    if (control & C_SYN) handle_sync(l, p, p ? n : 0, seq, control & C_ACK);
    if (control & C_ACK) { l->acc_acks++; handle_ack(l, ack, now); }
    if ((control & C_EAK) && p) handle_eak(l, p, n);
    if (!(control & ~C_ACK) && p) {
        pkt q = {seq, session, malloc(n ? n : 1), n, 0, 0};
        if (q.p) { memcpy(q.p, p, n); handle_data(l, q, now); }
    }
    if (l->peer.max_acks > 0 && l->acc_acks >= l->peer.max_acks) {
        l->acc_acks = 0;
        l->last_acked_rx = l->last_rx;
        send_ack(l);
    }
}

static void rx_discard(ilink *l, size_t n) {
    memmove(l->rx, l->rx + n, l->rx_n - n);
    l->rx_n -= n;
}

/* 1: consumed something, 0: needs more bytes */
static int parse_available(ilink *l, int64_t now) {
    if (l->state == L_DEAD) return 0;
    if (l->state == L_DETECTING) {
        if (l->rx_n < sizeof MARKER) return 0;
        if (memcmp(l->rx, MARKER, sizeof MARKER)) { die(l, "iAP2 marker not received"); return 0; }
        rx_discard(l, sizeof MARKER);
        enter_negotiating(l, now);
        return 1;
    }
    if (l->awaiting) {
        size_t need = (size_t)l->aw_len - HDR;
        if (l->rx_n < need) return 0;
        l->awaiting = 0;
        if (iap2_checksum(l->rx, need) == 0) /* payload + its checksum sums to zero */
            process_frame(l, l->aw_ctrl, l->aw_seq, l->aw_ack, l->aw_sess, l->rx, need - 1, now);
        rx_discard(l, need);
        return 1;
    }
    int discarded = 0;
    while (l->rx_n >= 2 && (l->rx[0] != 0xff || l->rx[1] != 0x5a)) { rx_discard(l, 1); discarded = 1; }
    if (l->rx_n < HDR) return discarded;
    uint8_t h[HDR];
    memcpy(h, l->rx, HDR);
    rx_discard(l, HDR);
    if (iap2_checksum(h, HDR) != 0) return 1;
    int len = h[2] << 8 | h[3];
    if (len < HDR) return 1;
    if (len == HDR) process_frame(l, h[4], h[5], h[6], h[7], NULL, 0, now);
    else l->awaiting = 1, l->aw_len = len, l->aw_ctrl = h[4], l->aw_seq = h[5], l->aw_ack = h[6], l->aw_sess = h[7];
    return 1;
}

static void link_feed(ilink *l, const uint8_t *b, size_t n, int64_t now) {
    size_t off = 0;
    while (off < n && l->state != L_DEAD) {
        size_t room = sizeof l->rx - l->rx_n, k = n - off < room ? n - off : room;
        if (!k) { if (!parse_available(l, now)) { die(l, "inbound frame too large"); return; } continue; }
        memcpy(l->rx + l->rx_n, b + off, k);
        l->rx_n += k;
        off += k;
        while (l->state != L_DEAD && parse_available(l, now)) {}
    }
}

static int64_t next_deadline(const ilink *l) {
    int64_t d[4] = {l->marker_dl, l->sync_dl, l->sack_dl, l->rack_dl}, best = -1;
    for (int i = 0; i < 4; i++) if (d[i] >= 0 && (best < 0 || d[i] < best)) best = d[i];
    return best;
}

static void link_advance(ilink *l, int64_t now) {
    for (int64_t dl; l->state != L_DEAD && (dl = next_deadline(l)) >= 0 && dl <= now;) {
        if (l->marker_dl >= 0 && l->marker_dl <= now) {
            l->marker_dl = -1;
            if (l->state == L_DETECTING) { bytes_put(&l->out, MARKER, sizeof MARKER); l->marker_dl = now + 1000; }
        } else if (l->sync_dl >= 0 && l->sync_dl <= now) {
            l->sync_dl = -1;
            if (l->state == L_NEGOTIATING) { send_sync(l); l->sync_dl = now + 500; }
        } else if (l->sack_dl >= 0 && l->sack_dl <= now) {
            l->sack_dl = -1;
            if (l->state == L_NORMAL) { l->last_acked_rx = l->last_rx; send_ack(l); }
        } else if (l->rack_dl >= 0 && l->rack_dl <= now) {
            l->rack_dl = -1;
            if (l->state != L_NORMAL || !l->n_unacked) continue;
            int next = 0;
            for (int i = 1; i < l->n_unacked; i++) if (l->unacked[i].deadline < l->unacked[next].deadline) next = i;
            int64_t second = -1;
            for (int i = 0; i < l->n_unacked; i++)
                if (i != next && (second < 0 || l->unacked[i].deadline < second)) second = l->unacked[i].deadline;
            pkt *p = &l->unacked[next];
            p->deadline = now + l->peer.rto;
            if (++p->retrans == l->peer.max_retrans) { die(l, "packet not acknowledged"); return; }
            write_packet(l, p->p, p->n, p->seq, C_ACK, p->session);
            l->rack_dl = second >= 0 ? second : p->deadline;
        }
    }
}

/* ======================= CSM messages ======================= */

static void p_put(bytes *b, int id, const void *v, size_t n) {
    uint8_t h[4] = {(uint8_t)((n + 4) >> 8), (uint8_t)(n + 4), (uint8_t)(id >> 8), (uint8_t)id};
    bytes_put(b, h, 4);
    bytes_put(b, v, n);
}
static void p_void(bytes *b, int id) { p_put(b, id, NULL, 0); }
static void p_u8(bytes *b, int id, int v) { uint8_t x = (uint8_t)v; p_put(b, id, &x, 1); }
static void p_u16(bytes *b, int id, int v) { uint8_t x[2] = {(uint8_t)(v >> 8), (uint8_t)v}; p_put(b, id, x, 2); }
static void p_u32(bytes *b, int id, uint32_t v) {
    uint8_t x[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
    p_put(b, id, x, 4);
}
static void p_str(bytes *b, int id, const char *s) { p_put(b, id, s, strlen(s) + 1); }
static size_t p_begin(bytes *b, int id) { size_t at = b->n; p_put(b, id, NULL, 0); return at; }
static void p_end(bytes *b, size_t at) {
    size_t n = b->n - at;
    b->b[at] = (uint8_t)(n >> 8);
    b->b[at + 1] = (uint8_t)n;
}

/* First parameter id in a body; NULL when absent or the framing is invalid. */
static const uint8_t *p_find(const uint8_t *b, size_t n, int id, size_t *len) {
    for (size_t off = 0; off + 4 <= n;) {
        size_t plen = (size_t)b[off] << 8 | b[off + 1];
        if (plen < 4 || plen > n - off) return NULL;
        if ((b[off + 2] << 8 | b[off + 3]) == id) { *len = plen - 4; return b + off + 4; }
        off += plen;
    }
    return NULL;
}

typedef struct {
    const iap2_config *cfg;
    const char *label;
    ilink l;
    bytes csm;
    int64_t now;
    int authenticated, identified, retried, wifi_pre, wifi_post, starts, transport_seen;
    int omitted[32], n_omitted;
} ctl;

static void send_csm(ctl *c, int id, const bytes *body) {
    size_t n = 6 + (body ? body->n : 0);
    if (n > MAX_FRAME) return;
    uint8_t *f = malloc(n);
    if (!f) return;
    f[0] = 0x40, f[1] = 0x40, f[2] = (uint8_t)(n >> 8), f[3] = (uint8_t)n, f[4] = (uint8_t)(id >> 8), f[5] = (uint8_t)id;
    if (body && body->n) memcpy(f + 6, body->b, body->n);
    size_t chunk = (size_t)(c->l.peer.max_len - HDR - 1);
    if (chunk > 65525) chunk = 65525;
    for (size_t off = 0; off < n; off += chunk) link_send(&c->l, CONTROL_SESSION, f + off, n - off < chunk ? n - off : chunk, c->now);
    free(f);
}

static int omitted(const ctl *c, int id) {
    for (int i = 0; i < c->n_omitted; i++) if (c->omitted[i] == id) return 1;
    return 0;
}

static void u16_list(ctl *c, bytes *b, int pid, const int *ids, size_t n, const int *extra, size_t m) {
    uint8_t buf[128];
    size_t k = 0;
    for (size_t i = 0; i < n + m; i++) {
        int id = i < n ? ids[i] : extra[i - n];
        if (omitted(c, id) || k + 2 > sizeof buf) continue;
        buf[k++] = (uint8_t)(id >> 8);
        buf[k++] = (uint8_t)id;
    }
    p_put(b, pid, buf, k);
}

static void send_identification(ctl *c) {
    const iap2_config *cfg = c->cfg;
    /* What the accessory sends / receives (DiPlay's lists: PowerSourceUpdate only over USB, Wi-Fi config only wireless). */
    static const int sent[] = {0xaa01, 0xaa03, 0x5000, 0x5002, 0x5200, 0x5203, 0xae00, 0xae02, 0x4157, 0x4159,
                               0x4154, 0x4156, 0x4301};
    static const int sent_wireless[] = {0x5703}, sent_wired[] = {0xae03};
    static const int received[] = {0xaa00, 0xaa02, 0xaa04, 0xaa05, 0xea00, 0xea01, 0x5001, 0x5201, 0x5202, 0x5204,
                                   0xae01, 0x4158, 0x4155, 0x4300};
    static const int received_wireless[] = {0x4e0d, 0x4e0e, 0x5702};
    bytes b = {0};
    p_str(&b, 0, cfg->name);
    p_str(&b, 1, cfg->model);
    p_str(&b, 2, cfg->manufacturer);
    p_str(&b, 3, cfg->serial);
    p_str(&b, 4, cfg->firmware);
    p_str(&b, 5, cfg->hardware);
    u16_list(c, &b, 6, sent, sizeof sent / sizeof *sent, cfg->wired ? sent_wired : sent_wireless, 1);
    u16_list(c, &b, 7, received, sizeof received / sizeof *received, received_wireless, cfg->wired ? 0 : 3);
    p_u8(&b, 8, cfg->wired ? 2 : 0); /* power: the USB port charges the iPhone; none over wireless */
    p_u16(&b, 9, 20); /* max current draw */
    size_t g = p_begin(&b, 10); /* external accessory protocol */
    p_u8(&b, 0, 1);
    p_str(&b, 1, "com.shilapi.xcertplay");
    p_u8(&b, 2, 0);
    p_end(&b, g);
    p_str(&b, 12, "en");
    p_put(&b, 13, "en", 3);
    if (cfg->wired) {
        g = p_begin(&b, 16); /* USB host transport component */
        p_u16(&b, 0, 0);
        p_str(&b, 1, "USBHostTransport");
        p_void(&b, 2);
        p_u8(&b, 3, 3); /* shortcut: CarPlay USB interface number fixed at 3 as in DiPlay; read it from the descriptors if an iPhone refuses */
        p_void(&b, 4);
        p_end(&b, g);
    } else {
        g = p_begin(&b, 17); /* Bluetooth transport component */
        p_u16(&b, 0, 0);
        p_str(&b, 1, "blue");
        p_void(&b, 2);
        p_put(&b, 3, cfg->bt_mac, 6);
        p_str(&b, 4, "blue");
        p_void(&b, 5);
        p_end(&b, g);
        g = p_begin(&b, 24); /* wireless CarPlay transport component */
        p_u16(&b, 0, 1);
        p_str(&b, 1, cfg->ssid);
        p_void(&b, 2);
        p_u16(&b, 3, 1);
        p_void(&b, 4);
        p_void(&b, 5);
        p_end(&b, g);
    }
    g = p_begin(&b, 30); /* route guidance display */
    p_u16(&b, 0, 42);
    p_str(&b, 1, "RouteGuidance");
    p_u16(&b, 2, 64);
    p_u16(&b, 4, 64);
    p_u16(&b, 6, 8);
    p_u16(&b, 7, 64);
    p_u16(&b, 8, 8);
    p_end(&b, g);
    send_csm(c, 0x1d01, &b);
    bytes_free(&b);
    LOG("iap2 %s: identification sent", c->label);
}

static void send_wifi(ctl *c) {
    if (c->cfg->wired) return; /* no Wi-Fi join over USB */
    bytes b = {0};
    p_str(&b, 1, c->cfg->ssid);
    p_str(&b, 2, c->cfg->passphrase);
    p_u8(&b, 3, c->cfg->security);
    p_u8(&b, 4, c->cfg->channel);
    send_csm(c, 0x5703, &b);
    bytes_free(&b);
    LOG("iap2 %s: Wi-Fi configuration sent (ssid %s, channel %d)", c->label, c->cfg->ssid, c->cfg->channel);
}

static void send_start_session(ctl *c) {
    bytes b = {0};
    size_t g;
    if (c->cfg->wired) { /* where the iPhone opens AirPlay: our link-local address on the NCM link */
        g = p_begin(&b, 0);
        p_str(&b, 0, c->cfg->ip);
        p_end(&b, g);
    } else {
        g = p_begin(&b, 1);
        p_str(&b, 0, c->cfg->ssid);
        p_str(&b, 1, c->cfg->passphrase);
        p_u8(&b, 2, c->cfg->channel);
        p_str(&b, 3, c->cfg->ip);
        p_u8(&b, 4, c->cfg->security);
        p_end(&b, g);
    }
    p_u32(&b, 2, (uint32_t)c->cfg->airplay_port);
    p_str(&b, 3, c->cfg->device_id);
    p_str(&b, 4, c->cfg->public_key_hex);
    p_str(&b, 5, c->cfg->source_version);
    send_csm(c, 0x4301, &b);
    bytes_free(&b);
    LOG("iap2 %s: CarPlay start session sent (AirPlay at %s port %d)", c->label, c->cfg->ip, c->cfg->airplay_port);
}

static void send_subscriptions(ctl *c) {
    bytes b = {0};
    if (c->cfg->wired) { /* PowerSourceUpdate: available current, charge while powered */
        p_u16(&b, 0, c->cfg->charge_ma);
        p_u8(&b, 1, 1);
        send_csm(c, 0xae03, &b);
        b.n = 0;
    }
    size_t g = p_begin(&b, 0); /* now playing: media item attributes */
    static const int item[] = {1, 4, 6, 12, 26}, player[] = {0, 1, 7};
    for (size_t i = 0; i < 5; i++) p_void(&b, item[i]);
    p_end(&b, g);
    g = p_begin(&b, 1); /* playback attributes */
    for (size_t i = 0; i < 3; i++) p_void(&b, player[i]);
    p_end(&b, g);
    send_csm(c, 0x5000, &b);
    b.n = 0;
    p_u16(&b, 0, 42); p_void(&b, 1); p_void(&b, 2);
    send_csm(c, 0x5200, &b); /* route guidance */
    b.n = 0;
    p_void(&b, 4); p_void(&b, 5); p_void(&b, 6);
    send_csm(c, 0xae00, &b); /* power */
    b.n = 0;
    p_void(&b, 0); p_void(&b, 4); p_void(&b, 5);
    send_csm(c, 0x4157, &b); /* communications */
    b.n = 0;
    static const int call[] = {0, 1, 2, 3, 4, 11};
    for (size_t i = 0; i < 6; i++) p_void(&b, call[i]);
    send_csm(c, 0x4154, &b); /* call state */
    bytes_free(&b);
    LOG("iap2 %s: subscriptions sent", c->label);
}

/* IdentificationRejected that lists only unknown message ids: drop them and retry once. */
static int take_omittable(ctl *c, const uint8_t *body, size_t n) {
    int any = 0;
    for (size_t off = 0; off + 4 <= n;) {
        size_t plen = (size_t)body[off] << 8 | body[off + 1];
        int id = body[off + 2] << 8 | body[off + 3];
        if (plen < 4 || plen > n - off) return 0;
        if (id != 6 && id != 7) return 0;
        if ((plen - 4) % 2) return 0;
        for (size_t k = off + 4; k + 1 < off + plen; k += 2) {
            int msg = body[k] << 8 | body[k + 1];
            if ((msg & 0xff00) == 0xaa00 || c->n_omitted >= 32) return 0; /* never drop authentication */
            c->omitted[c->n_omitted++] = msg;
            any = 1;
        }
        off += plen;
    }
    return any;
}

static int handle_csm(ctl *c, int id, const uint8_t *body, size_t n) {
    bytes b = {0};
    size_t len;
    const uint8_t *p;
    switch (id) {
    case 0x1d00: send_identification(c); break;
    case 0x1d02: c->identified = 1; LOG("iap2 %s: identification accepted", c->label); break;
    case 0x1d03:
        if (c->retried || !take_omittable(c, body, n)) { LOG("iap2 %s: identification rejected", c->label); return -1; }
        c->retried = 1;
        LOG("iap2 %s: identification retry without %d unsupported messages", c->label, c->n_omitted);
        send_identification(c);
        break;
    case 0xaa00:
        if (!c->cfg->mfi || mfi_certificate(c->cfg->mfi, &b)) { LOG("iap2 %s: no MFi certificate", c->label); return -1; }
        {
            bytes body2 = {0};
            p_put(&body2, 0, b.b, b.n);
            send_csm(c, 0xaa01, &body2);
            bytes_free(&body2);
        }
        LOG("iap2 %s: MFi certificate sent (%zu bytes)", c->label, b.n);
        break;
    case 0xaa02:
        if (!(p = p_find(body, n, 0, &len)) || !len || len > 128) { LOG("iap2 %s: bad MFi challenge", c->label); return -1; }
        if (!c->cfg->mfi || mfi_sign(c->cfg->mfi, p, len, &b)) { LOG("iap2 %s: MFi signing failed", c->label); return -1; }
        {
            bytes body2 = {0};
            p_put(&body2, 0, b.b, b.n);
            send_csm(c, 0xaa03, &body2);
            bytes_free(&body2);
        }
        LOG("iap2 %s: MFi challenge answered", c->label);
        break;
    case 0xaa05:
        c->authenticated = 1;
        LOG("iap2 %s: MFi authentication accepted", c->label);
        send_subscriptions(c);
        break;
    case 0xaa04: LOG("iap2 %s: iPhone rejected MFi authentication", c->label); return -1;
    case 0x5702:
        if (c->transport_seen ? c->wifi_post++ < 2 : c->wifi_pre++ < 5) send_wifi(c);
        break;
    case 0x4300:
        LOG("iap2 %s: CarPlay availability received", c->label);
        if (c->starts++ < 3) send_start_session(c);
        break;
    case 0x4e0d:
        p = p_find(body, n, 0, &len);
        LOG("iap2 %s: wireless CarPlay %s", c->label, p && len && p[0] ? "available" : "unavailable");
        break;
    case 0x4e0e:
        c->transport_seen = 1;
        LOG("iap2 %s: device transport identified; resending Wi-Fi configuration", c->label);
        if (c->wifi_post++ < 2) send_wifi(c);
        break;
    default: break; /* now playing, route guidance, calls: not shown on this head unit yet */
    }
    bytes_free(&b);
    return 0;
}

/* Extracts complete CSM frames (0x4040 | len | id | body) from the control-session bytes. */
static int drain_csm(ctl *c) {
    bytes_put(&c->csm, c->l.control.b, c->l.control.n);
    c->l.control.n = 0;
    for (;;) {
        while (c->csm.n >= 2 && (c->csm.b[0] != 0x40 || c->csm.b[1] != 0x40)) bytes_consume(&c->csm, 1);
        if (c->csm.n < 6) return 0;
        size_t len = (size_t)c->csm.b[2] << 8 | c->csm.b[3];
        if (len < 6) { bytes_consume(&c->csm, 1); continue; }
        if (c->csm.n < len) return 0;
        int id = c->csm.b[4] << 8 | c->csm.b[5];
        uint8_t *body = malloc(len - 6 + 1);
        if (!body) return -1;
        memcpy(body, c->csm.b + 6, len - 6);
        bytes_consume(&c->csm, len);
        int r = handle_csm(c, id, body, len - 6);
        free(body);
        if (r) return r;
    }
}

int iap2_run(const iap2_config *cfg, const char *label, int initiator, int zero_acks, iap2_read_fn rd,
             iap2_write_fn wr, void *ctx) {
    ctl *c = calloc(1, sizeof *c);
    if (!c) return -1;
    c->cfg = cfg;
    c->label = label;
    link_init(&c->l, zero_acks);
    c->now = mono_ns() / 1000000;
    link_start(&c->l, initiator, c->now);
    uint8_t buf[4096];
    int result = -1;
    LOG("iap2 %s: link starting", label);
    for (;;) {
        if (drain_csm(c)) break;
        if (c->l.out.n) {
            if (wr(ctx, c->l.out.b, c->l.out.n)) { LOG("iap2 %s: write failed", label); break; }
            c->l.out.n = 0;
        }
        if (c->l.state == L_DEAD) { LOG("iap2 %s: link ended (%s)", label, c->l.dead_reason); break; }
        c->now = mono_ns() / 1000000;
        int64_t dl = next_deadline(&c->l);
        int timeout = dl < 0 ? 1000 : dl <= c->now ? 0 : (int)(dl - c->now > 1000 ? 1000 : dl - c->now);
        long n = rd(ctx, buf, sizeof buf, timeout);
        c->now = mono_ns() / 1000000;
        if (n < 0) { LOG("iap2 %s: transport closed", label); result = c->authenticated ? 0 : -1; break; }
        if (n > 0) link_feed(&c->l, buf, (size_t)n, c->now);
        link_advance(&c->l, c->now);
    }
    link_free(&c->l);
    bytes_free(&c->csm);
    free(c);
    return result;
}

long iap2_fd_read(void *ctx, uint8_t *buf, size_t n, int timeout_ms) {
    int fd = *(int *)ctx;
    struct pollfd p = {fd, POLLIN, 0};
    int r = poll(&p, 1, timeout_ms);
    if (r == 0) return 0;
    ssize_t got = r > 0 ? read(fd, buf, n) : -1;
    return got > 0 ? got : -1;
}

int iap2_fd_write(void *ctx, const uint8_t *buf, size_t n) {
    int fd = *(int *)ctx;
    while (n) {
        ssize_t w = write(fd, buf, n);
        if (w <= 0) return -1;
        buf += w, n -= (size_t)w;
    }
    return 0;
}

iap2_link *iap2_link_new(int initiator, int zero_acks) {
    iap2_link *x = calloc(1, sizeof *x);
    if (!x) return NULL;
    link_init(&x->l, zero_acks);
    link_start(&x->l, initiator, mono_ns() / 1000000);
    return x;
}
void iap2_link_free(iap2_link *x) { if (x) { link_free(&x->l); free(x); } }
void iap2_link_feed(iap2_link *x, const uint8_t *b, size_t n) { link_feed(&x->l, b, n, mono_ns() / 1000000); }
void iap2_link_tick(iap2_link *x) { link_advance(&x->l, mono_ns() / 1000000); }
int iap2_link_ready(const iap2_link *x) { return x->l.state == L_NORMAL; }
int iap2_link_dead(const iap2_link *x) { return x->l.state == L_DEAD; }
void iap2_link_send_control(iap2_link *x, const uint8_t *b, size_t n) {
    link_send(&x->l, CONTROL_SESSION, b, n, mono_ns() / 1000000);
}
bytes *iap2_link_output(iap2_link *x) { return &x->l.out; }
bytes *iap2_link_control(iap2_link *x) { return &x->l.control; }
