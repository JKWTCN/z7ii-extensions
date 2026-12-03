/* SPDX-License-Identifier: MIT */
#ifndef Z72_ISO_SHORTCUT_SETTINGS_H
#define Z72_ISO_SHORTCUT_SETTINGS_H

#include "extension_settings.h"

static int iso_setting_valid(z72_u32 value)
{
    return value<=1u;
}

static struct extension_settings_file iso_settings_file={
    "B:\\EXTENSIONS\\ISO.CFG","B:\\EXTENSIONS\\ISO.TMP","B:\\EXTENSIONS\\ISO.BAK",
    0x314f5349u,iso_setting_valid /* ISO1 */
};

static void iso_settings_load(void)
{
    __atomic_store_n(&iso_shortcut_enabled,extension_settings_load(&iso_settings_file)==1u,__ATOMIC_RELEASE);
}

static int iso_settings_save(z72_u32 enabled)
{
    return extension_settings_save(&iso_settings_file,enabled);
}
#endif
