/* Plays the iPhone's side of a CarPlay AirPlay session against diplay, so the receiver can be tested
 * end to end without a phone: pair-setup (SRP-6a), pair-verify, encrypted control channel, /info,
 * MFi /auth-setup (checked against the certificate), SETUP of session/screen/audio, the event channel,
 * then encrypted H.264 frames and AAC + PCM audio with Wi-Fi-like stalls, /feedback and TEARDOWN.
 * It shares crypto, TLV8, bplist and framing code with the receiver, so it proves the two sides agree;
 * compatibility with a real iPhone rests on these being faithful ports of DiPlay. */
#include "bplist.h"
#include "crypto.h"
#include "iap2.h"
#include "pairing.h"
#include "tlv8.h"
#include "util.h"

#include <arpa/inet.h>
#include <assert.h>
#include <errno.h>
#include <libavcodec/avcodec.h>
#include <math.h>
#include <netinet/in.h>
#include <openssl/bn.h>
#include <openssl/ecdsa.h>
#include <openssl/evp.h>
#include <openssl/pkcs7.h>
#include <openssl/x509.h>
#include <poll.h>
#include <pthread.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define SEC 1000000000LL
#define CHECK(cond, ...) do { if (!(cond)) { LOG("FAIL: " __VA_ARGS__); exit(1); } } while (0)

static const char *host = "127.0.0.1", *h264 = NULL, *cert_path = NULL;
static int port = 7000, fps = 20, seconds = 20, iap_port = 0;
static int ctl_fd;
static frame_cipher ctl;
static int ctl_on;
static uint8_t shared[32];
static int64_t start_at;
static int port_global(void);

static int64_t mono(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * SEC + t.tv_nsec; }

static void sleep_until(int64_t t) {
    struct timespec ts = {t / SEC, t % SEC};
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR) {}
}

/* 300 ms stall every 10 s, then a burst; otherwise up to 4 ms jitter. */
static int64_t arrival_for(int64_t t) {
    int64_t phase = t % (10 * SEC);
    if (phase < 300000000LL) return start_at + t - phase + 300000000LL;
    return start_at + t + (rand() % 4000) * 1000LL;
}

static int connect_to(int p, int type) {
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)p)};
    inet_pton(AF_INET, host, &a.sin_addr);
    int fd = socket(AF_INET, type, 0);
    CHECK(fd >= 0 && connect(fd, (struct sockaddr *)&a, sizeof a) == 0, "connect to port %d: %s", p, strerror(errno));
    return fd;
}

static void send_all(int fd, const void *b, size_t n) {
    const uint8_t *p = b;
    while (n) { ssize_t r = send(fd, p, n, MSG_NOSIGNAL); CHECK(r > 0, "send"); p += r, n -= (size_t)r; }
}

/* One request/response on the control channel. Returns status, body in out. */
static int request(const char *method, const char *path, const char *ctype, const void *body, size_t n, bytes *out) {
    static int cseq;
    char head[512];
    int k = snprintf(head, sizeof head, "%s %s RTSP/1.0\r\nCSeq: %d\r\n%s%s%sContent-Length: %zu\r\n\r\n", method, path,
                     ++cseq, ctype ? "Content-Type: " : "", ctype ? ctype : "", ctype ? "\r\n" : "", n);
    bytes plain = {0}, wire = {0};
    bytes_put(&plain, head, (size_t)k);
    bytes_put(&plain, body, n);
    if (ctl_on) frame_encrypt(&ctl, plain.b, plain.n, &wire);
    else bytes_put(&wire, plain.b, plain.n);
    send_all(ctl_fd, wire.b, wire.n);
    bytes_free(&plain);
    bytes_free(&wire);
    bytes enc = {0}, in = {0};
    uint8_t buf[16384];
    for (;;) {
        ssize_t r = recv(ctl_fd, buf, sizeof buf, 0);
        CHECK(r > 0, "%s %s: connection closed", method, path);
        if (ctl_on) { bytes_put(&enc, buf, (size_t)r); CHECK(!frame_decrypt(&ctl, &enc, &in), "control decrypt"); }
        else bytes_put(&in, buf, (size_t)r);
        char *end = in.n >= 4 ? memmem(in.b, in.n, "\r\n\r\n", 4) : NULL;
        if (!end) continue;
        size_t hlen = (size_t)(end - (char *)in.b) + 4;
        char *cl = memmem(in.b, hlen, "Content-Length:", 15);
        size_t blen = cl ? strtoul(cl + 15, NULL, 10) : 0;
        if (in.n < hlen + blen) continue;
        int status = atoi((char *)in.b + 9);
        out->n = 0;
        bytes_put(out, in.b + hlen, blen);
        bytes_free(&enc);
        bytes_free(&in);
        return status;
    }
}

/* ---- pairing, controller side ---- */

static const char *N_HEX =
    "FFFFFFFFFFFFFFFFC90FDAA22168C234C4C6628B80DC1CD129024E088A67CC74020BBEA63B139B22514A08798E3404DDEF9519B3CD3A431B"
    "302B0A6DF25F14374FE1356D6D51C245E485B576625E7EC6F44C42E9A637ED6B0BFF5CB6F406B7EDEE386BFB5A899FA5AE9F24117C4B1FE6"
    "49286651ECE45B3DC2007CB8A163BF0598DA48361C55D39A69163FA8FD24CF5F83655D23DCA3AD961C62F356208552BB9ED529077096966D"
    "670C354E4ABC9804F1746C08CA18217C32905E462E36CE3BE39E772C180E86039B2783A2EC07A28FB5C55DF06F4C52C9DE2BCBF695581718"
    "3995497CEA956AE515D2261898FA051015728E5A8AAAC42DAD33170D04507A33A85521ABDF1CBA64ECFB850458DBEF0A8AEA71575D060C7D"
    "B3970F85A6E1E4C7ABF5AE8CDB0933D71E8C94E04A25619DCEE3D2261AD2EE6BF12FFA06D98A0864D87602733EC86A64521F2B18177B200C"
    "BBE117577A615D6C770988C0BAD946E208E24FA074E5AB3143DB5BFCE0FD108E4B82D120A93AD2CAFFFFFFFFFFFFFFFF";

static BIGNUM *H(const part *p, int n) { uint8_t h[64]; sha512v(h, n, p); return BN_bin2bn(h, 64, NULL); }

static void pair(void) {
    bytes out = {0}, req = {0};
    uint8_t s = 1;
    tlv8 t;
    /* M1 -> M2 */
    tlv8_put(&req, 0x06, &s, 1);
    CHECK(request("POST", "/pair-setup", "application/pairing+tlv8", req.b, req.n, &out) == 200, "pair-setup M1");
    tlv8_decode(&t, out.b, out.n);
    CHECK(t.n[0x06] == 1 && t.v[0x06][0] == 2 && t.n[0x03] == 384 && t.n[0x02] == 16, "pair-setup M2 shape");
    /* SRP client */
    BN_CTX *ctx = BN_CTX_new();
    BIGNUM *N = NULL, *g = BN_new(), *a = BN_new(), *A = BN_new(), *B = BN_bin2bn(t.v[0x03], 384, NULL);
    BN_hex2bn(&N, N_HEX);
    BN_set_word(g, 5);
    BN_rand(a, 256, -1, 0);
    BN_mod_exp(A, g, a, N, ctx);
    uint8_t Ap[384], Bp[384], Nb[384], gp[384], g1 = 5, inner[64], salt[16], K[64], hN[64], hG[64], hI[64], M1[64], M2[64];
    memcpy(salt, t.v[0x02], 16);
    BN_bn2binpad(A, Ap, 384);
    BN_bn2binpad(B, Bp, 384);
    int nlen = BN_bn2bin(N, Nb);
    BN_bn2binpad(g, gp, 384);
    BIGNUM *k = H((part[]){{Nb, (size_t)nlen}, {gp, 384}}, 2), *u = H((part[]){{Ap, 384}, {Bp, 384}}, 2);
    sha512v(inner, 1, (part[]){{"Pair-Setup:3939", 15}});
    BIGNUM *x = H((part[]){{salt, 16}, {inner, 64}}, 2), *S = BN_new(), *tmp = BN_new(), *e = BN_new();
    BN_mod_exp(tmp, g, x, N, ctx); /* S = (B - k*g^x)^(a + u*x) */
    BN_mod_mul(tmp, k, tmp, N, ctx);
    BN_mod_sub(tmp, B, tmp, N, ctx);
    BN_mul(e, u, x, ctx);
    BN_add(e, e, a);
    BN_mod_exp(S, tmp, e, N, ctx);
    uint8_t Sb[384];
    int slen = BN_bn2bin(S, Sb);
    sha512v(K, 1, (part[]){{Sb, (size_t)slen}});
    sha512v(hN, 1, (part[]){{Nb, (size_t)nlen}});
    sha512v(hG, 1, (part[]){{&g1, 1}});
    for (int i = 0; i < 64; i++) hN[i] ^= hG[i];
    sha512v(hI, 1, (part[]){{"Pair-Setup", 10}});
    sha512v(M1, 6, (part[]){{hN, 64}, {hI, 64}, {salt, 16}, {Ap, 384}, {Bp, 384}, {K, 64}});
    sha512v(M2, 3, (part[]){{Ap, 384}, {M1, 64}, {K, 64}});
    tlv8_free(&t);
    /* M3 -> M4 */
    req.n = 0;
    s = 3;
    tlv8_put(&req, 0x06, &s, 1);
    tlv8_put(&req, 0x03, Ap, 384);
    tlv8_put(&req, 0x04, M1, 64);
    CHECK(request("POST", "/pair-setup", "application/pairing+tlv8", req.b, req.n, &out) == 200, "pair-setup M3");
    tlv8_decode(&t, out.b, out.n);
    CHECK(t.n[0x04] == 64 && !memcmp(t.v[0x04], M2, 64), "pair-setup M4: server proof mismatch");
    tlv8_free(&t);
    LOG("ok: SRP-6a pair-setup proofs agree");
    /* M5 -> M6: exchange long-term keys */
    uint8_t ltsk[32], ltpk[32], sk[32], sig[64], key[32], nonce[12];
    const char *cid = "FAKE-IPHONE-0001";
    rand_bytes(ltsk, 32);
    ed25519_public(ltpk, ltsk);
    hkdf_sha512(sk, 32, K, 64, "Pair-Setup-Controller-Sign-Salt", "Pair-Setup-Controller-Sign-Info");
    bytes msg = {0}, sub = {0};
    bytes_put(&msg, sk, 32);
    bytes_put(&msg, cid, strlen(cid));
    bytes_put(&msg, ltpk, 32);
    ed25519_sign(sig, ltsk, msg.b, msg.n);
    tlv8_put(&sub, 0x01, cid, strlen(cid));
    tlv8_put(&sub, 0x03, ltpk, 32);
    tlv8_put(&sub, 0x0a, sig, 64);
    hkdf_sha512(key, 32, K, 64, "Pair-Setup-Encrypt-Salt", "Pair-Setup-Encrypt-Info");
    uint8_t sealed[512];
    nonce_label(nonce, "PS-Msg05");
    chacha_seal(key, nonce, NULL, 0, sub.b, sub.n, sealed);
    req.n = 0;
    s = 5;
    tlv8_put(&req, 0x06, &s, 1);
    tlv8_put(&req, 0x05, sealed, sub.n + 16);
    CHECK(request("POST", "/pair-setup", "application/pairing+tlv8", req.b, req.n, &out) == 200, "pair-setup M5");
    tlv8_decode(&t, out.b, out.n);
    CHECK(t.n[0x06] == 1 && t.v[0x06][0] == 6 && t.n[0x05] > 16, "pair-setup M6 shape (error %d)", t.n[7] ? t.v[7][0] : 0);
    uint8_t plain[512];
    nonce_label(nonce, "PS-Msg06");
    CHECK(!chacha_open(key, nonce, NULL, 0, t.v[0x05], t.n[0x05], plain), "pair-setup M6 decrypt");
    tlv8 acc;
    tlv8_decode(&acc, plain, t.n[0x05] - 16);
    uint8_t acc_ltpk[32];
    char acc_id[64] = {0};
    CHECK(acc.n[0x03] == 32 && acc.n[0x0a] == 64 && acc.n[0x01] < 64, "pair-setup M6 accessory fields");
    memcpy(acc_ltpk, acc.v[0x03], 32);
    memcpy(acc_id, acc.v[0x01], acc.n[0x01]);
    hkdf_sha512(sk, 32, K, 64, "Pair-Setup-Accessory-Sign-Salt", "Pair-Setup-Accessory-Sign-Info");
    msg.n = 0;
    bytes_put(&msg, sk, 32);
    bytes_put(&msg, acc_id, strlen(acc_id));
    bytes_put(&msg, acc_ltpk, 32);
    CHECK(ed25519_verify(acc_ltpk, msg.b, msg.n, acc.v[0x0a]), "pair-setup M6 accessory signature");
    tlv8_free(&acc);
    tlv8_free(&t);
    LOG("ok: pair-setup complete, accessory %s", acc_id);

    /* pair-verify */
    uint8_t eph_sk[32], eph_pk[32], acc_eph[32];
    x25519_keypair(eph_sk, eph_pk);
    req.n = 0;
    s = 1;
    tlv8_put(&req, 0x06, &s, 1);
    tlv8_put(&req, 0x03, eph_pk, 32);
    CHECK(request("POST", "/pair-verify", "application/pairing+tlv8", req.b, req.n, &out) == 200, "pair-verify M1");
    tlv8_decode(&t, out.b, out.n);
    CHECK(t.n[0x03] == 32 && t.n[0x05] > 16, "pair-verify M2 shape");
    memcpy(acc_eph, t.v[0x03], 32);
    x25519_shared(shared, eph_sk, acc_eph);
    hkdf_sha512(key, 32, shared, 32, "Pair-Verify-Encrypt-Salt", "Pair-Verify-Encrypt-Info");
    nonce_label(nonce, "PV-Msg02");
    CHECK(!chacha_open(key, nonce, NULL, 0, t.v[0x05], t.n[0x05], plain), "pair-verify M2 decrypt");
    tlv8_decode(&acc, plain, t.n[0x05] - 16);
    msg.n = 0;
    bytes_put(&msg, acc_eph, 32);
    bytes_put(&msg, acc_id, strlen(acc_id));
    bytes_put(&msg, eph_pk, 32);
    CHECK(acc.n[0x0a] == 64 && ed25519_verify(acc_ltpk, msg.b, msg.n, acc.v[0x0a]), "pair-verify M2 signature");
    tlv8_free(&acc);
    tlv8_free(&t);
    msg.n = 0;
    bytes_put(&msg, eph_pk, 32);
    bytes_put(&msg, cid, strlen(cid));
    bytes_put(&msg, acc_eph, 32);
    ed25519_sign(sig, ltsk, msg.b, msg.n);
    sub.n = 0;
    tlv8_put(&sub, 0x01, cid, strlen(cid));
    tlv8_put(&sub, 0x0a, sig, 64);
    nonce_label(nonce, "PV-Msg03");
    chacha_seal(key, nonce, NULL, 0, sub.b, sub.n, sealed);
    req.n = 0;
    s = 3;
    tlv8_put(&req, 0x06, &s, 1);
    tlv8_put(&req, 0x05, sealed, sub.n + 16);
    CHECK(request("POST", "/pair-verify", "application/pairing+tlv8", req.b, req.n, &out) == 200, "pair-verify M3");
    tlv8_decode(&t, out.b, out.n);
    CHECK(t.n[0x06] == 1 && t.v[0x06][0] == 4 && !t.present[0x07], "pair-verify M4 (rejected)");
    tlv8_free(&t);
    /* The iPhone writes with Control-Write and reads with Control-Read. */
    frame_cipher_init(&ctl, shared, "Control-Salt", "Control-Read-Encryption-Key", "Control-Write-Encryption-Key");
    ctl_on = 1;
    LOG("ok: pair-verify complete, control channel encrypted");
    bytes_free(&msg);
    bytes_free(&sub);
    bytes_free(&req);
    bytes_free(&out);
    BN_free(N); BN_free(g); BN_free(a); BN_free(A); BN_free(B); BN_free(k); BN_free(u); BN_free(x);
    BN_free(S); BN_free(tmp); BN_free(e);
    BN_CTX_free(ctx);
}

/* /auth-setup: decrypt the signature and verify it with the certificate's key. */
static void auth_setup(void) {
    uint8_t priv[32], pub[33], sh[32], key[20], iv[20], h[32];
    pub[0] = 1;
    x25519_keypair(priv, pub + 1);
    bytes out = {0};
    CHECK(request("POST", "/auth-setup", "application/octet-stream", pub, 33, &out) == 200, "auth-setup refused");
    CHECK(out.n > 40, "auth-setup response too short");
    uint32_t clen = (uint32_t)out.b[32] << 24 | (uint32_t)out.b[33] << 16 | (uint32_t)out.b[34] << 8 | out.b[35];
    CHECK(36 + clen + 4 <= out.n, "auth-setup certificate length");
    const uint8_t *cert = out.b + 36, *sp = cert + clen + 4;
    uint32_t slen = (uint32_t)sp[-4] << 24 | (uint32_t)sp[-3] << 16 | (uint32_t)sp[-2] << 8 | sp[-1];
    CHECK(sp + slen <= out.b + out.n && slen == 64, "auth-setup signature length %u", slen);
    x25519_shared(sh, priv, out.b);
    sha1v(key, 2, (part[]){{"AES-KEY", 7}, {sh, 32}});
    sha1v(iv, 2, (part[]){{"AES-IV", 6}, {sh, 32}});
    uint8_t raw[64];
    aes128_ctr(key, iv, sp, 64, raw);
    sha256v(h, 2, (part[]){{out.b, 32}, {pub + 1, 32}});
    const unsigned char *p = cert;
    PKCS7 *p7 = d2i_PKCS7(NULL, &p, clen);
    CHECK(p7 && PKCS7_type_is_signed(p7), "auth-setup certificate is not PKCS#7");
    EVP_PKEY *pk = X509_get0_pubkey(sk_X509_value(p7->d.sign->cert, 0));
    ECDSA_SIG *es = ECDSA_SIG_new();
    ECDSA_SIG_set0(es, BN_bin2bn(raw, 32, NULL), BN_bin2bn(raw + 32, 32, NULL));
    unsigned char *der = NULL;
    int dlen = i2d_ECDSA_SIG(es, &der);
    EVP_PKEY_CTX *c = EVP_PKEY_CTX_new(pk, NULL);
    CHECK(c && EVP_PKEY_verify_init(c) > 0 && EVP_PKEY_verify(c, der, (size_t)dlen, h, 32) == 1,
          "auth-setup signature does not verify");
    EVP_PKEY_CTX_free(c);
    OPENSSL_free(der);
    ECDSA_SIG_free(es);
    PKCS7_free(p7);
    bytes_free(&out);
    LOG("ok: MFi auth-setup signature verifies against the certificate");
}

/* ---- event channel: answer the receiver's commands ---- */

static frame_cipher ev;
static int ev_fd, keyframes, touches;
static pthread_mutex_t tunnel_mu = PTHREAD_MUTEX_INITIALIZER;
static bytes tunnel_in; /* iAP2 link bytes the receiver sent with iAPSendMessage */

static void *event_reader(void *arg) {
    (void)arg;
    bytes enc = {0}, in = {0};
    uint8_t buf[8192];
    for (;;) {
        ssize_t r = recv(ev_fd, buf, sizeof buf, 0);
        if (r <= 0) break;
        bytes_put(&enc, buf, (size_t)r);
        if (frame_decrypt(&ev, &enc, &in)) { LOG("FAIL: event decrypt"); exit(1); }
        char *end;
        while (in.n && (end = memmem(in.b, in.n, "\r\n\r\n", 4))) {
            size_t hlen = (size_t)(end - (char *)in.b) + 4;
            char *cl = memmem(in.b, hlen, "Content-Length:", 15);
            size_t blen = cl ? strtoul(cl + 15, NULL, 10) : 0;
            if (in.n < hlen + blen) break;
            if (!memcmp(in.b, "POST /command", 13)) {
                pv *cmd = bplist_decode(in.b + hlen, blen);
                const char *type = pv_str_or(pv_get(cmd, "type"), "?");
                if (!strcmp(type, "forceKeyFrame")) keyframes++;
                if (!strcmp(type, "hidSendReport")) touches++;
                const pv *data = pv_get(pv_get(cmd, "params"), "data");
                if (!strcmp(type, "iAPSendMessage") && data && data->t == PV_DATA) {
                    pthread_mutex_lock(&tunnel_mu);
                    bytes_put(&tunnel_in, data->d, data->n);
                    pthread_mutex_unlock(&tunnel_mu);
                } else {
                    LOG("event: receiver sent %s", type);
                }
                pv_free(cmd);
                const char *ok = "RTSP/1.0 200 OK\r\nContent-Length: 0\r\n\r\n";
                bytes wire = {0};
                frame_encrypt(&ev, (const uint8_t *)ok, strlen(ok), &wire);
                send_all(ev_fd, wire.b, wire.n);
                bytes_free(&wire);
            }
            bytes_consume(&in, hlen + blen);
        }
    }
    return NULL;
}

/* ---- media ---- */

typedef struct { size_t off, len; } au;
static uint8_t *file;
static au *units;
static size_t nunits;
static uint8_t scr_key[32], aac_key[32], pcm_key[32];

static void load_h264(void) {
    FILE *f = fopen(h264, "rb");
    CHECK(f, "open %s", h264);
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    rewind(f);
    file = malloc((size_t)n);
    CHECK(fread(file, 1, (size_t)n, f) == (size_t)n, "read %s", h264);
    fclose(f);
    units = malloc(sizeof *units * 65536);
    size_t cur = 0;
    int vcl = 0;
    for (size_t i = 0; i + 4 < (size_t)n; i++) {
        if (file[i] || file[i + 1] || file[i + 2] != 1) continue;
        size_t nal = i > 0 && !file[i - 1] ? i - 1 : i;
        int t = file[i + 3] & 0x1f;
        if (vcl && (t == 9 || t == 7 || t == 8 || t == 6 || ((t == 1 || t == 5) && (file[i + 4] & 0x80)))) {
            units[nunits++] = (au){cur, nal - cur};
            cur = nal;
            vcl = 0;
        }
        if (t == 1 || t == 5) vcl = 1;
        i += 3;
    }
    if (vcl) units[nunits++] = (au){cur, (size_t)n - cur};
}

/* Annex B access unit -> iPhone form: 4-byte big-endian NAL lengths, SPS/PPS kept out (they go in avcC). */
static void to_length_prefixed(const uint8_t *p, size_t n, bytes *out, bytes *sps, bytes *pps) {
    size_t i = 0;
    while (i + 3 < n) {
        if (p[i] || p[i + 1] || (p[i + 2] != 1 && !(p[i + 2] == 0 && i + 3 < n && p[i + 3] == 1))) { i++; continue; }
        size_t start = i + (p[i + 2] == 1 ? 3 : 4), end = start;
        while (end + 3 < n && !(p[end] == 0 && p[end + 1] == 0 && (p[end + 2] == 1 || (p[end + 2] == 0 && p[end + 3] == 1)))) end++;
        if (end + 3 >= n) end = n;
        int t = p[start] & 0x1f;
        if (t == 7 && sps) { sps->n = 0; bytes_put(sps, p + start, end - start); }
        else if (t == 8 && pps) { pps->n = 0; bytes_put(pps, p + start, end - start); }
        else if (t != 9) {
            uint8_t len[4] = {(uint8_t)((end - start) >> 24), (uint8_t)((end - start) >> 16), (uint8_t)((end - start) >> 8), (uint8_t)(end - start)};
            bytes_put(out, len, 4);
            bytes_put(out, p + start, end - start);
        }
        i = end;
    }
}

static void *video_sender(void *arg) {
    int fd = *(int *)arg;
    bytes sps = {0}, pps = {0}, body = {0};
    for (size_t i = 0; i < nunits && (!sps.n || !pps.n); i++) to_length_prefixed(file + units[i].off, units[i].len, &body, &sps, &pps);
    CHECK(sps.n && pps.n, "no SPS/PPS in %s", h264);
    /* VideoConfig: some prefix bytes, then "avcC" and the record */
    bytes cfg = {0};
    uint8_t avcc_head[6] = {1, sps.b[1], sps.b[2], sps.b[3], 0xff, 0xe1};
    bytes_put(&cfg, "\0\0\0\0avcC", 8);
    bytes_put(&cfg, avcc_head, 6);
    uint8_t l[2] = {(uint8_t)(sps.n >> 8), (uint8_t)sps.n};
    bytes_put(&cfg, l, 2);
    bytes_put(&cfg, sps.b, sps.n);
    uint8_t np = 1;
    bytes_put(&cfg, &np, 1);
    l[0] = (uint8_t)(pps.n >> 8), l[1] = (uint8_t)pps.n;
    bytes_put(&cfg, l, 2);
    bytes_put(&cfg, pps.b, pps.n);
    uint8_t header[128] = {0};
    header[0] = (uint8_t)cfg.n, header[1] = (uint8_t)(cfg.n >> 8);
    header[4] = 1;
    send_all(fd, header, 128);
    send_all(fd, cfg.b, cfg.n);

    uint64_t counter = 0;
    int64_t period = SEC / fps;
    uint8_t nonce[12];
    for (int64_t i = 0; mono() < start_at + seconds * SEC; i++) {
        int64_t t = i * period;
        sleep_until(arrival_for(t));
        body.n = 0;
        au u = units[i % (int64_t)nunits];
        to_length_prefixed(file + u.off, u.len, &body, NULL, NULL);
        memset(header, 0, 128);
        uint32_t size = (uint32_t)body.n + 16;
        for (int k = 0; k < 4; k++) header[k] = (uint8_t)(size >> (8 * k));
        int64_t sender = 5000 * SEC + t; /* NTP 32.32, little-endian at bytes 8..15 */
        uint64_t ntp = (uint64_t)(sender / SEC) << 32 | (((uint64_t)(sender % SEC)) << 32) / SEC;
        for (int k = 0; k < 8; k++) header[8 + k] = (uint8_t)(ntp >> (8 * k));
        uint8_t *sealed = malloc(body.n + 16);
        nonce64(nonce, counter++);
        chacha_seal(scr_key, nonce, header, 128, body.b, body.n, sealed);
        send_all(fd, header, 128);
        send_all(fd, sealed, body.n + 16);
        free(sealed);
    }
    bytes_free(&sps); bytes_free(&pps); bytes_free(&body); bytes_free(&cfg);
    LOG("ok: video sent");
    return NULL;
}

typedef struct { int port, aac; const uint8_t *key; } audio_job;

static void send_rtp(int fd, const uint8_t *key, uint16_t seq, uint32_t ts, const uint8_t *payload, size_t n, uint64_t *counter) {
    uint8_t pkt[4096] = {0x80, 0x60, (uint8_t)(seq >> 8), (uint8_t)seq, (uint8_t)(ts >> 24), (uint8_t)(ts >> 16),
                         (uint8_t)(ts >> 8), (uint8_t)ts, 0x12, 0x34, 0x56, 0x78};
    uint8_t nonce[12];
    nonce64(nonce, (*counter)++);
    chacha_seal(key, nonce, pkt + 4, 8, payload, n, pkt + 12);
    memcpy(pkt + 12 + n + 16, nonce + 4, 8);
    send(fd, pkt, 12 + n + 16 + 8, 0);
}

static void *audio_sender(void *arg) {
    audio_job *j = arg;
    int fd = connect_to(j->port, SOCK_DGRAM);
    uint64_t counter = 0;
    uint16_t seq = 0;
    AVCodecContext *enc = NULL;
    AVFrame *fr = NULL;
    AVPacket *pkt = NULL;
    int frames = 480; /* PCM: 10 ms */
    if (j->aac) {
        const AVCodec *c = avcodec_find_encoder(AV_CODEC_ID_AAC);
        enc = avcodec_alloc_context3(c);
        enc->sample_rate = 48000;
        enc->sample_fmt = AV_SAMPLE_FMT_FLTP;
        enc->bit_rate = 128000;
        av_channel_layout_default(&enc->ch_layout, 2);
        CHECK(avcodec_open2(enc, c, NULL) == 0, "AAC encoder");
        frames = enc->frame_size;
        fr = av_frame_alloc();
        fr->nb_samples = frames;
        fr->format = AV_SAMPLE_FMT_FLTP;
        av_channel_layout_copy(&fr->ch_layout, &enc->ch_layout);
        av_frame_get_buffer(fr, 0);
        pkt = av_packet_alloc();
    }
    /* Encode 2 s of tone once and loop it, so encoding does not compete with the receiver for the CPU. */
    enum { LOOP = 94 }; /* 94 x 1024 frames ~ 2 s at 48 kHz */
    static uint8_t aac_pkts[LOOP][2048];
    static size_t aac_len[LOOP];
    for (int i = 0, got = 0; j->aac && got < LOOP; i++) {
        float *l = (float *)fr->data[0], *r = (float *)fr->data[1];
        for (int k = 0; k < frames; k++) l[k] = r[k] = 0.2f * (float)sin(2 * M_PI * 375.0 * (double)(i * frames + k) / 48000);
        fr->pts = (int64_t)i * frames;
        avcodec_send_frame(enc, fr);
        while (got < LOOP && avcodec_receive_packet(enc, pkt) == 0) {
            memcpy(aac_pkts[got], pkt->data, (size_t)pkt->size);
            aac_len[got++] = (size_t)pkt->size;
            av_packet_unref(pkt);
        }
    }
    int lost = 0;
    for (int64_t i = 0; mono() < start_at + seconds * SEC; i++) {
        int64_t t = i * frames * SEC / 48000;
        double freq = 660;
        uint8_t payload[2048];
        size_t n = 0;
        if (j->aac) {
            n = aac_len[i % LOOP];
            memcpy(payload, aac_pkts[i % LOOP], n);
        } else {
            for (int k = 0; k < frames; k++) {
                int16_t v = (int16_t)(6000 * sin(2 * M_PI * freq * (double)(i * frames + k) / 48000));
                payload[4 * k] = payload[4 * k + 2] = (uint8_t)(v >> 8); /* big-endian */
                payload[4 * k + 1] = payload[4 * k + 3] = (uint8_t)v;
            }
            n = (size_t)frames * 4;
        }
        if (rand() % 100 < 2) { seq++; lost++; continue; } /* lost on Wi-Fi */
        sleep_until(arrival_for(t));
        send_rtp(fd, j->key, seq++, (uint32_t)(i * frames), payload, n, &counter);
    }
    if (enc) { avcodec_free_context(&enc); av_frame_free(&fr); av_packet_free(&pkt); }
    LOG("ok: %s audio sent (%d packets dropped on purpose)", j->aac ? "AAC" : "PCM", lost);
    close(fd);
    return NULL;
}

/* ---- iAP2, the iPhone's side ---- */

typedef struct {
    iap2_link *l;
    bytes csm, cert;
    int bootstrap, started, subs, wifi, starts, done;
    uint8_t challenge[32];
    const char *label;
} phone;

static void csm_param(bytes *b, int id, const void *v, size_t n) {
    uint8_t h[4] = {(uint8_t)((n + 4) >> 8), (uint8_t)(n + 4), (uint8_t)(id >> 8), (uint8_t)id};
    bytes_put(b, h, 4);
    bytes_put(b, v, n);
}

static const uint8_t *csm_find(const uint8_t *b, size_t n, int id, size_t *len) {
    for (size_t off = 0; off + 4 <= n;) {
        size_t plen = (size_t)b[off] << 8 | b[off + 1];
        if (plen < 4 || plen > n - off) return NULL;
        if ((b[off + 2] << 8 | b[off + 3]) == id) { *len = plen - 4; return b + off + 4; }
        off += plen;
    }
    return NULL;
}

static void phone_send(phone *p, int id, const bytes *body) {
    bytes f = {0};
    size_t n = 6 + (body ? body->n : 0);
    uint8_t h[6] = {0x40, 0x40, (uint8_t)(n >> 8), (uint8_t)n, (uint8_t)(id >> 8), (uint8_t)id};
    bytes_put(&f, h, 6);
    if (body) bytes_put(&f, body->b, body->n);
    iap2_link_send_control(p->l, f.b, f.n);
    bytes_free(&f);
}

/* Verifies a raw r|s P-256 signature over a 32-byte digest with the key in a PKCS#7 certificate. */
static int verify_raw(const uint8_t *p7der, size_t p7len, const uint8_t digest[32], const uint8_t raw[64]) {
    const unsigned char *p = p7der;
    PKCS7 *p7 = d2i_PKCS7(NULL, &p, (long)p7len);
    if (!p7 || !PKCS7_type_is_signed(p7)) { PKCS7_free(p7); return 0; }
    EVP_PKEY *pk = X509_get0_pubkey(sk_X509_value(p7->d.sign->cert, 0));
    ECDSA_SIG *es = ECDSA_SIG_new();
    ECDSA_SIG_set0(es, BN_bin2bn(raw, 32, NULL), BN_bin2bn(raw + 32, 32, NULL));
    unsigned char *der = NULL;
    int dlen = i2d_ECDSA_SIG(es, &der);
    EVP_PKEY_CTX *c = EVP_PKEY_CTX_new(pk, NULL);
    int ok = c && EVP_PKEY_verify_init(c) > 0 && EVP_PKEY_verify(c, der, (size_t)dlen, digest, 32) == 1;
    EVP_PKEY_CTX_free(c);
    OPENSSL_free(der);
    ECDSA_SIG_free(es);
    PKCS7_free(p7);
    return ok;
}

static void phone_handle(phone *p, int id, const uint8_t *b, size_t n) {
    size_t len;
    const uint8_t *v;
    bytes body = {0};
    switch (id) {
    case 0x1d01:
        CHECK(csm_find(b, n, 0, &len) && csm_find(b, n, 24, &len), "%s: identification lacks name or wireless component", p->label);
        LOG("ok: iAP2 %s identification received (%zu bytes)", p->label, n);
        phone_send(p, 0x1d02, NULL);
        phone_send(p, 0xaa00, NULL);
        break;
    case 0xaa01:
        CHECK((v = csm_find(b, n, 0, &len)) && len, "%s: empty MFi certificate", p->label);
        p->cert.n = 0;
        bytes_put(&p->cert, v, len);
        rand_bytes(p->challenge, 32);
        csm_param(&body, 0, p->challenge, 32);
        phone_send(p, 0xaa02, &body);
        break;
    case 0xaa03:
        CHECK((v = csm_find(b, n, 0, &len)) && len == 64, "%s: MFi response length", p->label);
        CHECK(verify_raw(p->cert.b, p->cert.n, p->challenge, v), "%s: MFi challenge signature does not verify", p->label);
        LOG("ok: iAP2 %s MFi challenge signature verifies", p->label);
        phone_send(p, 0xaa05, NULL);
        break;
    case 0x5000: case 0x5200: case 0xae00: case 0x4157: case 0x4154:
        if (++p->subs == 5) {
            LOG("ok: iAP2 %s received all 5 subscriptions", p->label);
            if (p->bootstrap) phone_send(p, 0x5702, NULL); /* ask for the car's Wi-Fi */
            else p->done = 1;
        }
        break;
    case 0x5703:
        CHECK((v = csm_find(b, n, 1, &len)) && len > 1, "%s: Wi-Fi configuration without SSID", p->label);
        LOG("ok: iAP2 %s Wi-Fi configuration for '%s'", p->label, (const char *)v);
        if (!p->wifi++) phone_send(p, 0x4300, NULL); /* CarPlay available */
        else if (p->starts) p->done = 1;
        break;
    case 0x4301: {
        const uint8_t *port = csm_find(b, n, 2, &len), *pk;
        size_t pklen;
        CHECK(port && len == 4 && (pk = csm_find(b, n, 4, &pklen)) && pklen == 65, "%s: start session fields", p->label);
        int ap = port[0] << 24 | port[1] << 16 | port[2] << 8 | port[3];
        const uint8_t *g = csm_find(b, n, 1, &len), *ip;
        size_t iplen;
        CHECK(g && (ip = csm_find(g, len, 3, &iplen)), "%s: start session has no address", p->label);
        LOG("ok: iAP2 %s start session: AirPlay at %s:%d", p->label, (const char *)ip, ap);
        CHECK(ap == port_global(), "%s: start session port %d", p->label, ap);
        p->starts++;
        const char *bt = "11:22:33:44:55:66";
        csm_param(&body, 0, bt, strlen(bt) + 1);
        phone_send(p, 0x4e0e, &body); /* the receiver answers with Wi-Fi again */
        break;
    }
    default: break;
    }
    bytes_free(&body);
}

static void phone_pump(phone *p) {
    bytes *ctl = iap2_link_control(p->l);
    bytes_put(&p->csm, ctl->b, ctl->n);
    ctl->n = 0;
    while (p->csm.n >= 6) {
        size_t len = (size_t)p->csm.b[2] << 8 | p->csm.b[3];
        CHECK(p->csm.b[0] == 0x40 && p->csm.b[1] == 0x40 && len >= 6, "%s: bad CSM framing", p->label);
        if (p->csm.n < len) break;
        phone_handle(p, p->csm.b[4] << 8 | p->csm.b[5], p->csm.b + 6, len - 6);
        bytes_consume(&p->csm, len);
    }
    if (iap2_link_ready(p->l) && !p->started) { p->started = 1; phone_send(p, 0x1d00, NULL); }
}

/* Bootstrap over TCP, as it would run over Bluetooth: the phone sends SYN, acknowledgements on. */
static void iap2_bootstrap(void) {
    int fd = connect_to(iap_port, SOCK_STREAM);
    phone p = {.l = iap2_link_new(0, 0), .bootstrap = 1, .label = "bootstrap"};
    int64_t end = mono() + 20 * SEC;
    uint8_t buf[4096];
    while (!p.done) {
        CHECK(mono() < end && !iap2_link_dead(p.l), "iAP2 bootstrap did not finish");
        bytes *o = iap2_link_output(p.l);
        if (o->n) { send_all(fd, o->b, o->n); o->n = 0; }
        struct pollfd pfd = {fd, POLLIN, 0};
        if (poll(&pfd, 1, 50) > 0) {
            ssize_t r = recv(fd, buf, sizeof buf, 0);
            CHECK(r > 0, "iAP2 bootstrap connection closed");
            iap2_link_feed(p.l, buf, (size_t)r);
        }
        iap2_link_tick(p.l);
        phone_pump(&p);
    }
    LOG("ok: iAP2 bootstrap complete (identification, MFi, subscriptions, Wi-Fi, start session)");
    iap2_link_free(p.l);
    close(fd);
}

/* Runtime iAP2 inside the AirPlay data stream: in via iAPSendMessage, out as encrypted "comm" packages. */
static uint8_t data_key[32];
static int data_fd, tunnel_done;

static void *tunnel_phone(void *arg) {
    (void)arg;
    phone p = {.l = iap2_link_new(0, 1), .label = "tunnel"};
    frame_cipher out;
    memset(&out, 0, sizeof out);
    memcpy(out.wk, data_key, 32);
    int64_t end = mono() + 30 * SEC;
    while (!p.done && mono() < end && !iap2_link_dead(p.l)) {
        pthread_mutex_lock(&tunnel_mu);
        if (tunnel_in.n) { iap2_link_feed(p.l, tunnel_in.b, tunnel_in.n); tunnel_in.n = 0; }
        pthread_mutex_unlock(&tunnel_mu);
        iap2_link_tick(p.l);
        phone_pump(&p);
        bytes *o = iap2_link_output(p.l);
        if (o->n) {
            bytes pkg = {0}, wire = {0};
            uint8_t head[32] = {0};
            uint32_t size = (uint32_t)(32 + o->n);
            head[0] = (uint8_t)(size >> 24), head[1] = (uint8_t)(size >> 16), head[2] = (uint8_t)(size >> 8), head[3] = (uint8_t)size;
            memcpy(head + 16, "comm", 4);
            bytes_put(&pkg, head, 32);
            bytes_put(&pkg, o->b, o->n);
            frame_encrypt(&out, pkg.b, pkg.n, &wire);
            send_all(data_fd, wire.b, wire.n);
            bytes_free(&pkg);
            bytes_free(&wire);
            o->n = 0;
        }
        usleep(10000);
    }
    tunnel_done = p.done;
    iap2_link_free(p.l);
    return NULL;
}

static void derive(uint8_t key[32], uint64_t conn) {
    char salt[64];
    snprintf(salt, sizeof salt, "DataStream-Salt%llu", (unsigned long long)conn);
    hkdf_sha512(key, 32, shared, 32, salt, "DataStream-Output-Encryption-Key");
}

static int port_of(const pv *streams, int type) {
    for (size_t i = 0; streams && i < streams->n; i++)
        if (pv_int_or(pv_get(streams->items[i], "type"), -1) == type) return (int)pv_int_or(pv_get(streams->items[i], "dataPort"), 0);
    return 0;
}

static int port_global(void) { return port; }

int main(int argc, char **argv) {
    int c;
    while ((c = getopt(argc, argv, "a:P:v:f:t:c:I:")) != -1) {
        switch (c) {
        case 'a': host = optarg; break;
        case 'P': port = atoi(optarg); break;
        case 'v': h264 = optarg; break;
        case 'f': fps = atoi(optarg); break;
        case 't': seconds = atoi(optarg); break;
        case 'c': cert_path = optarg; break;
        case 'I': iap_port = atoi(optarg); break;
        default: fprintf(stderr, "usage: fake_iphone -v file.h264 [-a host] [-P port] [-f fps] [-t seconds] [-c mfi]\n"); return 2;
        }
    }
    CHECK(h264, "need -v file.h264");
    load_h264();
    if (iap_port) iap2_bootstrap();
    ctl_fd = connect_to(port, SOCK_STREAM);
    pair();

    bytes out = {0};
    CHECK(request("GET", "/info", NULL, NULL, 0, &out) == 200, "/info");
    pv *info = bplist_decode(out.b, out.n);
    const pv *disp = pv_get(info, "displays");
    CHECK(disp && disp->n == 1, "/info displays");
    int w = (int)pv_int_or(pv_get(disp->items[0], "widthPixels"), 0), h = (int)pv_int_or(pv_get(disp->items[0], "heightPixels"), 0);
    CHECK(w == 1024 && h == 600, "/info display %dx%d", w, h);
    const pv *hid = pv_get(info, "hidDevices");
    CHECK(hid && hid->n == 4, "/info hidDevices");
    LOG("ok: /info declares %dx%d, %zu HID devices, name '%s'", w, h, hid->n, pv_str_or(pv_get(info, "name"), "?"));
    pv_free(info);

    if (cert_path) auth_setup();

    /* SETUP session */
    pv *setup = pv_dict();
    pv_set(setup, "name", pv_str("Fake iPhone"));
    pv_set(setup, "model", pv_str("iPhone17,1"));
    pv_set(setup, "osVersion", pv_str("27.0"));
    pv_set(setup, "timingPort", pv_int(9));
    size_t n;
    uint8_t *b = bplist_encode(setup, &n);
    pv_free(setup);
    CHECK(request("SETUP", "rtsp://x/1", "application/x-apple-binary-plist", b, n, &out) == 200, "SETUP session");
    free(b);
    pv *resp = bplist_decode(out.b, out.n);
    int ev_port = (int)pv_int_or(pv_get(resp, "eventPort"), 0);
    CHECK(ev_port > 0 && pv_get(resp, "timingPort"), "SETUP session ports");
    pv_free(resp);
    ev_fd = connect_to(ev_port, SOCK_STREAM);
    frame_cipher_init(&ev, shared, "Events-Salt", "Events-Write-Encryption-Key", "Events-Read-Encryption-Key");
    pthread_t evt;
    pthread_create(&evt, NULL, event_reader, NULL);
    LOG("ok: SETUP session, event channel connected");

    /* SETUP streams; the screen's connection ID is above INT64_MAX on purpose (16-byte plist integer). */
    uint64_t scr_conn = 0xF000000000000001ULL, aac_conn = 7, pcm_conn = 8;
    pv *streams = pv_array();
    pv_add(streams, pv_set(pv_set(pv_dict(), "type", pv_int(110)), "streamConnectionID", pv_uint(scr_conn)));
    pv_add(streams, pv_set(pv_set(pv_set(pv_set(pv_dict(), "type", pv_int(102)), "audioType", pv_str("media")),
                                  "audioFormat", pv_int(0x800000)), "streamConnectionID", pv_uint(aac_conn)));
    pv_add(streams, pv_set(pv_set(pv_set(pv_set(pv_dict(), "type", pv_int(100)), "audioType", pv_str("default")),
                                  "audioFormat", pv_int(0x8000)), "streamConnectionID", pv_uint(pcm_conn)));
    if (iap_port) {
        pv *ds = pv_dict();
        pv_set(ds, "type", pv_int(130));
        pv_set(ds, "clientTypeUUID", pv_str("E9459FD0-BCAD-4C45-820F-1E72447EF2F2"));
        pv_set(ds, "seed", pv_uint(4242));
        pv_set(ds, "streamConnectionID", pv_uint(9));
        pv_add(streams, ds);
    }
    setup = pv_set(pv_dict(), "streams", streams);
    b = bplist_encode(setup, &n);
    pv_free(setup);
    CHECK(request("SETUP", "rtsp://x/1", "application/x-apple-binary-plist", b, n, &out) == 200, "SETUP streams");
    free(b);
    resp = bplist_decode(out.b, out.n);
    const pv *got = pv_get(resp, "streams");
    int vport = port_of(got, 110), aport = port_of(got, 102), pport = port_of(got, 100);
    int dport = port_of(got, 130);
    CHECK(vport && aport && pport && (!iap_port || dport), "SETUP streams ports %d %d %d %d", vport, aport, pport, dport);
    pv_free(resp);
    LOG("ok: SETUP streams: screen %d, AAC %d, PCM %d", vport, aport, pport);

    derive(scr_key, scr_conn);
    derive(aac_key, aac_conn);
    derive(pcm_key, pcm_conn);
    CHECK(request("RECORD", "rtsp://x/1", NULL, NULL, 0, &out) == 200, "RECORD");
    start_at = mono() + 200000000LL;
    int vfd = connect_to(vport, SOCK_STREAM);
    pthread_t vt, at, pt;
    audio_job aj = {aport, 1, aac_key}, pj = {pport, 0, pcm_key};
    pthread_create(&vt, NULL, video_sender, &vfd);
    pthread_create(&at, NULL, audio_sender, &aj);
    pthread_create(&pt, NULL, audio_sender, &pj);
    pthread_t tt;
    if (iap_port) {
        derive(data_key, 4242);
        data_fd = connect_to(dport, SOCK_STREAM);
        pthread_create(&tt, NULL, tunnel_phone, NULL);
    }
    int feedbacks = 0;
    while (mono() < start_at + seconds * SEC) {
        sleep(2);
        CHECK(request("POST", "/feedback", NULL, NULL, 0, &out) == 200, "/feedback");
        pv *fb = bplist_decode(out.b, out.n);
        const pv *fs = pv_get(fb, "streams");
        for (size_t i = 0; fs && i < fs->n; i++) if (pv_get(fs->items[i], "sampleTime")) feedbacks++;
        pv_free(fb);
    }
    pthread_join(vt, NULL);
    pthread_join(at, NULL);
    pthread_join(pt, NULL);
    if (iap_port) {
        pthread_join(tt, NULL);
        CHECK(tunnel_done, "iAP2 over the AirPlay tunnel did not complete");
        LOG("ok: iAP2 runtime tunnel complete (identification, MFi, subscriptions)");
    }
    CHECK(feedbacks > 0, "/feedback never reported a playing stream");
    LOG("ok: /feedback reported playing streams %d times", feedbacks);

    b = bplist_encode(pv_set(pv_dict(), "streams", pv_add(pv_array(), pv_set(pv_dict(), "type", pv_int(110)))), &n);
    CHECK(request("TEARDOWN", "rtsp://x/1", "application/x-apple-binary-plist", b, n, &out) == 200, "TEARDOWN");
    free(b);
    LOG("ok: TEARDOWN; receiver asked for %d keyframes", keyframes);
    close(vfd);
    close(ctl_fd);
    LOG("PASS");
    return 0;
}
