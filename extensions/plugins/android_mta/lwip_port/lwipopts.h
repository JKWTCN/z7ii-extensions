/* SPDX-License-Identifier: MIT */
#ifndef Z72_AIRDROP_LWIPOPTS_H
#define Z72_AIRDROP_LWIPOPTS_H

/* One owner services raw TCP callbacks and calls tcp_tmr() every 250 ms. */
#define NO_SYS 1
#define SYS_LIGHTWEIGHT_PROT 0
#define LWIP_TIMERS 0
#define LWIP_NETCONN 0
#define LWIP_SOCKET 0
#define LWIP_STATS 0
#define LWIP_DNS 0
#define LWIP_DHCP 0
#define LWIP_UDP 0
#define LWIP_RAW 0

/* The two AWDL endpoints supply link-local addresses and IPv6 datagrams. */
#define LWIP_IPV4 0
#define LWIP_ARP 0
#define LWIP_ETHERNET 0
#define LWIP_NETIF_LOOPBACK 0
#define LWIP_SINGLE_NETIF 0
#define PBUF_LINK_HLEN 0
#define LWIP_IPV6 1
#define LWIP_IPV6_SCOPES 1
#define LWIP_IPV6_NUM_ADDRESSES 1
#define LWIP_IPV6_AUTOCONFIG 0
#define LWIP_IPV6_DUP_DETECT_ATTEMPTS 0
#define LWIP_IPV6_SEND_ROUTER_SOLICIT 0
#define LWIP_IPV6_DHCP6 0
#define LWIP_IPV6_FRAG 0
#define LWIP_IPV6_REASS 0
#define LWIP_IPV6_MLD 0
#define LWIP_ICMP6 0
/* lwIP 2.2.1 ip6.c invokes this unconditionally for invalid extensions.
 * Keep the discard path without generating an ICMPv6 reply. */
#define icmp6_param_problem(p,code,field) ((void)0)
#define LWIP_ND6_QUEUEING 0
#define LWIP_ND6_TCP_REACHABILITY_HINTS 0
#define LWIP_ND6_ALLOW_RA_UPDATES 0

#define LWIP_TCP 1
#define LWIP_CALLBACK_API 1
/* A full TLS record then fills twelve segments, and each frame with its 86
 * bytes of 802.11 and driver headers stays below Ethernet's 1,514 bytes. */
#define TCP_MSS 1368
#define TCP_CALCULATE_EFF_SEND_MSS 0
/* All of AirDrop's record ring (airdrop_records.h). */
#define LWIP_WND_SCALE 1
#define TCP_RCV_SCALE 0
#define TCP_SND_BUF (200 * TCP_MSS)
#define TCP_SNDLOWAT (2 * TCP_MSS + 1)
#define TCP_SND_QUEUELEN 400
#define MEMP_NUM_TCP_SEG 400
#define MEMP_NUM_PBUF 256
#define TCP_WND (24 * TCP_MSS)
#define TCP_QUEUE_OOSEQ 1
/* Sum 32-bit words. The ring is not cached on the ARM926. */
#define LWIP_CHKSUM_ALGORITHM 3
/* First retransmission after one second (RFC 6298 §2) instead of three. */
#define LWIP_TCP_RTO_TIME 1000
#define PBUF_POOL_SIZE 24
#define MEM_ALIGNMENT __SIZEOF_POINTER__
#define MEM_SIZE (100 * 1024)

#endif
