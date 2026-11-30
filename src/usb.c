#include "usb.h"
#include "util.h"

#include <ifaddrs.h>
#include <net/if.h>
#include <string.h>
#include <unistd.h>

#ifdef HAVE_IMOBILEDEVICE
#include <libimobiledevice/libimobiledevice.h>
#include <libimobiledevice/lockdown.h>

void usb_trigger(void) {
    idevice_t dev = NULL;
    if (idevice_new(&dev, NULL) != IDEVICE_E_SUCCESS || !dev) { LOG("usb: no iPhone over USB yet"); return; }
    lockdownd_client_t cl = NULL;
    if (lockdownd_client_new_with_handshake(dev, &cl, "diplay") != LOCKDOWN_E_SUCCESS) {
        LOG("usb: lockdown handshake failed (tap Trust on the iPhone, then replug)");
        idevice_free(dev);
        return;
    }
    lockdownd_service_descriptor_t svc = NULL;
    /* shortcut: CarKit service name from DiPlay's lockdown call; unconfirmed without a real iPhone.
       If usb0/NCM never comes up, this is the line to check against the device. */
    if (lockdownd_start_service(cl, "com.apple.carkit.service", &svc) != LOCKDOWN_E_SUCCESS)
        LOG("usb: could not start CarKit service (the iPhone may expose NCM on its own)");
    else
        LOG("usb: CarKit service started; waiting for the iPhone's NCM interface");
    if (svc) lockdownd_service_descriptor_free(svc);
    lockdownd_client_free(cl);
    idevice_free(dev);
}
#else
void usb_trigger(void) {
    LOG("usb: built without libimobiledevice; relying on the iPhone to expose NCM on its own (build IMD=1 to add the trigger)");
}
#endif

/* An NCM link shows up as a usb*, ncm*, enx* interface; the iPhone runs the DHCP server, so wait for the IPv4. */
int usb_wait_iface(char *name, size_t n, struct in_addr *addr, int timeout_s) {
    for (int t = 0; t <= timeout_s; t++) {
        struct ifaddrs *list = NULL;
        if (getifaddrs(&list) == 0) {
            for (struct ifaddrs *p = list; p; p = p->ifa_next) {
                if (!p->ifa_addr || p->ifa_addr->sa_family != AF_INET) continue;
                if ((p->ifa_flags & IFF_LOOPBACK) || !(p->ifa_flags & IFF_UP)) continue;
                if (strncmp(p->ifa_name, "usb", 3) && strncmp(p->ifa_name, "ncm", 3) &&
                    strncmp(p->ifa_name, "enx", 3))
                    continue;
                snprintf(name, n, "%s", p->ifa_name);
                *addr = ((struct sockaddr_in *)p->ifa_addr)->sin_addr;
                freeifaddrs(list);
                LOG("usb: NCM interface %s is up", name);
                return 0;
            }
            freeifaddrs(list);
        }
        sleep(1);
    }
    LOG("usb: no NCM interface after %d s (iPhone connected and trusted? CarPlay enabled?)", timeout_s);
    return -1;
}
