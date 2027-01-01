/* SPDX-License-Identifier: MIT */
/* AirDrop's additions to the radio firmware, Cortex-R4 Thumb-2.
 * airdrop_chip_r4.ld places each section and names the stock routines.
 * sdk/network/airdrop_chip.h explains how the changes reach the radio. */
#include "airdrop_shared.h"
    .syntax unified
    .cpu cortex-r4
    .thumb

/* wlc_monitor always skips its VHT-only block, which holds our code. */
    .section .skip_vht,"ax"
    b.w     monitor_after_vht
/* wlc_monitor calls the filter in place of wl_monitor. */
    .section .call_filter,"ax"
    bl      awdl_filter
/* wlc_recv frees A-MSDU subframes in place of the ROM A-MSDU monitor. */
    .section .call_drop,"ax"
    bl      awdl_drop_amsdu
/* wl_send offers us each frame from the host that is not TCP or UDP. */
    .section .call_send,"ax"
    bl      awdl_send
/* wlc_attach_cb_init registers our handler in place of wlc_ioctl. */
    .section .handler,"a"
    .word   awdl_ioctl

    .section .code,"ax"
/* (wl, sts, p). p->data holds PLCP(6) + MPDU + FCS. Keep good frames whose
 * address 3 is the AWDL BSSID, and mark them for the host's EAPOL hook by
 * writing 88 8E over the unused mcs/htflags bytes at sts+12. Free the rest. */
    .thumb_func
awdl_filter:
    ldrh    r3, [r2, #12]
    sub.w   r3, r3, #34             /* PLCP, 24-byte header and FCS */
    cmp.w   r3, #1696               /* Longest AWDL data MPDU fits */
    bhi     1f
    ldr     r3, [r1]                /* pkterror bit 0 is a bad FCS */
    lsls    r3, r3, #31
    bmi     1f
    ldr     r3, [r2, #8]
    ldrh.w  r12, [r3, #22]
    cmp.w   r12, #0x2500
    bne     1f
    ldrh.w  r12, [r3, #24]
    cmp.w   r12, #0xff00
    bne     1f
    ldrh    r3, [r3, #26]
    movw    r12, #0x7394
    cmp     r3, r12
    bne     1f
    movw    r3, #0x8e88
    strh    r3, [r1, #12]
    b.w     wl_monitor
1:  mov     r1, r2
    ldr     r0, [r0, #4]            /* wl->pub->osh */
    ldr     r0, [r0, #20]
    movs    r2, #0
    b.w     pktfree

/* (wlc, wrxh, p). The ROM A-MSDU monitor would hand whole foreign
 * aggregates to the host. Free each subframe as wlc_recv itself does. */
    .thumb_func
awdl_drop_amsdu:
    mov     r1, r2
    ldr     r0, [r0, #4]            /* wlc->osh */
    movs    r2, #0
    b.w     pktfree

/* (wlc, p, wlcif). A frame from the host whose EtherType is 88 B5, reserved
 * for local experiments, wraps a raw 802.11 frame without FCS. From byte 16:
 * u32 fifo, u32 ratespec, frame. Queue it the way the firmware sends its own
 * frames to unassociated stations. The MAC fills in sequence number, duration
 * and FCS, and retries unicast frames. The rest go to wlc_sendpkt. */
    .thumb_func
awdl_send:
    ldr     r3, [r1, #8]            /* p->data */
    ldrh    r3, [r3, #12]
    movw    r12, #0xb588
    cmp     r3, r12
    beq     1f
    b.w     wlc_sendpkt
1:  push    {r4-r7, lr}
    sub     sp, #12
    mov     r4, r0
    mov     r5, r1
    ldrh    r6, [r1, #12]           /* p->len */
    subs    r6, #24
    mov     r1, r6
    bl      wlc_frame_get_ctl       /* Reserves the transmit headroom. */
    cbz     r0, 2f
    mov     r7, r0
    ldr     r0, [r0, #8]
    ldr     r1, [r5, #8]
    adds    r1, #24
    mov     r2, r6
    bl      memcpy
    mov     r0, sp                  /* fifo and ratespec */
    ldr     r1, [r5, #8]
    adds    r1, #16
    movs    r2, #8
    bl      memcpy
    movs    r2, #0                  /* Send now, not only enqueue. */
    str     r2, [sp, #8]
    ldr     r3, [r4, #0x20]         /* wlc->band->hwrs_scb */
    ldr     r3, [r3, #0x18]
    ldr.w   r2, [r4, #0x5d0]        /* wlc->active_queue */
    mov     r1, r7
    mov     r0, r4
    bl      wlc_sendctl             /* Frees the packet when it fails. */
2:  ldr     r0, [r4, #4]            /* wlc->osh */
    mov     r1, r5
    movs    r2, #1
    bl      pktfree
    movs    r0, #0                  /* As when wlc_sendpkt took the frame. */
    add     sp, #12
    pop     {r4-r7, pc}

/* (wlc, cmd, arg, len, wlcif). AIRDROP_RANDOM fills arg from the routine
 * behind the firmware's own WPA2 nonces. The rest go to wlc_ioctl. */
    .thumb_func
awdl_ioctl:
    cmp.w   r1, #AIRDROP_RANDOM
    beq     1f
    b.w     wlc_ioctl
1:  push    {r3, lr}
    mov     r1, r2
    mov     r2, r3
    bl      wlc_getrand
    movs    r0, #0
    pop     {r3, pc}
