/* SPDX-License-Identifier: MIT */
#ifndef Z72_AIRDROP_RADIO_H
#define Z72_AIRDROP_RADIO_H

#include "probe.h"

struct airdrop_link;

/* Counts and result codes only. No address, name or frame leaves the radio
 * code. The tx_ and rx_ values are differences of the firmware's counters.
 * random is the number of set bits in 1,024 random bytes from the radio.
 * wake is 1 once Bluetooth advertises, 2 if it was asked to, otherwise 0 or
 * an error of Nikon's Bluetooth stack.
 * rate is the last one for unicast frames in Mb/s, slower counts how often
 * it went down. last_error is the driver's latest refusal. */
#define AIRDROP_RADIO_FIELDS(X) \
    X(stage) X(error) X(image) X(channel) X(restored) X(ms) X(random) X(wake) \
    X(frames) X(psf) X(mif) X(data) X(bad) X(odd) X(full) X(signal) \
    X(peers) X(schedules) X(packets) \
    X(sent) X(sent_data) X(rate) X(slower) X(busy) X(last_error) X(send_max_ms) \
    X(tx_all) X(tx_ctl) X(tx_data) X(tx_retry) X(tx_error) X(tx_ack) \
    X(rx_ack) X(rx_data) X(rx_crc)
struct airdrop_radio_report {
#define X(name) u32 name;
    AIRDROP_RADIO_FIELDS(X)
#undef X
};
enum { AIRDROP_RADIO_IMAGE=1, AIRDROP_RADIO_CODE, AIRDROP_RADIO_BUSY, AIRDROP_RADIO_VERSION,
       AIRDROP_RADIO_ADDRESS, AIRDROP_RADIO_TUNE, AIRDROP_RADIO_MONITOR, AIRDROP_RADIO_RANDOM,
       AIRDROP_RADIO_RESTORE };

/* ARM926, sender worker only, on a radio that airdrop_wlan_begin started
 * for this job. open checks that the patched image runs and returns the AWDL
 * link, or 0. Channel 0 picks the best one that the camera's region permits.
 * The link's stop turns everything back and reports failure. */
const struct airdrop_link *airdrop_radio_open(u32 channel,int listen_only);
/* Key material, available once open succeeds, unless the job only listens. */
int airdrop_radio_random(unsigned char *out,u32 bytes);
void airdrop_radio_details(struct airdrop_radio_report *out);

/* Supplied by the sender worker. The random numbers come from the Bluetooth
 * controller, which must be on. */
int airdrop_job_active(void);
int airdrop_job_random(unsigned char *out,u32 bytes);
#endif
