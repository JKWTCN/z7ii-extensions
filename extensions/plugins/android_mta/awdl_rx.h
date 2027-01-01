/* SPDX-License-Identifier: MIT */
#ifndef Z72_AWDL_RX_H
#define Z72_AWDL_RX_H

#include <stdint.h>

/* The schedule decoded from a PSF or MIF. Peer time has its own epoch. */
struct awdl_sync {
    uint32_t subtype,tx_time_us,next_aw_us,aw_counter;
    uint32_t metric,counter,height; /* Top master's metric/counter, sender's distance. */
    uint32_t version,device_class,own_metric,own_counter;
    unsigned char master[6],sync[6],channels[16];
    uint16_t sui,has_sui; /* Service update indicator. Zero is a valid value. */
};

/* One complete MPDU from an owned AWDL interface, without radiotap or FCS.
 * micros, now and last use the same wrapping local clock in microseconds.
 * last is the link start or the timestamp of the last accepted MPDU. */
struct awdl_rx {
    const unsigned char *frame;
    uint32_t bytes,channel,micros;
};

struct awdl_rx_window {
    uint32_t channel,now,last;
    unsigned char local[6];
};

/* All slices borrow the input and expire with it. No pointers cross the
 * radio/host boundary. The caller must finish consuming them synchronously. */
struct awdl_frame {
    const unsigned char *source,*destination,*body;
    uint32_t bytes,action,aggregate;
};

/* Return 1 for a scheduled PSF/MIF or a candidate data MPDU. On rejection
 * both outputs are cleared. Data has a zero schedule. The host still owns
 * peer qualification, aggregate validation, replay checks and delivery. */
int awdl_rx_accept(const struct awdl_rx *rx,const struct awdl_rx_window *window,
                   struct awdl_frame *frame,struct awdl_sync *schedule);

#endif
