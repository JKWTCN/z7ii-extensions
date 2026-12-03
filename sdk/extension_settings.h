/* SPDX-License-Identifier: MIT */
#ifndef Z72_EXTENSION_SETTINGS_H
#define Z72_EXTENSION_SETTINGS_H

#include "card_read.h"
#include "settings_card.h"

/* Independent settings files hold one validated word. */
struct extension_settings_file {
    char path[24],temp[24],backup[24];
    z72_u32 magic;
    int (*valid)(z72_u32 value);
};

static char extension_settings_directory[]="B:\\EXTENSIONS";

static int extension_settings_read(const struct extension_settings_file *settings,const char *path)
{
    z72_u32 file[10];
    _Alignas(64) z72_u32 data[16];
    if (!card_open(file,path)) return -1;
    int read=file[6]==3*sizeof(data[0]) && !file[7] &&
        card_read(file,data,sizeof(data),3*sizeof(data[0]),1);
    if (!card_close(file) || !read || data[0]!=settings->magic ||
        data[2]!=~data[1] || !settings->valid(data[1])) return -1;
    return (int)data[1];
}

static z72_u32 extension_settings_load(struct extension_settings_file *settings)
{
    extension_settings_directory[0]=settings->path[0]=settings->temp[0]=settings->backup[0]=z72_settings_drive;
    int value=extension_settings_read(settings,settings->path);
    if (value<0) value=extension_settings_read(settings,settings->backup);
    return value>=0 ? (z72_u32)value : 0;
}

static int extension_settings_save(const struct extension_settings_file *settings,z72_u32 value)
{
    const char *dir=extension_settings_directory;
    const char *path=settings->path,*temp=settings->temp,*backup=settings->backup;
    z72_u32 (*exists)(const char *)=Z72_CARD_CALL(0x104d3ef1u,z72_u32,const char *);
    if (!exists(dir) && Z72_CARD_CALL(0x104d3ea5u,z72_u32,const char *,z72_u32)(dir,0x10u)!=FS_OK &&
        !exists(dir)) return 0;

    _Alignas(64) z72_u32 data[16]={settings->magic,value,~value};
    const z72_u32 bytes=3*sizeof(data[0]);
    int handle=Z72_CARD_CALL(0x105beb2bu,int,const char *,z72_u32)(temp,0);
    if (handle<0) return 0;
    z72_u32 actual=0;
    struct { z72_u32 kind; void *buffer; z72_u32 capacity; } request={1,data,bytes};
    publish(data,sizeof(data));
    z72_u32 wrote=Z72_CARD_CALL(0x105bea79u,z72_u32,int,void *,z72_u32,z72_u32 *)(handle,&request,bytes,&actual);
    z72_u32 closed=Z72_CARD_CALL(0x105be9ddu,z72_u32,int)(handle);
    z72_u32 (*remove_file)(const char *)=Z72_CARD_CALL(0x105beb81u,z72_u32,const char *);
    z72_u32 (*rename_file)(const char *,const char *)=Z72_CARD_CALL(0x105beb5bu,z72_u32,const char *,const char *);
    if (wrote || closed || actual!=bytes || extension_settings_read(settings,temp)!=(int)value) goto failed;

    z72_u32 file[10];
    int backed_up=0;
    if (card_open(file,path)) {
        if (!card_close(file)) goto failed;
        if (card_open(file,backup)) {
            if (!card_close(file)) goto failed;
            /* Retain a valid backup when the previous primary was damaged. */
            if (extension_settings_read(settings,path)<0 && extension_settings_read(settings,backup)>=0) {
                if (remove_file(path)) goto failed;
            } else {
                if (remove_file(backup) || rename_file(path,backup)) goto failed;
                backed_up=1;
            }
        } else {
            if (rename_file(path,backup)) goto failed;
            backed_up=1;
        }
    }
    if (!rename_file(temp,path)) {
        remove_file(backup);
        return 1;
    }
    if (backed_up) rename_file(backup,path);
failed:
    remove_file(temp);
    return 0;
}

#endif
