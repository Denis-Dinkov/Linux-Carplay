#ifndef MDNS_H
#define MDNS_H

#include <netinet/in.h>
#include <stdint.h>

typedef struct {
    const char *name, *device_id, *model, *source_version, *pairing_id, *public_key_hex;
    uint64_t features;
    int port;
    struct in_addr addr; /* the hotspot address the iPhone reaches us at */
} mdns_config;

/* Publishes _airplay._tcp and asks a discovered iPhone (_carplay-ctrl._tcp) to connect. Background thread. */
int mdns_start(const mdns_config *c);

#endif
