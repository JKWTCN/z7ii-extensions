/* SPDX-License-Identifier: MIT */
enum {
    PIXEL_CAL_HUD_SLOT=1198, PIXEL_CAL_HUD_ID=0x2f1bu,
    PIXEL_CAL_HUD_ROOT=0xb202ce28u, PIXEL_CAL_HUD_POOL=0xb202ce20u,
    PIXEL_CAL_HUD_RESULT_MS=3000
};
static z72_u32 pixel_cal_hud_text,pixel_cal_hud_finished_at,pixel_cal_hud_object;

static void pixel_cal_hud_finish(unsigned result)
{
    if (z72_photo_powering_off()) {
        PIXEL_STORE(pixel_cal_hud_text,0);
        return;
    }
    PIXEL_STORE(pixel_cal_hud_finished_at,pixel_tick());
    PIXEL_STORE(pixel_cal_hud_text,PIXEL_CAL_ARMED_TEXT+result-1u);
}

/* Called by the live GUI task. The calibration worker only publishes a
 * text ID; the native LCD container owns the widget and its font cache. */
__attribute__((noinline)) static void pixel_cal_hud_update(z72_u32 output_before)
{
    if (z72_photo_powering_off()) return;
    z72_u32 text=PIXEL_LOAD(pixel_cal_hud_text);
    if (text && text<PIXEL_HUD_PREPARE &&
        pixel_tick()-PIXEL_LOAD(pixel_cal_hud_finished_at)>=PIXEL_CAL_HUD_RESULT_MS) text=0;
    if (!text && !pixel_cal_hud_object) return;

    z72_u32 pool=WORD(PIXEL_CAL_HUD_POOL);
    if (!pixel_ram_range(pool,12) || (unsigned short)HALF(pool+4)<=PIXEL_CAL_HUD_SLOT) {
        pixel_cal_hud_object=0;
        return;
    }
    z72_u32 slots=WORD(pool+8);
    if (!pixel_ram_range(slots,4*(PIXEL_CAL_HUD_SLOT+1u))) {
        pixel_cal_hud_object=0;
        return;
    }
    z72_u32 object=WORD(slots+4*PIXEL_CAL_HUD_SLOT);
    if (object && (object!=pixel_cal_hud_object || !pixel_ram_range(object,0x140u) ||
                   WORD(object)!=PIXEL_CAL_HUD_ID || WORD(object+0x48)!=PIXEL_CAL_HUD_ROOT)) {
        pixel_cal_hud_object=0;
        return;
    }
    if (output_before!=Z72_LCD_OUTPUT || (WORD(Z72_ACTIVE_OUTPUT_BITS)&7u)!=Z72_LCD_OUTPUT) return;
    if (!pixel_hud_visible()) text=0;
    if (!object && !text) return;
    if (text) text=pixel_text_id(text);
    if (object && !WORD(object+0x44) && !!WORD(object+0x28)==!!text &&
        (!text || WORD(object+8)==text)) return;
    if (z72_display_work_pending() || !CALL(0x1052336bu,z72_u32,void)()) return;

    if (!object) {
        object=CALL(0x10634623u,z72_u32,z72_u32,z72_u32,z72_u32)(pool,0,PIXEL_CAL_HUD_SLOT);
        if (!object) return;
        pixel_cal_hud_object=object;
        WORD(object)=PIXEL_CAL_HUD_ID;
        HALF(object+4)=2;
        WORD(object+8)=text;
        WORD(object+0xc)=1; /* Read-only ID in the localized text table. */
        WORD(object+0x98)=WORD(object+0x10)=180u|(70u<<16);
        WORD(object+0x9c)=WORD(object+0x14)=540u|(104u<<16);
        WORD(object+0x18)=0; /* Centered native text. */
        WORD(object+0x28)=0;
        WORD(object+0x2c)=1;
        WORD(object+0x34)=0x1000;
        WORD(object+0x38)=1;
        /* Transparent RGBA makes the stock text painter clear its rectangle
         * before changing text or hiding. Background flag 0x1000 skips it. */
        WORD(object+0x3c)=2;
        WORD(object+0x40)=0;
        WORD(object+0x48)=PIXEL_CAL_HUD_ROOT;
        CALL(0x1065101bu,void,z72_u32)(object);
        CALL(0x1065109bu,z72_u32,z72_u32,z72_u32)(object,1);
        CALL(0x10635cebu,z72_u32,z72_u32,z72_u32)(PIXEL_CAL_HUD_ROOT,object);
    }
    if (text) CALL(0x106361c9u,z72_u32,z72_u32,z72_u32,z72_u32)(object,text,1);
    CALL(0x106361b7u,z72_u32,z72_u32,z72_u32)(object,text!=0);
    if (!z72_photo_powering_off() && CALL(0x1052273fu,z72_u32,void)() &&
        !z72_photo_powering_off() && !z72_display_work_pending() &&
        (WORD(Z72_ACTIVE_OUTPUT_BITS)&7u)==Z72_LCD_OUTPUT && pixel_hud_visible())
        CALL(0x105218bbu,void,void)();
}
