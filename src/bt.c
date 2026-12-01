/* Bluetooth side of wireless CarPlay on BlueZ: the head unit connects over RFCOMM to the paired iPhone's
 * iAP2 service (UUID 00000000-deca-fade-deca-deafdecacafe), as DiPlay does, and runs the iAP2 bootstrap. */
#include "bt.h"
#include "ui.h"
#include "util.h"

#include <bluetooth/bluetooth.h>
#include <bluetooth/hci.h>
#include <bluetooth/hci_lib.h>
#include <bluetooth/rfcomm.h>
#include <bluetooth/sdp.h>
#include <bluetooth/sdp_lib.h>
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <sys/socket.h>
#include <unistd.h>

int bt_local_mac(uint8_t mac[6]) {
    int dev = hci_get_route(NULL);
    bdaddr_t a;
    if (dev < 0 || hci_devba(dev, &a) < 0) return -1;
    for (int i = 0; i < 6; i++) mac[i] = a.b[5 - i]; /* bdaddr_t is little-endian */
    return 0;
}

/* SDP lookup of the iPhone's iAP2 RFCOMM channel. */
static int iap2_channel(const char *phone) {
    static const uint8_t uuid[16] = {0x00, 0x00, 0x00, 0x00, 0xde, 0xca, 0xfa, 0xde,
                                     0xde, 0xca, 0xde, 0xaf, 0xde, 0xca, 0xca, 0xfe};
    bdaddr_t target, any = {{0, 0, 0, 0, 0, 0}};
    str2ba(phone, &target);
    sdp_session_t *s = sdp_connect(&any, &target, SDP_RETRY_IF_BUSY);
    if (!s) return -1;
    uuid_t svc;
    sdp_uuid128_create(&svc, uuid);
    uint32_t range = 0x0000ffff;
    sdp_list_t *search = sdp_list_append(NULL, &svc), *attrs = sdp_list_append(NULL, &range), *resp = NULL;
    int channel = -1;
    if (sdp_service_search_attr_req(s, search, SDP_ATTR_REQ_RANGE, attrs, &resp) == 0) {
        for (sdp_list_t *r = resp; r && channel < 0; r = r->next) {
            sdp_record_t *rec = r->data;
            sdp_list_t *protos = NULL;
            if (sdp_get_access_protos(rec, &protos) == 0) {
                channel = sdp_get_proto_port(protos, RFCOMM_UUID);
                for (sdp_list_t *p = protos; p; p = p->next) sdp_list_free(p->data, 0);
                sdp_list_free(protos, 0);
            }
            sdp_record_free(rec);
        }
    }
    sdp_list_free(resp, 0);
    sdp_list_free(search, 0);
    sdp_list_free(attrs, 0);
    sdp_close(s);
    return channel > 0 ? channel : -1;
}

static void f_save(const char *path, const char *mac) {
    FILE *f = fopen(path, "w");
    if (f) { fprintf(f, "%s\n", mac); fclose(f); }
}

typedef struct { const iap2_config *cfg; char phone[18], saved[256]; } bt_job;

static int is_mac(const char *s) {
    unsigned v[6];
    return strlen(s) == 17 && sscanf(s, "%2x:%2x:%2x:%2x:%2x:%2x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) == 6;
}

/* The paired iPhone: the last one used (state file), else the first device BlueZ has paired
   (/var/lib/bluetooth/<adapter>/<device>/) that offers the iAP2 service. Fills phone, returns its channel. */
static int find_iphone(bt_job *j) {
    FILE *f = fopen(j->saved, "r");
    if (f) {
        char mac[32] = "";
        if (fgets(mac, sizeof mac, f)) mac[strcspn(mac, "\n")] = 0;
        fclose(f);
        int ch = is_mac(mac) ? iap2_channel(mac) : -1;
        if (ch > 0) { snprintf(j->phone, sizeof j->phone, "%s", mac); return ch; }
    }
    DIR *top = opendir("/var/lib/bluetooth");
    if (!top) return -1;
    struct dirent *a, *d;
    int ch = -1;
    while (ch < 0 && (a = readdir(top))) {
        if (!is_mac(a->d_name)) continue;
        char path[300];
        snprintf(path, sizeof path, "/var/lib/bluetooth/%s", a->d_name);
        DIR *dev = opendir(path);
        while (dev && ch < 0 && (d = readdir(dev))) {
            if (!is_mac(d->d_name)) continue;
            if ((ch = iap2_channel(d->d_name)) > 0) snprintf(j->phone, sizeof j->phone, "%s", d->d_name);
        }
        if (dev) closedir(dev);
    }
    closedir(top);
    return ch;
}

static pthread_mutex_t ctl_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t ctl_cv = PTHREAD_COND_INITIALIZER;
static int ctl_enabled = 1, ctl_kicked;
static char ctl_phone[18];
static int ctl_fd = -1; /* the live RFCOMM socket, so Disconnect can end it */

/* Waits up to s seconds, or until Connect / Choose iPhone; while disabled, until enabled again. */
static void ctl_wait(int s) {
    pthread_mutex_lock(&ctl_mu);
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += s;
    while (!ctl_kicked && (!ctl_enabled || pthread_cond_timedwait(&ctl_cv, &ctl_mu, &ts) == 0) && !ctl_kicked)
        if (!ctl_enabled) pthread_cond_wait(&ctl_cv, &ctl_mu);
    ctl_kicked = 0;
    pthread_mutex_unlock(&ctl_mu);
}

void bt_set_enabled(int on) {
    pthread_mutex_lock(&ctl_mu);
    ctl_enabled = on;
    if (!on && ctl_fd >= 0) shutdown(ctl_fd, SHUT_RDWR);
    pthread_cond_broadcast(&ctl_cv);
    pthread_mutex_unlock(&ctl_mu);
}

void bt_connect_now(const char *phone_mac) {
    pthread_mutex_lock(&ctl_mu);
    if (phone_mac) snprintf(ctl_phone, sizeof ctl_phone, "%s", phone_mac);
    ctl_enabled = 1;
    ctl_kicked = 1;
    pthread_cond_broadcast(&ctl_cv);
    pthread_mutex_unlock(&ctl_mu);
}

int bt_paired(bt_device *out, int max) {
    int n = 0;
    DIR *top = opendir("/var/lib/bluetooth");
    if (!top) return 0;
    struct dirent *a, *d;
    while (n < max && (a = readdir(top))) {
        if (!is_mac(a->d_name)) continue;
        char path[300];
        snprintf(path, sizeof path, "/var/lib/bluetooth/%s", a->d_name);
        DIR *dev = opendir(path);
        while (dev && n < max && (d = readdir(dev))) {
            if (!is_mac(d->d_name)) continue;
            bt_device *b = &out[n++];
            snprintf(b->mac, sizeof b->mac, "%s", d->d_name);
            snprintf(b->name, sizeof b->name, "%s", d->d_name);
            char info[400], line[256];
            snprintf(info, sizeof info, "%s/%s/info", path, d->d_name);
            FILE *f = fopen(info, "r");
            while (f && fgets(line, sizeof line, f))
                if (!strncmp(line, "Name=", 5)) { line[strcspn(line, "\n")] = 0; snprintf(b->name, sizeof b->name, "%s", line + 5); }
            if (f) fclose(f);
        }
        if (dev) closedir(dev);
    }
    closedir(top);
    return n;
}

static void *bt_main(void *arg) {
    bt_job *j = arg;
    for (;;) {
        ctl_wait(0); /* blocks only while disabled (Disconnect) */
        char want[18];
        pthread_mutex_lock(&ctl_mu);
        snprintf(want, sizeof want, "%s", ctl_phone); /* chosen with -B or Choose iPhone, else automatic */
        pthread_mutex_unlock(&ctl_mu);
        int automatic = !want[0];
        if (!automatic) snprintf(j->phone, sizeof j->phone, "%s", want);
        int channel = automatic ? find_iphone(j) : iap2_channel(j->phone);
        if (channel < 0 && automatic) {
            LOG("bt: no paired iPhone in range: pair it in Bluetooth settings, keep Bluetooth on");
            ui_status_problem("No paired iPhone in range. Pair it in Bluetooth settings and keep Bluetooth on.");
            ctl_wait(5);
            continue;
        }
        if (channel < 0) {
            LOG("bt: iPhone %s has no iAP2 service in range (paired, Bluetooth on?)", j->phone);
            ui_status_problem("iPhone not in range. Turn on its Bluetooth and Wi-Fi.");
            ctl_wait(5);
            continue;
        }
        int fd = socket(AF_BLUETOOTH, SOCK_STREAM, BTPROTO_RFCOMM);
        struct sockaddr_rc a = {.rc_family = AF_BLUETOOTH, .rc_channel = (uint8_t)channel};
        str2ba(j->phone, &a.rc_bdaddr);
        if (fd < 0 || connect(fd, (struct sockaddr *)&a, sizeof a) < 0) {
            LOG("bt: RFCOMM connect to %s channel %d failed: %s", j->phone, channel, strerror(errno));
            if (fd >= 0) close(fd);
            ui_status_problem("Could not reach the iPhone over Bluetooth. Retrying.");
            ctl_wait(5);
            continue;
        }
        LOG("bt: RFCOMM connected to %s channel %d", j->phone, channel);
        if (j->saved[0]) f_save(j->saved, j->phone); /* reconnect to this phone first next time */
        ui_status_connecting(j->phone);
        pthread_mutex_lock(&ctl_mu);
        ctl_fd = fd;
        pthread_mutex_unlock(&ctl_mu);
        /* Over Bluetooth the iPhone starts synchronisation and acknowledgements stay on. */
        iap2_run(j->cfg, "bluetooth", 0, 0, iap2_fd_read, iap2_fd_write, &fd);
        pthread_mutex_lock(&ctl_mu);
        ctl_fd = -1;
        pthread_mutex_unlock(&ctl_mu);
        close(fd);
        ctl_wait(2);
    }
    return NULL;
}

int bt_start(const iap2_config *cfg, const char *phone_mac, const char *state_dir) {
    bt_job *j = calloc(1, sizeof *j);
    if (!j) return -1;
    j->cfg = cfg;
    if (phone_mac && *phone_mac) snprintf(ctl_phone, sizeof ctl_phone, "%s", phone_mac);
    if (state_dir) snprintf(j->saved, sizeof j->saved, "%s/iphone", state_dir);
    pthread_t th;
    if (pthread_create(&th, NULL, bt_main, j)) { free(j); return -1; }
    pthread_detach(th);
    return 0;
}
