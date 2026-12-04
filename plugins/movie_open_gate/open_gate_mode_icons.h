/* SPDX-License-Identifier: MIT */

#include "open_gate_icon_assets.h"

enum {
    OG_MOVIE_PAGE=0xb2bb9d88u, OG_MOVIE_CALLBACKS=0x1096824cu,
    OG_SIZE_CALLBACKS=0x10968288u, OG_SIZE_STOCK_ID=0x196bu,
    OG_I_INPUT=0xb1821a1cu, OG_I_INPUT_NATIVE=0x105c1639u,
    OG_I_EVENT=0xb1821a20u, OG_I_EVENT_NATIVE=0x105c1eb1u,
    OG_I_APP=0xb1821964u, OG_I_MODEL=0xb20327b4u, OG_I_SIZE_SCENE=0x3fu,
    OG_I_FHD_HIGH=0xb1846fd4u, OG_I_FHD_NORMAL=0xb1846fe8u,
    OG_LIVE_CALLBACK=0xb1821b38u, OG_LIVE_NATIVE=0x104e6cb5u,
    OG_HUD=0xb181f3acu, OG_HUD_SIZE_CONTROL=0x18u,
    OG_ATLAS_POINTER=0xb18107acu, OG_ATLAS_LIMIT=0xb181079cu,
    OG_ICON_MENU=Z72_OG_ICON_BASE,
    OG_ICON_FOREGROUND, OG_ICON_OUTLINE, OG_ATLAS_COUNT
};

static u32 og_movie_callbacks[5],og_size_callbacks[5];
static u32 (*og_i_input_next)(u32),(*og_i_event_next)(u32);

static int og_fx_selected(void)
{
    return CALL(0x1063c7d5u,u32,u32)(0xc3du)==4u;
}

static int og_mode_selected(void)
{
    const u32 stage=load(&state);
    return stage>=PRIME && stage<=WIDE && (!load(&og_i_requested) || stage==WIDE) &&
        !load(&og_stock_requested) &&
        og_fx_selected() && og_size_preset()==OG_SIZE_FHD25;
}

static void og_size_page_init(const u32 *page)
{
    CALL(0x10592a49u,void,const u32 *)(page);
    const int selected=og_mode_selected();
    if (!selected) return;
    CALL(0x1063ac0du,void,const u32 *,u32,u32)(page,OG_SIZE_STOCK_ID,0);
    if (CALL(0x1063bf77u,u32,void)()!=1u)
        CALL(0x10638983u,void,const u32 *,u32)(page,OG_SIZE_ITEM);
    CALL(0x1063ac0du,void,const u32 *,u32,u32)(page,OG_SIZE_ITEM,1);
}

static void og_movie_value(const u32 *page)
{
    CALL(0x10595c61u,void,const u32 *)(page);
    if (!og_mode_selected() || !page[9]) return;
    const int row=CALL(0x10638957u,int,const u32 *,u32)(page,0x1967u);
    if (row<0) return;
    const u32 widget=CALL(0x1063466du,u32,u32,u32,u32)(page[9],(u32)row,0);
    CALL(0x106361cdu,void,u32,u32)(widget,OG_ICON_MENU);
}

static void og_i_icons(int selected)
{
    const u32 high=selected ? OG_ICON_FOREGROUND : 0xccbu;
    if (WORD(OG_I_FHD_HIGH)==high) return;
    WORD(OG_I_FHD_HIGH)=high;
    WORD(OG_I_FHD_NORMAL)=selected ? OG_ICON_FOREGROUND : 0xccdu;
}

#include "open_gate_i_picker.h"

static void og_hud_icon(int selected)
{
    if (!WORD(0xb25519b8u) || WORD(0xb202f728u)!=0xb1821b1cu) return;
    const u32 control=WORD(OG_HUD+0x2cu);
    const u32 outline=WORD(control+0x24u), foreground=WORD(control+0x54u);
    if (!outline || !foreground || !WORD(foreground+0x28u)) return;
    const u32 image=WORD(foreground+8u);
    if (selected && (image==0xccbu || image==0xccdu))
        CALL(0x105238fdu,void,u32,u32,u32,u32,u32)(OG_HUD_SIZE_CONTROL,1,0,OG_ICON_FOREGROUND,OG_ICON_OUTLINE);
    else if (!selected && image==OG_ICON_FOREGROUND)
        CALL(0x1052556bu,void,void)();
}

static u32 og_live_ui(u32 a,u32 b,u32 c,u32 d)
{
    const int selected=og_mode_selected();
    og_i_icons(selected);
    const u32 result=CALL(OG_LIVE_NATIVE,u32,u32,u32,u32,u32)(a,b,c,d);
    if (load(&state)==PRIME && !load(&deadline) && BYTE(MENU_RASTER)!=MENU_CLASS &&
        WORD(0xb202f728u)==0xb1821b1cu)
        store(&deadline,clock_us()+SWITCH_WINDOW_US);
    og_hud_icon(selected);
    return result;
}

static int og_icons_prepare(struct z72_icon_resource *atlas)
{
    if (WORD(OG_ATLAS_POINTER)!=(u32)atlas || WORD(OG_ATLAS_LIMIT)<OG_ATLAS_COUNT ||
        WORD(OG_SIZE_PAGE+0x10u)!=OG_SIZE_CALLBACKS || WORD(OG_SIZE_CALLBACKS)!=0x10592a49u ||
        WORD(OG_MOVIE_PAGE)!=0xfd0002u || WORD(OG_MOVIE_PAGE+0x10u)!=OG_MOVIE_CALLBACKS ||
        WORD(OG_MOVIE_CALLBACKS+16u)!=0x10595c61u || WORD(0x116cb6a0u)!=0xb1846ec8u ||
        WORD(OG_I_FHD_HIGH)!=0xccbu || WORD(OG_I_FHD_NORMAL)!=0xccdu ||
        !WORD(OG_I_INPUT) || !WORD(OG_I_EVENT) ||
        WORD(OG_LIVE_CALLBACK)!=OG_LIVE_NATIVE || WORD(0x1094aa24u+4*OG_HUD_SIZE_CONTROL)!=OG_HUD ||
        WORD(OG_HUD+0x2cu)!=0xb181f34cu) return 0;

    if (!og_i_prepare()) return 0;
    static const struct z72_icon_resource masks[]={
        {0x100,sizeof(og_icon_menu),{0,0},og_icon_menu},
        {0x100,sizeof(og_icon_foreground),{0,0},og_icon_foreground},
        {0x100,sizeof(og_icon_outline),{0,0},og_icon_outline}
    };
    void (*const copy)(void *,const void *,u32)=CALL(0x10360facu,void,void *,const void *,u32);
    copy(atlas+OG_ICON_MENU,masks,sizeof(masks));
    og_i_input_next=(u32 (*)(u32))WORD(OG_I_INPUT);
    og_i_event_next=(u32 (*)(u32))WORD(OG_I_EVENT);
    copy(og_movie_callbacks,(const void *)OG_MOVIE_CALLBACKS,sizeof(og_movie_callbacks));
    copy(og_size_callbacks,(const void *)OG_SIZE_CALLBACKS,sizeof(og_size_callbacks));
    og_movie_callbacks[4]=(u32)og_movie_value;
    og_size_callbacks[0]=(u32)og_size_page_init;
    return 1;
}

static void og_icons_install(void)
{
    WORD(OG_MOVIE_PAGE+0x10u)=(u32)og_movie_callbacks;
    WORD(OG_SIZE_PAGE+0x10u)=(u32)og_size_callbacks;
    WORD(OG_I_INPUT)=(u32)og_i_input;
    WORD(OG_I_EVENT)=(u32)og_i_event;
    WORD(OG_LIVE_CALLBACK)=(u32)og_live_ui;
}
