/* SPDX-License-Identifier: MIT */
#ifndef Z72_AIRDROP_MDNS_H
#define Z72_AIRDROP_MDNS_H

#include "probe.h"

enum { AIRDROP_MDNS_QUERY_BYTES=37, AIRDROP_MDNS_MAX_BYTES=4096, AIRDROP_MDNS_PORT=5353 };

struct airdrop_mdns_peer {
    unsigned char address[16];
    u32 port;
    char instance[64];
};

/* One incomplete DNS-SD chain per validated AWDL neighbor. A completed
 * chain is consumed. Time is monotonic microseconds modulo 2^32. */
struct airdrop_mdns_cache {
    struct airdrop_mdns_peer peer;
    char host[64];
    u32 records,since,lifetime_us,asked;
};

/* Send to ff02::fb on the AWDL interface. Only pass replies from UDP
 * port 5353 on that interface. Keep the same scope for the TLS connection. */
u32 airdrop_mdns_query(unsigned char *out,u32 capacity);
int airdrop_mdns_parse(const unsigned char *packet,u32 bytes,const unsigned char source[16],
                       struct airdrop_mdns_peer *peer);
int airdrop_mdns_collect(struct airdrop_mdns_cache *cache,u32 now,const unsigned char *packet,
                         u32 bytes,const unsigned char source[16],struct airdrop_mdns_peer *peer);
u32 airdrop_mdns_followup(struct airdrop_mdns_cache *cache,u32 now,unsigned char *out,u32 capacity);

#endif
