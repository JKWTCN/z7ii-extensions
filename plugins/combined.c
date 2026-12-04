/* SPDX-License-Identifier: MIT */
#define Z72_GRID_2X2 1
#define Z72_GRID_TRACE 0
#define Z72_PORTRAIT_TRACE 0
#define Z72_GRID_WITH_PORTRAIT 1
#define Z72_DEFER_PORTRAIT_HOOKS 1
#define Z72_PHOTO_ZEBRA 1
#define Z72_MENU_EXTRA_ROWS 15u
#define Z72_FIRMWARE_INFO 1
#define Z72_WIDE_AF 1
#define Z72_SUBJECT_TRACKING 1
#define Z72_BIRD_AF 1
#define Z72_CUSTOM_DISP 1
#define Z72_FOCAL_LENGTH 1
#define Z72_BATTERY_PERCENT 1
#define Z72_AF_SHORTCUT 1
#define Z72_ISO_DOUBLE_CLICK 1
#define Z72_WIFI_5GHZ 1
#define Z72_FTP_FULL 1
#define Z72_WIFI_GALLERY 1
#define Z72_COMPOSITION_REFERENCE 1
#define Z72_JPEG_PRE_CAPTURE 1
#define Z72_TRAP_FOCUS 1
#define Z72_SHUTTER_SOUND 1
#define Z72_MENU_SOUND_FONT 1
#define Z72_FILTERED_PLAYBACK 1
#define Z72_PHOTO_PLAYBACK 1
#define Z72_PIXEL_SHIFT 1
#define Z72_FLEXIBLE_COMBINED 1
#define Z72_MOVIE_RAW 1
#define Z72_MOVIE_SLOW_SHUTTER 1
#define Z72_MOVIE_OPEN_GATE 1
#include "movie_open_gate.h"
#include "movie_slow_shutter.h"
#include "movie_raw.h"
#include "z72.h"
#include "host_version.h"
#include "settings_card.h"

static int settings_card_init(void);
static void menu_status_wake(void);
static void cloud_before_live_update(void);
static void pixel_cal_hud_update(z72_u32 output_before);
static void cloud_restore_selection(void);
static void cloud_combined_picture_key(z72_u32 key);
static z72_u32 cloud_i_input(z72_u32 key);
static z72_u32 cloud_live_idle(z72_u32 a,z72_u32 b,z72_u32 c,z72_u32 d);
#include "disp.h"
#include "af_shortcut.h"
#include "movie_limit.h"
#include "movie_rotation.h"
#include "photo_rotation.h"
#include "photo_peer_rotation.h"
#include "wifi.h"
#ifndef Z72_ZEBRA_OBSERVE_ONLY
#define Z72_ZEBRA_OBSERVE_ONLY 0
#endif
#include "grid_live.c"
#include "portrait_menu.c"
#include "wide_af.c"
#include "af_shortcut_menu.h"
#include "filtered_playback/filtered_playback.c"
#include "pixel_shift/pixel_shift.c"

static u32 pre_capture_menu_source(u32 header)
{
    return header==(u32)rotation_menu.header || zebra_header_owned(header) ||
        disp_header_owned(header) || wifi_header_owned(header) || af_menu_header_owned(header) ||
        sound_header_owned(header) || filter_header_owned(header) || wide_header_owned(header) ||
        pixel_header_owned(header) || ftp_header_owned(header) || gallery_menu_owned(header);
}

static void sound_shutter_event(z72_u32 fn);
static z72_u32 trap_shutter_event(z72_u32 callback);
static z72_u32 trap_capture_active(void);
#include "pre_capture/pre_capture.c"
#include "trap_focus.h"
#include "shutter_sound.c"
#include "pixel_shift/pixel_shift_menu.h"

static int menu_status_changed(u32 header)
{
    if (header==(u32)pixel_menu_views[PIXEL_ROOT_VIEW].header ||
        header==(u32)pixel_menu_views[PIXEL_MODE_VIEW].header)
        return PIXEL_LOAD(pixel_mode)!=PIXEL_LOAD(pixel_menu_status_mode);
    return header==(u32)gallery_menu_views[0].header &&
        gallery_menu_status_text()!=__atomic_load_n(&gallery_menu_views[0].title[32],__ATOMIC_ACQUIRE);
}

static u32 menu_status_input(u32 event,u32 message,u32 c,u32 d)
{
    u32 result=CALL(MERGE_MENU_INPUT_NATIVE,u32,u32,u32,u32,u32)(event,message,c,d);
    u32 header=WORD(ROTATION_PAGE+0x28);
    if (event!=3 || !WORD(ROTATION_PAGE+0x24) || !menu_status_changed(header) ||
        CALL(0x1063c2b3u,u32,void)()!=ROTATION_PAGE || CALL(0x106355a1u,u32,void)()) return result;

    const u32 *page=(const u32 *)ROTATION_PAGE;
    int changed=header==(u32)gallery_menu_views[0].header ?
        gallery_menu_refresh_status(page) : pixel_menu_refresh_status(page);
    if (changed) {
        CALL(0x1061db49u,void,const u32 *)(page);
        CALL(0x10635a8bu,void,u32,u32,u32)(0x106355a1u,3,7);
    }
    return result;
}

static void menu_status_wake(void)
{
    if (BYTE(0xb1824f0cu)!=1 || !WORD(ROTATION_PAGE+0x24) ||
        WORD(MERGE_MENU_INPUT_SLOT)!=(u32)menu_status_input ||
        !menu_status_changed(WORD(ROTATION_PAGE+0x28))) return;
    /* Wake GuiMnu on its input event, even without a queued key. */
    u32 event=CALL(0x10634031u,u32,void)();
    CALL(0x10634089u,void,u32,u32)(event,2);
}

int z72_raw_save_settings(z72_u32 value)
{
    if (!(value&1u) && z72_open_gate_engaged()) return 0;
    struct z72_config config=z72_config_current;
    const z72_u32 previous=config.movie_raw;
    config.movie_raw=value;
    if (z72_config_save(config)==Z72_CFG_OK) return 1;
    z72_config_current.movie_raw=previous;
    return 0;
}

int z72_slow_shutter_save_settings(z72_u32 on)
{
    struct z72_config config=z72_config_current;
    const z72_u32 previous=config.movie_slow_shutter;
    config.movie_slow_shutter=on;
    if (z72_config_save(config)==Z72_CFG_OK) return 1;
    z72_config_current.movie_slow_shutter=previous;
    return 0;
}

z72_u32 z72_main(const struct z72_api *api)
{
    if (!grid_ready(api) || !z72_grid_menu_ready() || !histogram_horizon_ready(api) || !disp_ready() ||
        !focal_ready() || !battery_ready() || !af_shortcut_ready() || !af_menu_ready() || !wifi_ready() ||
        !movie_limit_ready() || !pre_capture_ready() || !filtered_playback_ready() || !wide_ready())
        return 1;
    if (!settings_card_init()) return 1;
    bird_settings_load();
    z72_u32 result=portrait_init(api);
    if (result) {
        if (*PRIMARY_SLOT==(u32)grid_primary) *PRIMARY_SLOT=PRIMARY_HANDLER;
        if (*SECONDARY_SLOT==(u32)grid_secondary) *SECONDARY_SLOT=SECONDARY_HANDLER;
        return result;
    }
    z72_grid_menu_publish(rotation_menu.title[0] ? Z72_TEXT_GRID_GOLDEN : 0);
    zebra_producer_install();
    __atomic_store_n(&grid_zebra_ready,1,__ATOMIC_RELEASE);
    if (rotation_menu.title[0]) filtered_playback_install();
    disp_install();
    if (rotation_menu.title[0]) wide_install();
    af_menu_install();
    af_shortcut_install();
    wifi_install();
    if (pixel_menu_available || gallery_menu_available) {
        u32 native=MERGE_MENU_INPUT_NATIVE;
        if (__atomic_compare_exchange_n(&WORD(MERGE_MENU_INPUT_SLOT),&native,(u32)menu_status_input,
                                        0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))
            PIXEL_STORE(menu_input_base,(u32)menu_status_input);
    }
    if (ftp_menu_available) ftp_restore_large_option();
    if (gallery_menu_available && z72_config_current.gallery_enabled) gallery_menu_apply(1);
    movie_limit_install();
    movie_rot_install();
    if (rotation_menu.title[0]) {
        z72_slow_shutter_install((u32)movie_rot_task|1u,movie_limit_record);
        z72_raw_video_install(Z72_TEXT_RAW_VIDEO,Z72_TEXT_MOVIE_SLOW_SHUTTER,
                              z72_config_current.movie_raw,z72_config_current.movie_slow_shutter,movie_limit_ui);
        if (wide_icons_load())
            z72_open_gate_install(Z72_TEXT_OPEN_GATE_SIZE,Z72_TEXT_OPEN_GATE_WHEEL,
                                  (u32)movie_rot_task|1u,wide_icon_atlas,(u32)zebra_producer_3);
    }
    photo_rot_install();
    if (pre_capture_menu_available) pre_capture_install();
    photo_peer_install();
    if (pixel_menu_available) {
        if (WORD(INPUT_SLOT)==INPUT_NATIVE) install_shared_capture_hooks();
        pixel_load_settings();
    }
    if (trap_menu_available) {
        if (WORD(INPUT_SLOT)==INPUT_NATIVE) install_shared_capture_hooks();
        trap_focus_install();
    }
    if (sound_menu_available) sound_install();
    /* Activate display/GUI hooks only after all dependent subsystems finish installing. */
    portrait_activate_hooks();
    return 0;
}

#include "flexible_color/flexible_cloud_native.c"

static int settings_card_init(void)
{
    const enum z72_host_revision host=z72_host_detect();
    if (host==Z72_HOST_UNKNOWN) return 0;
    const int slot=host==Z72_HOST_R4 ? z72_r4_load_slot() : Z72_LOAD_SLOT_SD;
    if (slot==Z72_LOAD_SLOT_UNKNOWN) return 0;

    /* Fix the volume before loading settings or publishing feature callbacks. */
    const char drive=slot==Z72_LOAD_SLOT_CFB ? 'A' : 'B';
    z72_settings_drive=drive;
    z72_config_path[0]=drive;
    cloud_directory[0]=cloud_selection_path[0]=cloud_resume_path[0]=cloud_calibration_path[0]=drive;
    for (unsigned i=0;i<FTP_CONFIGS;++i)
        ftp_profiles[i][0]=ftp_backups[i][0]=ftp_temporary[i][0]=drive;
    for (unsigned i=0;i<Z72_SOUND_CLIP_COUNT;++i)
        sound_paths[i][0]=drive;
    for (unsigned i=0;i<sizeof(pixel_cal_paths)/sizeof(pixel_cal_paths[0]);++i)
        for (unsigned j=0;j<3;++j) pixel_cal_paths[i][j][0]=drive;
    return 1;
}
