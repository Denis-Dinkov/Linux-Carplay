/* Wireless CarPlay network, "Existing Wi-Fi / Same LAN" as in DiPlay: the head unit (or laptop) and the
 * iPhone share the Wi-Fi network this machine is already on; the iPhone is told its name and password
 * over Bluetooth (0x5703) and where to find AirPlay (0x4301). The network must have a password. */
#ifndef WIFI_H
#define WIFI_H

#include <stddef.h>

typedef struct {
    char ifname[32], ssid[64], passphrase[128];
    int channel;  /* 0 when unknown */
    int security; /* 2 WPA2, 3 WPA2/WPA3 mixed, 4 WPA3 (iAP2 values) */
} wifi_network;

/* Finds the connected Wi-Fi interface (IPv4 up) and reads its network's name and password from
 * NetworkManager (root needed for the password). Returns 0 on success. */
int wifi_existing(wifi_network *w);

#endif
