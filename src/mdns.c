/* Minimal mDNS (port of DiPlay's CarPlayBonjour): publishes this receiver as _airplay._tcp on the hotspot
 * interface, browses for the iPhone's _carplay-ctrl._tcp and asks it to connect with
 * GET /ctrl-int/1/connect. IPv4 only, which is what the head unit's hotspot serves. */
#include "mdns.h"
#include "util.h"

#include <arpa/inet.h>
#include <errno.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define T_A 1
#define T_PTR 12
#define T_TXT 16
#define T_SRV 33
#define T_ANY 255
#define FLUSH 0x8000

static mdns_config cfg;
static char instance[128], host[96];
static uint8_t txt[512];
static size_t txt_n;
static int fd = -1;
static struct sockaddr_in group = {.sin_family = AF_INET}; /* 224.0.0.251:5353, set in mdns_start */

static void put_name(bytes *b, const char *name) { /* "a.b.local" -> labels, no compression */
    for (const char *p = name; *p;) {
        const char *dot = strchr(p, '.');
        size_t n = dot ? (size_t)(dot - p) : strlen(p);
        uint8_t len = (uint8_t)n;
        bytes_put(b, &len, 1);
        bytes_put(b, p, n);
        p += n + (dot ? 1 : 0);
    }
    bytes_put(b, "", 1);
}

static void put16(bytes *b, int v) { uint8_t x[2] = {(uint8_t)(v >> 8), (uint8_t)v}; bytes_put(b, x, 2); }
static void put32(bytes *b, uint32_t v) { put16(b, (int)(v >> 16)); put16(b, (int)(v & 0xffff)); }

static void rr(bytes *b, const char *name, int type, int cls, uint32_t ttl, const bytes *rdata) {
    put_name(b, name);
    put16(b, type);
    put16(b, cls);
    put32(b, ttl);
    put16(b, (int)rdata->n);
    bytes_put(b, rdata->b, rdata->n);
}

/* One response carrying every record of our service (PTR, SRV, TXT, A): small enough and always useful. */
static void send_records(uint32_t ttl, const struct sockaddr_in *to) {
    bytes b = {0}, rd = {0};
    uint8_t head[12] = {0, 0, 0x84, 0, 0, 0, 0, 4, 0, 0, 0, 0};
    bytes_put(&b, head, 12);
    put_name(&rd, instance);
    rr(&b, "_airplay._tcp.local", T_PTR, 1, ttl, &rd);
    rd.n = 0;
    put16(&rd, 0); put16(&rd, 0); put16(&rd, cfg.port);
    put_name(&rd, host);
    rr(&b, instance, T_SRV, 1 | FLUSH, ttl, &rd);
    rd.n = 0;
    bytes_put(&rd, txt, txt_n);
    rr(&b, instance, T_TXT, 1 | FLUSH, ttl, &rd);
    rd.n = 0;
    bytes_put(&rd, &cfg.addr, 4);
    rr(&b, host, T_A, 1 | FLUSH, ttl, &rd);
    sendto(fd, b.b, b.n, 0, (const struct sockaddr *)to, sizeof *to);
    bytes_free(&b);
    bytes_free(&rd);
}

static void send_query(const char *name, int type) {
    bytes b = {0};
    uint8_t head[12] = {0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0};
    bytes_put(&b, head, 12);
    put_name(&b, name);
    put16(&b, type);
    put16(&b, 1);
    sendto(fd, b.b, b.n, 0, (struct sockaddr *)&group, sizeof group);
    bytes_free(&b);
}

/* Reads a possibly compressed name at *off into out ("a.b.local"); -1 when malformed. */
static int read_name(const uint8_t *p, size_t n, size_t *off, char *out, size_t cap) {
    size_t pos = *off, k = 0;
    int jumped = 0, hops = 0;
    for (;;) {
        if (pos >= n || ++hops > 64) return -1;
        uint8_t len = p[pos];
        if ((len & 0xc0) == 0xc0) {
            if (pos + 1 >= n) return -1;
            if (!jumped) *off = pos + 2;
            pos = (size_t)(len & 0x3f) << 8 | p[pos + 1];
            jumped = 1;
            continue;
        }
        if (!len) { if (!jumped) *off = pos + 1; break; }
        if (pos + 1 + len > n || k + len + 2 > cap) return -1;
        if (k) out[k++] = '.';
        memcpy(out + k, p + pos + 1, len);
        k += len;
        pos += 1 + len;
    }
    out[k] = 0;
    return 0;
}

/* What browsing has learnt about the iPhone. */
static char phone_instance[256], phone_host[256];
static int phone_port;
static struct in_addr phone_addr;
static int64_t last_probe;

static int64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
}

static void probe(void) {
    char ip[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &phone_addr, ip, sizeof ip);
    int s = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)phone_port), .sin_addr = phone_addr};
    struct timeval tv = {3, 0};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    if (connect(s, (struct sockaddr *)&a, sizeof a) < 0) {
        LOG("mdns: iPhone control service %s:%d unreachable: %s", ip, phone_port, strerror(errno));
        close(s);
        return;
    }
    char id[16] = {0}, req[512];
    for (const char *p = cfg.device_id; *p && strlen(id) < 12; p++) if (*p != ':') id[strlen(id)] = *p;
    int k = snprintf(req, sizeof req,
                     "GET /ctrl-int/1/connect HTTP/1.1\r\nHost: %s:%d\r\nUser-Agent: AirPlay/%s\r\n"
                     "AirPlay-Receiver-Device-ID: %s\r\nConnection: close\r\n\r\n",
                     ip, phone_port, cfg.source_version, id);
    send(s, req, (size_t)k, MSG_NOSIGNAL);
    char line[128] = {0};
    ssize_t got = recv(s, line, sizeof line - 1, 0);
    char *nl = got > 0 ? strpbrk(line, "\r\n") : NULL;
    if (nl) *nl = 0;
    LOG("mdns: asked iPhone at %s:%d to connect: %s", ip, phone_port, got > 0 ? line : "no answer");
    close(s);
}

static void handle_packet(const uint8_t *p, size_t n, const struct sockaddr_in *from) {
    if (n < 12) return;
    int flags = p[2] << 8 | p[3], qd = p[4] << 8 | p[5], an = p[6] << 8 | p[7], ns = p[8] << 8 | p[9],
        ar = p[10] << 8 | p[11];
    size_t off = 12;
    char name[256];
    if (!(flags & 0x8000)) { /* a query: answer when it asks for our service */
        int ours = 0, unicast = 0;
        for (int i = 0; i < qd; i++) {
            if (read_name(p, n, &off, name, sizeof name) || off + 4 > n) return;
            int type = p[off] << 8 | p[off + 1], cls = p[off + 2] << 8 | p[off + 3];
            off += 4;
            if ((type == T_PTR || type == T_ANY) && !strcasecmp(name, "_airplay._tcp.local")) ours = 1;
            if (!strcasecmp(name, instance) || !strcasecmp(name, host)) ours = 1;
            if (cls & FLUSH) unicast = 1; /* QU bit */
        }
        if (ours) send_records(120, unicast ? from : &group);
        return;
    }
    int total = an + ns + ar;
    for (int i = 0; i < qd; i++) { /* skip echoed questions */
        if (read_name(p, n, &off, name, sizeof name) || off + 4 > n) return;
        off += 4;
    }
    for (int i = 0; i < total; i++) {
        if (read_name(p, n, &off, name, sizeof name) || off + 10 > n) return;
        int type = p[off] << 8 | p[off + 1];
        size_t rdlen = (size_t)p[off + 8] << 8 | p[off + 9], rd = off + 10;
        off = rd + rdlen;
        if (off > n) return;
        char target[256];
        size_t at = rd;
        if (type == T_PTR && !strcasecmp(name, "_carplay-ctrl._tcp.local") && !read_name(p, n, &at, target, sizeof target)) {
            if (strcmp(phone_instance, target)) LOG("mdns: found iPhone control service '%s'", target);
            snprintf(phone_instance, sizeof phone_instance, "%s", target);
        } else if (type == T_SRV && phone_instance[0] && !strcasecmp(name, phone_instance) && rdlen > 6) {
            phone_port = p[rd + 4] << 8 | p[rd + 5];
            at = rd + 6;
            if (!read_name(p, n, &at, target, sizeof target)) snprintf(phone_host, sizeof phone_host, "%s", target);
        } else if (type == T_A && rdlen == 4 && phone_host[0] && !strcasecmp(name, phone_host)) {
            memcpy(&phone_addr, p + rd, 4);
        }
    }
    if (phone_port && phone_addr.s_addr && now_ms() - last_probe > 15000) {
        last_probe = now_ms();
        probe();
    }
}

static void *mdns_main(void *arg) {
    (void)arg;
    int64_t next_announce = 0, next_browse = 0;
    int announcements = 0;
    uint8_t buf[9000];
    for (;;) {
        int64_t now = now_ms();
        if (now >= next_announce) { /* three announcements at start, then once a minute */
            send_records(120, &group);
            next_announce = now + (++announcements < 3 ? 1000 : 60000);
        }
        if (now >= next_browse) {
            send_query("_carplay-ctrl._tcp.local", T_PTR);
            if (phone_instance[0] && !phone_port) send_query(phone_instance, T_SRV);
            if (phone_host[0] && !phone_addr.s_addr) send_query(phone_host, T_A);
            next_browse = now + 3000;
        }
        struct pollfd pfd = {fd, POLLIN, 0};
        if (poll(&pfd, 1, 500) <= 0) continue;
        struct sockaddr_in from;
        socklen_t flen = sizeof from;
        ssize_t got = recvfrom(fd, buf, sizeof buf, 0, (struct sockaddr *)&from, &flen);
        if (got > 0) handle_packet(buf, (size_t)got, &from);
    }
    return NULL;
}

int mdns_start(const mdns_config *c) {
    cfg = *c;
    inet_pton(AF_INET, "224.0.0.251", &group.sin_addr);
    group.sin_port = htons(5353);
    char id[16] = {0};
    for (const char *p = cfg.device_id; *p && strlen(id) < 12; p++) if (*p != ':') id[strlen(id)] = *p;
    snprintf(instance, sizeof instance, "%s._airplay._tcp.local", cfg.name);
    snprintf(host, sizeof host, "carplay-%s.local", id);
    /* TXT: the same keys as DiPlay's airPlayTxtRecords */
    char features[48];
    snprintf(features, sizeof features, "0x%llx,0x%llx", (unsigned long long)(cfg.features & 0xffffffffULL),
             (unsigned long long)(cfg.features >> 32));
    const char *keys[][2] = {{"deviceid", cfg.device_id}, {"features", features}, {"flags", "0x4"},
                             {"model", cfg.model}, {"srcvers", cfg.source_version}, {"protovers", "1.1"},
                             {"pi", cfg.pairing_id}, {"pk", cfg.public_key_hex}};
    txt_n = 0;
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++) {
        char kv[200];
        int k = snprintf(kv, sizeof kv, "%s=%s", keys[i][0], keys[i][1]);
        if (k <= 0 || k > 255 || txt_n + (size_t)k + 1 > sizeof txt) continue;
        txt[txt_n++] = (uint8_t)k;
        memcpy(txt + txt_n, kv, (size_t)k);
        txt_n += (size_t)k;
    }
    fd = socket(AF_INET, SOCK_DGRAM, 0);
    int on = 1, ttl = 255;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
#ifdef SO_REUSEPORT
    setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &on, sizeof on);
#endif
    struct sockaddr_in any = {.sin_family = AF_INET, .sin_port = htons(5353), .sin_addr = {INADDR_ANY}};
    if (bind(fd, (struct sockaddr *)&any, sizeof any) < 0) { LOG("mdns: bind 5353: %s", strerror(errno)); close(fd); return -1; }
    struct ip_mreq m = {.imr_multiaddr = group.sin_addr, .imr_interface = cfg.addr};
    if (setsockopt(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &m, sizeof m) < 0) LOG("mdns: join group: %s", strerror(errno));
    setsockopt(fd, IPPROTO_IP, IP_MULTICAST_IF, &cfg.addr, sizeof cfg.addr);
    setsockopt(fd, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof ttl);
    char ip[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &cfg.addr, ip, sizeof ip);
    LOG("mdns: publishing '%s' at %s:%d", cfg.name, ip, cfg.port);
    pthread_t th;
    pthread_create(&th, NULL, mdns_main, NULL);
    pthread_detach(th);
    return 0;
}
