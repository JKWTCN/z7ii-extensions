/* SPDX-License-Identifier: MIT */
#include "features.h"
#include "extension_settings.h"
#include "live_hooks.h"
#include "feature_labels.h"
#include "menu_input.h"
#include "setup_switch.h"
#include "movie_menu.h"
#include "photo_menu.h"
#include "photo_capture_hooks.h"
#include "photo_af.h"
#include "i_menu.h"
#include "f2_menu.h"
#include "playback.h"
#include "playback_menu.h"
#include "playback_i.h"
#include "graphics.h"
#include "photo_status.h"
#include "wireless.h"

static struct z72_menu_storage menu;

static const z72_u32 *choice_header;

static int setup_page_owned(const z72_u32 *header)
{
    return header && header==choice_header && Z72_SWITCH_WORD(ROTATION_PAGE)==2 &&
        Z72_SWITCH_WORD(ROTATION_PAGE+0x28)==(z72_u32)header;
}

static void setup_page_select(const z72_u32 *header,const z72_u32 *callbacks)
{
    choice_header=header;
    *(volatile unsigned short *)(ROTATION_PAGE+0x16)=0;
    *(volatile unsigned short *)(ROTATION_PAGE+0x18)=0;
    Z72_SWITCH_WORD(ROTATION_PAGE+0x10)=(z72_u32)callbacks;
    Z72_SWITCH_WORD(ROTATION_PAGE+0x28)=(z72_u32)header;
}

z72_u32 z72_setup_menu_show_child(const z72_u32 *previous,const z72_u32 *header,const z72_u32 *callbacks)
{
    if (!setup_page_owned(previous)) return 1;
    setup_page_select(header,callbacks);
    Z72_SWITCH_CALL(0x1063ab75u,void,z72_u32,z72_u32)(2,ROTATION_PAGE_ID);
    return 0;
}

z72_u32 z72_setup_menu_try_child(const z72_u32 *previous,const z72_u32 *header,const z72_u32 *callbacks)
{
    if (!setup_page_owned(previous)) return 1;
    const z72_u32 *old_callbacks=(const z72_u32 *)Z72_SWITCH_WORD(ROTATION_PAGE+0x10);
    volatile unsigned short *focus=(volatile unsigned short *)(ROTATION_PAGE+0x16);
    unsigned short row=focus[0],offset=focus[1];
    setup_page_select(header,callbacks);
    __asm__ volatile("dmb sy" ::: "memory");
    if (!Z72_SWITCH_CALL(0x1063a7a7u,z72_u32,z72_u32,z72_u32)(2,ROTATION_PAGE_ID)) {
        setup_page_select(previous,old_callbacks);
        focus[0]=row;
        focus[1]=offset;
        return 1;
    }
    Z72_SWITCH_CALL(0x10635a8bu,void,z72_u32,z72_u32,z72_u32)(0x106355a1u,3,7);
    return 0;
}

z72_u32 z72_setup_menu_open(const z72_u32 *header,const z72_u32 *callbacks)
{
    if (Z72_SWITCH_WORD(ROTATION_PAGE+0x24)) return 1;
    return z72_setup_menu_show_child(choice_header,header,callbacks);
}

/* The native i menu opens Interval timer shooting this way (root OK 105c2192):
 * 1062e624 stores the menu's start page and its menu, and 105b64c6 switches
 * to the menu app, whose event 8 (1044e952) opens that page. A back key from
 * there leaves the menu app instead of going up to the menu's list. */
enum {
    MENU_START=0x1062e625u, MENU_APP_SWITCH=0x105b64c7u, MENU_APP_FROM_I_MENU=0x20008u,
    PHOTO_SHOOTING_MENU=0x14e6u
};

void z72_photo_menu_launch(const z72_u32 *header,const z72_u32 *callbacks)
{
    setup_page_select(header,callbacks);
    __asm__ volatile("dmb sy" ::: "memory");
    Z72_SWITCH_CALL(MENU_START,void,z72_u32,z72_u32)(ROTATION_PAGE_ID,PHOTO_SHOOTING_MENU);
    Z72_SWITCH_CALL(MENU_APP_SWITCH,void,z72_u32)(MENU_APP_FROM_I_MENU);
}

void z72_setup_menu_refresh_status(const struct z72_feature_setup *setup)
{
    z72_u32 row=0;
    if (setup->group==Z72_SETUP_BOTTOM_GROUP) {
        row=Z72_MENU_ROWS;
        for (z72_u32 i=0;i<Z72_FEATURE_COUNT;++i) {
            const struct z72_feature_setup *entry=z72_feature_registry[i]->setup;
            if (entry && entry->group==Z72_SETUP_GROUP) ++row;
        }
    }
    for (z72_u32 i=0;i<Z72_FEATURE_COUNT;++i) {
        const struct z72_feature_setup *entry=z72_feature_registry[i]->setup;
        if (!entry || entry->group!=setup->group) continue;
        if (entry==setup) {
            z72_u32 *item=menu.rows[row];
            z72_u32 value;
            if ((item[4]&8u) && setup->value_text_slot) {
                value=setup->value_text_slot();
                if (!value) return;
            } else value=setup->value();
            setup_set_row_status(SETUP_PAGE,&item[5],row,value);
            return;
        }
        ++row;
    }
}

static int has_live_keys,has_live_idle;

static z72_u32 dispatch_live_key(z72_u32 key,z72_u32 a,z72_u32 b,z72_u32 c)
{
    for (z72_u32 i=0;i<Z72_FEATURE_COUNT;++i) {
        const struct z72_feature *feature=z72_feature_registry[i];
        z72_u32 result=0;
        if (feature->consume_live_key && feature->consume_live_key(key,&result)) return result;
    }
    return Z72_LIVE_KEY_NATIVE(key,a,b,c);
}

static z72_u32 dispatch_input(z72_u32 packet,z72_u32 a,z72_u32 b,z72_u32 c)
{
    z72_f2_observe_input(packet);
    return z72_f2_route_input(packet,a,b,c);
}

static z72_u32 dispatch_live(z72_u32 a,z72_u32 b,z72_u32 c,z72_u32 d)
{
    if (z72_features_show_capture_review()) return 0;
    z72_photo_af_dial_update();
    z72_features_update_live();
    z72_photo_af_hud_before();
    z72_u32 output_before=Z72_DISPLAY_WORD(Z72_ACTIVE_OUTPUT_BITS)&7u;
    z72_u32 result=Z72_LIVE_UPDATE_NATIVE(a,b,c,d);
    z72_photo_af_hud_after();
    z72_features_after_live();
    z72_photo_status_update(output_before);
    return result;
}

static z72_u32 dispatch_live_idle(z72_u32 a,z72_u32 b,z72_u32 c,z72_u32 d)
{
    if (z72_features_show_capture_review()) return 0;
    for (z72_u32 i=0;i<Z72_FEATURE_COUNT;++i)
        if (z72_feature_registry[i]->before_live_idle) z72_feature_registry[i]->before_live_idle();
    z72_u32 result=Z72_LIVE_IDLE_NATIVE(a,b,c,d);
    for (z72_u32 i=0;i<Z72_FEATURE_COUNT;++i)
        if (z72_feature_registry[i]->after_live_idle) z72_feature_registry[i]->after_live_idle();
    return result;
}

z72_u32 z72_main(const struct z72_api *api)
{
    if (!api || api->abi!=Z72_ABI || api->size<sizeof(*api) || api->target!=Z72_TARGET ||
        !z72_input_hook_ready() || !z72_live_update_hook_ready() || !z72_movie_ui_prepare() ||
        !z72_photo_capture_hooks_ready() || !z72_features_prepare_hooks() || !z72_menu_input_prepare() ||
        !z72_display_packets_ready() || !z72_playback_prepare() ||
        !z72_graphics_prepare()) return 1;
    for (z72_u32 i=0;i<Z72_FEATURE_COUNT;++i) {
        const struct z72_feature *feature=z72_feature_registry[i];
        has_live_keys |= feature->consume_live_key!=0;
        has_live_idle |= feature->before_live_idle!=0 || feature->after_live_idle!=0 ||
                         feature->show_capture_review!=0;
    }
    if (has_live_keys && Z72_LIVE_KEY_SLOT!=(z72_u32)Z72_LIVE_KEY_NATIVE) return 1;
    if (has_live_idle && (Z72_LIVE_IDLE_SLOT!=(z72_u32)Z72_LIVE_IDLE_NATIVE ||
        Z72_LIVE_IDLE_OTHER_SLOT!=(z72_u32)Z72_LIVE_IDLE_NATIVE)) return 1;
    extension_settings_init();
    z72_features_load_settings();
    struct z72_menu_row rows[Z72_FEATURE_COUNT];
    const z72_u32 leading=z72_features_menu_rows(Z72_SETUP_GROUP,rows);
    const z72_u32 count=leading+z72_features_menu_rows(Z72_SETUP_BOTTOM_GROUP,rows+leading);
    struct z72_menu_page initial={0};
    if (setup_switch_slot_busy() || (count && z72_menu_prepare_groups(&menu,rows,leading,count)) ||
        !z72_movie_menu_prepare() || !z72_playback_menu_prepare(z72_setup_menu_open,&initial) ||
        !z72_photo_menu_prepare(z72_setup_menu_open,&initial) || !z72_playback_i_prepare() ||
        !z72_photo_af_prepare() || !z72_i_menu_prepare() || !z72_f2_prepare(&initial) || !z72_feature_labels_install()) return 1;
    if (count>leading)
        initial=z72_features_menu_bind(Z72_SETUP_BOTTOM_GROUP,menu.rows,Z72_MENU_ROWS+leading,Z72_FIRST_FEATURE_LABEL,z72_setup_menu_open);
    if (leading)
        initial=z72_features_menu_bind(Z72_SETUP_GROUP,menu.rows,0,Z72_FIRST_FEATURE_LABEL,z72_setup_menu_open);
    choice_header=initial.header;
    if (initial.header) setup_switch_publish_slot(initial.header,initial.callbacks);
    if (count) z72_menu_publish_rows(&menu,count);
    z72_playback_menu_publish();
    z72_playback_i_publish();
    z72_movie_menu_publish();
    z72_photo_menu_publish();
    z72_movie_ui_install();
    z72_photo_capture_hooks_install();
    z72_features_install_hooks();
    z72_wifi_idle_install();
    z72_photo_af_publish();
    z72_i_menu_publish();
    z72_f2_install();
    z72_playback_publish();
    z72_graphics_publish();
    z72_card_peer_install();
    z72_menu_input_install();
    z72_display_packets_install();
    if (has_live_keys) __atomic_store_n(&Z72_LIVE_KEY_SLOT,(z72_u32)dispatch_live_key,__ATOMIC_RELEASE);
    if (has_live_idle) {
        __atomic_store_n(&Z72_LIVE_IDLE_SLOT,(z72_u32)dispatch_live_idle,__ATOMIC_RELEASE);
        __atomic_store_n(&Z72_LIVE_IDLE_OTHER_SLOT,(z72_u32)dispatch_live_idle,__ATOMIC_RELEASE);
    }
    z72_live_update_hook_install(dispatch_live);
    z72_input_hook_install(dispatch_input);
    return 0;
}
