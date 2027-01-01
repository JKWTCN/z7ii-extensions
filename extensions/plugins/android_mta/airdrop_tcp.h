/* SPDX-License-Identifier: MIT */
#ifndef Z72_AIRDROP_TCP_H
#define Z72_AIRDROP_TCP_H

#include "awdl_tcp.h"
#include <stddef.h>

/* Blocking BearSSL I/O on the single AWDL worker. The driver owns the
 * session and calls awdl_tcp_start before the first connection. One poll
 * services both AWDL directions, announcements and airdrop_tcp_service, then
 * yields for at most a millisecond or two. sending and rate are the radio's
 * (awdl_link.h). While airdrop_tcp_disconnect runs, active and poll must
 * still work, even if the job has been stopped. */
struct airdrop_tcp_driver {
    struct awdl_session *session;
    u32 (*ms)(void);
    u32 (*micros)(void);
    int (*active)(void);
    int (*poll)(struct awdl_tcp_port *port);
    awdl_tcp_send send;
    int (*sending)(void);
    void (*rate)(u32 step);
};

int airdrop_tcp_connect(const struct airdrop_tcp_driver *driver,const struct airdrop_mdns_peer *peer);
/* Send whatever the receiver can take now. */
void airdrop_tcp_service(void);
int airdrop_tcp_read(void *ctx,unsigned char *data,size_t bytes);
int airdrop_tcp_write(void *ctx,const unsigned char *data,size_t bytes);
/* The same without a copy. The data stays in use until the receiver has
 * acknowledged the stream position in end. */
int airdrop_tcp_lend(const unsigned char *data,u32 bytes,u32 *end);
int airdrop_tcp_acknowledged(u32 *position);
/* stopped ends a transfer that is not complete. Either way the receiver gets
 * to know, which takes up to a second. */
void airdrop_tcp_disconnect(int stopped);

#endif
