/* SPDX-License-Identifier: MIT */
#include "reference_files.h"
#include "card_read.h"
#include "extension_settings.h"

static z72_u32 revisions[Z72_REFERENCE_SLOTS];

int z72_reference_open(z72_u32 *file,z72_u32 slot)
{
    char path[]="B:\\Z72REF1.RFG",backup[]="B:\\Z72REF1.BAK";
    path[0]=backup[0]=extension_settings_module_drive();
    if (!path[0] || slot>=Z72_REFERENCE_SLOTS) return 0;
    path[9]=backup[9]=(char)('1'+slot);
    return card_open(file,path) || card_open(file,backup);
}

z72_u32 z72_reference_revision(z72_u32 slot)
{
    return slot<Z72_REFERENCE_SLOTS ? __atomic_load_n(&revisions[slot],__ATOMIC_ACQUIRE) : 0;
}

int z72_reference_save(z72_u32 slot,const void *image,int (*active)(void *),void *context)
{
    char path[]="B:\\Z72REF1.RFG",temp[]="B:\\Z72REF1.TMP",backup[]="B:\\Z72REF1.BAK";
    path[0]=temp[0]=backup[0]=extension_settings_module_drive();
    if (!path[0] || slot>=Z72_REFERENCE_SLOTS || !reference_header_valid(image) || !active(context))
        return 0;
    path[9]=temp[9]=backup[9]=(char)('1'+slot);
    int handle=Z72_CARD_CALL(0x105beb2bu,int,const char *,z72_u32)(temp,0);
    if (handle<0) return 0;
    z72_u32 offset=0;
    while (offset<REFERENCE_BYTES && active(context)) {
        z72_u32 size=REFERENCE_BYTES-offset,actual=0;
        if (size>65536u) size=65536u;
        struct { z72_u32 kind; const void *buffer; z72_u32 capacity; }
            request={1,(const unsigned char *)image+offset,size};
        if (Z72_CARD_CALL(0x105bea79u,z72_u32,int,void *,z72_u32,z72_u32 *)(
                handle,&request,size,&actual) || actual!=size) break;
        offset+=size;
    }
    z72_u32 closed=Z72_CARD_CALL(0x105be9ddu,z72_u32,int)(handle);
    if (closed || offset!=REFERENCE_BYTES || !active(context)) goto cleanup;

    z72_u32 file[10];
    int backed_up=0;
    /* The reader can keep using the previous image during replacement. */
    if (card_open(file,path)) {
        if (!card_close(file)) goto cleanup;
        if (card_open(file,backup)) {
            if (!card_close(file) || Z72_CARD_CALL(0x105beb81u,z72_u32,const char *)(backup))
                goto cleanup;
        }
        if (Z72_CARD_CALL(0x105beb5bu,z72_u32,const char *,const char *)(path,backup)) goto cleanup;
        backed_up=1;
    }
    if (!Z72_CARD_CALL(0x105beb5bu,z72_u32,const char *,const char *)(temp,path)) {
        __atomic_add_fetch(&revisions[slot],1,__ATOMIC_RELEASE);
        if (backed_up || (card_open(file,backup) && card_close(file)))
            Z72_CARD_CALL(0x105beb81u,z72_u32,const char *)(backup);
        return 1;
    }
    if (backed_up) Z72_CARD_CALL(0x105beb5bu,z72_u32,const char *,const char *)(backup,path);
cleanup:
    Z72_CARD_CALL(0x105beb81u,z72_u32,const char *)(temp);
    return 0;
}
