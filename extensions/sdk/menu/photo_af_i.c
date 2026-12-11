/* SPDX-License-Identifier: MIT */
/* C 1.70 photo AF picker. Both entry points consume a snapshot of the
 * currently available registered areas; the camera filters its own rows. */
#include "photo_af.h"
#include "photo_af_i.h"
#include "i_menu_item_panel.h"
#include "i_menu_items.h"
#include "setup_switch.h"
#define WORD Z72_SWITCH_WORD
#define HALF(a) (*(volatile unsigned short *)(a))
#define CALL Z72_SWITCH_CALL
#include "wide_af_i_native.h"

#define AF_I_BYTE(address) (*(volatile unsigned char *)(address))

enum {
    AF_I_APP_STATE=0xb1821964u, AF_I_SETTING=0xb1824270u,
    AF_I_VALUES=0xb20327b4u, AF_I_CURSOR=0xb1824564u, AF_I_NAV=0xb203250cu,
    AF_I_AF_S_SCENE=0x47, AF_I_AF_C_SCENE=0x48,
    AF_I_STOCK=9, AF_I_NATIVE_STATUS_ROWS=12,
    AF_I_STOCK_SLOTS=16, AF_I_COLUMNS=5,
    AF_I_CHOICES=AF_I_STOCK+Z72_AF_MAX-Z72_AF_NATIVE,
    AF_I_ROW_PITCH=46, AF_I_TILE_HEIGHT=44, AF_I_ICON_HEIGHT=32, AF_I_TOP_SHIFT=44,
    AF_I_OK=0x1b, AF_I_TOUCH=0x50, AF_I_LAYOUT=0x1c,
    AF_I_MAIN_EVENTS=31, AF_I_SETTINGS_EVENTS=36
};

_Static_assert(AF_I_CHOICES<=4*AF_I_COLUMNS,"The photo AF grid has four visible rows");

static const struct {
    z72_u32 page,header,entries;
} af_i_stock[]={
    {0xb2bc6ce0u,0x1147,0x116c7948u},
    {0xb2bc6cecu,0x1148,0x116c7a48u},
    {0xb2bc72f8u,0x1147,0x116c79c8u},
    {0xb2bc7304u,0x1148,0x116c7ac8u}
};

struct af_i_page {
    z72_u32 header[3],entries[AF_I_CHOICES+2][2];
    z72_u32 title[5],title_spec[9],title_rects[2][2],title_rows[AF_I_CHOICES][5];
    z72_u32 tiles[AF_I_CHOICES][5],tile_specs[AF_I_CHOICES][9];
    z72_u32 icons[AF_I_CHOICES][5],rects[AF_I_CHOICES][4][2];
    z72_u32 outlines[AF_I_CHOICES][6];
};

static struct af_i_page af_i_pages[sizeof(af_i_stock)/sizeof(af_i_stock[0])];
static z72_u32 af_i_dispatch[3][2],af_i_root_keys[AF_I_MAIN_EVENTS][2];
static z72_u32 af_i_setting_keys[AF_I_SETTINGS_EVENTS][2];
#define AF_I_CODE_BYTES (WIDE_I_CODE_END-WIDE_I_CODE_START)
static _Alignas(64) unsigned char af_i_code[AF_I_CODE_BYTES+sizeof(wide_i_branches)];

static z72_u32 af_i_local(z72_u32 address)
{
    return (z72_u32)af_i_code+address-WIDE_I_CODE_START;
}

static void af_i_copy(void *destination,const void *source,z72_u32 bytes)
{
    ((void (*)(void *,const void *,z72_u32))0x10360facu)(destination,source,bytes);
}

static z72_u32 page_ids[Z72_AF_MAX-Z72_AF_NATIVE],page_count,page_scene;
static void af_i_build(z72_u32 variant,z72_u32 choices);

static z72_u32 selected_index(const z72_u32 *ids,z72_u32 stock,z72_u32 count,z72_u32 fallback)
{
    z72_u32 selected=z72_photo_af_selected_target();
    for (z72_u32 i=stock;i<count;++i)
        if (ids[i-stock]==selected) return i;
    return fallback;
}

static z72_u32 af_i_is_open(void)
{
    if (WORD(0xb25519b8u) ||
        (HALF(AF_I_APP_STATE)!=0x1601u && HALF(AF_I_APP_STATE)!=0x1701u) ||
        (unsigned short)HALF(AF_I_VALUES+2)!=page_count) return 0;
    z72_u32 page=WORD(AF_I_SETTING+0x70);
    for (z72_u32 i=0;i<sizeof(af_i_stock)/sizeof(af_i_stock[0]);++i)
        if (page==(z72_u32)af_i_pages[i].header) return 1;
    return 0;
}

static void af_i_extend(z72_u32 count)
{
    z72_u32 selected=selected_index(page_ids,AF_I_STOCK,count,WORD(AF_I_CURSOR+0xc));
    if (selected>=count) selected=0;
    for (z72_u32 i=AF_I_STOCK;i<count;++i) {
        z72_u32 address=AF_I_VALUES+i*8;
        WORD(address+4)=0;
        WORD(address+8)=i;
        if (i<AF_I_NATIVE_STATUS_ROWS) {
            WORD(AF_I_VALUES+0x194+i*8)=0;
            WORD(AF_I_VALUES+0x198+i*8)=0;
        }
    }
    HALF(AF_I_VALUES+2)=count;
    WORD(AF_I_CURSOR+0xc)=selected;
    WORD(AF_I_CURSOR+0x1c)=selected;
    if (count<=AF_I_NATIVE_STATUS_ROWS) WORD(AF_I_VALUES+0x1f8)=selected;
    else {
        /* 1060262a reads twelve native status pairs. Its two later reads
         * alias the scene-specific +1f4..+200 words. The expanded page uses
         * the cursor and navigation records below. Clear the aliased status. */
        WORD(AF_I_VALUES+0x1f4)=0;
        WORD(AF_I_VALUES+0x1f8)=0;
        WORD(AF_I_VALUES+0x1fc)=0;
        WORD(AF_I_VALUES+0x200)=0;
    }
    WORD(AF_I_NAV)=count;
    WORD(AF_I_NAV+4)=selected;
}

static void af_i_refresh(z72_u32 count)
{
    for (z72_u32 display=0;display<2;++display) {
        CALL(0x1060d03fu,void,z72_u32)(display);
        if (!WORD(AF_I_SETTING+0x6c)) continue;
        CALL(0x106101c1u,void,z72_u32,z72_u32,z72_u32,z72_u32)(0,1,count+1,1);
        CALL(0x1060dcbfu,void,void)();
    }
    CALL(0x1060d03fu,void,z72_u32)(0);
}

static z72_u32 af_i_render(z72_u32 count)
{
    /* Layout 0x1c uses the full body count and a separate footer. Layout
     * 0x10 fixes the body at 14 tiles and uses entry 15 for the footer. The
     * native display switch clears +6c when the secondary page is absent. */
    CALL(0x106230f7u,void,z72_u32)(0);
    CALL(0x106230fdu,void,z72_u32)(0);
    WORD(AF_I_SETTING+0x2c)=count;
    for (z72_u32 display=0;display<2;++display) {
        CALL(0x1060d03fu,void,z72_u32)(display);
        z72_u32 page=WORD(AF_I_SETTING+0x6c);
        if (!page) continue;
        const z72_u32 (*entries)[2]=(const z72_u32 (*)[2])WORD(page+4);
        WORD(AF_I_SETTING+0x24)=CALL(0x10604783u,z72_u32,void)();
        WORD(AF_I_SETTING+0x28)=CALL(0x10604963u,z72_u32,void)();
        CALL(0x106119fbu,void,z72_u32,z72_u32)(entries[count+1][0],entries[count+1][1]);
        CALL(0x106119fbu,void,z72_u32,z72_u32)(entries[0][0],entries[0][1]);
        CALL(0x1061006bu,void,z72_u32,z72_u32)(WORD(entries[0][0]),0);
        CALL(0x10612d09u,void,void)();
        CALL(0x106127cdu,void,void)();
        CALL(0x10612b8bu,void,void)();
    }
    af_i_refresh(count);
    return 1;
}

z72_u32 z72_photo_i_panel_first_display(void)
{
    z72_u32 display=CALL(0x10631947u,z72_u32,void)();
    return display==1 || (display==4 && CALL(0x10632495u,z72_u32,void)());
}

/* Stock 10613a3c scene initialization, with a private page in place of the stock one. */
z72_u32 z72_photo_i_panel_show(z72_u32 scene,z72_u32 page,z72_u32 count,z72_u32 lcd,z72_u32 evf,
    z72_u32 pool,z72_u32 parent)
{
    CALL(0x1060cfa5u,void,void)();
    AF_I_BYTE(AF_I_SETTING)=scene;
    WORD(AF_I_SETTING+0x30)=parent;
    WORD(AF_I_SETTING+0x6c)=page;
    WORD(AF_I_SETTING+0x70)=page;
    WORD(AF_I_SETTING+0x74)=0;
    WORD(AF_I_SETTING+0x78)=lcd;
    WORD(AF_I_SETTING+0x7c)=evf;
    WORD(AF_I_SETTING+0x80)=pool;
    return af_i_render(count);
}

static z72_u32 af_i_draw(z72_u32 scene,z72_u32 lcd,z72_u32 evf,z72_u32 pool,z72_u32 parent)
{
    z72_u32 count=HALF(AF_I_VALUES+2),result;
    if (z72_i_menu_item_panel_draw(scene,lcd,evf,pool,parent,&result)) return result;
    if (!lcd || !evf || !pool || WORD(0xb25519b8u) ||
        (scene!=AF_I_AF_S_SCENE && scene!=AF_I_AF_C_SCENE) || AF_I_BYTE(AF_I_VALUES)!=scene-0x24 ||
        (count!=AF_I_STOCK && (page_scene!=scene || page_count<=AF_I_STOCK || count!=page_count)) ||
        CALL(0x104e6403u,z72_u32,void)()>=0xf)
        return CALL(0x10613a3du,z72_u32,z72_u32,z72_u32,z72_u32,z72_u32,z72_u32)(
            scene,lcd,evf,pool,parent);

    /* Substitute the private descriptor before its first render, inside native open. */
    z72_u32 variant=(z72_photo_i_panel_first_display() ? 0u : 2u)+scene-AF_I_AF_S_SCENE;
    if (count==AF_I_STOCK) {
        page_scene=scene;
        page_count=AF_I_STOCK+z72_photo_af_available_targets(page_ids);
        if (page_count==AF_I_STOCK)
            return CALL(0x10613a3du,z72_u32,z72_u32,z72_u32,z72_u32,z72_u32,z72_u32)(
                scene,lcd,evf,pool,parent);
        af_i_extend(page_count);
    }
    struct af_i_page *view=&af_i_pages[variant];
    if (view->title_spec[2]!=page_count) af_i_build(variant,page_count);
    for (z72_u32 i=AF_I_STOCK;i<page_count;++i) {
        z72_u32 id=page_ids[i-AF_I_STOCK];
        view->title_rows[i][2]=z72_photo_af_name(id);
        view->icons[i][2]=z72_photo_af_icon(id);
    }
    return z72_photo_i_panel_show(scene,(z72_u32)view->header,page_count,lcd,evf,pool,parent);
}

static z72_u32 af_i_photo_af_tile(z72_u32 row)
{
    return !WORD(0xb25519b8u) && row<12 && AF_I_BYTE(AF_I_VALUES)==1 &&
        CALL(0x10602087u,z72_u32,z72_u32)(row)==0x15 &&
        CALL(0x106020edu,z72_u32,void)()==0x23;
}

#include "photo_af_i_wheel.h"

/* The generic branch of native root OK 105c2192, run through the private
 * copy so the panel's draw reaches af_i_draw: tile kind -> panel state. */
static z72_u32 af_i_open_through_copy(z72_u32 row)
{
    z72_u32 status[2],state=0;
    CALL(0x1060262bu,void,z72_u32 *,z72_u32)(status,row);
    if (status[1]) return CALL(0x105c2193u,z72_u32,void)();
    int alternate=CALL(0x1063c7d5u,z72_u32,z72_u32)(0x168c)==1;
    CALL(0x106ef29bu,z72_u32,z72_u32,z72_u32,z72_u32,z72_u32 *)(
        alternate ? WORD(0x105c265cu) : WORD(0x105c224cu),alternate ? 0x1d : 0x30,
        CALL(0x10602087u,z72_u32,z72_u32)(row),&state);
    CALL(0x10613c73u,void,void)();
    CALL(0x10606f1du,void,z72_u32)(CALL(0x106020edu,z72_u32,void)());
    CALL(af_i_local(0x105c1215u),void,z72_u32)(state&0xffu);
    return 0;
}

/* As native root OK does for Interval timer shooting: 10613c72 readies the
 * i menu to close, then the item switches to the menu app. */
static z72_u32 af_i_open_item_menu(z72_u32 row,const struct z72_i_menu_item *item)
{
    z72_u32 status[2];
    CALL(0x1060262bu,void,z72_u32 *,z72_u32)(status,row);
    if (status[1]) return CALL(0x105c2193u,z72_u32,void)();
    CALL(0x10613c73u,void,void)();
    item->open_menu();
    return 0;
}

static z72_u32 af_i_root_ok(void)
{
    z72_u32 row=CALL(0x10601e77u,z72_u32,void)(),status[2];
    const struct z72_i_menu_item *item=z72_i_menu_items_in_tile(row);
    if (item) {
        if (item->open_menu) return af_i_open_item_menu(row,item);
        z72_i_menu_item_panel_opening();
        return af_i_open_through_copy(row);
    }
    if (!af_i_photo_af_tile(row)) return CALL(0x105c2193u,z72_u32,void)();
    CALL(0x1060262bu,void,z72_u32 *,z72_u32)(status,row);
    if (status[1]) return CALL(0x105c2193u,z72_u32,void)();

    CALL(0x10613c73u,void,void)();
    CALL(0x10606f1du,void,z72_u32)(0x23);
    CALL(af_i_local(0x105c1215u),void,z72_u32)(0x16);
    return 0;
}

static z72_u32 af_i_confirm(void)
{
    if (af_i_is_open() && !CALL(0x1060e05fu,z72_u32,void)()) {
        z72_u32 selected=CALL(0x10601e77u,z72_u32,void)();
        if (selected>=AF_I_STOCK && selected<(unsigned short)HALF(AF_I_VALUES+2)) {
            if (!z72_photo_af_select(page_ids[selected-AF_I_STOCK])) return 0;
        } else if (selected<AF_I_STOCK && !z72_photo_af_leave_extensions()) {
            return 0;
        }
    } else if (z72_i_menu_item_panel_open() && !CALL(0x1060e05fu,z72_u32,void)()) {
        z72_i_menu_item_panel_choose(CALL(0x10601e77u,z72_u32,void)());
    }
    return CALL(0x105c2055u,z72_u32,void)();
}

static void af_i_cursor_set(z72_u32 index)
{
    CALL(0x1060263bu,void,z72_u32)(index);
    WORD(AF_I_NAV+4)=WORD(AF_I_CURSOR+0xc);
}

static z72_u32 af_i_direction(z72_u32 direction,z72_u32 native,int stick)
{
    if (!af_i_is_open() ||
        (stick && CALL(0x1063c7d5u,z72_u32,z72_u32)(0x1151)==3))
        return CALL(native,z72_u32,void)();
    direction=z72_photo_i_setting_direction(direction);
    if (direction>=2) {
        /* Both AF scenes use native navigation mode 4. Its horizontal path
         * handles the full count and edge wrapping. Direction is already mapped. */
        CALL(0x10657c57u,z72_u32,z72_u32)(direction);
        return 1;
    }

    /* Mode 4 rejects layout 0x1c for vertical movement. Keep the five-column
     * movement and partial-last-row behavior of the expanded picker. */
    z72_u32 index=WORD(AF_I_CURSOR+0xc);
    z72_u32 last_row=(page_count-1)/AF_I_COLUMNS*AF_I_COLUMNS;
    if (direction==1) {
        index=index>=last_row ? index-last_row : index+AF_I_COLUMNS;
    } else if (index<AF_I_COLUMNS) {
        index+=last_row;
    } else {
        index-=AF_I_COLUMNS;
    }
    af_i_cursor_set(index<page_count ? index : page_count-1);
    return 1;
}

static z72_u32 af_i_up(void) { return af_i_direction(0,0x105c20f5u,0); }
static z72_u32 af_i_down(void) { return af_i_direction(1,0x105c2115u,0); }
static z72_u32 af_i_right(void) { return af_i_direction(2,0x105c20d7u,0); }
static z72_u32 af_i_left(void) { return af_i_direction(3,0x105c202fu,0); }
static z72_u32 af_i_stick_up(void) { return af_i_direction(0,0x105c24a9u,1); }
static z72_u32 af_i_stick_down(void) { return af_i_direction(1,0x105c24c5u,1); }
static z72_u32 af_i_stick_right(void) { return af_i_direction(2,0x105c24fdu,1); }
static z72_u32 af_i_stick_left(void) { return af_i_direction(3,0x105c24e1u,1); }

/* A tap on tiles first to count-1 of a private page: the press moves the
 * cursor and a release on the same tile confirms. */
static int af_i_tap(z72_u32 first,z72_u32 count,z72_u32 *result)
{
    z72_u32 page=WORD(AF_I_SETTING+0x6c),touch,widget;
    if (!page) return 0;
    CALL(0x10623521u,void,z72_u32 *,z72_u32 *)(&touch,&widget);
    if (!widget || AF_I_BYTE(touch+9)!=1 || CALL(0x10623147u,z72_u32,void)()) return 0;
    const z72_u32 (*entries)[2]=(const z72_u32 (*)[2])WORD(page+4);
    for (z72_u32 i=first;i<count;++i) {
        /* Match the hit-tested widget to the same descriptor as
         * the renderer. Title, footer and other gestures stay native. */
        if (WORD(WORD(entries[i+1][0]+4))!=WORD(widget)) continue;
        if (AF_I_BYTE(touch+8)) {
            struct z72_i_menu_item_panel_guard guard;
            WORD(AF_I_APP_STATE+0x30)=widget;
            z72_i_menu_item_panel_guard_begin(&guard,1);
            af_i_cursor_set(i);
            z72_i_menu_item_panel_guard_end(&guard);
            *result=1;
            return 1;
        }
        z72_u32 pressed=WORD(AF_I_APP_STATE+0x30);
        WORD(AF_I_APP_STATE+0x30)=0;
        /* Confirm a tap on the same tile even if it moved the cursor.
         * The native handler compares against the previous tile. */
        *result=pressed==widget && WORD(AF_I_CURSOR+0xc)==i &&
            CALL(0x106375b7u,z72_u32,z72_u32,z72_u32)(widget,touch+0x12) ? af_i_confirm() : 0;
        return 1;
    }
    return 0;
}

static z72_u32 af_i_settings_touch(void)
{
    z72_u32 result;
    if (af_i_is_open() && af_i_tap(AF_I_STOCK,page_count,&result)) return result;
    if (z72_i_menu_item_panel_open() && af_i_tap(0,z72_i_menu_item_panel_count(),&result)) return result;
    return CALL(af_i_local(0x105c254du),z72_u32,void)();
}

/* Setting-state keys whose native handlers move the panel cursor:
 * multi-selector, sub-selector and command dials. */
static int af_i_moves_cursor(z72_u32 key)
{
    return (key>=2 && key<=9) || (key>=0x30 && key<=0x33) ||
        (key>=AF_I_WHEEL_FIRST_KEY && key<=AF_I_WHEEL_LAST_KEY);
}

/* Item panels open and run through the private copy: OK on an item's tile,
 * any root tap (it may land on an item's tile) and keys on an item panel. */
static int af_i_item_input(z72_u32 key)
{
    if (!z72_i_menu_items_registered()) return 0;
    if (z72_i_menu_item_panel_open()) return 1;
    if (AF_I_BYTE(AF_I_APP_STATE)) return 0;
    return key==AF_I_TOUCH || (key==AF_I_OK && z72_i_menu_items_in_tile(CALL(0x10601e77u,z72_u32,void)()));
}

static z72_u32 af_i_input(z72_u32 key)
{
    z72_u32 controller=(z72_u32)Z72_I_NATIVE_INPUT;
    z72_u32 was_open=af_i_is_open();
    if (was_open || ((key==AF_I_OK || key==AF_I_TOUCH) && !AF_I_BYTE(AF_I_APP_STATE) &&
        af_i_photo_af_tile(CALL(0x10601e77u,z72_u32,void)()) && z72_photo_af_available_targets(0)))
        controller=af_i_local((z72_u32)Z72_I_NATIVE_INPUT);
    if (key>=AF_I_WHEEL_FIRST_KEY && key<=AF_I_WHEEL_LAST_KEY &&
        (af_i_wheel_active() || af_i_wheel_available()))
        controller=af_i_local((z72_u32)Z72_I_NATIVE_INPUT);
    if (af_i_item_input(key)) controller=af_i_local((z72_u32)Z72_I_NATIVE_INPUT);
    struct z72_i_menu_item_panel_guard guard;
    z72_i_menu_item_panel_guard_begin(&guard,af_i_moves_cursor(key));
    int item_panel_was_open=z72_i_menu_item_panel_open();
    z72_u32 result=CALL(controller,z72_u32,z72_u32)(key);
    z72_i_menu_item_panel_guard_end(&guard);
    if (was_open && af_i_is_open()) af_i_refresh(page_count);
    if (item_panel_was_open && z72_i_menu_item_panel_open()) af_i_refresh(z72_i_menu_item_panel_count());
    return result;
}

static z72_u32 af_i_event(z72_u32 event)
{
    if (event!=2 || (!af_i_is_open() && !z72_i_menu_item_panel_open())) {
        struct z72_i_menu_item_panel_guard guard;
        z72_i_menu_item_panel_guard_begin(&guard,0);
        z72_u32 result=Z72_I_NATIVE_EVENT(event);
        z72_i_menu_item_panel_guard_end(&guard);
        if (af_i_is_open()) af_i_refresh(page_count);
        else if (z72_i_menu_item_panel_open()) af_i_refresh(z72_i_menu_item_panel_count());
        return result;
    }
    /* Match the native event 2 admission before using its private rebuild. */
    if (!CALL(0x1061dd6du,z72_u32,z72_u32)(0x2c) &&
        (CALL(0x10631501u,z72_u32,void)()!=4 || !CALL(0x1069577du,z72_u32,void)())) {
        struct z72_i_menu_item_panel_guard guard;
        z72_i_menu_item_panel_guard_begin(&guard,0);
        CALL(af_i_local(0x105c1d87u),void,void)();
        z72_i_menu_item_panel_guard_end(&guard);
    }
    return 0;
}

static void af_i_build(z72_u32 variant,z72_u32 choices)
{
    const z72_u32 (*entries)[2]=(const z72_u32 (*)[2])af_i_stock[variant].entries;
    struct af_i_page *out=&af_i_pages[variant];
    out->header[0]=(af_i_stock[variant].header&255u)|(AF_I_LAYOUT<<8);
    out->header[1]=(z72_u32)out->entries;
    out->header[2]=choices+2;
    out->entries[0][1]=entries[0][1];
    af_i_copy(out->entries[choices+1],entries[AF_I_STOCK_SLOTS-1],sizeof(out->entries[0]));
    af_i_copy(out->title,(const void *)entries[0][0],sizeof(out->title));
    af_i_copy(out->title_spec,(const void *)out->title[0],sizeof(out->title_spec));
    af_i_copy(out->title_rows,(const void *)out->title_spec[1],AF_I_STOCK*sizeof(out->title_rows[0]));
    out->title[0]=(z72_u32)out->title_spec;
    out->title_spec[1]=(z72_u32)out->title_rows;
    out->title_spec[2]=choices;
    for (z72_u32 display=0;display<2;++display) {
        const z72_u32 *rect=(const z72_u32 *)out->title_spec[3+display*2];
        for (z72_u32 corner=0;corner<2;++corner)
            out->title_rects[display][corner]=rect[corner]-(AF_I_TOP_SHIFT<<16);
        out->title_spec[3+display*2]=(z72_u32)out->title_rects[display];
        out->title_spec[4+display*2]=(z72_u32)out->title_rects[display];
    }
    out->entries[0][0]=(z72_u32)out->title;

    const z72_u32 *first_tile=(const z72_u32 *)entries[1][0];
    const z72_u32 *first_spec=(const z72_u32 *)first_tile[1];
    af_i_copy(out->icons,(const void *)first_spec[1],AF_I_STOCK*sizeof(out->icons[0]));
    for (z72_u32 i=0;i<choices;++i) {
        if (i>=AF_I_STOCK) {
            out->title_rows[i][0]=i;
            out->title_rows[i][1]=1;
            out->icons[i][0]=i;
            out->icons[i][1]=0;
        }
        z72_u32 source=i<AF_I_STOCK ? i : 3;
        af_i_copy(out->tiles[i],(const void *)entries[source+1][0],sizeof(out->tiles[i]));
        af_i_copy(out->tile_specs[i],(const void *)out->tiles[i][1],sizeof(out->tile_specs[i]));
        af_i_copy(out->outlines[i],(const void *)out->tiles[i][4],sizeof(out->outlines[i]));
        out->tiles[i][1]=(z72_u32)out->tile_specs[i];
        out->tiles[i][4]=(z72_u32)out->outlines[i];
        out->tile_specs[i][1]=(z72_u32)out->icons;
        out->tile_specs[i][2]=choices;
        /* Raise the title and grid together to fit four rows above the footer. */
        for (z72_u32 rect=0;rect<4;++rect) {
            const z72_u32 *stock=(const z72_u32 *)first_spec[3+rect];
            const z72_u32 *frame=(const z72_u32 *)first_spec[4+(rect&2u)];
            z72_u32 x=(i%AF_I_COLUMNS)*120, y=(i/AF_I_COLUMNS)*AF_I_ROW_PITCH;
            z72_u32 height=(rect&1u) ? AF_I_TILE_HEIGHT : AF_I_ICON_HEIGHT;
            z72_u32 top=(frame[0]>>16)-AF_I_TOP_SHIFT+y+(AF_I_TILE_HEIGHT-height)/2;
            out->rects[i][rect][0]=((stock[0]&0xffffu)+x)|(top<<16);
            out->rects[i][rect][1]=((stock[1]&0xffffu)+x)|((top+height)<<16);
            out->tile_specs[i][3+rect]=(z72_u32)out->rects[i][rect];
        }
        out->entries[i+1][0]=(z72_u32)out->tiles[i];
        out->entries[i+1][1]=1;
    }
}

static z72_u32 af_i_ready(void)
{
    if (WORD(0x116d2110u)!=0x116d1e08u || WORD(0x116d2114u)!=AF_I_MAIN_EVENTS ||
        WORD(0x116d2118u)!=0x116d1f00u || WORD(0x116d211cu)!=AF_I_SETTINGS_EVENTS ||
        WORD(0x116d2120u)!=0x116d2020u || WORD(0x116d2124u)!=AF_I_WHEEL_EVENTS ||
        WORD(0x116d13b8u)!=0x105c44b7u || WORD(0x116d1e4cu)!=0x105c2193u || WORD(0x116d1f8cu)!=0x105c2055u) return 0;
    z72_u32 hash=2166136261u;
    for (z72_u32 a=WIDE_I_CODE_START;a<WIDE_I_CODE_END;++a)
        hash=(hash^AF_I_BYTE(a))*16777619u;
    if (hash!=WIDE_I_CODE_HASH) return 0;
    for (z72_u32 i=0;i<sizeof(af_i_stock)/sizeof(af_i_stock[0]);++i) {
        z72_u32 page=af_i_stock[i].page;
        if (WORD(page)!=af_i_stock[i].header || WORD(page+4)!=af_i_stock[i].entries ||
            WORD(page+8)!=AF_I_STOCK_SLOTS) return 0;
    }
    return 1;
}

int z72_photo_af_i_prepare(void)
{
    if (!af_i_ready()) return 0;
    static z72_u32 wheel_keys[AF_I_WHEEL_EVENTS][2];
    static z72_u32 (*const dial[4])(void)={
        af_i_wheel_41,af_i_wheel_42,af_i_wheel_43,af_i_wheel_44
    };
    af_i_copy(af_i_dispatch,(const void *)0x116d2110u,sizeof(af_i_dispatch));
    af_i_copy(af_i_root_keys,(const void *)af_i_dispatch[0][0],sizeof(af_i_root_keys));
    af_i_copy(af_i_setting_keys,(const void *)af_i_dispatch[1][0],sizeof(af_i_setting_keys));
    af_i_copy(wheel_keys,(const void *)af_i_dispatch[2][0],sizeof(wheel_keys));
    for (z72_u32 i=0;i<4;++i) {
        af_i_root_keys[10+i][1]=(z72_u32)dial[i];
        wheel_keys[10+i][1]=(z72_u32)dial[i];
    }
    af_i_dispatch[2][0]=(z72_u32)wheel_keys;
    af_i_root_keys[8][1]=(z72_u32)af_i_root_ok;
    af_i_setting_keys[1][1]=(z72_u32)af_i_right;
    af_i_setting_keys[2][1]=(z72_u32)af_i_left;
    af_i_setting_keys[3][1]=(z72_u32)af_i_up;
    af_i_setting_keys[4][1]=(z72_u32)af_i_down;
    af_i_setting_keys[5][1]=(z72_u32)af_i_right;
    af_i_setting_keys[6][1]=(z72_u32)af_i_left;
    af_i_setting_keys[7][1]=(z72_u32)af_i_right;
    af_i_setting_keys[8][1]=(z72_u32)af_i_left;
    af_i_setting_keys[13][1]=(z72_u32)af_i_stick_up;
    af_i_setting_keys[14][1]=(z72_u32)af_i_stick_down;
    af_i_setting_keys[15][1]=(z72_u32)af_i_stick_right;
    af_i_setting_keys[16][1]=(z72_u32)af_i_stick_left;
    af_i_setting_keys[17][1]=(z72_u32)af_i_confirm;
    af_i_setting_keys[25][1]=(z72_u32)af_i_settings_touch;
    af_i_dispatch[0][0]=(z72_u32)af_i_root_keys;
    af_i_dispatch[1][0]=(z72_u32)af_i_setting_keys;
    for (z72_u32 state=0;state<2;++state)
        for (z72_u32 i=0;i<af_i_dispatch[state][1];++i) {
            z72_u32 (*keys)[2]=(z72_u32 (*)[2])af_i_dispatch[state][0];
            if (keys[i][1]==0x105c254du) keys[i][1]=af_i_local(keys[i][1]);
        }
    af_i_copy(af_i_code,(const void *)WIDE_I_CODE_START,AF_I_CODE_BYTES);
    WORD(af_i_local(0x105c19d4u))=(z72_u32)af_i_dispatch;
    WORD(af_i_local(0x105c2668u))=(z72_u32)af_i_dispatch;
    for (z72_u32 i=0;i<sizeof(wide_i_branches)/sizeof(wide_i_branches[0]);++i) {
        z72_u32 site=af_i_local(wide_i_branches[i][0]);
        z72_u32 stub=(z72_u32)af_i_code+AF_I_CODE_BYTES+i*8;
        z72_u32 target=wide_i_branches[i][1];
        WORD(stub)=0xf000f8dfu;
        WORD(stub+4)=target==0x10613a3du ? (z72_u32)af_i_draw : target;
        z72_u32 delta=stub-site-4;
        z72_u32 j1=1u^(delta>>23&1u),j2=1u^(delta>>22&1u);
        z72_u32 link=HALF(site+2)&0x4000u;
        HALF(site)=(unsigned short)(0xf000u|(delta>>12&0x3ffu));
        HALF(site+2)=(unsigned short)(0x9000u|link|(j1<<13)|(j2<<11)|(delta>>1&0x7ffu));
    }
    for (z72_u32 p=(z72_u32)af_i_code;p<(z72_u32)af_i_code+sizeof(af_i_code);p+=32)
        __asm__ volatile("mcr p15,0,%0,c7,c11,1" :: "r"(p) : "memory");
    z72_u32 zero=0;
    __asm__ volatile("dsb sy\n mcr p15,0,%0,c7,c1,0\n dsb sy\n isb sy" :: "r"(zero) : "memory");
    return 1;
}


const struct z72_i_menu_client z72_photo_af_i={af_i_input,af_i_event};
