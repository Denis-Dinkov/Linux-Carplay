#ifndef BT_H
#define BT_H

#include <stdint.h>

#include "iap2.h"

int bt_local_mac(uint8_t mac[6]);
/* Keeps connecting to the paired iPhone and running the iAP2 bootstrap. phone_mac NULL: find it among the
 * paired devices (the one used last first, remembered in state_dir/iphone). */
int bt_start(const iap2_config *cfg, const char *phone_mac, const char *state_dir);

typedef struct { char mac[18], name[64]; } bt_device;

/* Paired Bluetooth devices with their names (BlueZ's /var/lib/bluetooth), for "Choose iPhone". */
int bt_paired(bt_device *out, int max);
/* Connect phone / Choose iPhone: try now, optionally with this phone (NULL: the last one used). */
void bt_connect_now(const char *phone_mac);
/* Disconnect (0) ends the Bluetooth link and stops retrying until bt_connect_now or bt_set_enabled(1). */
void bt_set_enabled(int on);

#endif
