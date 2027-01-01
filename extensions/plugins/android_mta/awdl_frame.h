/* SPDX-License-Identifier: MIT */
#ifndef Z72_AWDL_FRAME_H
#define Z72_AWDL_FRAME_H

#include "awdl_session.h"
#include "awdl_rx.h"

enum {
    AWDL_ACTION_HEADER=24, AWDL_QOS_HEADER=26,
    AWDL_FRAME_MAX=AWDL_QOS_HEADER+AWDL_DATA_HEADER+AWDL_IPV6_MTU
};

/* Borrowed slices of one 802.11 MPDU, without radiotap or FCS. Hand off to
 * awdl_action_rx or awdl_data_rx for full validation and peer checks.
 * Receive aggregates and peer actions may exceed the TX buffer size. */
int awdl_frame_parse(const unsigned char *raw,u32 n,const unsigned char local[6],struct awdl_frame *out);

/* Encode the body first at raw+AWDL_ACTION_HEADER or raw+AWDL_QOS_HEADER.
 * seq is the 12-bit MAC sequence, independent of the AWDL data counter.
 * Return the total size, or zero without modifying the buffer. */
u32 awdl_frame_action(const struct awdl_session *s,u32 seq,unsigned char *raw,u32 capacity,u32 body_bytes);
u32 awdl_frame_data(const struct awdl_session *s,u32 seq,const unsigned char dst[6],
                    unsigned char *raw,u32 capacity,u32 body_bytes);

#endif
