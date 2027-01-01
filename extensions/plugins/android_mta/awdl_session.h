/* SPDX-License-Identifier: MIT */
#ifndef Z72_AWDL_SESSION_H
#define Z72_AWDL_SESSION_H

#include "awdl_sync.h"
#include "awdl_data.h"
#include "airdrop_mdns.h"

/* A single-channel sender. Time is local monotonic microseconds modulo 2^32.
 * The driver must filter the AWDL BSSID, supply the actual source MAC and
 * timestamp reception before queueing. No radio operations in this layer. */
enum {
    AWDL_NEIGHBORS=6, AWDL_TU=1024, AWDL_SLOT=64*AWDL_TU,
    AWDL_GUARD=3*AWDL_TU, AWDL_EXPIRY=5000000, AWDL_MAX_AGGREGATE=16,
    AWDL_MIF=3, AWDL_PSF=0,
    AWDL_RATES=5 /* Steps for unicast frames, the fastest first. */
};

struct awdl_neighbor {
    unsigned char address[6],ip[16];
    struct awdl_sync schedule;
    struct airdrop_mdns_cache mdns;
    u32 last_seen,origin,generation;
    int valid;
};

/* AWDL-17 evidence only. A pending source has either a MIF or a Version
 * observation, never an IP address, election vote or usable schedule. */
struct awdl_pending {
    u32 last_seen;
    unsigned char address[6],mif,version,device_class,has_sui;
    unsigned short sui;
};

struct awdl_session {
    struct awdl_neighbor peers[AWDL_NEIGHBORS];
    struct awdl_pending pending[AWDL_NEIGHBORS];
    unsigned char address[6],ip[16];
    u32 channel,origin,seq,master,last_mif,last_psf,last_query;
    u32 psf_anchor; /* Nominal cadence, independent of actual wakeup delays. */
    u32 query_cursor,generation;
    u32 actions,packets; /* Schedules and packets accepted from peers. */
};

int awdl_begin(struct awdl_session *s,const unsigned char address[6],u32 channel,u32 now);
void awdl_expire(struct awdl_session *s,u32 now);
int awdl_has_neighbor(const struct awdl_session *s,const unsigned char ip[16],u32 now);
/* Nonzero while a particular neighbor and its advertised service remain
 * current. Rejoining at the same address gets a new generation. */
u32 awdl_generation(const struct awdl_session *s,const unsigned char ip[16],u32 now);
/* Returns one for a qualified peer, zero for partial evidence or rejection. */
int awdl_action_rx(struct awdl_session *s,u32 now,const unsigned char from[6],
                   const unsigned char *body,u32 bytes);
/* Same qualification after awdl_rx_accept has already decoded the action. */
int awdl_action_decoded(struct awdl_session *s,u32 now,const unsigned char from[6],
                        const struct awdl_sync *schedule);
u32 awdl_action_due(struct awdl_session *s,u32 now,unsigned char *body,u32 capacity);

/* Only release outbound traffic in a shared slot. Zero means retry later or
 * invalid input. Unicast must target a validated neighbor on this interface. */
int awdl_window(const struct awdl_session *s,const struct awdl_neighbor *peer,u32 now);
/* Microseconds until the peer leaves the channel or expires. A frame must be
 * on air by then, with everything queued before it. Zero means closed. */
u32 awdl_window_remaining(const struct awdl_session *s,const struct awdl_neighbor *peer,u32 now);
u32 awdl_ipv6_tx(struct awdl_session *s,u32 now,const unsigned char *ip,u32 bytes,
                 unsigned char dst[6],unsigned char *out,u32 capacity);
u32 awdl_query_due(struct awdl_session *s,u32 now,unsigned char dst[6],unsigned char *out,u32 capacity);

typedef int (*awdl_deliver)(void *context,const unsigned char *ip,u32 bytes);
u32 awdl_data_rx(struct awdl_session *s,u32 now,const unsigned char from[6],
                 const unsigned char *body,u32 bytes,int aggregate,awdl_deliver deliver,void *context);
/* Use from the delivery callback, after awdl_data_rx validates the peer
 * and timestamps receipt. Partial records schedule further questions. */
int awdl_service_rx(struct awdl_session *s,const unsigned char *ip,u32 bytes,
                    struct airdrop_mdns_peer *service);
#endif
