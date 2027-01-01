/* SPDX-License-Identifier: MIT */
#ifndef Z72_AIRDROP_SHARED_H
#define Z72_AIRDROP_SHARED_H

/* Radio ioctl added by the patched image. */
#define AIRDROP_RANDOM 0x1d0
#ifndef __ASSEMBLER__

/* What Nikon's radio start and stop just did, for the main processor. Each
 * processor writes only its own cache line. */
struct airdrop_radio_state {
    unsigned stamp;    /* ARM926: generation<<8 | event | access point state */
    unsigned image;    /* ARM926: the image used by the latest start */
    unsigned pad[14];
    unsigned request;  /* Main: AIRDROP_IMAGE_REQUEST for one patched start */
    unsigned pad2[15];
};
enum { AIRDROP_RADIO_STARTED=0x10, AIRDROP_RADIO_STOPPED=0x20, AIRDROP_RADIO_OTHER=0x40,
       AIRDROP_RADIO_FOREIGN=15 };
/* LOST means the copy in RAM could not be restored. */
enum { AIRDROP_IMAGE_STOCK, AIRDROP_IMAGE_PATCHED, AIRDROP_IMAGE_REFUSED, AIRDROP_IMAGE_LOST };
enum { AIRDROP_IMAGE_REQUEST=0xad520001u };
_Static_assert(sizeof(struct airdrop_radio_state)==128,"two cache lines");
#endif
#endif
