/* SPDX-License-Identifier: MIT */
#include "wifi_settings.h"
#include "extension_settings.h"
#include "wireless.h"

static int valid(u32 word)
{
    return !(word&~(Z72_WIFI_REGION_MASK|Z72_WIFI_80MHZ_ON)) &&
        (word&Z72_WIFI_REGION_MASK)<Z72_WIFI_REGION_COUNT;
}

static struct extension_settings_file config=Z72_EXTENSION_SETTINGS("WIFIDEV",0x31464957u,valid);
static u32 options=Z72_WIFI_REGION_BODY;

u32 wifi_settings_options(void)
{
    return __atomic_load_n(&options,__ATOMIC_ACQUIRE);
}

void wifi_settings_load(void)
{
    int value=extension_settings_select(&config);
    __atomic_store_n(&options,value<0 ? Z72_WIFI_REGION_BODY : (u32)value,__ATOMIC_RELEASE);
}

int wifi_settings_save(u32 next)
{
    if (next==wifi_settings_options()) return 1;
    if (!z72_wireless_available() || !extension_settings_save(&config,next)) return 0;
    z72_wireless_set_options(next);
    __atomic_store_n(&options,next,__ATOMIC_RELEASE);
    return 1;
}
