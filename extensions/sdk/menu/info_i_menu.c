/* SPDX-License-Identifier: MIT */
/* The information display's photo i menu (app 16, C 1.70). Its keys go to
 * per-state tables of {key, handler}: state 0 is the tile page, 1 a panel and
 * 2 a dial adjustment of the focused tile's setting. Two code literals reach
 * the list of state tables; they are pointed at a copy whose tile-page table
 * sends OK (a tap confirms through it too) and the command dials on a feature
 * item's tile to the item. The app's input, update and close are wrapped to
 * draw the item tiles as in the live-view i menu. */
#include "info_i_menu.h"
#include "i_menu_items.h"
#include "i_menu_item_tile.h"
#include "inline_call.h"

typedef z72_u32 u32;
#define WORD(a) (*(volatile u32 *)(a))
#define BYTE(a) (*(volatile unsigned char *)(a))
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))

enum {
    APP=0xb1823430u, APP_ID=0x10u, ACTIVE_APP=0xb1821b18u, APP_SLOTS=0xb202f728u, SHOOTING_MODE=0xb25519b8u,
    /* The same app-object layout as the live-view i menu's (i_menu.c). */
    CLOSE_SLOT=APP+0x10u, INPUT_SLOT=APP+0x14u, UPDATE_SLOT=APP+0x1cu,
    NATIVE_CLOSE=0x10586b69u, NATIVE_INPUT=0x10586c43u, NATIVE_UPDATE=0x10586317u,
    /* {.., state, page, ..}: state 0 on page 0 shows the tiles. */
    STATE=0xb18233bcu, STATE_BYTE=1, PAGE_BYTE=2, TILE_PAGE_STATE=0, TILE_PAGE=0,
    STATE_LIST=0x116bdd60u, STATES=3, TILE_PAGE_TABLE=0x116bda80u, TILE_PAGE_KEYS=29,
    KEY_OK=0x1bu, KEY_DIAL_FIRST=0x41u, KEY_DIAL_LAST=0x44u, DIALS=KEY_DIAL_LAST-KEY_DIAL_FIRST+1,
    /* The native tile-page OK, the twin of the live-view root OK 105c2192. */
    NATIVE_OK=0x10586ff1u, FOCUSED_TILE=0x10601e77u, TILE_STATUS=0x1060262bu, READY_TO_CLOSE=0x10613c73u
};
static const u32 state_list_literals[]={0x10586cd0u,0x10587520u};
enum { LITERALS=sizeof(state_list_literals)/sizeof(*state_list_literals) };
static const u32 native_dials[DIALS]={0x105870edu,0x10587125u,0x10587141u,0x1058715du};

static u32 state_list[STATES][2];
static u32 tile_page_keys[TILE_PAGE_KEYS][2];
static int prepared,installed;

int z72_info_i_active(void)
{
    return WORD(APP_SLOTS+4u*BYTE(ACTIVE_APP))==APP;
}

int z72_info_i_root_shown(void)
{
    return installed && !WORD(SHOOTING_MODE) && z72_info_i_active() &&
        BYTE(STATE+STATE_BYTE)==TILE_PAGE_STATE && BYTE(STATE+PAGE_BYTE)==TILE_PAGE;
}

/* A handler's nonzero result makes the app redraw. */
static u32 tile_page_ok(void)
{
    const struct z72_i_menu_item *item=z72_i_menu_items_focused();
    if (!item) return CALL(NATIVE_OK,u32,void)();
    u32 tile=CALL(FOCUSED_TILE,u32,void)(),status[2];
    CALL(TILE_STATUS,void,u32 *,u32)(status,tile);
    if (status[1]) return 0; /* Greyed out, as the native OK. */
    if (item->open_menu) {
        CALL(READY_TO_CLOSE,void,void)();
        item->open_menu();
        return 0;
    }
    /* The item panels are drawn through the live-view i menu only. */
    z72_i_menu_items_step(item,1);
    return 1;
}

static u32 tile_page_dial(u32 key)
{
    u32 result;
    if (z72_i_menu_items_consume_input(key,&result)) return 1;
    return CALL(native_dials[key-KEY_DIAL_FIRST],u32,void)();
}

static u32 dial_0(void) { return tile_page_dial(KEY_DIAL_FIRST); }
static u32 dial_1(void) { return tile_page_dial(KEY_DIAL_FIRST+1); }
static u32 dial_2(void) { return tile_page_dial(KEY_DIAL_FIRST+2); }
static u32 dial_3(void) { return tile_page_dial(KEY_DIAL_FIRST+3); }
static u32 (*const dials[DIALS])(void)={dial_0,dial_1,dial_2,dial_3};

static u32 app_input(u32 key)
{
    u32 result=CALL(NATIVE_INPUT,u32,u32)(key);
    z72_i_menu_item_tiles_refresh();
    return result;
}

static u32 app_update(void)
{
    u32 result=CALL(NATIVE_UPDATE,u32,void)();
    z72_i_menu_item_tiles_refresh();
    return result;
}

/* The tile widgets go with the app: return them first. */
static u32 app_close(void)
{
    z72_i_menu_item_tiles_release();
    return CALL(NATIVE_CLOSE,u32,void)();
}

static int build_tile_page_keys(void)
{
    const u32 (*stock)[2]=(const u32 (*)[2])TILE_PAGE_TABLE;
    u32 replaced=0;
    for (u32 i=0;i<TILE_PAGE_KEYS;++i) {
        u32 key=stock[i][0],handler=stock[i][1];
        tile_page_keys[i][0]=key;
        tile_page_keys[i][1]=handler;
        if (key==KEY_OK) {
            if (handler!=NATIVE_OK) return 0;
            tile_page_keys[i][1]=(u32)tile_page_ok;
            ++replaced;
        } else if (key>=KEY_DIAL_FIRST && key<=KEY_DIAL_LAST) {
            if (handler!=native_dials[key-KEY_DIAL_FIRST]) return 0;
            tile_page_keys[i][1]=(u32)dials[key-KEY_DIAL_FIRST];
            ++replaced;
        }
    }
    return replaced==1+DIALS;
}

int z72_info_i_prepare(void)
{
    if (!z72_i_menu_items_registered()) return 1;
    if (WORD(APP+4)!=APP_ID || WORD(CLOSE_SLOT)!=NATIVE_CLOSE || WORD(INPUT_SLOT)!=NATIVE_INPUT ||
        WORD(UPDATE_SLOT)!=NATIVE_UPDATE) return 0;
    for (u32 i=0;i<LITERALS;++i)
        if (WORD(state_list_literals[i])!=STATE_LIST) return 0;
    const u32 (*stock)[2]=(const u32 (*)[2])STATE_LIST;
    if (stock[TILE_PAGE_STATE][0]!=TILE_PAGE_TABLE || stock[TILE_PAGE_STATE][1]!=TILE_PAGE_KEYS ||
        !build_tile_page_keys()) return 0;
    for (u32 state=0;state<STATES;++state) {
        state_list[state][0]=stock[state][0];
        state_list[state][1]=stock[state][1];
    }
    state_list[TILE_PAGE_STATE][0]=(u32)tile_page_keys;
    prepared=1;
    return 1;
}

static void restore_literals(void)
{
    for (u32 i=0;i<LITERALS;++i)
        z72_inline_literal_install(state_list_literals[i],(u32)state_list,STATE_LIST);
}

void z72_info_i_publish(void)
{
    if (!prepared || !z72_i_menu_items_registered()) return;
    __asm__ volatile("dmb sy" ::: "memory");
    for (u32 i=0;i<LITERALS;++i)
        if (z72_inline_literal_install(state_list_literals[i],STATE_LIST,(u32)state_list)!=Z72_INLINE_READY) {
            restore_literals();
            return;
        }
    __atomic_store_n(&WORD(CLOSE_SLOT),(u32)app_close,__ATOMIC_RELEASE);
    __atomic_store_n(&WORD(UPDATE_SLOT),(u32)app_update,__ATOMIC_RELEASE);
    __atomic_store_n(&WORD(INPUT_SLOT),(u32)app_input,__ATOMIC_RELEASE);
    installed=1;
}
