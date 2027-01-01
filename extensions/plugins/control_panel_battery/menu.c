/* SPDX-License-Identifier: MIT */
#include "panel.h"
#include "extension_settings.h"
#include "host_version.h"

typedef z72_u32 u32;
static u32 enabled;
static int panel_host_supported;

static int valid(u32 value) { return value<=1; }
static struct extension_settings_file config=Z72_EXTENSION_SETTINGS("PANELBAT",0x31544250u,valid);

int panel_enabled(void) { return __atomic_load_n(&enabled,__ATOMIC_ACQUIRE)!=0; }
int panel_supported(void) { return panel_host_supported; }

void panel_load_settings(void)
{
    panel_host_supported=z72_host_detect()==Z72_HOST_R5;
    if (!panel_host_supported) return;
    __atomic_store_n(&enabled,extension_settings_select(&config)==1,__ATOMIC_RELEASE);
}

int panel_set_enabled(z72_u32 value)
{
    if (!panel_supported()) return 0;
    if (value==(u32)panel_enabled()) return 1;
    if (!extension_settings_save(&config,value)) return 0;
    __atomic_store_n(&enabled,value,__ATOMIC_RELEASE);
    panel_wake();
    return 1;
}
