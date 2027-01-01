/* SPDX-License-Identifier: MIT */
#ifndef Z72_AWDL_TCP_H
#define Z72_AWDL_TCP_H

#include "awdl_session.h"
#include "lwip/tcp.h"
#include "lwip/netif.h"

/* Single-worker lwIP raw API. One point-to-point scoped IPv6 interface per
 * direction. Never route through the camera's infrastructure or AP sockets.
 * Keep this object in static storage, off the 16 KiB worker stack. */
struct awdl_tcp_port;
/* Copies one IPv6 packet for the port's neighbor into a frame and sends it.
 * Returns 0 if it cannot go out now. lwIP then keeps the segment. */
typedef int (*awdl_tcp_send)(struct awdl_tcp_port *port,const struct pbuf *packet);
struct awdl_tcp_port {
    struct netif netif;
    ip_addr_t local,peer;
    struct awdl_session *session;
    struct awdl_neighbor *neighbor;
    awdl_tcp_send send;
    u32 sent; /* Packets that send has accepted. */
};

/* A single owner installs entropy before starting lwIP, removes it only
 * after all connections have been retired. */
void awdl_tcp_entropy(u32 (*random_word)(void));
void awdl_tcp_start(u32 now_ms);
void awdl_tcp_tick(u32 now_ms);
/* Call this before a timeout sends everything again. lwIP answers three equal
 * ACKs by moving the first segment from the unacknowledged to the unsent ones.
 * While the radio refuses it there, a timeout would put all later segments
 * ahead of it. The receiver would then never get it. */
void awdl_tcp_reorder(struct tcp_pcb *pcb);
int awdl_tcp_attach(struct awdl_tcp_port *p,struct awdl_session *s,const unsigned char peer[16],awdl_tcp_send send);
/* Send what lwIP kept. Returns whether there was a connection or a last ACK,
 * also after tcp_close, when only the interface is safe to inspect. */
int awdl_tcp_push(const struct awdl_tcp_port *p);
/* Release all owned callbacks, sockets and listeners before detaching. */
void awdl_tcp_detach(struct awdl_tcp_port *p);

/* Feed only validated AWDL traffic through awdl_data_rx. */
int awdl_tcp_in(void *ctx,const unsigned char *ip,u32 bytes);
#endif
