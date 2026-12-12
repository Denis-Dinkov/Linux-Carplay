/* Wired USB CarPlay (port of DiPlay's IphoneUsbHost / LockdownCarKitClient / Iap2WiredControlClient).
 *
 * 1. The iPhone is asked (vendor request 0x52) to re-enumerate in CarPlay mode, which adds a USB
 *    configuration with the Apple USB Multiplexor, a CDC NCM function and Apple Ethernet; that
 *    configuration is selected through sysfs.
 * 2. The kernel's cdc_ncm driver turns the NCM function into a network interface. CarPlay runs over
 *    IPv6 link-local on it; no DHCP, no IPv4.
 * 3. iAP2 runs inside the Lockdown service com.apple.carkit.service (over usbmuxd). After
 *    identification and MFi it sends CarPlayStartSession with our link-local address, and the iPhone
 *    opens AirPlay to it over the NCM link. */
#ifndef USB_H
#define USB_H

#include <stddef.h>
#include <stdint.h>

#include "iap2.h"

/* Parses a raw USB descriptor dump (sysfs "descriptors": device descriptor + every configuration)
 * and returns the bConfigurationValue that has USBMUX and CDC NCM, preferring one that also has
 * Apple Ethernet (only CarPlay mode adds it). *full is set to 1 in that case. -1 when none. */
int usb_carplay_config(const uint8_t *d, size_t n, int *full);

/* 1 when an Apple device is on the USB bus. */
int usb_present(void);

/* Puts the attached iPhone in its CarPlay configuration (requesting CarPlay mode when needed).
 * Returns 0 on success. */
int usb_select_carplay(void);

/* Waits up to timeout_s for the cdc_ncm interface, brings it up and waits for its IPv6 link-local
 * address. Fills name, ip6 (text, no scope) and mac. Returns 0 on success, -1 on timeout. */
int usb_wait_ncm(char *name, size_t name_n, char *ip6, size_t ip6_n, uint8_t mac[6], int timeout_s);

/* Opens com.apple.carkit.service and runs iAP2 over it until the iPhone goes away. Needs
 * libimobiledevice (make IMD=1); returns -1 without it. */
int usb_run_iap2(const iap2_config *cfg);

#endif
