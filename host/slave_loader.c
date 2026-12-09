/* SPDX-License-Identifier: MIT */
#include "slave_loader.h"

typedef unsigned char byte;
typedef z72_slave_u32 u32;
typedef __UINTPTR_TYPE__ address;

_Static_assert(sizeof(address)==4, "Z72S requires 32-bit ARM pointers");

enum { HEADER = 64, CRC = 32 };
#define Z72S_MAGIC 0x5332375au
static const struct z72_slave_api api = {Z72_SLAVE_ABI, sizeof(api), Z72_SLAVE_TARGET};

static u32 le32(const byte *p)
{
    return (u32)p[0] | (u32)p[1]<<8 | (u32)p[2]<<16 | (u32)p[3]<<24;
}

static u32 checksum(const byte *file, u32 size)
{
    static const u32 table[16] = {
        0x00000000u, 0x1db71064u, 0x3b6e20c8u, 0x26d930acu,
        0x76dc4190u, 0x6b6b51f4u, 0x4db26158u, 0x5005713cu,
        0xedb88320u, 0xf00f9344u, 0xd6d6a3e8u, 0xcb61b38cu,
        0x9b64c2b0u, 0x86d3d2d4u, 0xa00ae278u, 0xbdbdf21cu
    };
    u32 crc = ~0u;
    for (u32 i=0; i<size; ++i) {
        crc ^= i>=CRC && i<CRC+4 ? 0 : file[i];
        crc = (crc>>4)^table[crc&15];
        crc = (crc>>4)^table[crc&15];
    }
    return ~crc;
}

u32 z72_slave_image_memory(const void *data, u32 size)
{
    const byte *file = data;
    if (!file || size<HEADER || size>Z72_SLAVE_MAX_FILE)
        return 0;
    u32 image_size=le32(file+16), bss=le32(file+20);
    u32 entry=le32(file+24), count=le32(file+28);
    if (le32(file)!=Z72S_MAGIC || le32(file+4)!=Z72_SLAVE_ABI ||
        le32(file+8)!=Z72_SLAVE_TARGET || le32(file+12)!=size ||
        !image_size || (image_size&63) || image_size>size-HEADER ||
        bss>Z72_SLAVE_MAX_MEMORY-image_size || (entry&1) || entry>=image_size ||
        count>(size-HEADER-image_size)/4 || size!=HEADER+image_size+4*count)
        return 0;
    for (u32 i=CRC+4; i<HEADER; ++i)
        if (file[i]) return 0;
    return image_size+bss;
}

enum z72_slave_status z72_slave_load(const void *data, u32 size, void *storage,
                                   u32 capacity, void (*publish)(void *, u32))
{
    const byte *file = data;
    byte *image = storage;
    address source = (address)file, destination = (address)image;
    if (source+size<source) return Z72_SLAVE_BAD_HEADER;
    u32 memory_size=z72_slave_image_memory(file,size);
    if (!memory_size) return Z72_SLAVE_BAD_HEADER;
    const byte *body=file+HEADER;
    if (!image || (destination&63) || capacity<memory_size || !publish ||
        destination+memory_size<destination ||
        (image!=body && destination<source+size && source<destination+memory_size))
        return Z72_SLAVE_BAD_MEMORY;
    if (checksum(file,size)!=le32(file+CRC)) return Z72_SLAVE_BAD_CRC;

    u32 image_size=le32(file+16), entry=le32(file+24), count=le32(file+28);
    const byte *relocs=body+image_size;
    u32 previous=0;
    for (u32 i=0; i<count; ++i) {
        u32 offset=le32(relocs+4*i);
        if ((offset&3) || offset>image_size-4 || (i && offset<=previous) ||
            le32(body+offset)>=memory_size)
            return Z72_SLAVE_BAD_RELOC;
        previous=offset;
    }
    if (image!=body)
        for (u32 i=0; i<image_size; ++i) image[i]=body[i];
    for (u32 i=0; i<count; ++i) {
        u32 offset=le32(relocs+4*i);
        u32 value=(u32)destination+le32(body+offset);
        for (u32 j=0; j<4; ++j) image[offset+j]=(byte)(value>>(8*j));
    }
    /* In-place relocation consumes the table before BSS can overwrite it. */
    for (u32 i=image_size; i<memory_size; ++i) image[i]=0;
    publish(image,memory_size);
    u32 (*entry_point)(const struct z72_slave_api *) =
        (u32 (*)(const struct z72_slave_api *))(destination+entry+1);
    return entry_point(&api) ? Z72_SLAVE_ENTRY_FAILED : Z72_SLAVE_LOADED;
}
