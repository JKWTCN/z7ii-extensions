/* SPDX-License-Identifier: MIT */
#include "send_photo.h"
#include "dcim_index.h"

u32 mta_playback_id(void)
{
    return Z72_CARD_CALL(0x1063c7d5u,u32,u32)(0x3b10u);
}

static int jpeg_path(u32 id,char path[DCIM_PATH_BYTES])
{
    const int format=dcim_photo_path(id,path);
    return format==DCIM_MEDIA_JPEG ||
        (format==DCIM_MEDIA_NEF && (id&15u)<=1u && dcim_file_path(dcim_media_key(id),path)==DCIM_MEDIA_JPEG);
}

int mta_photo_selectable(u32 id)
{
    char path[DCIM_PATH_BYTES];
    return jpeg_path(id,path);
}

static int open_path(struct mta_photo_file *photo,const char *path,char name[MTA_SEND_NAME_BYTES+1],
                     u32 minimum,u32 maximum)
{
    const char *base=path;
    for (const char *p=path;*p;++p) if (*p=='\\') base=p+1;
    u32 length=0;
    while (length<MTA_SEND_NAME_BYTES && base[length]) ++length;
    if (length<5u || base[length] || !card_open(photo->file,path)) return 0;

    const u32 bytes=photo->file[6];
    if (photo->file[7] || bytes<minimum || bytes>maximum) {
        card_close(photo->file);
        return 0;
    }
    for (u32 i=0;i<=length;++i) name[i]=base[i];
    photo->remaining=bytes;
    return 1;
}

int mta_photo_open(struct mta_photo_file *photo,u32 id,char name[MTA_SEND_NAME_BYTES+1])
{
    char path[DCIM_PATH_BYTES];
    return jpeg_path(id,path) && open_path(photo,path,name,4u,MTA_SEND_MAX_BYTES);
}

#ifdef Z72_EXPERIMENTAL_AIRDROP
/* The camera shows a RAW+JPEG pair as one picture, under the ID of either
 * file. Find the other one, and accept it only with the same card, folder
 * and name. */
static int companion(u32 id,const char *path,int wanted,char other[DCIM_PATH_BYTES])
{
    if ((id&15u)>1u || dcim_file_path(dcim_media_key(id)|(wanted==DCIM_MEDIA_NEF),other)!=wanted) return 0;
    u32 length=0,second=0;
    while (path[length]) ++length;
    while (other[second]) ++second;
    if (length!=second) return 0;
    for (u32 i=0;i<length-3u;++i) if (path[i]!=other[i]) return 0; /* All but the extension. */
    return 1;
}

int mta_still_formats(u32 id)
{
    char path[DCIM_PATH_BYTES],other[DCIM_PATH_BYTES];
    const int format=dcim_photo_path(id,path);
    if (format==DCIM_MEDIA_JPEG) return companion(id,path,DCIM_MEDIA_NEF,other) ? 3 : 1;
    if (format==DCIM_MEDIA_NEF) return companion(id,path,DCIM_MEDIA_JPEG,other) ? 3 : 2;
    return 0;
}

static int media_path(u32 id,char path[DCIM_PATH_BYTES],u32 flags)
{
    char shown[DCIM_PATH_BYTES];
    const int format=dcim_photo_path(id,shown);
    if (format==DCIM_MEDIA_MOV || format==DCIM_MEDIA_MP4) {
        if (!(flags&MTA_ALLOW_MOVIES)) return 0;
    } else {
        const int wanted=flags&MTA_WANT_NEF ? DCIM_MEDIA_NEF : DCIM_MEDIA_JPEG;
        if (format!=DCIM_MEDIA_JPEG && format!=DCIM_MEDIA_NEF) return 0;
        if (format!=wanted) return companion(id,shown,wanted,path);
    }
    for (u32 i=0;(path[i]=shown[i]);++i) {}
    return 1;
}

int mta_media_selectable(u32 id,u32 flags)
{
    char path[DCIM_PATH_BYTES];
    return media_path(id,path,flags);
}

int mta_media_open(struct mta_photo_file *photo,u32 id,char name[MTA_SEND_NAME_BYTES+1],u32 flags)
{
    char path[DCIM_PATH_BYTES];
    const u32 limit=flags&MTA_ALLOW_MOVIES ? 0x7fffffffu : MTA_SEND_MAX_BYTES;
    return media_path(id,path,flags) && open_path(photo,path,name,4u,limit);
}
#endif

int mta_photo_read_chunk(struct mta_photo_file *photo,void *buffer,u32 capacity,u32 bytes)
{
    if (!bytes || bytes>photo->remaining || bytes>MTA_SEND_CHUNK || ((u32)buffer&63u) ||
        capacity<((bytes+64u)&~63u)) return -1;
    const int last=bytes==photo->remaining;
    if (!card_read(photo->file,buffer,capacity,bytes,last)) return -1;
    photo->remaining-=bytes;
    return (int)bytes;
}

int mta_photo_close(struct mta_photo_file *photo)
{
    photo->remaining=0;
    return card_close(photo->file);
}
