/* SPDX-License-Identifier: MIT */
#ifndef Z72_COMPOSITION_REFERENCE_SETTINGS_H
#define Z72_COMPOSITION_REFERENCE_SETTINGS_H

#include "settings_card.h"

static char composition_boot_path[]="A:\\EXTENSIONS\\REFBOOT.CFG";
static u32 composition_boot_enabled,composition_boot_pending;

static void composition_boot_load(void)
{
    u32 file[10];
    _Alignas(64) u32 data[16];
    if (!z72_open_settings(file,composition_boot_path)) return;
    int valid=file[6]==12 && !file[7] && card_read(file,data,sizeof(data),12,1);
    if (card_close(file) && valid && data[0]==0x31424652u &&
        data[1]<=1 && data[2]==~data[1])
        composition_boot_enabled=composition_boot_pending=data[1];
}

static int composition_boot_save(u32 enabled)
{
    if (enabled==composition_boot_enabled) return 1;
    char directory[]="A:\\EXTENSIONS";
    directory[0]=composition_boot_path[0];
    if (!directory[0]) directory[0]=composition_boot_path[0]=z72_data_drive();
    if (!directory[0]) return 0;
    if (!CALL(0x104d3ef1u,u32,const char *)(directory) &&
        CALL(0x104d3ea5u,u32,const char *,u32)(directory,0x10u)!=FS_OK &&
        !CALL(0x104d3ef1u,u32,const char *)(directory)) return 0;
    _Alignas(64) u32 data[16];
    data[0]=0x31424652u; data[1]=enabled; data[2]=~enabled; /* RFB1 */
    int file=CALL(0x105beb2bu,int,const char *,u32)(composition_boot_path,0);
    if (file<0) return 0;
    u32 actual=0;
    struct { u32 kind; void *buffer; u32 capacity; } request={1,data,12};
    publish(data,sizeof(data));
    u32 result=CALL(0x105bea79u,u32,int,void *,u32,u32 *)(file,&request,12,&actual);
    u32 closed=CALL(0x105be9ddu,u32,int)(file);
    if (result || closed || actual!=12) return 0;
    composition_boot_enabled=enabled;
    composition_boot_pending=enabled;
    return 1;
}

#endif
