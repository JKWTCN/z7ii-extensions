/* SPDX-License-Identifier: MIT */
#ifndef Z72_ISO_SHORTCUT_SETTINGS_H
#define Z72_ISO_SHORTCUT_SETTINGS_H

#include "card_read.h"
#include "settings_card.h"

#define ISO_CFG_MAGIC 0x314f5349u /* ISO1 */
static char iso_directory[]="B:\\EXTENSIONS";
static char iso_config[]="B:\\EXTENSIONS\\ISO.CFG";
static char iso_temp[]="B:\\EXTENSIONS\\ISO.TMP";
static char iso_backup[]="B:\\EXTENSIONS\\ISO.BAK";

static int iso_read_setting(const char *path)
{
    z72_u32 file[10];
    _Alignas(64) z72_u32 data[16];
    if (!card_open(file,path)) return -1;
    int read=file[6]==3*sizeof(data[0]) && !file[7] &&
        card_read(file,data,sizeof(data),3*sizeof(data[0]),1);
    if (!card_close(file) || !read || data[0]!=ISO_CFG_MAGIC ||
        data[1]>1 || data[2]!=~data[1]) return -1;
    return (int)data[1];
}

static void iso_settings_load(void)
{
    iso_directory[0]=iso_config[0]=iso_temp[0]=iso_backup[0]=z72_settings_drive;
    int enabled=iso_read_setting(iso_config);
    if (enabled<0) enabled=iso_read_setting(iso_backup);
    __atomic_store_n(&iso_shortcut_enabled,enabled==1,__ATOMIC_RELEASE);
}

static int iso_settings_save(z72_u32 enabled)
{
    z72_u32 (*exists)(const char *)=Z72_CARD_CALL(0x104d3ef1u,z72_u32,const char *);
    if (!exists(iso_directory) &&
        Z72_CARD_CALL(0x104d3ea5u,z72_u32,const char *,z72_u32)(iso_directory,0x10u)!=FS_OK &&
        !exists(iso_directory)) return 0;

    _Alignas(64) z72_u32 data[16]={ISO_CFG_MAGIC,enabled,~enabled};
    const z72_u32 bytes=3*sizeof(data[0]);
    int handle=Z72_CARD_CALL(0x105beb2bu,int,const char *,z72_u32)(iso_temp,0);
    if (handle<0) return 0;
    z72_u32 actual=0;
    struct { z72_u32 kind; void *buffer; z72_u32 capacity; } request={1,data,bytes};
    publish(data,sizeof(data));
    z72_u32 wrote=Z72_CARD_CALL(0x105bea79u,z72_u32,int,void *,z72_u32,z72_u32 *)(handle,&request,bytes,&actual);
    z72_u32 closed=Z72_CARD_CALL(0x105be9ddu,z72_u32,int)(handle);
    z72_u32 (*remove_file)(const char *)=Z72_CARD_CALL(0x105beb81u,z72_u32,const char *);
    z72_u32 (*rename_file)(const char *,const char *)=Z72_CARD_CALL(0x105beb5bu,z72_u32,const char *,const char *);
    if (wrote || closed || actual!=bytes || iso_read_setting(iso_temp)!=(int)enabled) goto failed;

    z72_u32 file[10];
    int backed_up=0;
    if (card_open(file,iso_config)) {
        if (!card_close(file)) goto failed;
        if (card_open(file,iso_backup)) {
            if (!card_close(file)) goto failed;
            /* Preserve a valid backup if an interrupted write left a damaged primary. */
            if (iso_read_setting(iso_config)<0 && iso_read_setting(iso_backup)>=0) {
                if (remove_file(iso_config)) goto failed;
            } else {
                if (remove_file(iso_backup) || rename_file(iso_config,iso_backup)) goto failed;
                backed_up=1;
            }
        } else {
            if (rename_file(iso_config,iso_backup)) goto failed;
            backed_up=1;
        }
    }
    if (!rename_file(iso_temp,iso_config)) {
        remove_file(iso_backup);
        return 1;
    }
    if (backed_up) rename_file(iso_backup,iso_config);
failed:
    remove_file(iso_temp);
    return 0;
}
#endif
