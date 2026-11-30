/* Wired USB CarPlay. On Linux the kernel (cdc_ncm) and usbmuxd already do the USB multiplexing that
 * DiPlay reimplements by hand on Android, so the wired path reuses the whole wireless engine: the iPhone
 * is nudged into CarPlay mode, brings up a USB network interface (usb0, NCM) with a real IP, and mDNS +
 * AirPlay + the iAP2 tunnel run over it exactly as over Wi-Fi. */
#ifndef USB_H
#define USB_H

#include <netinet/in.h>
#include <stddef.h>

/* Nudges the iPhone into CarPlay-over-USB (lockdown handshake + CarKit service). Best-effort: some head
 * units trigger NCM from the USB descriptors alone, so a failure is only logged. No-op without libimobiledevice. */
void usb_trigger(void);

/* Waits up to timeout_s for a USB network interface (usb*, ncm*, enx*) that is up and has an IPv4 the
 * iPhone's DHCP gave us. Fills name (size n) and addr. Returns 0 on success, -1 on timeout. */
int usb_wait_iface(char *name, size_t n, struct in_addr *addr, int timeout_s);

#endif
