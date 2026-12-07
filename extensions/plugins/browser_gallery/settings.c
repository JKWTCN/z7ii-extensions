/* SPDX-License-Identifier: MIT */
#include "gallery.h"
#include "extension_settings.h"

static int valid(z72_u32 value) { return value<=1; }
static struct extension_settings_file config=Z72_EXTENSION_SETTINGS("GALLERY",0x314c4147u,valid);
static int saved_enabled;
static z72_u32 last_change;

enum gallery_change gallery_last_change(void)
{
    return __atomic_load_n(&last_change,__ATOMIC_ACQUIRE);
}

void gallery_load_settings(void)
{
    saved_enabled=extension_settings_select(&config)==1;
}

void gallery_restore_settings(void)
{
    if (!saved_enabled) return;
    if (gallery_start_worker()) gallery_publish_enabled(1);
    else __atomic_store_n(&last_change,GALLERY_START_FAILED,__ATOMIC_RELEASE);
}

void gallery_change_enabled(int enabled)
{
    enum gallery_change result=GALLERY_CHANGE_OK;
    if (enabled && !gallery_start_worker()) result=GALLERY_START_FAILED;
    else if (enabled!=saved_enabled && !extension_settings_save(&config,enabled))
        result=GALLERY_SAVE_FAILED;
    else {
        saved_enabled=enabled;
        gallery_publish_enabled(enabled);
    }
    __atomic_store_n(&last_change,result,__ATOMIC_RELEASE);
}
