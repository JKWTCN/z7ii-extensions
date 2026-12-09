/* SPDX-License-Identifier: MIT */
#include "slave_loader.h"
#include "modules.h"

typedef unsigned int u32;
static unsigned char image[512] __attribute__((aligned(64)));
static volatile u32 publications;

static void publish(void *memory, u32 size)
{
    u32 ctr;
    __asm__ volatile("mrc p15, 0, %0, c0, c0, 1" : "=r"(ctr));
    u32 line = 4u << ((ctr>>16)&15u);
    for (u32 offset=0; offset<size; offset+=line) {
        u32 location=(u32)memory+offset;
        __asm__ volatile("mcr p15, 0, %0, c7, c11, 1" :: "r"(location) : "memory");
    }
    u32 zero=0;
    __asm__ volatile("dsb sy\n mcr p15, 0, %0, c7, c1, 0\n dsb sy\n isb sy"
                     :: "r"(zero) : "memory");
    ++publications;
}

static void semihost(u32 operation, const void *argument)
{
    register u32 r0 __asm__("r0") = operation;
    register const void *r1 __asm__("r1") = argument;
    __asm__ volatile("svc #0x123456" : "+r"(r0), "+r"(r1) :: "memory", "cc");
}

static void __attribute__((noreturn)) finish(u32 status, const char *message)
{
    u32 exit_args[] = {0x20026, status};
    semihost(4, message);
    semihost(0x20, exit_args);
    for (;;) __asm__ volatile("wfi");
}

static void reject(const void *file, u32 size, u32 capacity, enum z72_slave_status status)
{
    for (u32 i=0; i<sizeof(image); ++i) image[i]=0xa5;
    if (z72_slave_load(file, size, image, capacity, publish)!=status || publications)
        finish(1, "FAIL invalid input accepted\n");
    for (u32 i=0; i<sizeof(image); ++i)
        if (image[i]!=0xa5) finish(1, "FAIL bad input wrote image\n");
}

static void run(void) __attribute__((used, noreturn));
static void run(void)
{
    const u32 image_size = ok[16] | ((u32)ok[17]<<8);
    reject(master, sizeof(master), sizeof(image), Z72_SLAVE_BAD_HEADER);
    reject(ok, sizeof(ok)-1, sizeof(image), Z72_SLAVE_BAD_HEADER);
    reject(bad_bss, sizeof(bad_bss), sizeof(image), Z72_SLAVE_BAD_HEADER);
    reject(bad_crc, sizeof(bad_crc), sizeof(image), Z72_SLAVE_BAD_CRC);
    reject(bad_offset, sizeof(bad_offset), sizeof(image), Z72_SLAVE_BAD_RELOC);
    reject(duplicate, sizeof(duplicate), sizeof(image), Z72_SLAVE_BAD_RELOC);
    reject(ok, sizeof(ok), image_size+3, Z72_SLAVE_BAD_MEMORY);
    if (z72_slave_load(ok,sizeof(ok),image,sizeof(image),publish)!=Z72_SLAVE_LOADED ||
        publications!=1 || image[image_size]!=0x29 || image[image_size+4]!=0xa5)
        finish(1, "FAIL relocated entry or BSS\n");
    if (z72_slave_load(entry_error,sizeof(entry_error),image,sizeof(image),publish)!=
        Z72_SLAVE_ENTRY_FAILED || publications!=2 || image[image_size]!=0x63)
        finish(1, "FAIL failed entry result or residency\n");
    finish(0, "PASS Z72S valid image, relocation, zeroed BSS, entry failure and 7 rejections\n");
}

void _start(void) __attribute__((naked, noreturn, section(".text.boot")));
void _start(void)
{
    __asm__ volatile("ldr sp, =0x401ff000\n b run");
}
