/* Bluetooth side of wireless CarPlay on BlueZ: the head unit connects over RFCOMM to the paired iPhone's
 * iAP2 service (UUID 00000000-deca-fade-deca-deafdecacafe), as DiPlay does, and runs the iAP2 bootstrap. */
#include "bt.h"
#include "util.h"

#include <bluetooth/bluetooth.h>
#include <bluetooth/hci.h>
#include <bluetooth/hci_lib.h>
#include <bluetooth/rfcomm.h>
#include <bluetooth/sdp.h>
#include <bluetooth/sdp_lib.h>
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

typedef struct { const iap2_config *cfg; char phone[18]; } bt_job;

static void *bt_main(void *arg) {
    bt_job *j = arg;
    for (;;) {
        int channel = iap2_channel(j->phone);
        if (channel < 0) {
            LOG("bt: iPhone %s has no iAP2 service in range (paired, Bluetooth on?)", j->phone);
            sleep(5);
            continue;
        }
        int fd = socket(AF_BLUETOOTH, SOCK_STREAM, BTPROTO_RFCOMM);
        struct sockaddr_rc a = {.rc_family = AF_BLUETOOTH, .rc_channel = (uint8_t)channel};
        str2ba(j->phone, &a.rc_bdaddr);
        if (fd < 0 || connect(fd, (struct sockaddr *)&a, sizeof a) < 0) {
            LOG("bt: RFCOMM connect to %s channel %d failed: %s", j->phone, channel, strerror(errno));
            if (fd >= 0) close(fd);
            sleep(5);
            continue;
        }
        LOG("bt: RFCOMM connected to %s channel %d", j->phone, channel);
        /* Over Bluetooth the iPhone starts synchronisation and acknowledgements stay on. */
        iap2_run(j->cfg, "bluetooth", 0, 0, iap2_fd_read, iap2_fd_write, &fd);
        close(fd);
        sleep(2);
    }
    return NULL;
}

int bt_start(const iap2_config *cfg, const char *phone_mac) {
    bt_job *j = calloc(1, sizeof *j);
    if (!j) return -1;
    j->cfg = cfg;
    snprintf(j->phone, sizeof j->phone, "%s", phone_mac);
    pthread_t th;
    if (pthread_create(&th, NULL, bt_main, j)) { free(j); return -1; }
    pthread_detach(th);
    return 0;
}
