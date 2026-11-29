#include "pairing.h"
#include "crypto.h"
#include "tlv8.h"

#include <openssl/bn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

enum { T_IDENTIFIER = 0x01, T_SALT = 0x02, T_PUBLIC_KEY = 0x03, T_PROOF = 0x04, T_ENCRYPTED = 0x05,
       T_STATE = 0x06, T_ERROR = 0x07, T_SIGNATURE = 0x0a };
#define ERROR_AUTHENTICATION 2
#define N_BYTES 384

/* RFC 5054 3072-bit group, g = 5 */
static const char *N_HEX =
    "FFFFFFFFFFFFFFFFC90FDAA22168C234C4C6628B80DC1CD129024E088A67CC74"
    "020BBEA63B139B22514A08798E3404DDEF9519B3CD3A431B302B0A6DF25F1437"
    "4FE1356D6D51C245E485B576625E7EC6F44C42E9A637ED6B0BFF5CB6F406B7ED"
    "EE386BFB5A899FA5AE9F24117C4B1FE649286651ECE45B3DC2007CB8A163BF05"
    "98DA48361C55D39A69163FA8FD24CF5F83655D23DCA3AD961C62F356208552BB"
    "9ED529077096966D670C354E4ABC9804F1746C08CA18217C32905E462E36CE3B"
    "E39E772C180E86039B2783A2EC07A28FB5C55DF06F4C52C9DE2BCBF6955817183"
    "995497CEA956AE515D2261898FA051015728E5A8AAAC42DAD33170D04507A33A"
    "85521ABDF1CBA64ECFB850458DBEF0A8AEA71575D060C7DB3970F85A6E1E4C7AB"
    "F5AE8CDB0933D71E8C94E04A25619DCEE3D2261AD2EE6BF12FFA06D98A0864D8"
    "7602733EC86A64521F2B18177B200CBBE117577A615D6C770988C0BAD946E208"
    "E24FA074E5AB3143DB5BFCE0FD108E4B82D120A93AD2CAFFFFFFFFFFFFFFFF";

struct pairing {
    const ap_identity *id;
    char dir[256];
    /* pair-setup */
    BIGNUM *srp_b, *srp_B, *srp_v;
    uint8_t salt[16], K[64];
    int have_K;
    /* pair-verify */
    uint8_t eph_priv[32], eph_pub[32], client_eph[32], shared[32], enc_key[32];
    int have_shared, verified;
};

/* ---- identity and pairing store ---- */

static void hex(char *out, const uint8_t *b, size_t n) {
    for (size_t i = 0; i < n; i++) sprintf(out + 2 * i, "%02x", b[i]);
}

static int unhex(uint8_t *out, const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) {
        unsigned v;
        if (sscanf(s + 2 * i, "%2x", &v) != 1) return -1;
        out[i] = (uint8_t)v;
    }
    return 0;
}

int identity_load(ap_identity *id, const char *dir) {
    char path[300], line[200];
    snprintf(path, sizeof path, "%s/identity", dir);
    FILE *f = fopen(path, "r");
    if (f) {
        int ok = fgets(line, sizeof line, f) && strlen(line) >= 64 && !unhex(id->priv, line, 32) &&
                 fgets(line, sizeof line, f) && sscanf(line, "%39s", id->id) == 1;
        fclose(f);
        if (ok && !ed25519_public(id->pub, id->priv)) return 0;
        LOG("identity: %s is damaged, making a new one", path);
    }
    uint8_t u[16];
    if (rand_bytes(id->priv, 32) || rand_bytes(u, 16) || ed25519_public(id->pub, id->priv)) return -1;
    u[6] = (uint8_t)((u[6] & 0x0f) | 0x40);
    u[8] = (uint8_t)((u[8] & 0x3f) | 0x80);
    snprintf(id->id, sizeof id->id, "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X", u[0], u[1],
             u[2], u[3], u[4], u[5], u[6], u[7], u[8], u[9], u[10], u[11], u[12], u[13], u[14], u[15]);
    mkdir(dir, 0700);
    f = fopen(path, "w");
    if (!f) { perror(path); return -1; }
    chmod(path, 0600);
    char h[65];
    hex(h, id->priv, 32);
    fprintf(f, "%s\n%s\n", h, id->id);
    fclose(f);
    return 0;
}

static int store_get(const char *dir, const char *who, uint8_t pub[32]) {
    char path[300], name[128], h[80];
    snprintf(path, sizeof path, "%s/pairings", dir);
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    int found = -1;
    while (fscanf(f, "%127s %79s", name, h) == 2)
        if (!strcmp(name, who) && strlen(h) == 64 && !unhex(pub, h, 32)) found = 0; /* last one wins */
    fclose(f);
    return found;
}

static void store_save(const char *dir, const char *who, const uint8_t pub[32]) {
    char path[300], h[65];
    snprintf(path, sizeof path, "%s/pairings", dir);
    FILE *f = fopen(path, "a");
    if (!f) { perror(path); return; }
    hex(h, pub, 32);
    fprintf(f, "%s %s\n", who, h);
    fclose(f);
}

/* ---- SRP-6a server ---- */

static int bn_bytes(const BIGNUM *x, uint8_t *out, int pad) { /* pad=0: minimal big-endian */
    if (pad) return BN_bn2binpad(x, out, N_BYTES);
    int n = BN_bn2bin(x, out);
    if (n == 0) { out[0] = 0; n = 1; }
    return n;
}

static BIGNUM *bn_hash(const part *parts, int n) {
    uint8_t h[64];
    sha512v(h, n, parts);
    return BN_bin2bn(h, 64, NULL);
}

static int srp_start(pairing *p) {
    BN_CTX *ctx = BN_CTX_new();
    BIGNUM *N = NULL, *g = BN_new(), *k = NULL, *x = NULL, *gb = BN_new();
    BN_hex2bn(&N, N_HEX);
    BN_set_word(g, 5);
    uint8_t Nb[N_BYTES], gpad[N_BYTES], inner[64], b[32];
    int nlen = bn_bytes(N, Nb, 0);
    bn_bytes(g, gpad, 1);
    k = bn_hash((part[]){{Nb, (size_t)nlen}, {gpad, N_BYTES}}, 2);
    rand_bytes(p->salt, 16);
    sha512v(inner, 1, (part[]){{"Pair-Setup:3939", 15}});
    x = bn_hash((part[]){{p->salt, 16}, {inner, 64}}, 2);
    rand_bytes(b, 32);
    BN_free(p->srp_b); BN_free(p->srp_B); BN_free(p->srp_v);
    p->srp_v = BN_new();
    p->srp_b = BN_bin2bn(b, 32, NULL);
    p->srp_B = BN_new();
    BN_mod_exp(p->srp_v, g, x, N, ctx);
    BN_mod_mul(p->srp_B, k, p->srp_v, N, ctx);
    BN_mod_exp(gb, g, p->srp_b, N, ctx);
    BN_mod_add(p->srp_B, p->srp_B, gb, N, ctx);
    BN_free(N); BN_free(g); BN_free(k); BN_free(x); BN_free(gb);
    BN_CTX_free(ctx);
    return 0;
}

/* Checks the client proof; on success fills K and the server proof M2. */
static int srp_verify(pairing *p, const uint8_t *A_bytes, size_t alen, const uint8_t *M1, size_t m1len,
                      uint8_t M2[64]) {
    if (!p->srp_B || m1len != 64) return -1;
    BN_CTX *ctx = BN_CTX_new();
    BIGNUM *N = NULL, *g = BN_new(), *A = BN_bin2bn(A_bytes, (int)alen, NULL), *r = BN_new(), *S = BN_new();
    BN_hex2bn(&N, N_HEX);
    BN_set_word(g, 5);
    int result = -1;
    BN_mod(r, A, N, ctx);
    if (BN_is_zero(r)) goto done;
    uint8_t Apad[N_BYTES], Bpad[N_BYTES], Sb[N_BYTES], Nb[N_BYTES], gb[4], hN[64], hG[64], hI[64], M[64];
    bn_bytes(A, Apad, 1);
    bn_bytes(p->srp_B, Bpad, 1);
    BIGNUM *u = bn_hash((part[]){{Apad, N_BYTES}, {Bpad, N_BYTES}}, 2);
    BN_mod_exp(S, p->srp_v, u, N, ctx); /* S = (A * v^u)^b mod N */
    BN_mod_mul(S, A, S, N, ctx);
    BN_mod_exp(S, S, p->srp_b, N, ctx);
    BN_free(u);
    int slen = bn_bytes(S, Sb, 0);
    sha512v(p->K, 1, (part[]){{Sb, (size_t)slen}});
    int nlen = bn_bytes(N, Nb, 0), glen = bn_bytes(g, gb, 0);
    sha512v(hN, 1, (part[]){{Nb, (size_t)nlen}});
    sha512v(hG, 1, (part[]){{gb, (size_t)glen}});
    for (int i = 0; i < 64; i++) hN[i] ^= hG[i];
    sha512v(hI, 1, (part[]){{"Pair-Setup", 10}});
    sha512v(M, 6, (part[]){{hN, 64}, {hI, 64}, {p->salt, 16}, {Apad, N_BYTES}, {Bpad, N_BYTES}, {p->K, 64}});
    if (memcmp(M, M1, 64)) goto done;
    sha512v(M2, 3, (part[]){{Apad, N_BYTES}, {M1, 64}, {p->K, 64}});
    p->have_K = 1;
    result = 0;
done:
    BN_free(N); BN_free(g); BN_free(A); BN_free(r); BN_free(S);
    BN_CTX_free(ctx);
    return result;
}

/* ---- pair-setup / pair-verify ---- */

pairing *pairing_new(const ap_identity *id, const char *dir) {
    pairing *p = calloc(1, sizeof *p);
    if (!p) return NULL;
    p->id = id;
    snprintf(p->dir, sizeof p->dir, "%s", dir);
    return p;
}

void pairing_free(pairing *p) {
    if (!p) return;
    BN_clear_free(p->srp_b);
    BN_free(p->srp_B);
    BN_free(p->srp_v);
    memset(p, 0, sizeof *p);
    free(p);
}

static void error_reply(bytes *out, uint8_t state) {
    uint8_t e = ERROR_AUTHENTICATION;
    tlv8_put(out, T_STATE, &state, 1);
    tlv8_put(out, T_ERROR, &e, 1);
}

void pairing_setup(pairing *p, const uint8_t *body, size_t n, bytes *out) {
    tlv8 t;
    tlv8_decode(&t, body, n);
    uint8_t state = t.present[T_STATE] && t.n[T_STATE] ? t.v[T_STATE][0] : 0, s;
    if (state == 1) {
        srp_start(p);
        uint8_t B[N_BYTES];
        bn_bytes(p->srp_B, B, 1);
        s = 2;
        tlv8_put(out, T_STATE, &s, 1);
        tlv8_put(out, T_PUBLIC_KEY, B, N_BYTES);
        tlv8_put(out, T_SALT, p->salt, 16);
    } else if (state == 3) {
        uint8_t M2[64];
        if (!t.present[T_PUBLIC_KEY] || !t.present[T_PROOF] ||
            srp_verify(p, t.v[T_PUBLIC_KEY], t.n[T_PUBLIC_KEY], t.v[T_PROOF], t.n[T_PROOF], M2)) {
            error_reply(out, 4);
        } else {
            s = 4;
            tlv8_put(out, T_STATE, &s, 1);
            tlv8_put(out, T_PROOF, M2, 64);
        }
    } else if (state == 5 && p->have_K && t.present[T_ENCRYPTED] && t.n[T_ENCRYPTED] >= 16) {
        uint8_t key[32], nonce[12], sign_key[32];
        hkdf_sha512(key, 32, p->K, 64, "Pair-Setup-Encrypt-Salt", "Pair-Setup-Encrypt-Info");
        size_t plen = t.n[T_ENCRYPTED] - 16;
        uint8_t *plain = malloc(plen + 1);
        nonce_label(nonce, "PS-Msg05");
        tlv8 sub = {0};
        int ok = plain && !chacha_open(key, nonce, NULL, 0, t.v[T_ENCRYPTED], t.n[T_ENCRYPTED], plain);
        if (ok) tlv8_decode(&sub, plain, plen);
        ok = ok && sub.present[T_IDENTIFIER] && sub.n[T_IDENTIFIER] < 128 && sub.present[T_PUBLIC_KEY] &&
             sub.n[T_PUBLIC_KEY] == 32 && sub.present[T_SIGNATURE] && sub.n[T_SIGNATURE] == 64;
        if (ok) {
            /* The controller signs HKDF(K) | its id | its long-term key. */
            hkdf_sha512(sign_key, 32, p->K, 64, "Pair-Setup-Controller-Sign-Salt", "Pair-Setup-Controller-Sign-Info");
            bytes msg = {0};
            bytes_put(&msg, sign_key, 32);
            bytes_put(&msg, sub.v[T_IDENTIFIER], sub.n[T_IDENTIFIER]);
            bytes_put(&msg, sub.v[T_PUBLIC_KEY], 32);
            ok = ed25519_verify(sub.v[T_PUBLIC_KEY], msg.b, msg.n, sub.v[T_SIGNATURE]);
            bytes_free(&msg);
        }
        if (!ok) {
            error_reply(out, 6);
        } else {
            char who[128];
            memcpy(who, sub.v[T_IDENTIFIER], sub.n[T_IDENTIFIER]);
            who[sub.n[T_IDENTIFIER]] = 0;
            store_save(p->dir, who, sub.v[T_PUBLIC_KEY]);
            LOG("pair-setup: paired controller %s", who);

            hkdf_sha512(sign_key, 32, p->K, 64, "Pair-Setup-Accessory-Sign-Salt", "Pair-Setup-Accessory-Sign-Info");
            size_t idlen = strlen(p->id->id);
            bytes msg = {0}, inner = {0};
            uint8_t sig[64];
            bytes_put(&msg, sign_key, 32);
            bytes_put(&msg, p->id->id, idlen);
            bytes_put(&msg, p->id->pub, 32);
            ed25519_sign(sig, p->id->priv, msg.b, msg.n);
            tlv8_put(&inner, T_IDENTIFIER, p->id->id, idlen);
            tlv8_put(&inner, T_PUBLIC_KEY, p->id->pub, 32);
            tlv8_put(&inner, T_SIGNATURE, sig, 64);
            uint8_t *sealed = malloc(inner.n + 16);
            nonce_label(nonce, "PS-Msg06");
            if (sealed && !chacha_seal(key, nonce, NULL, 0, inner.b, inner.n, sealed)) {
                s = 6;
                tlv8_put(out, T_STATE, &s, 1);
                tlv8_put(out, T_ENCRYPTED, sealed, inner.n + 16);
            } else {
                error_reply(out, 6);
            }
            free(sealed);
            bytes_free(&msg);
            bytes_free(&inner);
        }
        tlv8_free(&sub);
        free(plain);
    } else {
        error_reply(out, state);
    }
    tlv8_free(&t);
}

void pairing_verify(pairing *p, const uint8_t *body, size_t n, bytes *out) {
    tlv8 t;
    tlv8_decode(&t, body, n);
    uint8_t state = t.present[T_STATE] && t.n[T_STATE] ? t.v[T_STATE][0] : 0, s, nonce[12];
    if (state == 1 && t.present[T_PUBLIC_KEY] && t.n[T_PUBLIC_KEY] == 32) {
        memcpy(p->client_eph, t.v[T_PUBLIC_KEY], 32);
        p->verified = 0;
        if (x25519_keypair(p->eph_priv, p->eph_pub) || x25519_shared(p->shared, p->eph_priv, p->client_eph)) {
            error_reply(out, 2);
            goto done;
        }
        p->have_shared = 1;
        hkdf_sha512(p->enc_key, 32, p->shared, 32, "Pair-Verify-Encrypt-Salt", "Pair-Verify-Encrypt-Info");
        size_t idlen = strlen(p->id->id);
        bytes msg = {0}, inner = {0};
        uint8_t sig[64];
        bytes_put(&msg, p->eph_pub, 32);
        bytes_put(&msg, p->id->id, idlen);
        bytes_put(&msg, p->client_eph, 32);
        ed25519_sign(sig, p->id->priv, msg.b, msg.n);
        tlv8_put(&inner, T_IDENTIFIER, p->id->id, idlen);
        tlv8_put(&inner, T_SIGNATURE, sig, 64);
        uint8_t *sealed = malloc(inner.n + 16);
        nonce_label(nonce, "PV-Msg02");
        if (sealed && !chacha_seal(p->enc_key, nonce, NULL, 0, inner.b, inner.n, sealed)) {
            s = 2;
            tlv8_put(out, T_STATE, &s, 1);
            tlv8_put(out, T_PUBLIC_KEY, p->eph_pub, 32);
            tlv8_put(out, T_ENCRYPTED, sealed, inner.n + 16);
        } else {
            error_reply(out, 2);
        }
        free(sealed);
        bytes_free(&msg);
        bytes_free(&inner);
    } else if (state == 3 && p->have_shared && t.present[T_ENCRYPTED] && t.n[T_ENCRYPTED] >= 16) {
        size_t plen = t.n[T_ENCRYPTED] - 16;
        uint8_t *plain = malloc(plen + 1), ltpk[32];
        tlv8 sub = {0};
        nonce_label(nonce, "PV-Msg03");
        int ok = plain && !chacha_open(p->enc_key, nonce, NULL, 0, t.v[T_ENCRYPTED], t.n[T_ENCRYPTED], plain);
        if (ok) tlv8_decode(&sub, plain, plen);
        ok = ok && sub.present[T_IDENTIFIER] && sub.n[T_IDENTIFIER] < 128 && sub.present[T_SIGNATURE] &&
             sub.n[T_SIGNATURE] == 64;
        char who[128] = "";
        if (ok) {
            memcpy(who, sub.v[T_IDENTIFIER], sub.n[T_IDENTIFIER]);
            who[sub.n[T_IDENTIFIER]] = 0;
            ok = !store_get(p->dir, who, ltpk);
            if (!ok) LOG("pair-verify: unknown controller %s (pair-setup needed)", who);
        }
        if (ok) {
            bytes msg = {0};
            bytes_put(&msg, p->client_eph, 32);
            bytes_put(&msg, sub.v[T_IDENTIFIER], sub.n[T_IDENTIFIER]);
            bytes_put(&msg, p->eph_pub, 32);
            ok = ed25519_verify(ltpk, msg.b, msg.n, sub.v[T_SIGNATURE]);
            bytes_free(&msg);
        }
        if (ok) {
            p->verified = 1;
            s = 4;
            tlv8_put(out, T_STATE, &s, 1);
            LOG("pair-verify: controller %s verified", who);
        } else {
            error_reply(out, 4);
        }
        tlv8_free(&sub);
        free(plain);
    } else {
        error_reply(out, state);
    }
done:
    tlv8_free(&t);
}

int pairing_verified(const pairing *p) { return p->verified; }
const uint8_t *pairing_shared(const pairing *p) { return p->have_shared ? p->shared : NULL; }

/* ---- encrypted framing ---- */

void frame_cipher_init(frame_cipher *c, const uint8_t *shared, const char *salt, const char *read_info,
                       const char *write_info) {
    memset(c, 0, sizeof *c);
    hkdf_sha512(c->rk, 32, shared, 32, salt, read_info);
    hkdf_sha512(c->wk, 32, shared, 32, salt, write_info);
}

int frame_decrypt(frame_cipher *c, bytes *in, bytes *out) {
    size_t off = 0;
    uint8_t nonce[12], plain[0x4000];
    while (in->n - off >= 2) {
        size_t len = (size_t)in->b[off] | (size_t)in->b[off + 1] << 8;
        if (len > sizeof plain) return -1;
        if (in->n - off < 2 + len + 16) break;
        nonce64(nonce, c->rc++);
        if (chacha_open(c->rk, nonce, in->b + off, 2, in->b + off + 2, len + 16, plain)) return -1;
        bytes_put(out, plain, len);
        off += 2 + len + 16;
    }
    bytes_consume(in, off);
    return 0;
}

int frame_encrypt(frame_cipher *c, const uint8_t *in, size_t n, bytes *out) {
    uint8_t nonce[12], sealed[0x4000 + 16];
    size_t off = 0;
    do {
        size_t len = n - off > 0x4000 ? 0x4000 : n - off;
        uint8_t head[2] = {(uint8_t)len, (uint8_t)(len >> 8)};
        nonce64(nonce, c->wc++);
        if (chacha_seal(c->wk, nonce, head, 2, in + off, len, sealed)) return -1;
        bytes_put(out, head, 2);
        bytes_put(out, sealed, len + 16);
        off += len;
    } while (off < n);
    return 0;
}
