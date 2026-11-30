#include "wifi.h"
#include "util.h"

#include <dirent.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>

/* First line of a command's output, newline stripped. */
static int run_line(const char *cmd, char *out, size_t n) {
    FILE *p = popen(cmd, "r");
    if (!p) return -1;
    int ok = fgets(out, (int)n, p) != NULL;
    pclose(p);
    if (!ok) return -1;
    out[strcspn(out, "\n")] = 0;
    /* nmcli's terse output escapes ':' and '\\' with a backslash (passwords and SSIDs may contain both) */
    char *w = out;
    for (char *r = out; *r; r++) *w++ = (*r == '\\' && (r[1] == ':' || r[1] == '\\')) ? *++r : *r;
    *w = 0;
    return out[0] ? 0 : -1;
}

/* A wireless interface (it has /sys/class/net/X/wireless) with an IPv4 address and the link up. */
static int find_iface(char *name, size_t n) {
    struct ifaddrs *list = NULL;
    if (getifaddrs(&list)) return -1;
    int found = -1;
    for (struct ifaddrs *p = list; p && found; p = p->ifa_next) {
        if (!p->ifa_addr || p->ifa_addr->sa_family != AF_INET || !(p->ifa_flags & IFF_UP)) continue;
        char path[128];
        struct stat st;
        snprintf(path, sizeof path, "/sys/class/net/%s/wireless", p->ifa_name);
        if (stat(path, &st) == 0) { snprintf(name, n, "%s", p->ifa_name); found = 0; }
    }
    freeifaddrs(list);
    return found;
}

int wifi_existing(wifi_network *w) {
    memset(w, 0, sizeof *w);
    if (find_iface(w->ifname, sizeof w->ifname)) { LOG("wifi: no connected Wi-Fi interface"); return -1; }
    char cmd[256], conn[128], v[128];
    snprintf(cmd, sizeof cmd, "nmcli -t -g GENERAL.CONNECTION device show '%s' 2>/dev/null", w->ifname);
    if (run_line(cmd, conn, sizeof conn) || strchr(conn, '\'')) {
        LOG("wifi: %s is not managed by NetworkManager; pass -w/-S/-K", w->ifname);
        return -1;
    }
    snprintf(cmd, sizeof cmd, "nmcli -g 802-11-wireless.ssid connection show '%s' 2>/dev/null", conn);
    if (run_line(cmd, w->ssid, sizeof w->ssid)) snprintf(w->ssid, sizeof w->ssid, "%s", conn);
    snprintf(cmd, sizeof cmd, "nmcli -s -g 802-11-wireless-security.psk connection show '%s' 2>/dev/null", conn);
    if (run_line(cmd, w->passphrase, sizeof w->passphrase)) {
        /* An iPhone told to use an open network never opens CarPlay (DiPlay #1232). */
        LOG("wifi: no password for '%s' (open network, or not run as root); CarPlay needs WPA2", w->ssid);
        return -1;
    }
    snprintf(cmd, sizeof cmd, "nmcli -g 802-11-wireless-security.key-mgmt connection show '%s' 2>/dev/null", conn);
    w->security = 2;
    if (!run_line(cmd, v, sizeof v)) w->security = !strcmp(v, "sae") ? 4 : strstr(v, "sae") ? 3 : 2;
    snprintf(cmd, sizeof cmd, "nmcli -t -f IN-USE,CHAN device wifi list ifname '%s' --rescan no 2>/dev/null | grep '^\\*'",
             w->ifname);
    if (!run_line(cmd, v, sizeof v)) w->channel = atoi(v + 2);
    LOG("wifi: using '%s' on %s (channel %d)", w->ssid, w->ifname, w->channel);
    return 0;
}
