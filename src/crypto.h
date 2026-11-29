/* Crypto primitives for CarPlay pairing and streams, on OpenSSL 1.1.1+/3.x (port of AirPlayCrypto). */
#ifndef CRYPTO_H
#define CRYPTO_H

#include <stddef.h>
#include <stdint.h>

typedef struct { const void *p; size_t n; } part;

int rand_bytes(void *out, size_t n);
void sha512v(uint8_t out[64], int nparts, const part *parts);
void sha1v(uint8_t out[20], int nparts, const part *parts);
void sha256v(uint8_t out[32], int nparts, const part *parts);
int hkdf_sha512(uint8_t *out, size_t outlen, const void *ikm, size_t ikmlen, const char *salt, const char *info);

/* ChaCha20-Poly1305, 12-byte nonce, tag appended. seal writes inlen+16 bytes; open writes inlen-16. 0 = ok. */
int chacha_seal(const uint8_t key[32], const uint8_t nonce[12], const void *aad, size_t aadlen,
                const void *in, size_t inlen, uint8_t *out);
int chacha_open(const uint8_t key[32], const uint8_t nonce[12], const void *aad, size_t aadlen,
                const void *in, size_t inlen, uint8_t *out);
void nonce64(uint8_t nonce[12], uint64_t counter); /* 4 zero bytes + LE counter */
void nonce_label(uint8_t nonce[12], const char *label); /* 4 zero bytes + 8-byte ASCII label */

int x25519_keypair(uint8_t priv[32], uint8_t pub[32]);
int x25519_shared(uint8_t out[32], const uint8_t priv[32], const uint8_t peer[32]);
int ed25519_public(uint8_t pub[32], const uint8_t priv[32]);
int ed25519_sign(uint8_t sig[64], const uint8_t priv[32], const void *msg, size_t n);
int ed25519_verify(const uint8_t pub[32], const void *msg, size_t n, const uint8_t sig[64]); /* 1 = valid */
int aes128_ctr(const uint8_t key[16], const uint8_t iv[16], const void *in, size_t n, uint8_t *out);

#endif
