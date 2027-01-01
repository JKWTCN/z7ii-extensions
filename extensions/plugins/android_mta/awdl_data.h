/* SPDX-License-Identifier: MIT */
#ifndef Z72_AWDL_DATA_H
#define Z72_AWDL_DATA_H

#include "probe.h"

enum { AWDL_DATA_HEADER=16, AWDL_IPV6_MTU=1500, AWDL_MDNS_HEADER=48 };

void awdl_link_local(const unsigned char mac[6],unsigned char ip[16]);

/* One LLC/SNAP payload, after any 802.11 or A-MSDU headers. The caller owns
 * the sequence counter. Encoders allow the payload to be in place after its
 * header. Parsers return borrowed slices valid for the input's lifetime. */
u32 awdl_data_encode(unsigned char *out,u32 capacity,u32 seq,const unsigned char *ip,u32 bytes);
int awdl_data_parse(const unsigned char *data,u32 bytes,u32 *seq,const unsigned char **ip,u32 *ip_bytes);

/* Multicast query to ff02::fb. Replies may be unicast to local instead.
 * The caller must also match the source (ip+8) to the AWDL peer's MAC. */
u32 awdl_mdns_encode(unsigned char *ip,u32 capacity,const unsigned char src[16],
                     const unsigned char *dns,u32 dns_bytes);
int awdl_mdns_parse(const unsigned char *ip,u32 bytes,const unsigned char local[16],
                    const unsigned char **dns,u32 *dns_bytes);

#endif
