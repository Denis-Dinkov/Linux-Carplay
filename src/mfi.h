/* MFi authentication: an Apple authentication coprocessor on /dev/i2c-N, or a local P-256 identity
 * (identity.pk8 + certificate.p7b, the DiPlay "offline-mfi" layout). Port of DiPlay's mfi/ and
 * MfiSapAuthSetup. */
#ifndef MFI_H
#define MFI_H

#include <stddef.h>
#include <stdint.h>

#include "util.h"

typedef struct mfi mfi;

/* spec: "i2c:/dev/i2c-1:0x10" or "local:/path/to/dir". NULL on failure (reason logged). */
mfi *mfi_open(const char *spec);
void mfi_close(mfi *m);
int mfi_protocol_major(mfi *m);
int mfi_certificate(mfi *m, bytes *out);
int mfi_sign(mfi *m, const uint8_t *challenge, size_t n, bytes *sig);

/* /auth-setup body: [1-byte version 1][32-byte controller X25519 key]. -1 when malformed. */
int mfi_auth_setup(mfi *m, const uint8_t *body, size_t n, bytes *out);

#endif
