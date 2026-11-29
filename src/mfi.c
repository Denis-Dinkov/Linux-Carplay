#include "mfi.h"
#include "crypto.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <openssl/ecdsa.h>
#include <openssl/evp.h>
#include <openssl/pkcs7.h>
#include <openssl/x509.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

/* Coprocessor registers (Apple MFi auth IC, as used by DiPlay/LIVI) */
enum { R_PROTOCOL_MAJOR = 0x02, R_ERROR = 0x05, R_AUTH_STATUS = 0x10, R_RESPONSE_LEN = 0x11, R_RESPONSE = 0x12,
       R_CHALLENGE_LEN = 0x20, R_CHALLENGE = 0x21, R_CERT_LEN = 0x30, R_CERT = 0x31 };

struct mfi {
    int fd, addr;        /* i2c */
    EVP_PKEY *key;       /* local */
    bytes cert;          /* local */
};

static void msleep(long ms) {
    struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
    nanosleep(&ts, NULL);
}

/* One I2C message: a write, or a read. The chip may be asleep and NACK, so retry for up to 2 s. */
static int i2c_xfer(mfi *m, int read, uint8_t *buf, uint16_t len) {
    struct i2c_msg msg = {(uint16_t)m->addr, (uint16_t)(read ? I2C_M_RD : 0), len, buf};
    struct i2c_rdwr_ioctl_data data = {&msg, 1};
    for (int tries = 0; tries < 100; tries++) {
        if (ioctl(m->fd, I2C_RDWR, &data) == 1) return 0;
        msleep(20);
    }
    return -1;
}

static int reg_read(mfi *m, uint8_t reg, uint8_t *out, uint16_t len) {
    for (int tries = 0; tries < 20; tries++) /* retry the select+read pair together, not only the read */
        if (!i2c_xfer(m, 0, &reg, 1) && !i2c_xfer(m, 1, out, len)) return 0;
    return -1;
}

static int reg_write(mfi *m, uint8_t reg, const uint8_t *data, size_t len) {
    uint8_t buf[132];
    if (len + 1 > sizeof buf) return -1;
    buf[0] = reg;
    memcpy(buf + 1, data, len);
    return i2c_xfer(m, 0, buf, (uint16_t)(len + 1));
}

static int read_file(const char *path, bytes *out) {
    FILE *f = fopen(path, "rb");
    if (!f) { LOG("mfi: cannot open %s", path); return -1; }
    uint8_t chunk[1024];
    size_t n;
    while ((n = fread(chunk, 1, sizeof chunk, f)) > 0 && out->n <= 16384) bytes_put(out, chunk, n);
    fclose(f);
    return out->n && out->n <= 16384 ? 0 : -1;
}

mfi *mfi_open(const char *spec) {
    mfi *m = calloc(1, sizeof *m);
    if (!m) return NULL;
    m->fd = -1;
    if (!strncmp(spec, "i2c:", 4)) {
        char path[64];
        const char *colon = strrchr(spec + 4, ':');
        size_t plen = colon ? (size_t)(colon - spec - 4) : strlen(spec + 4);
        if (plen >= sizeof path) goto fail;
        memcpy(path, spec + 4, plen);
        path[plen] = 0;
        m->addr = colon ? (int)strtol(colon + 1, NULL, 0) : 0x10;
        if ((m->fd = open(path, O_RDWR)) < 0) { LOG("mfi: %s: %s", path, strerror(errno)); goto fail; }
        int major = mfi_protocol_major(m);
        if (major < 0) { LOG("mfi: no coprocessor answering at %s 0x%02x", path, m->addr); goto fail; }
        LOG("mfi: coprocessor at %s 0x%02x, protocol %d", path, m->addr, major);
        return m;
    }
    if (!strncmp(spec, "local:", 6)) {
        char path[512];
        bytes der = {0};
        snprintf(path, sizeof path, "%s/identity.pk8", spec + 6);
        if (read_file(path, &der)) goto fail;
        const unsigned char *p = der.b;
        m->key = d2i_AutoPrivateKey(NULL, &p, (long)der.n);
        OPENSSL_cleanse(der.b, der.n);
        bytes_free(&der);
        snprintf(path, sizeof path, "%s/certificate.p7b", spec + 6);
        if (!m->key || read_file(path, &m->cert)) { LOG("mfi: bad local identity in %s", spec + 6); goto fail; }
        /* The key must match the certificate, or the iPhone rejects every signature. */
        p = m->cert.b;
        PKCS7 *p7 = d2i_PKCS7(NULL, &p, (long)m->cert.n);
        STACK_OF(X509) *certs = p7 && PKCS7_type_is_signed(p7) ? p7->d.sign->cert : NULL;
        EVP_PKEY *pub = certs && sk_X509_num(certs) == 1 ? X509_get0_pubkey(sk_X509_value(certs, 0)) : NULL;
        int match = pub && EVP_PKEY_eq(pub, m->key) == 1;
        PKCS7_free(p7);
        if (!match) { LOG("mfi: local private key does not match certificate.p7b"); goto fail; }
        LOG("mfi: local identity from %s", spec + 6);
        return m;
    }
    LOG("mfi: unknown source '%s' (use i2c:/dev/i2c-N:0x10 or local:DIR)", spec);
fail:
    mfi_close(m);
    return NULL;
}

void mfi_close(mfi *m) {
    if (!m) return;
    if (m->fd >= 0) close(m->fd);
    EVP_PKEY_free(m->key);
    bytes_free(&m->cert);
    free(m);
}

int mfi_protocol_major(mfi *m) {
    if (m->key) return 3;
    uint8_t v;
    return reg_read(m, R_PROTOCOL_MAJOR, &v, 1) ? -1 : v;
}

int mfi_certificate(mfi *m, bytes *out) {
    if (m->key) return bytes_put(out, m->cert.b, m->cert.n);
    uint8_t len2[2], window[128];
    if (reg_read(m, R_CERT_LEN, len2, 2)) return -1;
    size_t len = (size_t)len2[0] << 8 | len2[1];
    if (!len) return -1;
    for (size_t off = 0, reg = R_CERT; off < len; off += 128, reg++) { /* 128-byte register windows */
        uint16_t n = (uint16_t)(len - off < 128 ? len - off : 128);
        if (reg_read(m, (uint8_t)reg, window, n)) return -1;
        bytes_put(out, window, n);
    }
    return 0;
}

int mfi_sign(mfi *m, const uint8_t *challenge, size_t n, bytes *sig) {
    if (m->key) {
        /* Local identity signs the 32-byte digest as-is (NONEwithECDSA), raw r|s. */
        EVP_PKEY_CTX *c = EVP_PKEY_CTX_new(m->key, NULL);
        uint8_t der[80];
        size_t dlen = sizeof der;
        int ok = c && EVP_PKEY_sign_init(c) > 0 && EVP_PKEY_sign(c, der, &dlen, challenge, n) > 0;
        EVP_PKEY_CTX_free(c);
        if (!ok) return -1;
        const unsigned char *p = der;
        ECDSA_SIG *es = d2i_ECDSA_SIG(NULL, &p, (long)dlen);
        if (!es) return -1;
        uint8_t raw[64];
        BN_bn2binpad(ECDSA_SIG_get0_r(es), raw, 32);
        BN_bn2binpad(ECDSA_SIG_get0_s(es), raw + 32, 32);
        ECDSA_SIG_free(es);
        return bytes_put(sig, raw, 64);
    }
    if (n < 1 || n > 128) return -1;
    uint8_t len2[2] = {(uint8_t)(n >> 8), (uint8_t)n}, start = 1, status = 0;
    if (reg_write(m, R_CHALLENGE_LEN, len2, 2) || reg_write(m, R_CHALLENGE, challenge, n) ||
        reg_write(m, R_AUTH_STATUS, &start, 1))
        return -1;
    msleep(10);
    for (int waited = 0; status != 0x10; waited += 10) { /* 0x10: signature ready */
        if (waited > 3000) {
            uint8_t err = 0;
            reg_read(m, R_ERROR, &err, 1);
            LOG("mfi: coprocessor signature timed out, error 0x%02x", err);
            return -1;
        }
        if (reg_read(m, R_AUTH_STATUS, &status, 1)) status = 0;
        if (status != 0x10) msleep(10);
    }
    if (reg_read(m, R_RESPONSE_LEN, len2, 2)) return -1;
    size_t len = (size_t)len2[0] << 8 | len2[1];
    uint8_t *buf = malloc(len ? len : 1);
    int r = buf && len && len < 0x10000 && !reg_read(m, R_RESPONSE, buf, (uint16_t)len) ? bytes_put(sig, buf, len) : -1;
    free(buf);
    return r;
}

static void put_u32be(bytes *o, uint32_t v) {
    uint8_t b[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
    bytes_put(o, b, 4);
}

int mfi_auth_setup(mfi *m, const uint8_t *body, size_t n, bytes *out) {
    if (!m || n != 33 || body[0] != 1) return -1;
    const uint8_t *peer = body + 1;
    uint8_t priv[32], pub[32], shared[32], h[32], key[20], iv[20];
    if (x25519_keypair(priv, pub) || x25519_shared(shared, priv, peer)) return -1;
    uint8_t zero = 0;
    for (int i = 0; i < 32; i++) zero |= shared[i];
    if (!zero) return -1;
    sha1v(key, 2, (part[]){{"AES-KEY", 7}, {shared, 32}});
    sha1v(iv, 2, (part[]){{"AES-IV", 6}, {shared, 32}});
    size_t hlen = 32;
    if (mfi_protocol_major(m) == 2) { sha1v(h, 2, (part[]){{pub, 32}, {peer, 32}}); hlen = 20; }
    else sha256v(h, 2, (part[]){{pub, 32}, {peer, 32}});
    bytes cert = {0}, sig = {0};
    int r = -1;
    if (!mfi_certificate(m, &cert) && !mfi_sign(m, h, hlen, &sig)) {
        uint8_t *enc = malloc(sig.n);
        if (enc && !aes128_ctr(key, iv, sig.b, sig.n, enc)) {
            bytes_put(out, pub, 32);
            put_u32be(out, (uint32_t)cert.n);
            bytes_put(out, cert.b, cert.n);
            put_u32be(out, (uint32_t)sig.n);
            bytes_put(out, enc, sig.n);
            r = 0;
        }
        free(enc);
    } else {
        LOG("mfi: auth-setup failed to read certificate or sign");
    }
    bytes_free(&cert);
    bytes_free(&sig);
    OPENSSL_cleanse(priv, sizeof priv);
    return r;
}
