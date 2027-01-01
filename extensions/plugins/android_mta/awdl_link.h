/* SPDX-License-Identifier: MIT */
#ifndef Z72_AWDL_LINK_H
#define Z72_AWDL_LINK_H

#include "airdrop.h"
#include "awdl_frame.h"

/* One trusted, single-channel backend. All callbacks run on the sender.
 * Both directions carry AWDL only, no radiotap or FCS. RX bytes are borrowed
 * until the next receive or stop. Timestamps share micros()'s wrapping timeline. */
struct awdl_backend {
    unsigned char address[6];
    u32 channel; /* start may still change it. */
    u32 (*ms)(void);
    u32 (*micros)(void);
    /* Whether the job goes on, and whether the radio is still ours. A job that
     * has been stopped still uses the radio to tell its receiver. */
    int (*active)(void);
    int (*owned)(void);
    /* Begin the owned link and anonymous BLE wake. stop must restore even
     * a partially started backend. It is called once for each attempted start. */
    int (*start)(const unsigned char *wake,u32 bytes);
    int (*stop)(void);
    /* Returns 1, 0 for empty, negative for a terminal error. */
    int (*receive)(struct awdl_rx *rx);
    /* Returns the place for the next frame, or 0 if the radio could not send
     * all of it before deadline_us. Unicast frames wait for each other, the
     * others overtake them. send takes a frame of at most the reserved size
     * from there and returns 1, 0 for busy or negative for failure. */
    unsigned char *(*reserve)(u32 bytes,int unicast,u32 deadline_us);
    int (*send)(u32 bytes);
    /* Whether the radio still has unicast frames to send. */
    int (*sending)(void);
    /* Step 0 to AWDL_RATES-1 for the next unicast frames. All others always
     * use the last, most robust one. */
    void (*rate)(u32 step);
    /* Yield for at most one polling interval. */
    void (*wait)(void);
    /* Platform entropy, never derived from a peer or the scheduler clock. */
    int (*entropy)(unsigned char *out,u32 bytes);
};

/* Borrow the backend through link->stop. This does not start the radio. */
const struct airdrop_link *awdl_link_open(const struct awdl_backend *backend);
#endif
