/* SPDX-License-Identifier: MIT */
#ifndef Z72_AWDL_SYNC_H
#define Z72_AWDL_SYNC_H

#include "probe.h"
#include "awdl_rx.h"

/* OWL's AWDL 3.4 desktop compatibility profile (owl/src/state.c).
 * This version belongs in TLV 21. The action header always uses 1.0. */
enum { AWDL_LOCAL_VERSION=0x34, AWDL_LOCAL_DEVICE_CLASS=1, AWDL_SYNC_BYTES=272 };

/* Vendor action body only. Subtype 0 is a PSF, 3 a MIF. Parse returns 1 for
 * a v2 schedule. A lone peer may omit version and device_class (both zero).
 * Before electing a peer, require a MIF and a nonzero version/device_class.
 * tx_time_us is the peer's PHY clock, not a local receive timestamp. */
int awdl_sync_parse(const unsigned char *body,u32 size,struct awdl_sync *out);

/* aw_counter counts 16 TU windows modulo 65536. next_aw_us counts down to
 * the next 64 TU slot (1..65536 us), rounded up to whole TU on the wire.
 * Each channel covers one slot, zero denotes idle. The sender advertises
 * a stable zero SUI unless has_sui is set. Returns length or zero. */
u32 awdl_sync_encode(unsigned char *body,u32 capacity,const struct awdl_sync *in);

#endif
