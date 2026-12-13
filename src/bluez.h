/* Bluetooth through BlueZ's D-Bus API: the devices, scanning, and pairing with a code the driver confirms.
 * bz_start() while the Bluetooth page is open (scan, discoverable, our pairing agent), bz_stop() after. */
#ifndef BLUEZ_H
#define BLUEZ_H

#include <glib.h>

typedef struct {
    char path[80], name[64];
    gboolean paired, connected;
} bz_device;

typedef struct {
    void (*changed)(void);                                    /* devices came, went or changed */
    void (*confirm)(const char *name, guint32 passkey);       /* answer with bz_answer(); passkey 0: no code */
    void (*cancel)(void);                                     /* the question is gone (timeout, the device gave up) */
    void (*done)(const char *name, const char *error);        /* a pairing finished: error NULL when it worked */
} bz_ui;

gboolean bz_start(const bz_ui *ui);
void bz_stop(void);
gboolean bz_running(void);
/* Paired devices (paired TRUE) or the named ones found nearby (FALSE), by name. */
int bz_devices(bz_device *out, int max, gboolean paired);
void bz_pair(const char *path);
void bz_connect(const char *path, gboolean on);
void bz_forget(const char *path);
void bz_answer(gboolean yes);

#endif
