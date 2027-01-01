/* SPDX-License-Identifier: MIT */
#ifndef Z72_AIRDROP_LWIP_CC_H
#define Z72_AIRDROP_LWIP_CC_H

extern unsigned int awdl_tcp_random(void);
#define LWIP_RAND() awdl_tcp_random()
#define LWIP_HOOK_TCP_ISN(local,lp,remote,rp) ((void)(local),awdl_tcp_random())
#define LWIP_DONT_PROVIDE_BYTEORDER_FUNCTIONS
#define LWIP_DECLARE_MEMORY_ALIGNED(name,size) _Alignas(MEM_ALIGNMENT) u8_t name[size]

#if !__STDC_HOSTED__
#include <stddef.h>
#define LWIP_NO_INTTYPES_H 1
#define LWIP_NO_CTYPE_H 1
#define LWIP_NO_UNISTD_H 1
#define LWIP_PLATFORM_DIAG(message) ((void)0)
#define LWIP_PLATFORM_ASSERT(message) ((void)0)
/* def.c declares an optional string search, discarded by --gc-sections. */
int strncmp(const char *,const char *,size_t);
#endif

#endif
