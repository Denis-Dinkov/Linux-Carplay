/* CarPlay pairing (accessory side): pair-setup (SRP-6a, PIN 3939), pair-verify (X25519 + Ed25519)
 * and the ChaCha20-Poly1305 framing of the control/event channels. Port of DiPlay's PairSetup,
 * PairVerify, Srp6a and ControlCipher. */
#ifndef PAIRING_H
#define PAIRING_H

#include <stddef.h>
#include <stdint.h>

#include "util.h"

/* Long-term Ed25519 identity, persisted in <dir>/identity. */
typedef struct {
    uint8_t priv[32], pub[32];
    char id[40];
} ap_identity;

int identity_load(ap_identity *id, const char *dir); /* creates one on first use */

typedef struct pairing pairing;

pairing *pairing_new(const ap_identity *id, const char *dir);
void pairing_free(pairing *p);
/* Handle a /pair-setup or /pair-verify TLV8 body; the response goes to out. */
void pairing_setup(pairing *p, const uint8_t *body, size_t n, bytes *out);
void pairing_verify(pairing *p, const uint8_t *body, size_t n, bytes *out);
int pairing_verified(const pairing *p);
const uint8_t *pairing_shared(const pairing *p); /* X25519 secret after pair-verify M2, else NULL */

/* [2-byte LE length][ciphertext][16-byte tag], length as AAD, per-direction 64-bit nonce counter. */
typedef struct {
    uint8_t rk[32], wk[32];
    uint64_t rc, wc;
} frame_cipher;

void frame_cipher_init(frame_cipher *c, const uint8_t *shared, const char *salt, const char *read_info,
                       const char *write_info);
/* Decrypts every complete frame at the front of in, appends plaintext to out and consumes it from in.
 * -1 on an authentication failure. */
int frame_decrypt(frame_cipher *c, bytes *in, bytes *out);
int frame_encrypt(frame_cipher *c, const uint8_t *in, size_t n, bytes *out);

#endif
