/* SPDX-License-Identifier: MIT */

enum {
    OG_I_APP_SIZE=0x3301u, OG_I_VIEW=0xb1824270u,
    OG_I_LCD_PAGE=0xb2bc6e3cu, OG_I_EVF_PAGE=0xb2bc7454u,
    OG_I_LCD_ENTRIES=0x116ca5f0u, OG_I_EVF_ENTRIES=0x116ca6c8u,
    OG_I_PAGE_ROWS=27u, OG_I_TAIL_TILE=8u,
    OG_I_NAV=0xb203250cu, OG_I_FRAME_ROW=1u, OG_I_FRAME_COLUMNS=4u, OG_I_QUALITY_COLUMNS=2u,
    OG_I_TAIL_FIRST=OG_SIZE_ROWS-OG_SIZE_ROWS%OG_I_FRAME_COLUMNS
};

static u32 og_i_focus_gate;

static int og_i_fx_standby(void)
{
    return !BYTE(RAW_MOVIE_PHASE) && !BYTE(RAW_ENCODER_PHASE) && og_fx_selected() &&
        CALL(0x104e6403u,u32,void)()<0xfu;
}

static int og_i_size_focused(void)
{
    return !BYTE(OG_I_APP) && og_i_fx_standby() &&
        CALL(0x106020edu,u32,void)()==OG_I_SIZE_SCENE;
}

static u32 og_i_setting_signature(void)
{
    return 2u*og_size_preset()+!!CALL(0x1063c7d5u,u32,u32)(0xc04u);
}

static int og_i_arm(void)
{
    if (og_mode_selected()) return 1;
    if (load(&state)!=IDLE || !og_i_fx_standby()) return 0;
    store(&og_i_requested,1u);
    if (arm_expand()) return 1;
    store(&og_i_requested,0u);
    return 0;
}

static int og_i_page_open(void)
{
    return HALF(OG_I_APP)==OG_I_APP_SIZE && BYTE(OG_I_MODEL)==OG_I_SIZE_SCENE &&
        (WORD(OG_I_VIEW+0x70u)==OG_I_LCD_PAGE || WORD(OG_I_VIEW+0x74u)==OG_I_EVF_PAGE);
}

static u32 og_i_page_tile(u32 page)
{
    const u32 entries=WORD(page+4u);
    const u32 tile=WORD(entries+8u*OG_I_TAIL_TILE);
    return WORD(WORD(tile+4u));
}

static void og_i_page_highlight(u32 focused)
{
    og_i_focus_gate=focused;
    const u32 active_row=focused || CALL(0x10658837u,u32,void)()==OG_I_FRAME_ROW;
    const u32 previous_display=WORD(OG_I_VIEW+4u);
    for (u32 display=0;display<2;++display) {
        if (!WORD(OG_I_VIEW+0x70u+4u*display)) continue;
        CALL(0x1060d03fu,void,u32)(display);
        const u32 page=WORD(OG_I_VIEW+0x6cu);
        if (page!=OG_I_LCD_PAGE && page!=OG_I_EVF_PAGE) continue;
        const u32 id=og_i_page_tile(page);
        const u32 list=CALL(0x1060d027u,u32,void)();
        if (!id || !list) continue;
        const u32 widget=CALL(0x10635cefu,u32,u32,u32)(id,list);
        if (!widget) continue;
        /* The last page has only three stock presets. Use its fourth widget
         * without placing a tile over the arrow or extending stock tables. */
        const u32 color=CALL(0x1060d0dbu,u32,u32,u32,u32)(active_row,focused,0);
        const u32 border=CALL(0x1060d085u,u32,u32,u32,u32)(active_row,focused,0);
        CALL(0x106361c9u,void,u32,u32,u32)(widget,OG_ICON_FOREGROUND,0);
        CALL(0x10636193u,void,u32,u32)(widget,0);
        CALL(0x106361a5u,void,u32,u32)(widget,1);
        CALL(0x106361b7u,void,u32,u32)(widget,1);
        CALL(0x106361f5u,void,u32,u32,u32)(widget,WORD(widget+0x34u),color);
        CALL(0x10636207u,void,u32,u32,u32)(widget,WORD(widget+0x3cu),border);
        WORD(widget+0xb0u)=border;
        CALL(0x1063618bu,void,u32,u32)(widget,1);
        CALL(0x10635cf7u,void,u32,u32)(list,0x106355dbu);
    }
    CALL(0x1060d03fu,void,u32)(previous_display);
}

static int og_i_page_tail(void)
{
    if (!og_i_page_open() || !og_i_fx_standby()) return 0;
    const u32 index=CALL(0x106028fdu,u32,void)();
    return index>=OG_I_TAIL_FIRST && index<OG_SIZE_ROWS;
}

static void og_i_page_refresh(void)
{
    if (og_i_page_tail()) og_i_page_highlight(og_i_focus_gate);
    else og_i_focus_gate=0;
}

static u32 og_i_event(u32 event)
{
    const int page=og_i_page_open();
    const u32 result=og_i_event_next(event);
    if (page || event==2u) og_i_page_refresh();
    return result;
}

static u32 og_i_page_confirm(void)
{
    if (CALL(0x10601ecfu,u32,u32)(OG_SIZE_FHD25) || !og_i_arm()) return 0;
    og_i_focus_gate=0;
    /* Select the backing preset through the same cursor setters as native
     * navigation. Native OK commits the staged movie configuration. */
    const u32 column=OG_I_QUALITY_COLUMNS+OG_SIZE_FHD25%OG_I_FRAME_COLUMNS;
    WORD(OG_I_NAV+0xcu)=OG_I_FRAME_ROW;
    WORD(OG_I_NAV+4u)=column;
    CALL(0x10602625u,void,u32)(OG_SIZE_FHD25);
    CALL(0x1060263bu,void,u32)(column);
    return og_i_input_next(0x1bu);
}

static int og_i_page_touch(void)
{
    u32 route=0,widget=0;
    CALL(0x10623521u,void,u32 *,u32 *)(&route,&widget);
    if (!route || !widget || !WORD(widget)) return 0;
    const u32 lcd=WORD(OG_I_VIEW+0x70u),evf=WORD(OG_I_VIEW+0x74u);
    if ((lcd!=OG_I_LCD_PAGE || WORD(widget)!=og_i_page_tile(lcd)) &&
        (evf!=OG_I_EVF_PAGE || WORD(widget)!=og_i_page_tile(evf))) return 0;
    if (BYTE(route+8u)) og_i_page_highlight(1);
    else if (og_i_focus_gate) og_i_page_confirm();
    return 1;
}

#include "open_gate_i_wheel.h"

static u32 og_i_input(u32 key)
{
    const int dial=key>=0x41u && key<=0x44u;
    const int root=(dial || key==0x1bu || key==0x50u) && og_i_size_focused();
    const int page=og_i_page_open();
    const int size_dial=key==0x41u || key==0x42u;
    if (size_dial && (root || og_i_stock_wheel()) && og_i_wheel_input(key,root)) return 0;
    if (og_i_wheel_active()) {
        if (key==0x1bu) return og_i_wheel_confirm();
        if (dial) {
            og_i_wheel_step(key);
            return 0;
        }
        if (key==0x50u) return 0;
    }
    if (page && og_i_page_tail()) {
        if (key==0x50u && og_i_page_touch()) return 0;
        if (key==0x1bu && og_i_focus_gate) return og_i_page_confirm();
        const int right=key==3u || key==7u || key==9u || key==0x42u;
        if (!og_i_focus_gate && right && CALL(0x10658837u,u32,void)()==OG_I_FRAME_ROW &&
            CALL(0x106028fdu,u32,void)()==OG_SIZE_ROWS-1u) {
            og_i_page_highlight(1);
            return 0;
        }
        if (og_i_focus_gate && ((key>=2u && key<=9u) || dial)) {
            og_i_page_highlight(0);
            if (key==2u || key==6u || key==8u || key==0x41u) return 0;
        }
    }

    const u32 stage=load(&state);
    const int stock_page=HALF(OG_I_APP)==OG_I_APP_SIZE && BYTE(OG_I_MODEL)==OG_I_SIZE_SCENE;
    const int editing=stage>=PRIME && stage<=WIDE &&
        (((stock_page || og_i_stock_wheel()) &&
          ((key>=2u && key<=9u) || (key>=0x30u && key<=0x33u) ||
           dial || key==0x1bu || key==0x1fu || key==0x50u)) ||
         (root && (key==0x43u || key==0x44u)));
    u32 result;
    if (editing) {
        const u32 previous=og_i_setting_signature();
        const u32 requested=__atomic_exchange_n(&og_stock_requested,1u,__ATOMIC_ACQ_REL);
        result=og_i_input_next(key);
        if (!requested && load(&state)==stage && og_i_setting_signature()==previous)
            store(&og_stock_requested,0);
    } else {
        result=og_i_input_next(key);
    }
    og_i_page_refresh();
    return result;
}

static int og_i_prepare(void)
{
    if (WORD(OG_I_LCD_PAGE)!=0x1664u || WORD(OG_I_LCD_PAGE+4u)!=OG_I_LCD_ENTRIES ||
        WORD(OG_I_EVF_PAGE)!=0x1664u || WORD(OG_I_EVF_PAGE+4u)!=OG_I_EVF_ENTRIES ||
        WORD(OG_I_LCD_PAGE+8u)!=OG_I_PAGE_ROWS || WORD(OG_I_EVF_PAGE+8u)!=OG_I_PAGE_ROWS ||
        !og_i_wheel_ready()) return 0;
    return WORD(OG_I_LCD_ENTRIES+8u*OG_I_TAIL_TILE)==0xb184c498u &&
        WORD(OG_I_EVF_ENTRIES+8u*OG_I_TAIL_TILE)==0xb184c74cu;
}
