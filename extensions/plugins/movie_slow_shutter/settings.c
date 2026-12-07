/* SPDX-License-Identifier: MIT */
#include "extension_settings.h"
#include "slow_shutter.h"

static int valid(z72_u32 value)
{
    return value<=1u;
}

static struct extension_settings_file settings=
    Z72_EXTENSION_SETTINGS("SLOWDEV",0x31574c53u,valid);

int z72_slow_shutter_save_settings(z72_u32 value)
{
    return extension_settings_save(&settings,value);
}

void z72_slow_shutter_restore_settings(void)
{
    if (extension_settings_select(&settings)==1) z72_slow_shutter_set(1,0);
}
