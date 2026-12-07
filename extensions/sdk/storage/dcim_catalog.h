/* SPDX-License-Identifier: MIT */
#ifndef Z72_DCIM_CATALOG_H
#define Z72_DCIM_CATALOG_H

#include "z72.h"

#define Z72_CATALOG_CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))
enum { DCIM_CF, DCIM_SD, DCIM_CARD_COUNT, DCIM_FOLDER_START=1000 };
struct dcim_folder { z72_u32 card; unsigned short number; };

static inline z72_u32 dcim_id_card(z72_u32 id) { return id>>29; }
static inline z72_u32 dcim_id_folder(z72_u32 id) { return (id>>19)&0x3ffu; }

static inline int dcim_card_id(z72_u32 id)
{
    z72_u32 folder=dcim_id_folder(id);
    return dcim_id_card(id)<DCIM_CARD_COUNT && folder>=100 && folder<DCIM_FOLDER_START;
}

static inline int dcim_previous_folder(z72_u32 card,unsigned short *folder)
{
    unsigned short previous=*folder;
    if (previous<=100) return 0;
    z72_u32 status=Z72_CATALOG_CALL(0x10507d0du,z72_u32,z72_u32,unsigned short *,z72_u32)(card,folder,1);
    return status==0x043a0080u && *folder>=100 && *folder<previous;
}

static inline int dcim_previous_card_folder(struct dcim_folder *folder)
{
    if (dcim_previous_folder(folder->card,&folder->number)) return 1;
    if (folder->card==DCIM_SD) {
        folder->card=DCIM_CF;
        folder->number=DCIM_FOLDER_START;
        if (dcim_previous_folder(folder->card,&folder->number)) return 1;
    }
    folder->number=0;
    return 0;
}

static inline z72_u32 dcim_find_media(z72_u32 card,unsigned short folder,z72_u32 old,z72_u32 direction,
                                      const unsigned short *predicate,z72_u32 formats)
{
    struct {
        unsigned char slot,pad;
        unsigned short folder;
        z72_u32 reserved[2],formats;
        unsigned char sort,groups,extra,padding;
    } query={(unsigned char)card,0,folder,{0,0},formats,7,1,0,0};
    z72_u32 id=old;
    z72_u32 status=Z72_CATALOG_CALL(0x106d3285u,z72_u32,const void *,const void *,z72_u32,z72_u32 *)(
        &query,predicate,direction,&id);
    if (status!=0x042b0080u || dcim_id_card(id)!=card || dcim_id_folder(id)!=folder ||
        (old && (direction ? id>=old : id<=old))) return 0;
    return id;
}

static inline z72_u32 dcim_find_photo(z72_u32 card,unsigned short folder,z72_u32 old,z72_u32 direction,
                                      const unsigned short *predicate)
{
    return dcim_find_media(card,folder,old,direction,predicate,7u|(1u<<5)|(1u<<6));
}
#undef Z72_CATALOG_CALL
#endif
