#include "crypto.h"

#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/rand.h>
#include <string.h>

int rand_bytes(void *out, size_t n) { return RAND_bytes(out, (int)n) == 1 ? 0 : -1; }

static void hashv(const EVP_MD *md, uint8_t *out, int nparts, const part *parts) {
    EVP_MD_CTX *c = EVP_MD_CTX_new();
    EVP_DigestInit_ex(c, md, NULL);
    for (int i = 0; i < nparts; i++) EVP_DigestUpdate(c, parts[i].p, parts[i].n);
    EVP_DigestFinal_ex(c, out, NULL);
    EVP_MD_CTX_free(c);
}

void sha512v(uint8_t out[64], int n, const part *p) { hashv(EVP_sha512(), out, n, p); }
void sha1v(uint8_t out[20], int n, const part *p) { hashv(EVP_sha1(), out, n, p); }
void sha256v(uint8_t out[32], int n, const part *p) { hashv(EVP_sha256(), out, n, p); }

int hkdf_sha512(uint8_t *out, size_t outlen, const void *ikm, size_t ikmlen, const char *salt, const char *info) {
    EVP_PKEY_CTX *c = EVP_PKEY_CTX_new_id(EVP_PKEY_HKDF, NULL);
    int ok = c && EVP_PKEY_derive_init(c) > 0 && EVP_PKEY_CTX_set_hkdf_md(c, EVP_sha512()) > 0 &&
             EVP_PKEY_CTX_set1_hkdf_salt(c, (const unsigned char *)salt, (int)strlen(salt)) > 0 &&
             EVP_PKEY_CTX_set1_hkdf_key(c, ikm, (int)ikmlen) > 0 &&
             EVP_PKEY_CTX_add1_hkdf_info(c, (const unsigned char *)info, (int)strlen(info)) > 0 &&
             EVP_PKEY_derive(c, out, &outlen) > 0;
    EVP_PKEY_CTX_free(c);
    return ok ? 0 : -1;
}

static int chacha(int enc, const uint8_t key[32], const uint8_t nonce[12], const void *aad, size_t aadlen,
                  const uint8_t *in, size_t inlen, uint8_t *out) {
    if (!enc && inlen < 16) return -1;
    size_t body = enc ? inlen : inlen - 16;
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
    int len, ok = c && EVP_CipherInit_ex(c, EVP_chacha20_poly1305(), NULL, NULL, NULL, enc) &&
                  EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_SET_IVLEN, 12, NULL) &&
                  EVP_CipherInit_ex(c, NULL, NULL, key, nonce, enc);
    if (ok && aadlen) ok = EVP_CipherUpdate(c, NULL, &len, aad, (int)aadlen);
    if (ok && !enc) ok = EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_SET_TAG, 16, (void *)(in + body));
    if (ok && body) ok = EVP_CipherUpdate(c, out, &len, in, (int)body);
    if (ok) ok = EVP_CipherFinal_ex(c, out + body, &len) > 0; /* decrypt: fails on a bad tag */
    if (ok && enc) ok = EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_GET_TAG, 16, out + body);
    EVP_CIPHER_CTX_free(c);
    return ok ? 0 : -1;
}

int chacha_seal(const uint8_t key[32], const uint8_t nonce[12], const void *aad, size_t aadlen,
                const void *in, size_t inlen, uint8_t *out) {
    return chacha(1, key, nonce, aad, aadlen, in, inlen, out);
}

int chacha_open(const uint8_t key[32], const uint8_t nonce[12], const void *aad, size_t aadlen,
                const void *in, size_t inlen, uint8_t *out) {
    return chacha(0, key, nonce, aad, aadlen, in, inlen, out);
}

void nonce64(uint8_t nonce[12], uint64_t counter) {
    memset(nonce, 0, 4);
    for (int i = 4; i < 12; i++, counter >>= 8) nonce[i] = (uint8_t)counter;
}

void nonce_label(uint8_t nonce[12], const char *label) {
    memset(nonce, 0, 12);
    size_t n = strlen(label);
    memcpy(nonce + 4, label, n < 8 ? n : 8);
}

int x25519_keypair(uint8_t priv[32], uint8_t pub[32]) {
    if (rand_bytes(priv, 32)) return -1;
    EVP_PKEY *k = EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, NULL, priv, 32);
    size_t n = 32;
    int ok = k && EVP_PKEY_get_raw_public_key(k, pub, &n) > 0;
    EVP_PKEY_free(k);
    return ok ? 0 : -1;
}

int x25519_shared(uint8_t out[32], const uint8_t priv[32], const uint8_t peer[32]) {
    EVP_PKEY *k = EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, NULL, priv, 32);
    EVP_PKEY *p = EVP_PKEY_new_raw_public_key(EVP_PKEY_X25519, NULL, peer, 32);
    EVP_PKEY_CTX *c = k ? EVP_PKEY_CTX_new(k, NULL) : NULL;
    size_t n = 32;
    int ok = c && p && EVP_PKEY_derive_init(c) > 0 && EVP_PKEY_derive_set_peer(c, p) > 0 &&
             EVP_PKEY_derive(c, out, &n) > 0;
    EVP_PKEY_CTX_free(c);
    EVP_PKEY_free(p);
    EVP_PKEY_free(k);
    return ok ? 0 : -1;
}

int ed25519_public(uint8_t pub[32], const uint8_t priv[32]) {
    EVP_PKEY *k = EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, NULL, priv, 32);
    size_t n = 32;
    int ok = k && EVP_PKEY_get_raw_public_key(k, pub, &n) > 0;
    EVP_PKEY_free(k);
    return ok ? 0 : -1;
}

int ed25519_sign(uint8_t sig[64], const uint8_t priv[32], const void *msg, size_t n) {
    EVP_PKEY *k = EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, NULL, priv, 32);
    EVP_MD_CTX *c = EVP_MD_CTX_new();
    size_t len = 64;
    int ok = k && c && EVP_DigestSignInit(c, NULL, NULL, NULL, k) > 0 && EVP_DigestSign(c, sig, &len, msg, n) > 0;
    EVP_MD_CTX_free(c);
    EVP_PKEY_free(k);
    return ok ? 0 : -1;
}

int ed25519_verify(const uint8_t pub[32], const void *msg, size_t n, const uint8_t sig[64]) {
    EVP_PKEY *k = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, NULL, pub, 32);
    EVP_MD_CTX *c = EVP_MD_CTX_new();
    int ok = k && c && EVP_DigestVerifyInit(c, NULL, NULL, NULL, k) > 0 && EVP_DigestVerify(c, sig, 64, msg, n) == 1;
    EVP_MD_CTX_free(c);
    EVP_PKEY_free(k);
    return ok;
}

int aes128_ctr(const uint8_t key[16], const uint8_t iv[16], const void *in, size_t n, uint8_t *out) {
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
    int len, ok = c && EVP_EncryptInit_ex(c, EVP_aes_128_ctr(), NULL, key, iv) &&
                  EVP_EncryptUpdate(c, out, &len, in, (int)n) && EVP_EncryptFinal_ex(c, out + len, &len);
    EVP_CIPHER_CTX_free(c);
    return ok ? 0 : -1;
}
