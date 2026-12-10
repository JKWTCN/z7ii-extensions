/* SPDX-License-Identifier: MIT */
#include "features.h"
#include "inline_call.h"

typedef z72_u32 u32;
#define WORD(a) (*(volatile u32 *)(a))
#define BYTE(a) (*(volatile unsigned char *)(a))
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))

enum {
    AF_C=2, AF_DRIVE=0xb23f7edcu, AF_DRIVE_MODE=AF_DRIVE+0x25,
    MOVIE_MODE=0xb25519b8u, CONTAF_OWNER=0xb1862dc4u,
    MEASURED_STATE=0xeaa8, AF_OVERLAY_MODE=0xb181a545u,
    BEEP_MODE=0x1263, BEEP_OFF=2, SILENT_PHOTOGRAPHY=0x057a,
    FRAME_ACTIVE=1, FRAME_FOCUSED=2, FOCUS_MAX_AGE_MS=150
};

static const struct z72_inline_site confirmation_site={
    .site=0x1022245eu,.original=0xfe55f7fdu,.continuation=0x6ba060b0u,.island=0x100fff20u
};
static const struct z72_inline_site overlay_site={
    .site=0x1057ff0eu,.original=0xfc16f7ffu,.continuation=0xf1386e60u,.island=0x100fff28u
};
static enum z72_inline_result overlay_hook,confirmation_hook;
static u32 confirmed_at,last_confirmed;

static int afc_active(void)
{
    return WORD(AF_DRIVE) && BYTE(AF_DRIVE_MODE)==AF_C && !WORD(MOVIE_MODE);
}

/* Keep zero available for the invalid timestamp, including across tick wrap. */
static u32 focus_tick(void) { return CALL(0x1062e59du,u32,void)()|1u; }

static int recently_confirmed(void)
{
    u32 stamp=__atomic_load_n(&confirmed_at,__ATOMIC_ACQUIRE);
    return stamp && focus_tick()-stamp<=FOCUS_MAX_AGE_MS;
}

static void play_focus_beep(void *unused)
{
    (void)unused;
    if (afc_active() && recently_confirmed() &&
        CALL(0x1034ffbfu,u32,u32)(BEEP_MODE)!=BEEP_OFF &&
        CALL(0x1063c7d5u,u32,u32)(SILENT_PHOTOGRAPHY)!=1)
        CALL(0x1037482du,u32,u32,void (*)(u32,const void *))(0,0);
}

static u32 confirm_focus(u32 work)
{
    /* CONTAF computes the independent confirmation here; states 1 and 3
     * produce result 2 in the later 0x10220028 focus report. */
    u32 confirmed=CALL(0x1022010du,u32,u32)(work);
    u32 owner=WORD(CONTAF_OWNER);
    if (!afc_active() || !owner || WORD(owner+0xc)!=AF_C) {
        last_confirmed=0;
        __atomic_store_n(&confirmed_at,0,__ATOMIC_RELEASE);
        return confirmed;
    }
    u32 state=WORD(work+MEASURED_STATE);
    if (!confirmed || (state!=1 && state!=3)) {
        __atomic_store_n(&confirmed_at,0,__ATOMIC_RELEASE);
        return confirmed;
    }

    u32 now=focus_tick();
    int acquired=!last_confirmed || now-last_confirmed>FOCUS_MAX_AGE_MS;
    last_confirmed=now;
    __atomic_store_n(&confirmed_at,now,__ATOMIC_RELEASE);
    if (acquired)
        CALL(0x10228d3bu,void,void (*)(void *),const void *,u32)(play_focus_beep,0,0);
    return confirmed;
}

static u32 focus_overlay(unsigned char *frame)
{
    u32 result=CALL(0x1057f73fu,u32,unsigned char *)(frame);
    if (BYTE(AF_OVERLAY_MODE)!=AF_C || !afc_active() || !recently_confirmed()) return result;

    /* Reuse the AF-S palette selector for the visible focus point or eye box.
     * Geometry, visibility and the native painter stay in the display task. */
    if (frame[0xb] && frame[0xa]<=FRAME_ACTIVE) frame[0xa]=FRAME_FOCUSED;
    if ((frame[4]==5 || frame[4]==6) && frame[0xd] && frame[0xc]<=FRAME_ACTIVE)
        frame[0xc]=FRAME_FOCUSED;
    return result;
}

static void install_feedback(void)
{
    if (overlay_hook==Z72_INLINE_BUSY)
        overlay_hook=z72_inline_call_install(&overlay_site,(u32)focus_overlay);
    if (overlay_hook==Z72_INLINE_READY && confirmation_hook==Z72_INLINE_BUSY)
        confirmation_hook=z72_inline_call_install(&confirmation_site,(u32)confirm_focus);
}

__attribute__((visibility("hidden"))) const struct z72_feature z72_afc_feedback={
    .update_live=install_feedback,
};
