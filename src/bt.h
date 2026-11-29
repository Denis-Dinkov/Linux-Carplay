#ifndef BT_H
#define BT_H

#include <stdint.h>

#include "iap2.h"

int bt_local_mac(uint8_t mac[6]);
/* Keeps connecting to the paired iPhone (XX:XX:XX:XX:XX:XX) and running the iAP2 bootstrap. */
int bt_start(const iap2_config *cfg, const char *phone_mac);

#endif
