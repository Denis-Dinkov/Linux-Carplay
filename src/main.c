/* diplay: CarPlay receiver for Linux head units (port of DiPlay). */
#include "airplay.h"
#include "mdns.h"
#include "touch.h"
#include "usb.h"
#include "util.h"
#include "video.h"
#include "wifi.h"
#ifdef HAVE_BT
#include "bt.h"
#endif

#include <arpa/inet.h>
#include <net/if.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

static void usage(void) {
    fprintf(stderr,
            "usage: diplay [options]\n"
            "  -m i2c:/dev/i2c-1:0x10   MFi coprocessor on I2C\n"
            "  -m local:DIR             DIR/identity.pk8 + DIR/certificate.p7b\n"
            "  -i alsa_capture         microphone for Siri and calls (default: default; -i none turns it off)\n"
            "  -o car_button.png -O label   the car button in CarPlay's dock (square PNG <= 192 px); it returns to the desktop\n"
            "  -n name -s state_dir -d /dev/fb0 -p alsa_pcm -t /dev/input/eventN -W w -H h -f fps -r (right-hand drive)\n"
            "wireless CarPlay, automatic (the iPhone paired over Bluetooth, both on the same password-protected Wi-Fi):\n"
            "  -a                       use the Wi-Fi this machine is on (NetworkManager) and the paired iPhone\n"
            "wireless CarPlay, manual (the head unit's hotspot must already be up):\n"
            "  -w wlan0                 hotspot interface (its IPv4 and MAC are advertised)\n"
            "  -S ssid -K passphrase -C channel   the hotspot the iPhone joins (WPA2)\n"
            "  -B AA:BB:CC:DD:EE:FF     the paired iPhone's Bluetooth address (default: found among paired devices)\n"
            "  -L AA:BB:CC:DD:EE:FF     this head unit's Bluetooth address (default: hci0)\n"
            "  -I port                  test only: accept the iAP2 bootstrap over TCP instead of Bluetooth\n"
            "wired USB CarPlay (plug the iPhone in; no -S/-K/-B needed; root, make IMD=1):\n"
            "  -u                       switch the iPhone to CarPlay mode, iAP2 over USB, AirPlay over its NCM link\n"
            "  -c mA                    charging current offered to the iPhone over USB (2400, 1500, 1000, 500; default 2400)\n");
}

/* "Open CarPlay" in the app: the helper sends SIGUSR1. Handled on its own thread, not in a signal handler. */
static void *show_main(void *arg) {
    sigset_t *set = arg;
    for (int sig; !sigwait(set, &sig);) video_show();
    return NULL;
}

/* A square PNG for the car button: its width from the IHDR chunk. */
static uint8_t *load_png(const char *path, size_t *len, int *px) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    static uint8_t buf[256 * 1024];
    size_t n = fread(buf, 1, sizeof buf, f);
    fclose(f);
    if (n < 24 || n == sizeof buf || memcmp(buf, "\x89PNG", 4)) return NULL;
    int w = buf[16] << 24 | buf[17] << 16 | buf[18] << 8 | buf[19], h = buf[20] << 24 | buf[21] << 16 | buf[22] << 8 | buf[23];
    if (w != h || w <= 0 || w > 192) { LOG("car button icon %s must be square, at most 192 px", path); return NULL; }
    *len = n, *px = w;
    return buf;
}

static int parse_mac(const char *s, uint8_t mac[6]) {
    unsigned v[6];
    if (sscanf(s, "%x:%x:%x:%x:%x:%x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) return -1;
    for (int i = 0; i < 6; i++) mac[i] = (uint8_t)v[i];
    return 0;
}

static int iface_info(const char *name, struct in_addr *addr, uint8_t mac[6]) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct ifreq r;
    memset(&r, 0, sizeof r);
    snprintf(r.ifr_name, sizeof r.ifr_name, "%s", name);
    int ok = fd >= 0 && ioctl(fd, SIOCGIFADDR, &r) == 0;
    if (ok) *addr = ((struct sockaddr_in *)&r.ifr_addr)->sin_addr;
    ok = ok && ioctl(fd, SIOCGIFHWADDR, &r) == 0;
    if (ok) memcpy(mac, r.ifr_hwaddr.sa_data, 6);
    if (fd >= 0) close(fd);
    return ok ? 0 : -1;
}

/* Test transport: one iAP2 bootstrap per TCP connection, with the iPhone's link role (it sends SYN). */
static void *iap2_tcp_main(void *arg) {
    const iap2_config *cfg = ((void **)arg)[0];
    int port = *(int *)((void **)arg)[1];
    int lfd = socket(AF_INET, SOCK_STREAM, 0), on = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port), .sin_addr = {INADDR_ANY}};
    if (bind(lfd, (struct sockaddr *)&a, sizeof a) < 0 || listen(lfd, 1) < 0) { LOG("iap2: cannot listen on %d", port); return NULL; }
    LOG("iap2: test bootstrap listening on TCP %d", port);
    for (;;) {
        int fd = accept(lfd, NULL, NULL);
        if (fd < 0) continue;
        iap2_run(cfg, "tcp", 0, 0, iap2_fd_read, iap2_fd_write, &fd);
        close(fd);
    }
    return NULL;
}

/* Wired control channel: one iAP2 session per plug-in, again after the iPhone comes back. */
static void *usb_main(void *arg) {
    for (;;) {
        usb_run_iap2(arg);
        video_release_screen(); /* the iPhone is gone: back to the desktop */
        LOG("usb: iAP2 ended; waiting for the iPhone again");
        sleep(2);
        /* shortcut: assumes the NCM link-local address survives a replug (it is MAC-derived on most systems);
           re-run usb_wait_ncm here if a reconnect never brings AirPlay back. */
        while (usb_select_carplay()) sleep(2);
    }
    return NULL;
}

int main(int argc, char **argv) {
    static ap_config cfg = {
        .name = "DiPlay", .model = "SY-9010", .manufacturer = "Bonroad", .source_version = "950.7.1",
        .width = 1024, .height = 600, .fps = 60, .width_mm = 154, .height_mm = 90, /* 7" panel */
        .wireless = 1, .fbdev = "/dev/fb0", .pcm = "default", .mic = "default", .state_dir = "/var/lib/diplay",
    };
    static iap2_config iap = {.firmware = "1.0", .hardware = "1.0", .security = 2, .channel = 36};
    const char *oem_icon = "/usr/share/diplay/car-button.png";
    const char *mfi_spec = NULL, *touch = NULL, *iface = NULL, *phone = NULL, *local_bt = NULL;
    int port = 7000, iap_port = 0, same_lan = 0, charge_ma = 2400, c;
    while ((c = getopt(argc, argv, "n:m:s:d:p:i:o:O:t:W:H:f:uarP:w:S:K:C:B:L:I:c:h")) != -1) {
        switch (c) {
        case 'n': cfg.name = optarg; break;
        case 'm': mfi_spec = optarg; break;
        case 's': cfg.state_dir = optarg; break;
        case 'd': cfg.fbdev = optarg; break;
        case 'p': cfg.pcm = optarg; break;
        case 'o': oem_icon = optarg; break;
        case 'O': cfg.oem_label = optarg; break;
        case 'i': cfg.mic = strcmp(optarg, "none") ? optarg : NULL; break;
        case 't': touch = optarg; break;
        case 'W': cfg.width = atoi(optarg); break;
        case 'H': cfg.height = atoi(optarg); break;
        case 'f': cfg.fps = atoi(optarg); break;
        case 'u': cfg.wireless = 0; iap.wired = 1; break;
        case 'a': same_lan = 1; break;
        case 'r': cfg.right_hand_drive = 1; break;
        case 'P': port = atoi(optarg); break;
        case 'w': iface = optarg; break;
        case 'S': iap.ssid = optarg; break;
        case 'K': iap.passphrase = optarg; break;
        case 'C': iap.channel = atoi(optarg); break;
        case 'B': phone = optarg; break;
        case 'L': local_bt = optarg; break;
        case 'I': iap_port = atoi(optarg); break;
        case 'c': charge_ma = atoi(optarg); break;
        default: usage(); return 2;
        }
    }
    if (charge_ma < 0 || charge_ma > 2400) { usage(); return 2; }
    if (cfg.width <= 0 || cfg.height <= 0 || cfg.fps <= 0 || cfg.fps > 60) { usage(); return 2; }
    signal(SIGPIPE, SIG_IGN);
    static sigset_t usr1;
    sigemptyset(&usr1);
    sigaddset(&usr1, SIGUSR1);
    pthread_sigmask(SIG_BLOCK, &usr1, NULL); /* before any thread: only show_main receives it */
    pthread_t show_th;
    pthread_create(&show_th, NULL, show_main, &usr1);
    pthread_detach(show_th);
    if (oem_icon && *oem_icon) cfg.oem_icon = load_png(oem_icon, &cfg.oem_icon_len, &cfg.oem_icon_px);
    if (!cfg.oem_label) cfg.oem_label = "DiPlay";
    if (identity_load(&cfg.id, cfg.state_dir)) { LOG("cannot load or create the identity in %s", cfg.state_dir); return 1; }
    airplay_device_id(&cfg);
    if (mfi_spec && !(cfg.mfi = mfi_open(mfi_spec))) return 1;
    if (!cfg.mfi) LOG("warning: no MFi source (-m); the iPhone will refuse CarPlay");

    static char bt_text[18], pk_hex[65], ip_text[INET6_ADDRSTRLEN];
    snprintf(bt_text, sizeof bt_text, "%s", cfg.device_id);
    for (int i = 0; i < 32; i++) sprintf(pk_hex + 2 * i, "%02x", cfg.id.pub[i]);
    iap.name = cfg.name, iap.model = cfg.model, iap.manufacturer = cfg.manufacturer;
    iap.serial = cfg.device_id, iap.ip = ip_text, iap.airplay_port = port;
    iap.device_id = cfg.device_id, iap.public_key_hex = pk_hex, iap.source_version = cfg.source_version;
    iap.mfi = cfg.mfi;
    static wifi_network lan;
    if (same_lan && !iap.wired) { /* "Existing Wi-Fi / Same LAN": take the network this machine is already on */
        if (wifi_existing(&lan)) return 1;
        iface = lan.ifname, iap.ssid = lan.ssid, iap.passphrase = lan.passphrase, iap.security = lan.security;
        if (lan.channel) iap.channel = lan.channel;
    }
    if (iap.wired) {
        /* Wired: CarPlay configuration, NCM link (IPv6 link-local), iAP2 inside com.apple.carkit.service.
           AirPlay itself stays the wireless engine; the iPhone connects to ip_text over NCM. */
        static char ncm_if[IFNAMSIZ];
        uint8_t mac[6] = {0};
        if (usb_select_carplay() || usb_wait_ncm(ncm_if, sizeof ncm_if, ip_text, sizeof ip_text, mac, 30)) return 1;
        snprintf(cfg.device_id, sizeof cfg.device_id, "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3],
                 mac[4], mac[5]);
        iap.charge_ma = charge_ma; /* DiPlay: Normal 2400, Reduced 1500, Medium 1000, Low 500 */
        pthread_t th;
        pthread_create(&th, NULL, usb_main, &iap);
        pthread_detach(th);
    } else if (iface) {
        /* Wireless: the receiver is known by its hotspot interface (DiPlay uses the hotspot BSSID). */
        struct in_addr addr;
        uint8_t mac[6];
        if (iface_info(iface, &addr, mac)) { LOG("%s has no IPv4 address: start the hotspot first", iface); return 1; }
        if (!iap.ssid || !iap.passphrase) { LOG("wireless needs -S ssid and -K passphrase"); return 1; }
        snprintf(cfg.device_id, sizeof cfg.device_id, "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3],
                 mac[4], mac[5]);
        inet_ntop(AF_INET, &addr, ip_text, sizeof ip_text);
        if (local_bt) parse_mac(local_bt, iap.bt_mac);
#ifdef HAVE_BT
        else if (bt_local_mac(iap.bt_mac)) LOG("warning: no local Bluetooth adapter; pass -L");
#endif
        snprintf(bt_text, sizeof bt_text, "%02X:%02X:%02X:%02X:%02X:%02X", iap.bt_mac[0], iap.bt_mac[1], iap.bt_mac[2],
                 iap.bt_mac[3], iap.bt_mac[4], iap.bt_mac[5]);
        cfg.iap2 = &iap;
        mdns_config m = {cfg.name, cfg.device_id, cfg.model, cfg.source_version, cfg.id.id, pk_hex, 0x615653aee2ULL, port, addr};
        mdns_start(&m);
        if (!iap_port) {
#ifdef HAVE_BT
            bt_start(&iap, phone, cfg.state_dir); /* phone NULL: the paired iPhone, found automatically */
#else
            LOG("built without Bluetooth (make BT=1)");
#endif
        }
        if (iap_port) {
            static void *args[2];
            args[0] = &iap;
            args[1] = &iap_port;
            pthread_t th;
            pthread_create(&th, NULL, iap2_tcp_main, args);
            pthread_detach(th);
        }
    }
    cfg.bt_mac = bt_text;
    touch_start(touch); /* NULL: the first touchscreen, else the touchpad */
    return airplay_serve(&cfg, port) ? 1 : 0;
}
