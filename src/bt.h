#ifndef BT_H
#define BT_H

#include <stdint.h>

#include "iap2.h"

int bt_local_mac(uint8_t mac[6]);
/* Keeps connecting to the paired iPhone and running the iAP2 bootstrap. phone_mac NULL: find it among the
 * paired devices (the one used last first, remembered in state_dir/iphone). */
int bt_start(const iap2_config *cfg, const char *phone_mac, const char *state_dir);

#endif
