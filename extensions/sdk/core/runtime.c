/* SPDX-License-Identifier: MIT */
#include "z72.h"

/* Clang lowers aligned structure copies to these Arm EABI entry points. */
void __aeabi_memcpy4(void *dst,const void *src,z72_u32 size)
{
#ifdef Z72_SUBJECT_AF_SLAVE
    unsigned char *out=dst;
    const unsigned char *in=src;
    z72_u32 blocks=(((z72_u32)dst|(z72_u32)src)&3u) ? 0 : size/32u;
    size-=blocks*32u;
    /* Merge rows are tens of kilobytes. Move eight words at a time. */
    if (blocks) __asm__ volatile("1: ldmia.w %1!, {r3-r6,r8-r10,r12}\n stmia.w %0!, {r3-r6,r8-r10,r12}\n"
                                 " subs %2, #1\n bne 1b" : "+r"(out),"+r"(in),"+r"(blocks) ::
                                 "r3","r4","r5","r6","r8","r9","r10","r12","cc","memory");
    for (z72_u32 i=0;i<size;++i) out[i]=in[i];
#else
    ((void *(*)(void *,const void *,z72_u32))0x10360facu)(dst,src,size);
#endif
}
void __aeabi_memcpy8(void *dst,const void *src,z72_u32 size)
    __attribute__((alias("__aeabi_memcpy4")));

void __aeabi_memclr8(void *ptr,z72_u32 size)
{
#ifdef Z72_SUBJECT_AF_SLAVE
    unsigned char *out=ptr;
    if (!((z72_u32)out&3u)) {
        z72_u32 blocks=size/32u;
        size-=blocks*32u;
        if (blocks) __asm__ volatile(
            "movs r3, #0\n movs r4, #0\n movs r5, #0\n movs r6, #0\n"
            "mov r8, r3\n mov r9, r3\n mov r10, r3\n mov r12, r3\n"
            "1: stmia.w %0!, {r3-r6,r8-r10,r12}\n"
            " subs %1, #1\n bne 1b" : "+l"(out),"+l"(blocks) ::
            "r3","r4","r5","r6","r8","r9","r10","r12","cc","memory");
        while (size>=4u) {
            *(volatile z72_u32 *)(void *)out=0;
            out+=4u;
            size-=4u;
        }
    }
    while (size--) *(volatile unsigned char *)out++=0;
#else
    ((void (*)(void *,z72_u32))0x10361035u)(ptr,size);
#endif
}

void __aeabi_memclr4(void *ptr,z72_u32 size)
    __attribute__((alias("__aeabi_memclr8")));
