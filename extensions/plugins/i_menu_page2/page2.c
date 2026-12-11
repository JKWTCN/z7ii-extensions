/* SPDX-License-Identifier: MIT */
/* A second set of 12 photo i-menu items, shown by holding i. The camera's own
 * slot settings hold page 1; page 2 is swapped in while the i menu is open
 * and swapped out when it closes, so the native menu draws and runs it.
 * Pressing MENU on page 2 keeps it in the slots until live view returns, so
 * Custom Settings f1 Customize i menu shows and edits page 2 meanwhile. */
#include "extension_settings.h"
#include "features.h"
#include "i_menu.h"
#include "live_hooks.h"

typedef z72_u32 u32;
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))
#define WORD(a) (*(volatile u32 *)(a))

/* What the slot settings hold. Saved, so a power-off while page 2 is in the
 * slots restores page 1 at the next start. */
enum page2_state { PAGE1_SHOWN, PAGE2_SHOWN, PAGE2_EDITING, PAGE2_STATE_COUNT };
enum { SLOTS=12, STATE_WORD=0, PAGE2_WORDS=1, PAGE1_WORDS=PAGE2_WORDS+SLOTS, RECORD_WORDS=PAGE1_WORDS+SLOTS };
/* Photo i-menu slots 1-12 are settings 0x1139-0x1144 (group 0x11, items 0x39-0x44). */
enum { FIRST_SLOT_SETTING=0x1139u, MAX_ITEM=0xffu };
/* The i button: live-view key 0x1f, and bit 0x400 of the SW1 press/release masks. */
enum { I_KEY=0x1fu, I_BUTTON=0x400u, OK_BUTTON=0x1u, MENU_BUTTON=0x8000u, PRESS_MASK=0x24u, RELEASE_MASK=0x28u };
/* The key arrives about 100 ms after the press. A release older than
 * STALE_MS belongs to an i press the live view never resolved. OK and MENU
 * close the i menu within BUTTON_CLOSE_MS of their press. */
enum { HOLD_MS=500, KEY_AFTER_PRESS_MS=300, STALE_MS=300, BUTTON_CLOSE_MS=300 };
enum { SHOOTING_MODE=0xb25519b8u, PHOTO_MODE=0 };

static const u32 slot_settings[SLOTS]={
    FIRST_SLOT_SETTING+0,FIRST_SLOT_SETTING+1,FIRST_SLOT_SETTING+2,FIRST_SLOT_SETTING+3,
    FIRST_SLOT_SETTING+4,FIRST_SLOT_SETTING+5,FIRST_SLOT_SETTING+6,FIRST_SLOT_SETTING+7,
    FIRST_SLOT_SETTING+8,FIRST_SLOT_SETTING+9,FIRST_SLOT_SETTING+10,FIRST_SLOT_SETTING+11,
};

static struct extension_settings_file file=Z72_EXTENSION_SETTINGS("IMENU2",0x32554e4du,0); /* MNU2 */
/* GUI task only: the menus, live view and i-menu callbacks run there. */
static u32 record[RECORD_WORDS];
static int recovery_pending,item_settings_open;
/* Written by the input task, read by the GUI task. */
static u32 button_held,pressed_at,released_at,ok_pressed_at,menu_pressed_at;
static u32 key_pending;
static int open_requested;

static u32 now(void) { return CALL(0x1062e59du,u32,void)(); }

static void read_slots(u32 *items)
{
    for (u32 i=0;i<SLOTS;++i) items[i]=CALL(0x10100491u,u32,u32)(slot_settings[i]);
}

/* The batch setter stores each value and sends the camera's change notices.
 * It returns zero on success. */
static int write_slots(const u32 *items)
{
    return !CALL(0x101005ddu,u32,const u32 *,const u32 *,u32,u32)(slot_settings,items,SLOTS,1);
}

static int same_items(const u32 *a,const u32 *b)
{
    for (u32 i=0;i<SLOTS;++i) if (a[i]!=b[i]) return 0;
    return 1;
}

static int valid(const u32 *words,u32 count)
{
    if (count!=RECORD_WORDS || words[STATE_WORD]>=PAGE2_STATE_COUNT) return 0;
    for (u32 i=PAGE2_WORDS;i<RECORD_WORDS;++i) if (words[i]>MAX_ITEM) return 0;
    return 1;
}

/* The state changes even when the card write fails: page 1 must come back
 * either way, and a stale saved state only repeats that restore at startup. */
static int save(enum page2_state state,const u32 *page2,const u32 *page1)
{
    u32 next[RECORD_WORDS];
    next[STATE_WORD]=state;
    for (u32 i=0;i<SLOTS;++i) {
        next[PAGE2_WORDS+i]=page2[i];
        next[PAGE1_WORDS+i]=page1[i];
    }
    int saved=extension_settings_save_record(&file,next,RECORD_WORDS,valid);
    for (u32 i=0;i<RECORD_WORDS;++i) record[i]=next[i];
    return saved;
}

static int swap_in_page2(enum page2_state state)
{
    u32 page1[SLOTS];
    read_slots(page1);
    if (!save(state,record+PAGE2_WORDS,page1)) return 0;
    if (write_slots(record+PAGE2_WORDS)) return 1;
    save(PAGE1_SHOWN,record+PAGE2_WORDS,page1);
    return 0;
}

static void swap_out_page2(const u32 *page2)
{
    write_slots(record+PAGE1_WORDS);
    save(PAGE1_SHOWN,page2,record+PAGE1_WORDS);
}

static enum page2_state current_state(void) { return (enum page2_state)record[STATE_WORD]; }

/* While page 2 is in the slots, f1 Customize i menu shows and edits it, so
 * the slots are kept as page 2 unless page 1 is already back in them. */
static void restore_page1(void)
{
    u32 current[SLOTS];
    read_slots(current);
    const u32 *page2=same_items(current,record+PAGE1_WORDS) ? record+PAGE2_WORDS : current;
    u32 kept[SLOTS];
    for (u32 i=0;i<SLOTS;++i) kept[i]=page2[i];
    swap_out_page2(kept);
}

/* Page 2 is already in the slots, so only the state changes. */
static void keep_page2_for_editing(void)
{
    save(PAGE2_EDITING,record+PAGE2_WORDS,record+PAGE1_WORDS);
}

static void load_settings(void)
{
    u32 words[RECORD_WORDS]={PAGE1_SHOWN};
    if (!extension_settings_load_record(&file,words,RECORD_WORDS,valid)) {
        /* Until edited, page 2 starts as the camera's factory i menu. */
        for (u32 i=0;i<SLOTS;++i)
            CALL(0x10101931u,int,u32,u32 *)(slot_settings[i],&words[PAGE2_WORDS+i]);
    }
    for (u32 i=0;i<RECORD_WORDS;++i) record[i]=words[i];
    recovery_pending=words[STATE_WORD]!=PAGE1_SHOWN;
}

static void observe_input(u32 packet)
{
    if (!packet) return;
    /* Time only the first press packet, in case the mask repeats while held. */
    if ((WORD(packet+PRESS_MASK)&I_BUTTON) && !__atomic_load_n(&button_held,__ATOMIC_ACQUIRE)) {
        __atomic_store_n(&pressed_at,now(),__ATOMIC_RELAXED);
        __atomic_store_n(&button_held,1u,__ATOMIC_RELEASE);
    }
    if (WORD(packet+PRESS_MASK)&OK_BUTTON) __atomic_store_n(&ok_pressed_at,now(),__ATOMIC_RELEASE);
    if (WORD(packet+PRESS_MASK)&MENU_BUTTON) __atomic_store_n(&menu_pressed_at,now(),__ATOMIC_RELEASE);
    if (WORD(packet+RELEASE_MASK)&I_BUTTON) {
        __atomic_store_n(&released_at,now(),__ATOMIC_RELAXED);
        __atomic_store_n(&button_held,0u,__ATOMIC_RELEASE);
    }
}

/* Holding the key back until release or HOLD_MS decides the page. A touch
 * on the screen's i icon has no button press, so it opens page 1 at once. */
static int consume_key(u32 key,u32 *result)
{
    if (key!=I_KEY || WORD(SHOOTING_MODE)!=PHOTO_MODE || current_state()!=PAGE1_SHOWN ||
        !__atomic_load_n(&button_held,__ATOMIC_ACQUIRE) ||
        now()-__atomic_load_n(&pressed_at,__ATOMIC_RELAXED)>KEY_AFTER_PRESS_MS) return 0;
    __atomic_store_n(&key_pending,1u,__ATOMIC_RELEASE);
    *result=0;
    return 1;
}

/* Opened once the live pass has drawn: opened before it, the viewfinder's
 * live-view redraw in the same pass wipes the new i menu. */
static void open_i_menu(void) { open_requested=1; }

/* The live pass also runs under menus and overlays; act only in plain live view. */
static int live_view_on_top(void)
{
    return !*(volatile unsigned char *)0xb1821b18u && WORD(0xb202f728u)==0xb1821b1cu;
}

static void resolve_key(void)
{
    u32 time=now();
    if (!__atomic_load_n(&button_held,__ATOMIC_ACQUIRE)) {
        key_pending=0;
        if (time-__atomic_load_n(&released_at,__ATOMIC_RELAXED)<=STALE_MS) open_i_menu();
        return;
    }
    if (time-__atomic_load_n(&pressed_at,__ATOMIC_RELAXED)<HOLD_MS) return;
    key_pending=0;
    swap_in_page2(PAGE2_SHOWN);
    open_i_menu();
}

static void update_live(void)
{
    if (!live_view_on_top()) {
        key_pending=0;
        return;
    }
    /* After a power-off with page 2 in the slots, after leaving an item's
     * settings for live view instead of the i menu, or once the menus close
     * and f1 editing is over. */
    if (recovery_pending || current_state()==PAGE2_EDITING || (item_settings_open && current_state()==PAGE2_SHOWN)) {
        recovery_pending=item_settings_open=0;
        restore_page1();
    }
    if (__atomic_load_n(&key_pending,__ATOMIC_ACQUIRE)) resolve_key();
}

static void after_live(void)
{
    if (!open_requested) return;
    open_requested=0;
    if (live_view_on_top()) Z72_LIVE_KEY_NATIVE(I_KEY,0,0,0);
}

static int pressed_just_now(const u32 *pressed_at_time)
{
    return now()-__atomic_load_n(pressed_at_time,__ATOMIC_ACQUIRE)<=BUTTON_CLOSE_MS;
}

/* OK on a tile closes the i menu for that item's settings, and i returns
 * from them to the i menu, so page 2 stays in the slots meanwhile. MENU
 * opens the menus, where f1 edits page 2 until live view returns. */
static void observe_photo_i(enum z72_photo_i_phase phase)
{
    if (phase==Z72_PHOTO_I_OPENED) item_settings_open=0;
    if (phase!=Z72_PHOTO_I_CLOSING || current_state()!=PAGE2_SHOWN) return;
    if (pressed_just_now(&ok_pressed_at)) item_settings_open=1;
    else if (pressed_just_now(&menu_pressed_at)) keep_page2_for_editing();
    else restore_page1();
}

static const struct z72_photo_i_client photo_i={.notify=observe_photo_i};

__attribute__((visibility("hidden"))) const struct z72_feature z72_i_menu_page2={
    .load_settings=load_settings,.observe_input=observe_input,.consume_live_key=consume_key,
    .update_live=update_live,.after_live=after_live,.photo_i=&photo_i
};
