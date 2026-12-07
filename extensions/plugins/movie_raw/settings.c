/* SPDX-License-Identifier: MIT */
#include "extension_settings.h"
#include "raw.h"

static int valid(z72_u32 value)
{
    return !(value&0x2au) && ((value>>6)&3u)<=2u && ((value>>8)&255u)<=4u &&
           ((value>>16)&255u)<=2u && ((value&~RAW_CFG_SYNC_OFF)>>24)<=2u;
}

static struct extension_settings_file settings=Z72_EXTENSION_SETTINGS("RAWDEV",0x31574152u,valid);

int raw_save_options(z72_u32 options)
{
    return extension_settings_save(&settings,options);
}

void raw_restore_options(void)
{
    int saved=extension_settings_select(&settings);
    raw_apply_options(saved<0 ? RAW_DEFAULT_OPTIONS : (z72_u32)saved,0);
}
