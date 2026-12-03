/* SPDX-License-Identifier: MIT */
#ifndef Z72_HOST_VERSION_H
#define Z72_HOST_VERSION_H
#include "z72.h"

static inline z72_u32 z72_host_code_hash(z72_u32 size)
{
    const volatile unsigned char *code=(const volatile unsigned char *)0x12497b78u;
    z72_u32 hash=2166136261u;
    /* FNV-1a over the appended host code, excluding the member CRC. */
    for (z72_u32 i=0;i<size;++i) hash=(hash^code[i])*16777619u;
    return hash;
}

enum z72_host_revision {
    Z72_HOST_UNKNOWN, Z72_HOST_R1, Z72_HOST_R2, Z72_HOST_R3, Z72_HOST_R4
};

static inline enum z72_host_revision z72_host_detect(void)
{
    const volatile z72_u32 *hook=(const volatile z72_u32 *)0x1044e010u;
    if (hook[0]!=0xf000f8dfu || hook[1]!=0x12497b79u)
        return Z72_HOST_UNKNOWN;

    const z72_u32 copy_size=*(const volatile z72_u32 *)0x1002c020u;
    if (copy_size==0xaedb8u) {
        if (z72_host_code_hash(1664u)==0x52f92a4du) return Z72_HOST_R1;
        if (z72_host_code_hash(1676u)==0xd67cce8bu) return Z72_HOST_R2;
    }
    if (copy_size==0xaedc0u) {
        if (z72_host_code_hash(1668u)==0x53d71e97u) return Z72_HOST_R3;
        if (z72_host_code_hash(2316u)==0xb1473216u) return Z72_HOST_R4;
    }
    return Z72_HOST_UNKNOWN;
}

enum { Z72_LOAD_SLOT_UNKNOWN=-1, Z72_LOAD_SLOT_CFB, Z72_LOAD_SLOT_SD };

/* Read only after identifying the release r4 host. */
static inline int z72_r4_load_slot(void)
{
    const volatile z72_u32 *anchor=(const volatile z72_u32 *)0xb18aedb8u;
    const z72_u32 state=anchor[0];
    if (state && !(state&3u) && (state^anchor[1])==~0u) {
        /* The worker records the slot before calling the module entry. */
        const volatile z72_u32 *diagnostics=(const volatile z72_u32 *)(state+48u);
        enum { VERSION, SIZE, SLOT=7, ATTEMPTS };
        if (diagnostics[VERSION]==1u && diagnostics[SIZE]==144u && diagnostics[ATTEMPTS]) {
            const z72_u32 slot=diagnostics[SLOT];
            if (slot<=Z72_LOAD_SLOT_SD) return (int)slot;
        }
    }
    return Z72_LOAD_SLOT_UNKNOWN;
}

static inline const unsigned short *z72_r4_host_label(void)
{
    const int slot=z72_r4_load_slot();
    if (slot==Z72_LOAD_SLOT_SD) return u"Host: 1.70-r4 | BIN: SD";
    if (slot==Z72_LOAD_SLOT_CFB) return u"Host: 1.70-r4 | BIN: CFB";
    return u"Host: 1.70-r4 | BIN: unknown";
}

static inline const unsigned short *z72_host_version_label(void)
{
    switch (z72_host_detect()) {
    case Z72_HOST_R1: return u"Host: 1.70-r1";
    case Z72_HOST_R2: return u"Host: 1.70-r2";
    case Z72_HOST_R3: return u"Host: 1.70-r3";
    case Z72_HOST_R4: return z72_r4_host_label();
    default: return u"Host: unknown";
    }
}
#endif
