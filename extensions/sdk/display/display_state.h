/* SPDX-License-Identifier: MIT */
#ifndef Z72_DISPLAY_STATE_H
#define Z72_DISPLAY_STATE_H
#include "z72.h"

#define Z72_DISPLAY_WORD(a) (*(volatile z72_u32 *)(a))
#define Z72_DISPLAY_BYTE(a) (*(volatile unsigned char *)(a))
#define Z72_ACTIVE_OUTPUT_BITS 0xb181d3a4u
enum { Z72_LCD_OUTPUT=1, Z72_EVF_OUTPUT=4 };

static inline z72_u32 z72_active_live_output(void)
{
    z72_u32 scene=Z72_DISPLAY_BYTE(0xb181da91u);
    z72_u32 outputs=Z72_DISPLAY_WORD(Z72_ACTIVE_OUTPUT_BITS)&7u;
    if (scene==0u && (outputs&Z72_LCD_OUTPUT)) return Z72_LCD_OUTPUT;
    /* The live GUI selects scene 2 for the EVF. Require that
     * scene to be active and leave secondary output routing to firmware. */
    if (scene==2u && outputs==Z72_EVF_OUTPUT &&
        ((z72_u32 (*)(void))0x10631947u)()==Z72_EVF_OUTPUT) return Z72_EVF_OUTPUT;
    return 0;
}

static inline z72_u32 z72_active_photo_output(void)
{
    return Z72_DISPLAY_WORD(0xb25519b8u) ? 0u : z72_active_live_output();
}

static inline z72_u32 z72_display_work_pending(void)
{
    /* The stock abort callback polls queued display events and the requested
     * output without consuming those events. Check before its render waits. */
    if (((z72_u32 (*)(void))0x106355a1u)()) return 1;
    /* Match the busy conditions in the native render wait. This optional
     * pass can yield to the next GUI update instead of entering that wait. */
    return Z72_DISPLAY_WORD(0xb181d3b0) &&
           (Z72_DISPLAY_WORD(0xb181d3b4) || ((z72_u32 (*)(void))0x1062e289u)());
}

#endif
