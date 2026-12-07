/* SPDX-License-Identifier: MIT */
/* Photo f2's specialized layout has fixed ROM coordinates. Keep the native
 * overview and use its scrolling setup list for extended assignment pages. */
#include "f2_menu.h"
#include "setup_switch.h"
#include "af_control_bindings.h"
#include "display_state.h"

typedef z72_u32 u32;
#define WORD Z72_SWITCH_WORD
#define HALF(a) (*(volatile unsigned short *)(a))
#define CALL Z72_SWITCH_CALL
enum { AF_MENU_BUTTONS=Z72_F2_BUTTONS, AF_MENU_ROWS=45+Z72_FEATURE_COUNT,
       AF_MENU_EVENTS=16, AF_MENU_NONE_EVENTS=15, AF_MENU_TOTAL_ROWS=151+AF_MENU_BUTTONS*Z72_FEATURE_COUNT,
       FIRST_ROW_ID=0x3400u, UNASSIGNED=0xd7u };
static const u32 af_menu_pages[]={0xb2bbb800,0xb2bbb8b0,0xb2bbb960,0xb2bbba10,0xb2bbba68};
static const u32 af_menu_headers[]={0xb1850b64,0xb1850bc4,0xb1850c24,0xb1850c84,0xb1850cb4};
static const u32 af_menu_callback_tables[]={0x10968e54,0x10968ea4,0x10968ef4,0x10968f44,0x10968f6c};
static const u32 af_menu_counts[]={45,45,11,24,26};
static const u32 af_menu_none[]={0x106c8a71,0x106c9605,0x106c966d,0x106c9835,0x106c9969};
static const u32 af_menu_root_rows[]={0,1,2,4,5};
static struct {
    u32 header[6],title[24],rows[AF_MENU_ROWS][7],maps[AF_MENU_ROWS],callbacks[5];
} af_menus[AF_MENU_BUTTONS];
static u32 af_menu_events[AF_MENU_TOTAL_ROWS][AF_MENU_EVENTS+1][4];

static u32 af_root_callbacks[5],af_description_widget,af_description_native_draw;
static const struct z72_f2_action *actions[Z72_FEATURE_COUNT];
static u32 added;
static const u32 properties[]={0x1145,0x114a,0x114f,0x1153,0x1156};
static const unsigned char held_offsets[Z72_F2_BUTTONS]={0x04,0x2c,0x04,0x2c,0x18};
static const u32 button_masks[Z72_F2_BUTTONS]={0x4000,0x4000,0x200000,0x8000,0x2000};

int z72_f2_photo_context(void)
{
    u32 output=WORD(Z72_ACTIVE_OUTPUT_BITS)&7u,scene=Z72_DISPLAY_BYTE(0xb181da91u);
    u32 menu=Z72_DISPLAY_BYTE(0xb1824f0cu),playback=Z72_DISPLAY_BYTE(0xb1828174u);
    return ((output==1u && scene==0u) || (output==4u && scene==2u)) &&
        !Z72_DISPLAY_BYTE(0xb1821b18u) && WORD(0xb202f728u)==0xb1821b1cu &&
        !Z72_DISPLAY_BYTE(0xb202be70u) && !WORD(0xb25519b8u) && !WORD(0xb181dabcu) &&
        !Z72_DISPLAY_BYTE(0xb202c016u) && !Z72_DISPLAY_BYTE(0xb202c017u) &&
        !(menu>=1 && menu<=3) && !(playback>=1 && playback<=3);
}

int z72_f2_pressed(u32 packet,u32 button)
{
    return packet && button<Z72_F2_BUTTONS && (WORD(packet+held_offsets[button]+0x0c)&button_masks[button]);
}

int z72_f2_held(u32 packet,u32 button)
{
    return packet && button<Z72_F2_BUTTONS && (WORD(packet+held_offsets[button])&button_masks[button]);
}

static u32 af_menu_button(u32 page)
{
    for (u32 i=0;i<AF_MENU_BUTTONS;++i) if (page==af_menu_pages[i]) return i;
    return AF_MENU_BUTTONS;
}

u32 z72_f2_current_button(void)
{
    return af_menu_button(CALL(0x1063c2b3u,u32,void)());
}

u32 z72_f2_native_assignment(u32 button)
{
    return CALL(0x1063c7d5u,u32,u32)(properties[button]);
}

u32 z72_f2_active_target(const struct z72_f2_action *action,u32 button)
{
    if (button>=AF_MENU_BUTTONS || z72_f2_native_assignment(button)) return 0;
    /* Resolve any conflicting saved assignments in menu order. */
    for (u32 i=0;i<added;++i) {
        u32 target=actions[i]->target(button);
        if (target) return actions[i]==action ? target : 0;
    }
    return 0;
}

static void af_menu_set_status(u32 widgets,u32 row,u32 value)
{
    if (widgets && CALL(0x1063464fu,u32,u32,u32,u32)(widgets,row,0)) {
        u32 widget=CALL(0x1063466du,u32,u32,u32,u32)(widgets,row,0);
        if (widget) CALL(0x106361cdu,void,u32,u32)(widget,value);
    }
}

static void refresh_values(u32 button)
{
    u32 widgets=WORD(af_menu_pages[button]+0x24);
    u32 native=z72_f2_native_assignment(button);
    for (u32 i=0;i<added;++i) {
        const struct z72_f2_action *action=actions[i];
        u32 target=action->target(button);
        if (native && target) {
            action->save(button,0);
            target=0; /* The native assignment has priority even on a read-only card. */
        }
        u32 icon=target ? action->icon(target) : UNASSIGNED;
        af_menus[button].rows[i+1][5]=icon;
        af_menu_set_status(widgets,i+1,icon);
    }
}

static const struct z72_f2_action *selected(u32 button,u32 *index)
{
    for (u32 i=0;i<added;++i) {
        if (af_menus[button].rows[i+1][5]!=UNASSIGNED) {
            if (index) *index=i;
            return actions[i];
        }
    }
    return 0;
}

static u32 af_description_label(const u32 *page)
{
    u32 row=HALF((u32)page+0x16)+HALF((u32)page+0x18);
    const u32 *header=(const u32 *)page[10];
    if (row>=(header[5]&0xffffu)) return 0;
    u32 id=WORD(header[3]+row*28+24);
    for (u32 button=0;button<AF_MENU_BUTTONS;++button) {
        if (id!=WORD(0x116e2040u+af_menu_root_rows[button]*28+24)) continue;
        const struct z72_f2_action *action=selected(button,0);
        u32 target=action ? action->target(button) : 0;
        return target ? action->name(target) : 0;
    }
    return 0;
}

static u32 af_description_draw(u32 widget,u32 predicate)
{
    /* Run inside the native window's existing draw pass, before the original
     * text renderer establishes its clip/geometry. Never draw a window here. */
    if (widget==af_description_widget) {
        u32 label=af_description_label((const u32 *)0xb2bbb7d4u);
        if (label && WORD(widget+8)!=label)
            CALL(0x106361cdu,void,u32,u32)(widget,label);
    }
    return CALL(af_description_native_draw,u32,u32,u32)(widget,predicate);
}

static void af_menu_description(const u32 *page)
{
    u32 widget=CALL(0x10635cefu,u32,u32,u32)(0x86b,page[3]);
    if (!widget) return;
    u32 draw=WORD(widget+0x4c);
    if (!draw || draw==(u32)af_description_draw) return;
    af_description_widget=widget;
    af_description_native_draw=draw;
    __asm__ volatile("dmb sy" ::: "memory");
    WORD(widget+0x4c)=(u32)af_description_draw;
}

static void af_menu_summary(const u32 *page)
{
    if (!page[9]) return;
    for (u32 i=0;i<AF_MENU_BUTTONS;++i) {
        refresh_values(i);
        u32 index;
        if (selected(i,&index)) af_menu_set_status(page[9],af_menu_root_rows[i],af_menus[i].rows[index+1][5]);
    }
    af_menu_description(page);
}

static void af_menu_root_init(const u32 *page)
{
    CALL(0x106c227bu,void,const u32 *)(page);
    af_menu_summary(page);
}
static void af_menu_root_update(const u32 *page)
{
    CALL(0x106c24bfu,void,const u32 *)(page);
    af_menu_summary(page);
}

static void af_menu_init(const u32 *page)
{
    u32 button=af_menu_button((u32)page);
    if (button==AF_MENU_BUTTONS) return;
    refresh_values(button);
    /* Child native dialogs may have installed category scrolling callbacks.
     * This list uses only the generic native focus/scrollbar controller. */
    CALL(0x106230f7u,void,u32)(0);
    CALL(0x106230fdu,void,u32)(0);
    u32 value=z72_f2_native_assignment(button);
    const u32 *stock=(const u32 *)af_menu_headers[button];
    u32 id=value<84 ? af_control_bindings[button][value] :
                     WORD(stock[3]+(af_menu_counts[button]-1)*28+24);
    u32 index;
    if (selected(button,&index)) id=af_menus[button].rows[index+1][6];
    if ((int)CALL(0x10638957u,u32,const u32 *,u32)(page,id)<0)
        id=WORD(stock[3]+(af_menu_counts[button]-1)*28+24);
    CALL(0x10638983u,void,const u32 *,u32)(page,id);
    CALL(0x1063ac0du,void,const u32 *,u32,u32)(page,id,1);
}

static int clear_others(u32 button,const struct z72_f2_action *keep,u32 *displaced)
{
    for (u32 i=0;i<added;++i) {
        const struct z72_f2_action *action=actions[i];
        if (action==keep) continue;
        u32 target=action->target(button);
        if (!target) continue;
        if (!action->save(button,0)) return 0;
        displaced[i]=target;
    }
    return 1;
}

static void restore_displaced(u32 button,const u32 *displaced)
{
    for (u32 i=0;i<added;++i)
        if (displaced[i]) actions[i]->save(button,displaced[i]);
}

static u32 af_menu_clear(u32 a,u32 b,u32 c,u32 d)
{
    u32 button=z72_f2_current_button();
    if (button>=AF_MENU_BUTTONS) return 1;
    u32 displaced[Z72_FEATURE_COUNT]={0};
    if (!clear_others(button,0,displaced)) {
        restore_displaced(button,displaced);
        return 1;
    }
    u32 result=CALL(af_menu_none[button],u32,u32,u32,u32,u32)(a,b,c,d);
    refresh_values(button);
    return result;
}

int z72_f2_assign(const struct z72_f2_action *action,u32 button,u32 target,u32 a,u32 b,u32 c,u32 d)
{
    if (button>=AF_MENU_BUTTONS) return 0;
    u32 prior=action->target(button);
    if (!action->save(button,target)) return 0;
    u32 displaced[Z72_FEATURE_COUNT]={0};
    if (clear_others(button,action,displaced)) {
        /* Commit native None, including paired power-zoom cleanup, after
         * persisting the new binding and clearing the previous owner. */
        CALL(af_menu_none[button],u32,u32,u32,u32,u32)(a,b,c,d);
        if (!z72_f2_native_assignment(button)) {
            refresh_values(button);
            return 1;
        }
    }
    action->save(button,prior);
    restore_displaced(button,displaced);
    return 0;
}

int z72_f2_prepare(struct z72_menu_page *initial)
{
    added=0;
    for (u32 i=0;i<Z72_FEATURE_COUNT;++i)
        if (z72_feature_registry[i]->f2) actions[added++]=z72_feature_registry[i]->f2;
    if (!added) return 1;
    if (WORD(0xb2bbb7d4u+0x28)!=0xb1850b4c || WORD(0xb2bbb7d4u+0x10)!=0x10968e18) return 0;
    for (u32 i=0;i<AF_MENU_BUTTONS;++i) {
        const u32 *header=(const u32 *)af_menu_headers[i];
        if (WORD(af_menu_pages[i]+0x28)!=af_menu_headers[i] ||
            WORD(af_menu_pages[i]+0x10)!=af_menu_callback_tables[i] ||
            header[0]!=0x1030 || header[5]!=(0x70000u|af_menu_counts[i])) return 0;
        u32 map=WORD(header[4]+(af_menu_counts[i]-1)*4);
        u32 first=WORD(header[4]+4);
        if (WORD(map+(AF_MENU_NONE_EVENTS-1)*16)!=0x31a ||
            WORD(first+(AF_MENU_EVENTS-1)*16)!=0x31a) return 0;
    }
    for (u32 i=0;i<added;++i) {
        struct z72_menu_page choice=actions[i]->prepare_choice();
        if (!initial->header) *initial=choice;
    }
    return 1;
}

void z72_f2_add_right(u32 events[][4],u32 count,u32 callback,u32 destination)
{
    /* The Setup list omits the alternate native Right event. */
    for (u32 i=0;i<4;++i) events[count][i]=events[count-1][i];
    events[count-1][0]=0x270;
    events[count-1][1]=callback;
    events[count-1][2]=0;
    events[count-1][3]=destination;
}

void z72_f2_install(void)
{
    if (!added) return;
    const u32 *setup=(const u32 *)Z72_SETUP_MENU;
    const u32 *generic=(const u32 *)WORD(0x118111bcu);
    static const u32 titles[]={0x2b2,0x2b3,0x4ba,0x4d5,0x70b};
    const u32 *title=(const u32 *)WORD(0xb18545fcu+8);
    u32 offset=0;
    for (u32 button=0;button<AF_MENU_BUTTONS;++button) {
        const u32 *stock=(const u32 *)af_menu_headers[button];
        u32 count=af_menu_counts[button];
        for (u32 i=0;i<6;++i) af_menus[button].header[i]=setup[i];
        for (u32 i=0;i<24;++i) af_menus[button].title[i]=title[i];
        af_menus[button].title[0]=titles[button];
        af_menus[button].title[1]=1;
        for (u32 row=0;row<count+added;++row) {
            /* Put the shortcuts immediately below the original Press heading.
             * Original stable IDs, labels, icons and confirmation actions stay. */
            u32 custom=row && row<=added;
            u32 source=custom ? count-1 : row ? row-added : 0;
            u32 *item=af_menus[button].rows[row];
            for (u32 i=0;i<7;++i) item[i]=WORD(stock[3]+source*28+i*4);
            if (custom) {
                item[0]=actions[row-1]->title;
                item[1]=item[2]=0xffff;
                item[4]=0x1001; item[5]=0xd7;
                item[6]=FIRST_ROW_ID+(row-1)*AF_MENU_BUTTONS+button;
            }
            const u32 *native=(const u32 *)WORD(stock[4]+source*4);
            for (u32 i=0;i<AF_MENU_EVENTS;++i) {
                u32 *entry=af_menu_events[offset+row][i];
                for (u32 col=0;col<4;++col) entry[col]=generic[i*4+col];
                u32 ev=entry[0];
                if (ev==0x257 || ev==0x25c || ev==0x27d || ev==0x252 || ev==0x27f) {
                    /* The generic list owns focus, scrolling and Back. Only
                     * confirmation/help routes come from the original row. */
                    entry[1]=entry[2]=0; entry[3]=0x430;
                    u32 wanted=ev==0x25c ? 0x257 : ev;
                    for (u32 j=0;j<AF_MENU_EVENTS;++j) {
                        if (native[j*4]==0x31a) break;
                        if (native[j*4]!=wanted) continue;
                        for (u32 col=1;col<4;++col) entry[col]=native[j*4+col];
                        break;
                    }
                    if (custom) {
                        entry[1]=entry[2]=0; entry[3]=0x430;
                        if (ev==0x257 || ev==0x25c || ev==0x27d)
                            entry[1]=(u32)actions[row-1]->open;
                    } else if (source==count-1 && (ev==0x257 || ev==0x25c || ev==0x27d))
                        entry[1]=(u32)af_menu_clear;
                }
            }
            if (custom)
                z72_f2_add_right(af_menu_events[offset+row],AF_MENU_EVENTS,(u32)actions[row-1]->open,0x430);
            af_menus[button].maps[row]=(u32)af_menu_events[offset+row];
        }
        offset+=count+added;
        for (u32 i=0;i<5;++i)
            af_menus[button].callbacks[i]=WORD(af_menu_callback_tables[button]+i*4);
        af_menus[button].callbacks[0]=(u32)af_menu_init;
        af_menus[button].header[2]=(u32)af_menus[button].title;
        af_menus[button].header[3]=(u32)af_menus[button].rows;
        af_menus[button].header[4]=(u32)af_menus[button].maps;
        af_menus[button].header[5]=0x80000u|(count+added);
    }
    for (u32 i=0;i<5;++i) af_root_callbacks[i]=WORD(0x10968e18u+i*4);
    af_root_callbacks[0]=(u32)af_menu_root_init;
    af_root_callbacks[4]=(u32)af_menu_root_update;
    __asm__ volatile("dmb sy" ::: "memory");
    for (u32 i=0;i<AF_MENU_BUTTONS;++i) {
        WORD(af_menu_pages[i]+0x10)=(u32)af_menus[i].callbacks;
        WORD(af_menu_pages[i]+0x28)=(u32)af_menus[i].header;
    }
    WORD(0xb2bbb7d4u+0x10)=(u32)af_root_callbacks;
}
