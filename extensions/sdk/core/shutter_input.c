/* SPDX-License-Identifier: MIT */
#include "features.h"
#include "shutter_input.h"

enum { INPUT_SLOT=0xb23f7df8u, INPUT_NATIVE=0x10228c95u, INPUT_CALLBACKS=0xb23f7d94u };
#define WORD(a) (*(volatile z72_u32 *)(a))

void z72_shutter_notify(z72_u32 event)
{
    for (z72_u32 i=0;i<Z72_FEATURE_COUNT;++i) {
        if (z72_feature_registry[i]->observe_shutter)
            z72_feature_registry[i]->observe_shutter(event);
    }
}

static int consumed(z72_u32 event)
{
    for (z72_u32 i=0;i<Z72_FEATURE_COUNT;++i) {
        const struct z72_feature *feature=z72_feature_registry[i];
        if (feature->consume_shutter && feature->consume_shutter(event)) return 1;
    }
    return 0;
}

static int filtered(z72_u32 event,z72_u32 index)
{
    for (z72_u32 i=0;i<Z72_FEATURE_COUNT;++i) {
        const struct z72_feature *feature=z72_feature_registry[i];
        if (feature->filter_shutter && feature->filter_shutter(event,index)) return 1;
    }
    return 0;
}

void z72_shutter_replay(z72_u32 flags)
{
    ((void (*)(z72_u32))INPUT_NATIVE)(flags);
}

/* Match the native ascending order: finish each physical edge before
 * resolving the next callback. The upper flags go straight to firmware. */
static void dispatch(z72_u32 flags)
{
    for (z72_u32 bits=flags&0xffffu;bits;bits&=bits-1) {
        z72_u32 index=__builtin_ctz(bits),event=WORD(INPUT_CALLBACKS+4*index);
        if (consumed(event)) continue;
        z72_shutter_notify(event);
        if (!filtered(event,index)) z72_shutter_replay(1u<<index);
    }
    if (flags&0xffff0000u) z72_shutter_replay(flags&0xffff0000u);
}

int z72_shutter_input_active(void)
{
    return WORD(INPUT_SLOT)==(z72_u32)dispatch;
}

int z72_shutter_input_ready(void)
{
    z72_u32 slot=WORD(INPUT_SLOT);
    return (slot==INPUT_NATIVE || slot==(z72_u32)dispatch) && WORD(INPUT_NATIVE-1u)==0x41f0e92du;
}

int z72_shutter_input_install(void)
{
    z72_u32 expected=INPUT_NATIVE;
    return __atomic_compare_exchange_n((volatile z72_u32 *)INPUT_SLOT,&expected,(z72_u32)dispatch,
                                       0,__ATOMIC_RELEASE,__ATOMIC_RELAXED) || expected==(z72_u32)dispatch;
}
