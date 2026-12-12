/* CarPlay AirPlay receiver: control channel, pairing, MFi auth, /info, SETUP of screen, audio and data
 * streams, NTP timing, the encrypted event channel and HID input. Port of DiPlay's AirPlaySession,
 * CarPlayMediaEngine, ScreenStream, AudioStream, NtpClock and AirPlayInfoPlist. */
#ifndef AIRPLAY_H
#define AIRPLAY_H

#include "iap2.h"
#include "mfi.h"
#include "pairing.h"

typedef struct {
    const char *name, *model, *manufacturer, *source_version;
    char device_id[18]; /* "AA:BB:CC:DD:EE:FF" */
    const char *bt_mac;
    int width, height, fps, width_mm, height_mm;
    int wireless;             /* chooses the music buffer: 300 ms over Wi-Fi, 150 ms over USB */
    int right_hand_drive;
    const char *fbdev, *pcm, *state_dir;
    const char *mic;
    const uint8_t *oem_icon;  /* car button in CarPlay's dock: square PNG, oem_icon_px wide; NULL: none */
    size_t oem_icon_len;
    int oem_icon_px;
    const char *oem_label;          /* ALSA capture device for Siri and calls; NULL: no microphone offered */
    mfi *mfi;                 /* may be NULL: /auth-setup then fails and the iPhone refuses */
    const iap2_config *iap2;  /* runs iAP2 inside the AirPlay data stream (wireless); NULL drains it */
    ap_identity id;
} ap_config;

/* Accepts control connections on TCP port (7000 for CarPlay) forever; one session at a time. */
int airplay_serve(const ap_config *cfg, int port);

/* Touch for the current session; x and y are 0..1. Two slots. Returns 0 when sent. */
int airplay_touch(int slot, int down, double x, double y);

/* Ends the current session (the UI's Disconnect). */
void airplay_disconnect(void);

/* Fills device_id from the identity's public key (stable, locally administered MAC form). */
void airplay_device_id(ap_config *cfg);

#endif
