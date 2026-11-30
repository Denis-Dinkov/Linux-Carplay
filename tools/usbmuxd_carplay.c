/* LD_PRELOAD shim for usbmuxd 1.1.1 (Ubuntu/Debian): that version always forces an iPhone into
 * configuration 4 and detaches every kernel driver on the way, which drops CarPlay's configuration 6
 * and its NCM link. Reporting any configuration above 4 as 4 makes usbmuxd keep what diplay selected
 * and claim the multiplexor interface of that configuration instead. diplay installs it as a runtime
 * systemd drop-in (/run, gone after a reboot).
 * shortcut: only needed until diplay talks usbmux itself (as DiPlay does); newer usbmuxd with
 * USBMUXD_DEFAULT_DEVICE_MODE=4 needs no shim. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dlfcn.h>

/* no libusb headers needed: only this one symbol */
typedef struct libusb_device_handle libusb_device_handle;
#define LIBUSB_ERROR_OTHER (-99)

int libusb_get_configuration(libusb_device_handle *h, int *config) {
    static int (*real)(libusb_device_handle *, int *);
    if (!real) real = (int (*)(libusb_device_handle *, int *))dlsym(RTLD_NEXT, "libusb_get_configuration");
    int r = real ? real(h, config) : LIBUSB_ERROR_OTHER;
    if (r == 0 && *config > 4) *config = 4;
    return r;
}
