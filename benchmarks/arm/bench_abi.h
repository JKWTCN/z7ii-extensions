/* SPDX-License-Identifier: MIT */
/* Shared freestanding ABI, anti-DCE, LLVM-MCA marker, and CRC32 helpers
 * for ARMv7 Thumb-2 benchmark kernels.
 */
#ifndef Z72_BENCH_ABI_H
#define Z72_BENCH_ABI_H

#include <stddef.h>
#include <stdint.h>

#define BENCH_DEFAULT_BASE     0x00100000u
#define BENCH_DEFAULT_RAM_SIZE 0x02000000u /* 32 MiB */
#define BENCH_STACK_SIZE       0x00010000u /* 64 KiB */

#if defined(__GNUC__) || defined(__clang__)
#define BENCH_NOINLINE    __attribute__((noinline))
#define BENCH_KEEP        __attribute__((used, noinline))
#define BENCH_USED        __attribute__((used))
#define BENCH_SECTION(s)  __attribute__((section(s)))
#define BENCH_ALIGNED(n)  __attribute__((aligned(n)))
#define BENCH_BARRIER()   __asm__ volatile("" ::: "memory")
#define BENCH_CLOBBER()   __asm__ volatile("" ::: "memory")
#define BENCH_SINK(x)     __asm__ volatile("" : : "g"(x) : "memory")
#define MCA_BEGIN(name)   __asm__ volatile("# LLVM-MCA-BEGIN " #name ::: "memory")
#define MCA_END(name)     __asm__ volatile("# LLVM-MCA-END " #name ::: "memory")
#else
#define BENCH_NOINLINE
#define BENCH_KEEP
#define BENCH_USED
#define BENCH_SECTION(s)
#define BENCH_ALIGNED(n)
#define BENCH_BARRIER()   do { } while (0)
#define BENCH_CLOBBER()   do { } while (0)
#define BENCH_SINK(x)     do { (void)(x); } while (0)
#define MCA_BEGIN(name)   do { } while (0)
#define MCA_END(name)     do { } while (0)
#endif

/* Linker-provided memory map boundaries (defined in bench.ld). */
extern uint8_t __bench_base[];
extern uint8_t __text_start[];
extern uint8_t __text_end[];
extern uint8_t __rodata_start[];
extern uint8_t __rodata_end[];
extern uint8_t __data_start[];
extern uint8_t __data_end[];
extern uint8_t __bss_start[];
extern uint8_t __bss_end[];
extern uint8_t __stack_bottom[];
extern uint8_t __stack_top[];
extern uint8_t __arena_start[];
extern uint8_t __ram_end[];

/* Entry signature implemented by each standalone Unicorn ARM benchmark. */
uint32_t bench_main(uint32_t arg0);

/* Branchless IEEE 802.3 CRC32 (matches zlib.crc32 and bench_common.h).
 * Pass prev=0u for the first chunk; chain subsequent chunks via the return value.
 */
static inline uint32_t bench_crc32_update(uint32_t prev, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t c = prev ^ 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        c ^= (uint32_t)p[i];
        for (int b = 0; b < 8; ++b) {
            uint32_t mask = 0u - (c & 1u);
            c = (c >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return c ^ 0xFFFFFFFFu;
}

static inline uint32_t bench_crc32(const void *data, size_t len)
{
    return bench_crc32_update(0u, data, len);
}

static inline uint32_t bench_crc32_u32(uint32_t prev, uint32_t value)
{
    uint8_t buf[4];
    buf[0] = (uint8_t)(value & 0xFFu);
    buf[1] = (uint8_t)((value >> 8) & 0xFFu);
    buf[2] = (uint8_t)((value >> 16) & 0xFFu);
    buf[3] = (uint8_t)((value >> 24) & 0xFFu);
    return bench_crc32_update(prev, buf, 4u);
}

#endif /* Z72_BENCH_ABI_H */
