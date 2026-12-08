/* SPDX-License-Identifier: MIT */
#include "extension_settings.h"
#include "settings.h"

static int valid_profile(z72_u32 value) { return value<=1; }
static struct extension_settings_file settings=Z72_EXTENSION_SETTINGS("BITRATE",0x31414256u,valid_profile);

int z72_bitrate_load_profile(void)
{
    return extension_settings_select(&settings);
}

int z72_bitrate_save_profile(z72_u32 profile)
{
    return extension_settings_save(&settings,profile);
}

char z72_bitrate_settings_drive(void)
{
    return extension_settings_module_drive();
}
