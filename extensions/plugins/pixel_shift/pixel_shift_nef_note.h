/* SPDX-License-Identifier: MIT */
enum { NX_GROWTH = 36, NX_EXTRA = 104 };

/* The buffer belongs to the module. Existing file bytes are unaffected until
 * this entire expanded note has been validated and appended successfully. */
static int nx_expand_note(unsigned char *note,z72_u32 size,z72_u32 group,unsigned frame,
                          unsigned shots,int packed_raw)
{
    static const unsigned char header[]={ 'N','i','k','o','n',0,2,0x11,0,0,'I','I',42,0,8,0,0,0 };
    static const unsigned char version[]={'0','1','0','0'};
    if (size<24 || !nx_equal(note,header,sizeof(header))) return 0;
    unsigned char *ifd=note+18;
    z72_u32 end=24+nx_u16(ifd)*NX_ENTRY;
    if (end>size || nx_u32(note+end-4) || nx_entry(ifd,0x51) ||
        nx_entry(ifd,0x56) || nx_entry(ifd,0x5e)) return 0;
    unsigned char *position=nx_entry(ifd,0x54),*preview=nx_entry(ifd,0x11);
    unsigned char *compression=nx_entry(ifd,0x93);
    if (!nx_match(position,7,20) || !nx_match(preview,4,1) || !nx_match(compression,3,1)) return 0;
    unsigned format=nx_u16(compression+8);
    if (format!=NX_RAW_PACKED_14 || !packed_raw) return 0;
    z72_u32 pos=nx_u32(position+8),prev=nx_u32(preview+8);
    if (pos<end-10 || pos>size-30 || prev<end-10 || prev>size-16) return 0;
    if (!nx_equal(note+pos+10,version,4) || !nx_u32(note+pos+18) || !nx_u32(note+pos+26)) return 0;
    unsigned char *preview_ifd=note+prev+10;
    z72_u32 preview_bytes=6+nx_u16(preview_ifd)*NX_ENTRY;
    if (preview_bytes>size-10-prev || nx_u32(preview_ifd+preview_bytes-4) ||
        !nx_relocate(preview_ifd,end,size,0x201,NX_GROWTH) ||
        !nx_relocate(ifd,end,size,0x11,NX_GROWTH)) return 0;
    for (z72_u32 i=size;i>end;--i) note[i+NX_GROWTH-1]=note[i-1];

    z72_u32 data=size+NX_GROWTH;
    nx_insert(ifd,0x51,24,data-10);
    nx_insert(ifd,0x56,16,data+24-10);
    nx_insert(ifd,0x5e,28,data+40-10);
    nx_put(note+end+NX_GROWTH-4,0,4);
    for (unsigned i=0;i<68;++i) note[data+i]=0;
    nx_put(note+data,0x32303130u,4); /* 0102 */
    nx_put(note+data+10,format,2);
    nx_put(note+data+24,0x30303130u,4);
    nx_put(note+data+28,group,4);
    nx_put(note+data+32,frame,4);
    nx_put(note+data+36,1,4);
    nx_put(note+data+40,0x30303130u,4);
    note[data+44]=(unsigned char)(shots==4 ? 1 : shots==8 ? 2 : shots==16 ? 3 : 4);
    note[data+45]=(unsigned char)(shots==8 && frame>4 ? frame+12 : frame);
    return 1;
}
