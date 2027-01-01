/* SPDX-License-Identifier: MIT */
#ifndef Z72_AIRDROP_CHIP_H
#define Z72_AIRDROP_CHIP_H

/* C 1.70 uploads the CYW43455C0 image from this processor's RAM on every
 * WLAN start. For an AirDrop job, change that copy just before the stock
 * start and restore each byte right after it. The radio forgets the change
 * at its next power off. Nothing is written to flash or to a card.
 *
 * Monitor mode then delivers good AWDL frames only, frames of one unused
 * EtherType from this processor go out as raw 802.11 frames, and a spare
 * ioctl returns random bytes. Everything else behaves as before.
 * plugins/android_mta/airdrop_chip_r4.S is the source of the changes. */
#include "airdrop_chip_patch.h"

enum { CHIP_RAM=0x198000u, CHIP_IMAGE=0xb116c5c8u, CHIP_PATCHES=sizeof(chip_patches)/sizeof(*chip_patches) };
static unsigned short chip_saved[sizeof(chip_code)/sizeof(*chip_code)];
/* The changed functions, and wlc_send_bar whose send sequence we copy. */
static const struct { u32 address,bytes,fnv; } chip_stock_code[]={
    {0x19f48cu,308,0x6c4f49a6u},  /* wl_send */
    {0x1a3770u,1068,0xad563c82u}, /* wlc_monitor */
    {0x1aef20u,68,0xab3e5a30u},   /* wlc_recv at its A-MSDU call */
    {0x1b2400u,232,0x911bbb64u},  /* wlc_send_bar */
    {0x1fa200u,216,0xe4d47898u}   /* wlc_attach_cb_init */
};

static volatile unsigned short *chip_words(u32 address)
{
    return (volatile unsigned short *)(CHIP_IMAGE+(address-CHIP_RAM));
}

static int chip_is_stock(void)
{
    for (u32 i=0;i<sizeof(chip_stock_code)/sizeof(*chip_stock_code);++i) {
        const volatile unsigned char *p=(const volatile unsigned char *)chip_words(chip_stock_code[i].address);
        u32 h=2166136261u;
        for (u32 n=chip_stock_code[i].bytes;n;--n) h=(h^*p++)*16777619u;
        if (h!=chip_stock_code[i].fnv) return 0;
    }
    return 1;
}

static int chip_write(const unsigned short *words)
{
    int same=1;
    for (u32 i=0;i<CHIP_PATCHES;++i)
        for (u32 j=0;j<chip_patches[i].count;++j)
            chip_words(chip_patches[i].address)[j]=words[chip_patches[i].first+j];
    for (u32 i=0;i<CHIP_PATCHES;++i)
        for (u32 j=0;j<chip_patches[i].count;++j)
            same&=chip_words(chip_patches[i].address)[j]==words[chip_patches[i].first+j];
    return same;
}

static int chip_restore(void) { return chip_write(chip_saved) && chip_is_stock(); }

static u32 chip_patch(void)
{
    if (!chip_is_stock()) return AIRDROP_IMAGE_REFUSED;
    for (u32 i=0;i<CHIP_PATCHES;++i)
        for (u32 j=0;j<chip_patches[i].count;++j)
            chip_saved[chip_patches[i].first+j]=chip_words(chip_patches[i].address)[j];
    if (chip_write(chip_code)) return AIRDROP_IMAGE_PATCHED;
    return chip_restore() ? AIRDROP_IMAGE_REFUSED : AIRDROP_IMAGE_LOST;
}
#endif
