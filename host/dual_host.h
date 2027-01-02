/* SPDX-License-Identifier: MIT */
#ifndef Z72_DUAL_HOST_H
#define Z72_DUAL_HOST_H

#define Z72_HOST_MAX_FILE (4u << 20)
#define Z72_HOST_MAX_MEMORY (12u << 20)
#define Z72_HOST_HEADER 64u

#define Z72_SLAVE_REQUEST 0x5a373253u
#define Z72_SLAVE_AVAILABLE 0x5a373241u
#define Z72_SLAVE_STATE 0xc1017d60u
#define Z72_PEER_BASE 0x40000000u
#define Z72_PEER_SIZE 0x10000000u

enum { Z72_TRANSFER_PENDING, Z72_TRANSFER_DONE, Z72_TRANSFER_ABORTED };
enum { Z72_SLAVE_PENDING = -1, Z72_SLAVE_RECEIVING = -2 };

/* Each record has one writer. The other engine reads through its peer alias. */
struct z72_slave_transfer {
    volatile unsigned int result;
    unsigned int file_size, slot;
    _Alignas(64) unsigned char header[Z72_HOST_HEADER];
};

struct z72_slave_state {
    volatile unsigned int request;
    volatile int status;
    volatile unsigned int image;
};

static inline void z72_clean_to_poc(const volatile void *data, unsigned int size)
{
    if (!size) return;
    unsigned int address = (unsigned int)data;
    unsigned int last = size - 1u > ~0u - address ? ~0u : address + (size - 1u);
    unsigned int p = address & ~31u, end = last & ~31u;
    __asm__ volatile("dsb sy" ::: "memory");
    for (;;) {
        __asm__ volatile("mcr p15,0,%0,c7,c10,1" :: "r"(p) : "memory");
        if (p == end) break;
        p += 32u;
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

static inline void z72_invalidate_from_poc(const volatile void *data, unsigned int size)
{
    if (!size) return;
    unsigned int address = (unsigned int)data;
    unsigned int last = size - 1u > ~0u - address ? ~0u : address + (size - 1u);
    unsigned int p = address & ~31u, end = last & ~31u;
    __asm__ volatile("dsb sy" ::: "memory");
    for (;;) {
        __asm__ volatile("mcr p15,0,%0,c7,c6,1" :: "r"(p) : "memory");
        if (p == end) break;
        p += 32u;
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

#endif
