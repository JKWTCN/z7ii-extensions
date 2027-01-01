/* SPDX-License-Identifier: MIT */
#include "frame_producers.h"
typedef z72_u32 u32;
enum { NATIVE_DONE=0x10269d37u, STANDBY_SLOT=0xb2bcf490u, RECORD_SLOT=0xb2bd0f98u };
static z72_frame_wrapper wrapper;
static u32 completion[2]={NATIVE_DONE,NATIVE_DONE};

#define PRODUCER(name,target) static u32 name(u32 context,u32 a,u32 b,u32 c) \
{ z72_frame_fn fn=(z72_frame_fn)(target); \
  z72_frame_wrapper w=__atomic_load_n(&wrapper,__ATOMIC_ACQUIRE); \
  return w ? w(fn,context,a,b,c) : fn(context,a,b,c); }
PRODUCER(first,0x1026968bu)
PRODUCER(second,0x102697cfu)
PRODUCER(third,0x10269a55u)
PRODUCER(done,NATIVE_DONE)
PRODUCER(standby,__atomic_load_n(&completion[0],__ATOMIC_ACQUIRE))
PRODUCER(record,__atomic_load_n(&completion[1],__ATOMIC_ACQUIRE))
#undef PRODUCER

static const struct { u32 slot,native; z72_frame_fn dispatch; } producers[]={
    {0xb2bcf484u,0x1026968bu,first},{0xb2bd0208u,0x1026968bu,first},
    {0xb2bd0f8cu,0x1026968bu,first},{0xb2bd1e98u,0x1026968bu,first},
    {0xb2bd27bcu,0x1026968bu,first},{0xb2bd49c4u,0x1026968bu,first},
    {0xb2bd3304u,0x102697cfu,second},{0xb2bd3e58u,0x102697cfu,second},
    {0xb2bcfeccu,0x10269a55u,third},{0xb2bc870cu,NATIVE_DONE,done},
    {STANDBY_SLOT,NATIVE_DONE,standby},{0xb2bd0214u,NATIVE_DONE,done},
    {RECORD_SLOT,NATIVE_DONE,record},{0xb2bd1ea4u,NATIVE_DONE,done},
    {0xb2bd27c8u,NATIVE_DONE,done},{0xb2bd3310u,NATIVE_DONE,done},
    {0xb2bd3e64u,NATIVE_DONE,done},{0xb2bd49d0u,NATIVE_DONE,done}
};

void z72_frame_producers_refresh(void)
{
    if (!__atomic_load_n(&wrapper,__ATOMIC_ACQUIRE)) return;
    /* Native table entries are populated again on mode changes. Leave any
     * foreign handler in place, even if it appeared during inspection. */
    for (u32 i=0;i<sizeof(producers)/sizeof(*producers);++i) {
        const u32 native=producers[i].native;
        volatile u32 *slot=(volatile u32 *)producers[i].slot;
        if (__atomic_load_n(slot,__ATOMIC_RELAXED)==native) {
            u32 expected=native;
            __atomic_compare_exchange_n(slot,&expected,(u32)producers[i].dispatch,0,__ATOMIC_RELEASE,__ATOMIC_RELAXED);
        }
    }
}

void z72_frame_producers_bind(z72_frame_wrapper wrap)
{
    __atomic_store_n(&wrapper,wrap,__ATOMIC_RELEASE);
    if (wrap) z72_frame_producers_refresh();
}

/* A movie owner leases the continuation, while the shared dispatcher stays
 * installed. Release a held lease even if firmware has reset the outer slot. */
volatile u32 *z72_frame_target_slot(u32 slot,u32 expected)
{
    if (!__atomic_load_n(&wrapper,__ATOMIC_ACQUIRE) || (slot!=STANDBY_SLOT && slot!=RECORD_SLOT))
        return (volatile u32 *)slot;
    const u32 index=slot==RECORD_SLOT;
    if (expected==NATIVE_DONE) {
        const u32 handler=(u32)(index ? record : standby);
        u32 current=NATIVE_DONE;
        if (!__atomic_compare_exchange_n((volatile u32 *)slot,&current,handler,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)
                && current!=handler) return 0;
    }
    return &completion[index];
}
