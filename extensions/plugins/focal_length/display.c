/* SPDX-License-Identifier: MIT */
#include "focal.h"
#include "display_state.h"

typedef z72_u32 u32;
#define WORD Z72_DISPLAY_WORD
#define BYTE Z72_DISPLAY_BYTE
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))
#define DISPLAY_SNAPSHOT 0xb202be70u
#define FOCAL_DESCRIPTOR 0xb18213d4u
#define FOCAL_CONTROL 0xb18213a4u
#define FOCAL_WIDGET 60u

/* The native GUI owns the text object. Keep only the identity of a widget
 * we actually populated, so disabling the extension clears our last text. */
static u32 focal_value,focal_object,focal_output,focal_layout;
static u32 gui_depth,output_before,mode_before;

/* Some adapters report focal length only while the zoom ring is moving.
 * This sample belongs to the observed lens connection, not to a HUD widget. */
static u32 sampled_type,sampled_focal;

static u32 sample_lens(int enabled)
{
    if (!enabled) {
        sampled_type=sampled_focal=0;
        return 0;
    }
    u32 type=CALL(0x10634177u,u32,u32)(0x2014);
    if (type!=sampled_type) {
        sampled_type=type;
        sampled_focal=0;
    }
    if (type==1 || type==3) {
        u32 sample=CALL(0x10634177u,u32,u32)(0x2001);
        if (sample) sampled_focal=sample==0xffffffffu ? 0 : sample;
    }
    return sampled_focal;
}

int focal_ready(void)
{
    return WORD(0x1094aa24u+4*FOCAL_WIDGET)==FOCAL_DESCRIPTOR &&
        WORD(0x10949b30u+4*FOCAL_WIDGET)==0x1052819bu &&
        WORD(FOCAL_DESCRIPTOR+0x2c)==FOCAL_CONTROL && BYTE(FOCAL_DESCRIPTOR+0x28)==1;
}

/* Extend only the native focal-length text. The W/T bar and power-zoom
 * capability flags remain under the stock lens controller. Called on the GUI
 * task after the normal pass, so both paths use the same allocated object. */
__attribute__((noinline)) static void focal_update(u32 output_before)
{
    /* A power-zoom lens owns the native text, even when the page is hidden. */
    if (WORD(DISPLAY_SNAPSHOT+0x31c) && WORD(DISPLAY_SNAPSHOT+0x370)) {
        sampled_type=sampled_focal=0;
        focal_object=focal_value=0;
        return;
    }
    const u32 mode=WORD(0xb25519b8u);
    u32 value=sample_lens(mode<=1 && focal_enabled());
    if (!value && !focal_object) return;
    u32 object=WORD(FOCAL_CONTROL+0x24);
    if (object!=focal_object) focal_object=focal_value=0;
    if (object<0xb1800000u || object>0xc0000000u-0x44u || (object&3u)) {
        focal_value=0;
        return;
    }
    u32 output=z72_active_live_output();
    u32 state=BYTE(DISPLAY_SNAPSHOT+0x1a7);
    u32 menu=BYTE(0xb1824f0cu),playback=BYTE(0xb1828174u),op=BYTE(DISPLAY_SNAPSHOT);
    if (!output || output!=output_before || mode>1 || mode!=mode_before ||
        BYTE(0xb1821b18u) || WORD(0xb202f728u)!=0xb1821b1cu ||
        (op!=0 && op!=2 && op!=5) || BYTE(DISPLAY_SNAPSHOT+0x1a6) ||
        (mode==0 ? state!=0 : state>3) || WORD(0xb181dabcu) ||
        (menu>=1 && menu<=3) || (playback>=1 && playback<=3)) {
        focal_value=0;
        return;
    }
    if (z72_display_work_pending() || !CALL(0x1052336bu,u32,void)()) return;
    /* This native query returns 1 when the selected page/bank excludes the
     * widget. Its query is conditional on the record's dirty byte. */
    u32 dirty=BYTE(FOCAL_CONTROL);
    BYTE(FOCAL_CONTROL)=1;
    u32 excluded=CALL(0x10522db1u,u32,u32)(FOCAL_WIDGET);
    BYTE(FOCAL_CONTROL)=dirty;
    if (excluded) {
        focal_value=0;
        return;
    }
    /* Recording may change the native layout without changing the text object. */
    u32 layout=mode*4+state;
    if ((!value && !focal_object) ||
        (value && value==focal_value && object==focal_object && output==focal_output && layout==focal_layout &&
         BYTE(FOCAL_CONTROL+1) && !CALL(0x10551fefu,u32,void)())) return;

    BYTE(FOCAL_CONTROL)=1;
    BYTE(FOCAL_CONTROL+1)=!!value;
    /* Preserve the native force-hidden contexts and page/output masks. */
    if (CALL(0x1055503bu,u32,u32)(FOCAL_WIDGET)) {
        focal_value=0;
        return;
    }
    CALL(0x10555007u,void,u32)(FOCAL_WIDGET);
    CALL(0x10522ec9u,void,u32)(FOCAL_WIDGET);
    if (WORD(FOCAL_CONTROL+0x24)!=object) {
        focal_object=focal_value=0;
        return;
    }
    if (value && BYTE(FOCAL_CONTROL+1)) {
        /* Same formatter, dynamic text slot, object and styles as 1052819B.
         * Read the live property rather than changing the stock snapshot:
         * that snapshot's PZ field can retain an older focal length. */
        char text[16];
        u32 whole=value/10u,part=value%10u;
        if (part) CALL(0x103fa101u,u32,char *,const char *,u32,u32)(text,"%d.%dmm",whole,part);
        else CALL(0x103fa101u,u32,char *,const char *,u32)(text,"%dmm",whole);
        WORD(object+0x40)=0x2ed;
        CALL(0x10523373u,void,u32,u32)(FOCAL_WIDGET,0);
        CALL(0x10523b8du,void,u32,u32,u32,const char *,u32)(19,FOCAL_WIDGET,0,text,
            output==Z72_EVF_OUTPUT ? 0x2f8 : 1);
        focal_value=value;
        focal_object=object;
        focal_output=output;
        focal_layout=layout;
    } else {
        focal_object=focal_value=0;
    }
    if (CALL(0x1052273fu,u32,void)() && !z72_display_work_pending() &&
        z72_active_live_output()==output && WORD(0xb25519b8u)==mode)
        CALL(0x105218bbu,void,void)();
}

void focal_before_live(void)
{
    if (++gui_depth==1) {
        output_before=WORD(Z72_ACTIVE_OUTPUT_BITS)&7u;
        mode_before=WORD(0xb25519b8u);
    }
}

void focal_after_live(void)
{
    if (gui_depth==1) focal_update(output_before);
    --gui_depth;
}
