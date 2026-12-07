/* SPDX-License-Identifier: MIT */
#include "display_packets.h"
#include "features.h"

typedef z72_u32 u32;
typedef u32 (*handler)(void *,u32,u32,u32);
#define PRIMARY_SLOT ((volatile u32 *)0xb1d02098u)
#define SECONDARY_SLOT ((volatile u32 *)0xb1d0da44u)
#define PRIMARY_NATIVE ((handler)0x104d80cfu)
#define SECONDARY_NATIVE ((handler)0x10445713u)
static int requested;

/* The queue owns each packet through native completion. Observers may edit
 * their descriptor in place and must not retain or replace the packet. */
static void observe(enum z72_display_channel channel,void *message)
{
    for (u32 i=0;i<Z72_FEATURE_COUNT;++i) {
        const struct z72_feature *f=z72_feature_registry[i];
        if (f->before_display_packet) f->before_display_packet(channel,message);
    }
}

static u32 primary(void *message,u32 a,u32 b,u32 c)
{
    observe(Z72_DISPLAY_PRIMARY,message);
    return PRIMARY_NATIVE(message,a,b,c);
}

static u32 secondary(void *message,u32 a,u32 b,u32 c)
{
    observe(Z72_DISPLAY_SECONDARY,message);
    for (u32 i=0;i<Z72_FEATURE_COUNT;++i) {
        const struct z72_feature *f=z72_feature_registry[i];
        if (f->consume_secondary_packet && f->consume_secondary_packet(message)) return 1;
    }
    /* Native completion can hand the message back to its producer. Snapshot
     * the command before forwarding and never dereference it afterwards. */
    u32 address=(u32)message;
    u32 command=(!(address&3u) && address>=0xb0000000u && address<=0xc0000000u-24u)
        ? ((const volatile u32 *)message)[4] : 0;
    u32 result=SECONDARY_NATIVE(message,a,b,c);
    for (u32 i=0;i<Z72_FEATURE_COUNT;++i) {
        const struct z72_feature *f=z72_feature_registry[i];
        if (f->after_secondary_packet) f->after_secondary_packet(command,result);
    }
    return result;
}

int z72_display_packets_ready(void)
{
    for (u32 i=0;i<Z72_FEATURE_COUNT;++i)
        if (z72_feature_registry[i]->before_display_packet || z72_feature_registry[i]->consume_secondary_packet ||
            z72_feature_registry[i]->after_secondary_packet) requested=1;
    return !requested || (*PRIMARY_SLOT==(u32)PRIMARY_NATIVE && *SECONDARY_SLOT==(u32)SECONDARY_NATIVE);
}

void z72_display_packets_install(void)
{
    if (!requested) return;
    __atomic_store_n(PRIMARY_SLOT,(u32)primary,__ATOMIC_RELEASE);
    __atomic_store_n(SECONDARY_SLOT,(u32)secondary,__ATOMIC_RELEASE);
}
