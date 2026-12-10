/* SPDX-License-Identifier: MIT */
#include "diagnostics.h"
#include "extension_settings.h"
#include "slow_shutter.h"

static z72_u32 cfg_load,cfg_save;

static int valid(z72_u32 value)
{
    return value<=1u;
}

static struct extension_settings_file settings=
    Z72_EXTENSION_SETTINGS("SLOWDEV",0x31574c53u,valid);

int z72_slow_shutter_save_settings(z72_u32 value)
{
    const int saved=extension_settings_save(&settings,value);
    __atomic_store_n(&cfg_save,saved ? 2u : 1u,__ATOMIC_RELAXED);
    return saved;
}

void z72_slow_shutter_restore_settings(void)
{
    const int loaded=extension_settings_select(&settings);
    __atomic_store_n(&cfg_load,(z72_u32)(loaded+1),__ATOMIC_RELAXED);
    if (loaded==1) z72_slow_shutter_set(1,0);
}

void z72_slow_shutter_collect_settings(struct z72_diagnostic_log *log)
{
    z72_diagnostics_u32(log,"cfg_load",__atomic_load_n(&cfg_load,__ATOMIC_RELAXED));
    z72_diagnostics_u32(log,"cfg_save",__atomic_load_n(&cfg_save,__ATOMIC_RELAXED));
}
