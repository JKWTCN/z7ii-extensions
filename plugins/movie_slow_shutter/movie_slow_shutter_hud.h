/* SPDX-License-Identifier: MIT */
/* C 1.70 live-view shutter widget. Apply the selected speed to its text only. */
enum {
    SHUTTER_WIDGET=10u, SHUTTER_PARTS=9u, SHUTTER_CONTROL=0xb181e2ccu, SHUTTER_DESCRIPTOR=0xb181e47cu,
    SHUTTER_DRAW=0x105240b3u, SHUTTER_TEXT_DRAW=0x10650bd1u,
    SHUTTER_DISPLAY_TV=0xb202be8cu, SHUTTER_TEXT_POOL=0xb20287b4u,
    SHUTTER_OSD_1=28u, SHUTTER_OSD_1_3=29u, SHUTTER_OSD_1_6=31u, SHUTTER_OSD_30=44u,
    SHUTTER_INLINE=5u, SHUTTER_WITH_SLASH=7u, SHUTTER_VALUE_PARTS=0x1fcu
};

static unsigned char shutter_hud_label[SHUTTER_PARTS];

static int shutter_hud_ready(void)
{
    return WORD(0x1094aa24u+4u*SHUTTER_WIDGET)==SHUTTER_DESCRIPTOR &&
        WORD(0x10949b30u+4u*SHUTTER_WIDGET)==SHUTTER_DRAW &&
        WORD(SHUTTER_DESCRIPTOR+0x2cu)==SHUTTER_CONTROL && BYTE(SHUTTER_DESCRIPTOR+0x28u)==SHUTTER_PARTS;
}

static int shutter_hud_busy(void)
{
    return powering_off() || CALL(0x106355a1u,u32,void)() || (WORD(0xb181d3b0u) &&
        (WORD(0xb181d3b4u) || CALL(0x1062e289u,u32,void)()));
}

static u32 shutter_object(u32 slot,u32 owner)
{
    const u32 part=WORD(SHUTTER_CONTROL+0x30u*slot+0x24u);
    return part>=0xb1800000u && part<0xb5efff00u && !(part&3u) &&
        WORD(part+0x48u)==owner && WORD(part+0x28u)==1u ? part : 0u;
}

static int shutter_hud_erase(u32 owner,u32 slots,int hide,u32 output)
{
    /* Let the native painter clear the old text with its current metrics.
     * Its stock fill style skips clearing. Use transparent direct RGBA for
     * this hidden pass. When changing layout, keep the obsolete parts hidden. */
    struct { u32 object,fill,color; } parts[SHUTTER_PARTS];
    u32 count=0;
    void (*visible)(u32,u32)=CALL(0x106361b7u,void,u32,u32);
    for (u32 slot=0;slot<SHUTTER_PARTS;++slot) {
        if (!(slots&(1u<<slot))) continue;
        const u32 object=shutter_object(slot,owner);
        if (!object) continue;
        parts[count].object=object;
        parts[count].fill=WORD(object+0x3cu);
        parts[count++].color=WORD(object+0x40u);
        visible(object,0u);
        WORD(object+0x3cu)=2u;
        WORD(object+0x40u)=0u;
    }
    int erased=CALL(0x1052273fu,u32,void)() &&
        !shutter_hud_busy() && (WORD(0xb181d3a4u)&7u)==output;
    for (u32 i=0;i<count;++i) erased&=!WORD(parts[i].object+0x44u);
    for (u32 i=0;i<count;++i) {
        const u32 object=parts[i].object;
        WORD(object+0x3cu)=parts[i].fill;
        WORD(object+0x40u)=parts[i].color;
        if (!hide || !erased) visible(object,1u);
    }

    /* The numeric bounds touch the surrounding shutter frame in some layouts. */
    for (u32 i=0;i<SHUTTER_PARTS;++i) {
        const u32 part=shutter_object(i,owner);
        if (part) WORD(part+0x44u)=1u;
    }
    return erased;
}

static u32 shutter_hud_text(u32 slot,u32 owner)
{
    const u32 object=shutter_object(slot,owner), text_id=BYTE(SHUTTER_CONTROL+0x30u*slot+0x2cu);
    if (!object || WORD(object+0x4cu)!=SHUTTER_TEXT_DRAW ||
        WORD(object+0x0cu)!=2u || WORD(object+8u)!=text_id) return 0u;
    const u32 text=WORD(SHUTTER_TEXT_POOL+12u*text_id+4u);
    return text>=0xb1800000u && text<0xb5effffcu ? text : 0u;
}

static int shutter_text_is(u32 text,const char *label)
{
    if (!text || !label) return 0;
    for (u32 i=0;i<4u;++i) {
        const unsigned char ch=label[i];
        if (BYTE(text+i)!=ch) return 0;
        if (!ch) return 1;
    }
    return 0;
}

static void shutter_hud_set(u32 slot,u32 label,int evf)
{
    const char *text=CALL(0x104aad83u,const char *,u32)(label);
    CALL(0x10523b8du,void,u32,u32,u32,const char *,u32)(3u,SHUTTER_WIDGET,slot,text,evf ? 0x2f8u : 1u);
    shutter_hud_label[slot]=label;
}

static void shutter_hud_present(u32 output)
{
    if (!shutter_hud_busy() && (WORD(0xb181d3a4u)&7u)==output &&
        CALL(0x1052273fu,u32,void)() && !shutter_hud_busy())
        CALL(0x105218bbu,void,void)();
}

void z72_slow_shutter_hud_update(void)
{
    if (powering_off()) return;
    const u32 display=WORD(SHUTTER_DISPLAY_TV);
    const int native_label=display>=SHUTTER_OSD_1 && display<=SHUTTER_OSD_30;
    const u32 tv=native_label &&
        __atomic_load_n(&range_rate,__ATOMIC_ACQUIRE) && manual_movie() ? slow_selection() : NO_SLOW_TV;
    if (tv==NO_SLOW_TV && !shutter_hud_label[SHUTTER_INLINE] && !shutter_hud_label[SHUTTER_WITH_SLASH]) return;
    const u32 label=tv==NO_SLOW_TV ? display : tv==TV_1 ? SHUTTER_OSD_1 :
        tv==TV_1_3 ? SHUTTER_OSD_1_3 : SHUTTER_OSD_1_6+(tv-TV_1_6)/8u;

    const u32 menu=BYTE(0xb1824f0cu), playback=BYTE(0xb1828174u);
    const u32 output=WORD(0xb181d3a4u)&7u, scene=BYTE(0xb181da91u);
    const int evf=output==4u && scene==2u;
    if (!(evf || (output==1u && !scene)) || BYTE(0xb1821b18u) ||
        WORD(0xb202f728u)!=0xb1821b1cu || WORD(0xb181dabcu) ||
        (menu>=1u && menu<=3u) || (playback>=1u && playback<=3u) ||
        BYTE(SHUTTER_CONTROL+0x31u)!=1u || shutter_hud_busy() ||
        !CALL(0x1052336bu,u32,void)()) return;

    /* 10528fce uses the second numeric object when the slash sprite is shown. */
    const u32 slot=BYTE(SHUTTER_CONTROL+0x91u)==1u ? SHUTTER_WITH_SLASH : SHUTTER_INLINE;
    const u32 owner=evf ? 0xb202cfb8u : 0xb202ce28u;
    const char *(*native_text)(u32)=CALL(0x104aad83u,const char *,u32);
    if (tv==TV_1 || shutter_hud_label[SHUTTER_INLINE]==SHUTTER_OSD_1) {
        const int seconds=shutter_text_is(shutter_hud_text(SHUTTER_INLINE,owner),native_text(SHUTTER_OSD_1));
        if (tv==TV_1) {
            /* The native seconds layout uses only the inline text, in both displays. */
            int has_fraction_parts=0;
            for (u32 i=2u;i<SHUTTER_PARTS;++i)
                if (i!=SHUTTER_INLINE && shutter_object(i,owner)) has_fraction_parts=1;
            if (seconds && !has_fraction_parts) return;
            const u32 object=WORD(SHUTTER_CONTROL+0x30u*SHUTTER_INLINE+0x24u);
            if (object<0xb1800000u || object>=0xb5efff00u || (object&3u) ||
                WORD(object+0x48u)!=owner ||
                !shutter_hud_erase(owner,SHUTTER_VALUE_PARTS,1,output)) return;
            shutter_hud_label[SHUTTER_WITH_SLASH]=0;
            shutter_hud_set(SHUTTER_INLINE,SHUTTER_OSD_1,evf);
            shutter_hud_present(output);
            return;
        }
        if (seconds && display!=SHUTTER_OSD_1) {
            if (!shutter_hud_erase(owner,1u<<SHUTTER_INLINE,1,output)) return;
            shutter_hud_label[SHUTTER_INLINE]=0;
            CALL(SHUTTER_DRAW,void,void)();
            if (tv!=NO_SLOW_TV && label!=display) shutter_hud_set(slot,label,evf);
            shutter_hud_present(output);
            return;
        }
        shutter_hud_label[SHUTTER_INLINE]=0;
    }

    const u32 previous=shutter_hud_label[slot], text=shutter_hud_text(slot,owner);
    if ((tv==NO_SLOW_TV && !previous) || !text || display==SHUTTER_OSD_1) return;
    const char *old=previous ? native_text(previous) : 0;
    const char *shown=native_label ? native_text(display) : 0;
    const int has_old=shutter_text_is(text,old), has_native=shutter_text_is(text,shown);
    if ((has_native && label==display) || (has_old && label==previous)) {
        if (has_native && label==display) shutter_hud_label[slot]=0;
        return;
    }
    if (!has_old && !has_native) {
        shutter_hud_label[slot]=0;
        return;
    }
    if (!shutter_hud_erase(owner,1u<<slot,0,output)) return;
    if (label!=display) {
        shutter_hud_set(slot,label,evf);
    } else {
        shutter_hud_label[slot]=0;
        CALL(SHUTTER_DRAW,void,void)();
    }

    shutter_hud_present(output);
}
