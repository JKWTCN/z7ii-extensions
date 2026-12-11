/* SPDX-License-Identifier: MIT
 * Independent Z 7II port of tylermcm's original-Z7 lv_boost.h shoulder
 * transform. No Z7 firmware addresses or worker relocation are reused. */
#include "starlight.h"
#include "color_publisher.h"
typedef z72_u32 u32;
#define WORD(a) (*(volatile u32 *)(a))
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))
static _Alignas(64) u32 copy_root[53],copy_pointers[6];
static _Alignas(64) unsigned short copy_rgb[3][66];
static u32 pending,active,refused;

static int ram(u32 p,u32 bytes)
{
    return !(p&3u) && p>=0xb0000000u && p<0xc0000000u && bytes<=0xc0000000u-p;
}
/* +2 EV at the dark end, rolling off to 4095. Original MIT Z7 curve. */
static const unsigned short curve[65]={
    0,245,468,673,862,1037,1199,1349,1489,1620,1743,1858,1966,2068,2164,2254,
    2340,2422,2499,2572,2642,2709,2772,2833,2891,2946,2999,3050,3099,3146,3191,3235,
    3276,3317,3355,3393,3429,3464,3497,3530,3561,3592,3621,3650,3677,3704,3730,3756,
    3780,3804,3827,3850,3872,3893,3914,3934,3954,3973,3992,4010,4028,4046,4062,4079,4095
};
static unsigned short boost(u32 value)
{
    u32 i=value>>6,f=value&63u;
    return i>=64 ? curve[64] : curve[i]+(((curve[i+1]-curve[i])*f+32u)>>6);
}

const u32 *starlight_filter(u32 handle,const u32 *root)
{
    /* C 1.70 handles/layout: flexible_color/render.c and flexible_style_tables.h.
     * Only the live target, never the captured-photo target or split129 tables. */
    if (!__atomic_load_n(&active,__ATOMIC_ACQUIRE) || !starlight_enabled() || !z72_color_photo_mode() ||
        handle!=WORD(0xb18095c8u) || handle==WORD(0xb18095ccu) || !ram(handle,8) ||
        *(const volatile unsigned char *)(handle+4) || !ram((u32)root,sizeof(copy_root))) return root;
    u32 matrix=root[21],table=root[25];
    if (!ram(matrix,176) || !ram(table,sizeof(copy_pointers))) return root;
    u32 bank=*(const volatile unsigned char *)(matrix+0x3a);
    if (bank>1) return root;
    const u32 *pointers=(const u32 *)table;
    for (u32 k=0;k<3;++k) {
        if (pointers[2*k+!bank] || !ram(pointers[2*k+bank],sizeof(copy_rgb[k]))) return root;
        const unsigned short *nodes=(const void *)pointers[2*k+bank];
        for (u32 j=0;j<65;++j) if (nodes[j]>4095u) return root;
    }
    for (u32 i=0;i<53;++i) copy_root[i]=root[i];
    for (u32 i=0;i<6;++i) copy_pointers[i]=pointers[i];
    for (u32 k=0;k<3;++k) {
        const unsigned short *nodes=(const void *)pointers[2*k+bank];
        for (u32 j=0;j<66;++j) copy_rgb[k][j]=j<65 ? boost(nodes[j]) : nodes[j];
        copy_pointers[2*k+bank]=(u32)copy_rgb[k];
    }
    copy_root[25]=(u32)copy_pointers;
    /* The synchronous native publisher owns consumption and cache maintenance,
     * exactly as for Flexible Color's private transaction tables. */
    return starlight_enabled() && z72_color_photo_mode() && handle==WORD(0xb18095c8u) ? copy_root : root;
}

void starlight_request_refresh(void) { __atomic_store_n(&pending,1,__ATOMIC_RELEASE); }
void starlight_install(void)
{
    z72_color_publisher_filter(starlight_filter);
    starlight_request_refresh();
}
void starlight_update(void)
{
    if (refused || !z72_color_photo_ready()) return;
    if (!__atomic_load_n(&active,__ATOMIC_ACQUIRE)) {
        enum z72_inline_result result=z72_color_publisher_install();
        if (result==Z72_INLINE_MISMATCH) refused=1;
        if (result!=Z72_INLINE_READY) return;
        __atomic_store_n(&active,1,__ATOMIC_RELEASE);
    }
    if (!__atomic_load_n(&pending,__ATOMIC_ACQUIRE)) return;
    /* Re-notify existing Picture Control values, as cloud_restore_selection
     * does. No property, exposure, AF or capture routing value is changed. */
    u32 event=CALL(0x101010dfu,u32,u32)(1);
    if (!event) return;
    __atomic_store_n(&pending,0,__ATOMIC_RELEASE);
    CALL(0x10101001u,void,u32,u32,u32)(event,0x1677u,WORD(0xb2551958u));
    CALL(0x10101001u,void,u32,u32,u32)(event,0x1684u,CALL(0x1061d413u,u32,u32)(0x1684u));
    CALL(0x10100ee1u,u32,u32)(event);
}
