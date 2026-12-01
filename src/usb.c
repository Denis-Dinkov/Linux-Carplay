#include "usb.h"
#include "ui.h"
#include "util.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <limits.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __linux__
#include <linux/usbdevice_fs.h>
#endif

#define SYS_USB "/sys/bus/usb/devices"

int usb_carplay_config(const uint8_t *d, size_t n, int *full) {
    int best = -1, best_full = 0, cur = -1, mux = 0, ncm = 0, eth = 0;
    for (size_t i = 0;; i += d[i]) {
        int end = i + 2 > n || d[i] < 2 || i + d[i] > n;
        if (end || d[i + 1] == 2) { /* a configuration ends here */
            if (cur >= 0 && mux && ncm && (best < 0 || (eth && !best_full))) best = cur, best_full = eth;
            if (end) break;
            cur = d[i] >= 6 ? d[i + 5] : -1;
            mux = ncm = eth = 0;
        } else if (d[i + 1] == 4 && d[i] >= 9) { /* interface: class, subclass, protocol */
            int c = d[i + 5], s = d[i + 6], p = d[i + 7];
            mux |= c == 0xff && s == 0xfe && p == 2;
            ncm |= c == 2 && s == 0x0d;
            eth |= c == 0xff && s == 0xfd && p == 1;
        }
    }
    if (full) *full = best_full;
    return best;
}

static int read_attr(const char *dev, const char *attr, char *out, size_t n) {
    char path[PATH_MAX];
    snprintf(path, sizeof path, SYS_USB "/%s/%s", dev, attr);
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    int ok = fgets(out, (int)n, f) != NULL;
    fclose(f);
    if (!ok) return -1;
    out[strcspn(out, "\n")] = 0;
    return 0;
}

/* The sysfs name (e.g. "3-5") of the first Apple device on the bus. */
static int find_apple(char *dev, size_t n) {
    DIR *d = opendir(SYS_USB);
    if (!d) return -1;
    struct dirent *e;
    char vid[16];
    int found = -1;
    while (found && (e = readdir(d))) {
        if (e->d_name[0] == '.' || strchr(e->d_name, ':')) continue; /* interfaces, not devices */
        if (read_attr(e->d_name, "idVendor", vid, sizeof vid) == 0 && !strcmp(vid, "05ac")) {
            snprintf(dev, n, "%s", e->d_name);
            found = 0;
        }
    }
    closedir(d);
    return found;
}

static int wait_apple(char *dev, size_t n, int timeout_s) {
    for (int t = 0; t <= timeout_s; t++) {
        if (!find_apple(dev, n)) return 0;
        sleep(1);
    }
    return -1;
}

static int read_descriptors(const char *dev, bytes *out) {
    char path[PATH_MAX];
    snprintf(path, sizeof path, SYS_USB "/%s/descriptors", dev);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    uint8_t buf[4096];
    long r;
    while ((r = read(fd, buf, sizeof buf)) > 0) bytes_put(out, buf, (size_t)r);
    close(fd);
    return out->n ? 0 : -1;
}

/* DiPlay's CarPlay mode request: vendor IN, bRequest 0x52, wIndex 4, one byte back. The iPhone then
 * drops off the bus and comes back with the CarPlay configuration. */
static int request_carplay_mode(const char *dev) {
#ifdef __linux__
    char bus[16], num[16], node[64];
    if (read_attr(dev, "busnum", bus, sizeof bus) || read_attr(dev, "devnum", num, sizeof num)) return -1;
    snprintf(node, sizeof node, "/dev/bus/usb/%03d/%03d", atoi(bus), atoi(num));
    int fd = open(node, O_RDWR);
    if (fd < 0) { LOG("usb: cannot open %s (run as root)", node); return -1; }
    unsigned char resp[1] = {0};
    struct usbdevfs_ctrltransfer ct = {
        .bRequestType = 0xc0, .bRequest = 0x52, .wValue = 0, .wIndex = 4,
        .wLength = sizeof resp, .timeout = 1000, .data = resp,
    };
    int r = ioctl(fd, USBDEVFS_CONTROL, &ct);
    close(fd);
    return r == (int)sizeof resp ? 0 : -1;
#else
    (void)dev;
    return -1;
#endif
}

static int current_config(const char *dev) {
    char cur[16];
    return read_attr(dev, "bConfigurationValue", cur, sizeof cur) ? -1 : atoi(cur);
}

/* udev or usbmuxd may be switching configurations at the same moment, so allow a few seconds to settle. */
static int set_config(const char *dev, int value) {
    for (int t = 0; t < 10; t++) {
        if (current_config(dev) == value) return 0;
        char path[PATH_MAX];
        snprintf(path, sizeof path, SYS_USB "/%s/bConfigurationValue", dev);
        FILE *f = fopen(path, "w");
        if (!f) { LOG("usb: cannot write %s (run as root)", path); return -1; }
        fprintf(f, "%d\n", value);
        fclose(f);
        sleep(1);
    }
    LOG("usb: could not select configuration %d (the iPhone stays in %d)", value, current_config(dev));
    return -1;
}

/* Ubuntu/Debian ship usbmuxd 1.1.1, which forces every iPhone into configuration 4 and so drops CarPlay's
   configuration 6 and its NCM link (it has no USBMUXD_DEFAULT_DEVICE_MODE either). tools/usbmuxd_carplay.c
   makes it keep the selected configuration; it goes in as a runtime systemd drop-in (/run, gone after a
   reboot), and usbmuxd is restarted once configuration 6 is selected. */
#define USBMUXD_DROPIN "/run/systemd/system/usbmuxd.service.d"

static void usbmuxd_shim(void) {
    static int done;
    if (done++) return;
    char dir[PATH_MAX], so[PATH_MAX + 32];
    long r = readlink("/proc/self/exe", dir, sizeof dir - 1);
    if (r <= 0) return;
    dir[r] = 0;
    char *slash = strrchr(dir, '/');
    if (slash) *slash = 0;
    snprintf(so, sizeof so, "%s/usbmuxd_carplay.so", dir);
    if (access(so, R_OK)) { LOG("usb: %s missing (make diplay builds it)", so); return; }
    if (mkdir(USBMUXD_DROPIN, 0755) && errno != EEXIST) { LOG("usb: no systemd here; usbmuxd may undo CarPlay mode"); return; }
    FILE *f = fopen(USBMUXD_DROPIN "/diplay-carplay.conf", "w");
    if (!f) { LOG("usb: cannot write the usbmuxd drop-in (run as root)"); return; }
    fprintf(f, "[Service]\nEnvironment=\"LD_PRELOAD=%s\"\n", so);
    fclose(f);
    if (system("systemctl daemon-reload >/dev/null 2>&1")) LOG("usb: systemctl daemon-reload failed");
}

static void usbmuxd_restart(void) {
    LOG("usb: restarting usbmuxd on the CarPlay configuration");
    if (system("systemctl restart usbmuxd >/dev/null 2>&1")) LOG("usb: could not restart usbmuxd");
    sleep(2);
}

int usb_present(void) {
    char dev[256];
    return find_apple(dev, sizeof dev) == 0;
}

int usb_select_carplay(void) {
    char dev[256];
    usbmuxd_shim();
    if (wait_apple(dev, sizeof dev, 30)) { LOG("usb: no iPhone on USB"); return -1; }
    for (int requested = 0;; requested = 1) {
        bytes d = {0};
        int full = 0, cfg = read_descriptors(dev, &d) ? -1 : usb_carplay_config(d.b, d.n, &full);
        bytes_free(&d);
        /* iOS 17+ offers USBMUX + NCM outside CarPlay mode too, but never opens AirPlay on it (DiPlay #634),
           so that configuration is only a fallback once the mode request was tried. */
        if (cfg >= 0 && (full || requested)) {
            LOG("usb: %s CarPlay configuration %d%s", dev, cfg, full ? "" : " (without Apple Ethernet)");
            static int restarted;
            int changed = current_config(dev) != cfg;
            if (set_config(dev, cfg)) return -1;
            /* usbmuxd lost the iPhone when the configuration changed under it; once per run in any case,
               since an earlier run may have left it that way */
            if (changed || !restarted++) usbmuxd_restart();
            return 0;
        }
        if (requested) { LOG("usb: the iPhone offers no CarPlay configuration"); return -1; }
        if (request_carplay_mode(dev)) {
            /* iOS 12/15 and a locked iPhone reject it; use what it offers if anything (DiPlay #509, #100). */
            LOG("usb: CarPlay mode request rejected (iPhone locked?)");
            continue;
        }
        LOG("usb: CarPlay mode requested; waiting for the iPhone to reconnect");
        sleep(3);
        if (wait_apple(dev, sizeof dev, 15)) { LOG("usb: the iPhone did not come back"); return -1; }
    }
}

/* 1 if the network interface is driven by cdc_ncm (the iPhone's Personal Hotspot is ipheth, not this). */
static int is_ncm(const char *ifname) {
    char path[PATH_MAX], target[PATH_MAX];
    snprintf(path, sizeof path, "/sys/class/net/%s/device/driver", ifname);
    long r = readlink(path, target, sizeof target - 1);
    if (r <= 0) return 0;
    target[r] = 0;
    const char *base = strrchr(target, '/');
    return base && !strcmp(base + 1, "cdc_ncm");
}

static int bring_up(const char *ifname, uint8_t mac[6]) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return -1;
    struct ifreq r;
    memset(&r, 0, sizeof r);
    snprintf(r.ifr_name, sizeof r.ifr_name, "%s", ifname);
    int ok = ioctl(fd, SIOCGIFFLAGS, &r) == 0;
    if (ok && !(r.ifr_flags & IFF_UP)) {
        r.ifr_flags |= IFF_UP;
        ok = ioctl(fd, SIOCSIFFLAGS, &r) == 0;
    }
#ifdef SIOCGIFHWADDR
    ok = ok && ioctl(fd, SIOCGIFHWADDR, &r) == 0;
    if (ok) memcpy(mac, r.ifr_hwaddr.sa_data, 6);
#else
    (void)mac;
#endif
    close(fd);
    return ok ? 0 : -1;
}

/* When usbmuxd (not sysfs) selected the configuration, cdc_ncm may stay unbound from the NCM interfaces.
   Logs every interface of the active configuration and binds cdc_ncm to the NCM control interface. */
static void ncm_bind(void) {
    char dev[256], prefix[260], cls[8], sub[8], path[PATH_MAX], target[PATH_MAX];
    if (find_apple(dev, sizeof dev)) return;
    if (system("modprobe cdc_ncm >/dev/null 2>&1")) LOG("usb: modprobe cdc_ncm failed");
    snprintf(prefix, sizeof prefix, "%s:", dev);
    DIR *d = opendir(SYS_USB);
    if (!d) return;
    struct dirent *e;
    char first[256] = ""; /* the iPhone offers two NCM functions; DiPlay uses the first (lowest interface) */
    int first_n = 1 << 30, bound = 0;
    while ((e = readdir(d))) {
        if (strncmp(e->d_name, prefix, strlen(prefix))) continue;
        if (read_attr(e->d_name, "bInterfaceClass", cls, sizeof cls) ||
            read_attr(e->d_name, "bInterfaceSubClass", sub, sizeof sub))
            continue;
        snprintf(path, sizeof path, SYS_USB "/%s/driver", e->d_name);
        long r = readlink(path, target, sizeof target - 1);
        const char *drv = "none";
        if (r > 0) { target[r] = 0; drv = strrchr(target, '/') ? strrchr(target, '/') + 1 : target; }
        LOG("usb: interface %s class %s/%s driver %s", e->d_name, cls, sub, drv);
        if (!strcmp(cls, "02") && !strcmp(sub, "0d")) {
            const char *dot = strrchr(e->d_name, '.');
            int num = dot ? atoi(dot + 1) : 0;
            if (r > 0) bound = 1;
            else if (num < first_n) first_n = num, snprintf(first, sizeof first, "%s", e->d_name);
        }
    }
    closedir(d);
    if (bound || !first[0]) return;
    FILE *f = fopen("/sys/bus/usb/drivers/cdc_ncm/bind", "w");
    int ok = f && fprintf(f, "%s\n", first) > 0;
    if (f && fclose(f)) ok = 0;
    LOG("usb: binding cdc_ncm to %s %s", first, ok ? "done" : "failed");
}

int usb_wait_ncm(char *name, size_t name_n, char *ip6, size_t ip6_n, uint8_t mac[6], int timeout_s) {
    name[0] = 0;
    for (int t = 0; t <= timeout_s; t++) {
        if (!name[0] && t == 8) ncm_bind();
        if (!name[0]) {
            struct if_nameindex *list = if_nameindex();
            for (struct if_nameindex *p = list; p && p->if_index; p++)
                if (is_ncm(p->if_name)) { snprintf(name, name_n, "%s", p->if_name); break; }
            if (list) if_freenameindex(list);
            if (name[0]) {
                /* NetworkManager would try DHCP on it and take it down when that fails; CarPlay needs only link-local. */
                char cmd[128];
                snprintf(cmd, sizeof cmd, "nmcli device set %s managed no >/dev/null 2>&1", name);
                if (system(cmd)) { /* no NetworkManager: nothing to keep away */ }
                /* udev renames usb0 to enx<mac> right after it appears: on failure look the name up again */
                if (bring_up(name, mac)) { LOG("usb: %s not ready yet (renamed?), retrying", name); name[0] = 0; }
            }
        }
        struct ifaddrs *list = NULL;
        if (name[0] && getifaddrs(&list) == 0) {
            for (struct ifaddrs *p = list; p; p = p->ifa_next) {
                if (!p->ifa_addr || p->ifa_addr->sa_family != AF_INET6 || strcmp(p->ifa_name, name)) continue;
                const struct in6_addr *a = &((struct sockaddr_in6 *)p->ifa_addr)->sin6_addr;
                if (!IN6_IS_ADDR_LINKLOCAL(a)) continue;
                inet_ntop(AF_INET6, a, ip6, (socklen_t)ip6_n);
                freeifaddrs(list);
                LOG("usb: NCM interface %s is up at %s", name, ip6);
                return 0;
            }
            freeifaddrs(list);
        }
        sleep(1);
    }
    if (name[0]) LOG("usb: %s has no IPv6 link-local address after %d s (IPv6 disabled?)", name, timeout_s);
    else LOG("usb: no NCM interface after %d s (cdc_ncm module missing?)", timeout_s);
    return -1;
}

#ifdef HAVE_IMOBILEDEVICE
#include <libimobiledevice/libimobiledevice.h>
#include <libimobiledevice/lockdown.h>
#include <libimobiledevice/service.h>

static long carkit_read(void *ctx, uint8_t *buf, size_t n, int timeout_ms) {
    uint32_t got = 0;
    service_error_t e = service_receive_with_timeout(ctx, (char *)buf, (uint32_t)n, &got, (unsigned)timeout_ms);
    if (got) return got;
    return e == SERVICE_E_SUCCESS || e == SERVICE_E_TIMEOUT ? 0 : -1;
}

static int carkit_write(void *ctx, const uint8_t *buf, size_t n) {
    while (n) {
        uint32_t sent = 0;
        if (service_send(ctx, (const char *)buf, (uint32_t)n, &sent) != SERVICE_E_SUCCESS || !sent) return -1;
        buf += sent, n -= sent;
    }
    return 0;
}

int usb_run_iap2(const iap2_config *cfg) {
    idevice_t dev = NULL;
    for (int t = 0; t < 15 && idevice_new(&dev, NULL) != IDEVICE_E_SUCCESS; t++) sleep(1); /* usbmuxd re-attaches */
    if (!dev) { LOG("usb: usbmuxd does not see the iPhone (see: journalctl -u usbmuxd -n 40)"); return -1; }
    lockdownd_client_t cl = NULL;
    service_client_t sc = NULL;
    lockdownd_service_descriptor_t svc = NULL;
    int r = -1;
    /* An unpaired iPhone shows "Trust This Computer?" on the first handshake; keep asking until it is answered. */
    lockdownd_error_t le = LOCKDOWN_E_UNKNOWN_ERROR;
    service_error_t se;
    for (int t = 0; t < 120; t++) {
        le = lockdownd_client_new_with_handshake(dev, &cl, "diplay");
        if (le == LOCKDOWN_E_SUCCESS) break;
        if (t == 0) {
            LOG("usb: unlock the iPhone and tap Trust (waiting up to 2 minutes)");
            ui_status_problem("Unlock your iPhone and tap Trust.");
        }
        sleep(1);
    }
    if (le != LOCKDOWN_E_SUCCESS) {
        LOG("usb: lockdown handshake failed (error %d): the iPhone was not trusted", le);
        ui_status_problem("Unlock the iPhone and tap Trust, then plug it in again.");
    } else if ((le = lockdownd_start_service(cl, "com.apple.carkit.service", &svc)) != LOCKDOWN_E_SUCCESS || !svc) {
        LOG("usb: could not start com.apple.carkit.service (error %d)", le);
    } else if ((se = service_client_new(dev, svc, &sc)) != SERVICE_E_SUCCESS) {
        /* service_client_new already does the TLS handshake when ssl_enabled; a second one fails */
        LOG("usb: could not connect to com.apple.carkit.service (error %d, port %d, ssl %d)", se, svc->port,
            svc->ssl_enabled);
    } else {
        LOG("usb: com.apple.carkit.service open; starting iAP2");
        ui_status_connecting("iPhone (USB)");
        /* the Lockdown session stays open for the service's lifetime, as in DiPlay */
        r = iap2_run(cfg, "usb", 1, 1, carkit_read, carkit_write, sc);
    }
    if (sc) service_client_free(sc);
    if (svc) lockdownd_service_descriptor_free(svc);
    if (cl) lockdownd_client_free(cl);
    idevice_free(dev);
    return r;
}
#else
int usb_run_iap2(const iap2_config *cfg) {
    (void)cfg;
    LOG("usb: wired CarPlay needs libimobiledevice: rebuild with make IMD=1");
    return -1;
}
#endif
