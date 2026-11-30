/* iAP2 accessory side: link layer (port of DiPlay's Iap2LinkEngine), CSM framing and parameters,
 * identification, MFi authentication and the wireless CarPlay control loop (Iap2WirelessControlClient).
 * Transport-agnostic: the same code runs over Bluetooth RFCOMM and inside the AirPlay type-130 tunnel. */
#ifndef IAP2_H
#define IAP2_H

#include <stddef.h>
#include <stdint.h>

#include "mfi.h"
#include "util.h"

typedef struct {
    /* identification */
    const char *name, *model, *manufacturer, *serial, *firmware, *hardware;
    uint8_t bt_mac[6]; /* this head unit's Bluetooth address */
    /* the Wi-Fi network the iPhone joins, and where it finds AirPlay */
    const char *ssid, *passphrase, *ip; /* wired: ip is the NCM interface's IPv6 link-local address */
    int channel, security; /* security: 0 none, 2 WPA/WPA2, 3 WPA3 transition, 4 WPA3 */
    int wired;             /* USB: iAP2 runs in com.apple.carkit.service, AirPlay over the NCM link */
    int charge_ma;         /* wired: charging current offered to the iPhone (PowerSourceUpdate) */
    int airplay_port;
    const char *device_id, *public_key_hex, *source_version;
    mfi *mfi;
} iap2_config;

/* Reads iAP2 link bytes: returns >0 bytes, 0 on timeout, <0 when the transport ended. */
typedef long (*iap2_read_fn)(void *ctx, uint8_t *buf, size_t n, int timeout_ms);
typedef int (*iap2_write_fn)(void *ctx, const uint8_t *buf, size_t n);

/* Runs one link until the transport closes or the link dies. initiator: the accessory sends SYN first
 * (USB and the AirPlay tunnel); zero_acks: no acknowledgements (USB and the tunnel; Bluetooth keeps them).
 * label is used in log lines. Returns 0 when the transport closed after authentication, -1 otherwise. */
int iap2_run(const iap2_config *cfg, const char *label, int initiator, int zero_acks, iap2_read_fn rd,
             iap2_write_fn wr, void *ctx);

/* Transport helpers for a plain file descriptor (RFCOMM socket, TCP); ctx points to the int fd. */
long iap2_fd_read(void *ctx, uint8_t *buf, size_t n, int timeout_ms);
int iap2_fd_write(void *ctx, const uint8_t *buf, size_t n);

/* The bare link layer, for the test iPhone (the phone's side of the same protocol). */
typedef struct iap2_link iap2_link;
iap2_link *iap2_link_new(int initiator, int zero_acks);
void iap2_link_free(iap2_link *l);
void iap2_link_feed(iap2_link *l, const uint8_t *b, size_t n);
void iap2_link_tick(iap2_link *l);
int iap2_link_ready(const iap2_link *l); /* 1 once synchronised */
int iap2_link_dead(const iap2_link *l);
void iap2_link_send_control(iap2_link *l, const uint8_t *b, size_t n);
bytes *iap2_link_output(iap2_link *l);  /* bytes to write; caller empties it */
bytes *iap2_link_control(iap2_link *l); /* in-order control-session bytes; caller consumes them */

uint8_t iap2_checksum(const uint8_t *b, size_t n);

#endif
