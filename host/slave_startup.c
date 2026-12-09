/* SPDX-License-Identifier: MIT */
#include "slave_loader.h"

typedef z72_slave_u32 u32;
typedef unsigned char byte;
#define NATIVE(addr, type, ...) ((type (*)(__VA_ARGS__))(addr))

static struct z72_slave_state *const state = (void *)Z72_SLAVE_STATE;

static void publish(void *image, u32 size)
{
    u32 ctr, zero=0;
    __asm__ volatile("mrc p15, 0, %0, c0, c0, 1" : "=r"(ctr));
    u32 line=4u<<((ctr>>16)&15);
    for (u32 i=0; i<size; i+=line) {
        u32 address=(u32)image+i;
        __asm__ volatile("mcr p15, 0, %0, c7, c11, 1" :: "r"(address) : "memory");
    }
    __asm__ volatile("dsb sy\n mcr p15, 0, %0, c7, c1, 0\n dsb sy\n isb"
                     :: "r"(zero) : "memory");
}

static void *allocate(u32 size)
{
    return NATIVE(0x10069db9, void *, u32, u32)(size,0);
}

static void release(void *p)
{
    if (p) NATIVE(0x10069e07, void, void *)(p);
}

static void *align(void *p)
{
    return (void *)(((u32)p+63)&~63u);
}

static int receive_file(void *file, u32 size, const struct z72_slave_transfer *transfer)
{
    z72_clean_to_poc(file,size);
    z72_invalidate_from_poc(file,size);
    state->image=(u32)file;
    __asm__ volatile("dmb sy" ::: "memory");
    state->status=Z72_SLAVE_RECEIVING;
    z72_clean_to_poc(state,sizeof(*state));
    for (u32 attempt=0; attempt<2000; ++attempt) {
        z72_invalidate_from_poc(transfer,32);
        u32 result=transfer->result;
        if (result!=Z72_TRANSFER_PENDING) return result;
        NATIVE(0x10036009, int, u32)(10);
    }
    return Z72_TRANSFER_PENDING;
}

static enum z72_slave_status load_from_master(void)
{
    const struct z72_slave_transfer *transfer=(const void *)state->request;
    z72_invalidate_from_poc(transfer,sizeof(*transfer));
    if (transfer->result!=Z72_TRANSFER_PENDING) return Z72_SLAVE_TRANSFER_FAILED;
    u32 size=transfer->file_size;
    u32 memory=z72_slave_image_memory(transfer->header,size);
    if (!memory || transfer->slot>1) return Z72_SLAVE_BAD_HEADER;

    u32 capacity=memory+Z72_HOST_HEADER;
    if (capacity<size) capacity=size;
    void *allocation=allocate(((capacity+63)&~63u)+63);
    if (!allocation) return Z72_SLAVE_BAD_MEMORY;
    byte *file=align(allocation);
    int result=receive_file(file,size,transfer);
    if (result!=Z72_TRANSFER_DONE) {
        /* The sender may still own the destination if it never signalled. */
        if (result==Z72_TRANSFER_ABORTED) release(allocation);
        state->image=0;
        return Z72_SLAVE_TRANSFER_FAILED;
    }
    z72_invalidate_from_poc(file,size);
    byte *image=file+Z72_HOST_HEADER;
    enum z72_slave_status status=z72_slave_load(file,size,image,memory,publish);
    if (status==Z72_SLAVE_LOADED || status==Z72_SLAVE_ENTRY_FAILED) {
        state->image=(u32)image;
    } else {
        state->image=0;
        release(allocation);
    }
    return status;
}

static void run_loader(void)
{
    state->status=load_from_master();
    z72_clean_to_poc(state,sizeof(*state));
    for (;;) NATIVE(0x1003c5b4, void, void)(); /* tk_ext_tsk */
}

static const struct {
    u32 exinf, attributes;
    void (*entry)(void);
    u32 priority, stack_size, rest[7];
} task = { .attributes=0x41, .entry=run_loader, .priority=80, .stack_size=8192 };

int z72_slave_receive_request(u32 service, const u32 *packet)
{
    if (service!=0x42070001 || !packet || packet[0]!=Z72_SLAVE_REQUEST ||
        (packet[1] & 0xffff00ffu)!=0x00040008u)
        return 0;
    u32 request=packet[2], available=Z72_SLAVE_AVAILABLE;
    if ((request&63) || request<Z72_PEER_BASE ||
        request>Z72_PEER_BASE+Z72_PEER_SIZE-sizeof(struct z72_slave_transfer) ||
        !__atomic_compare_exchange_n(&state->request,&available,request,0,
                                     __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))
        return 1;
    state->status=Z72_SLAVE_PENDING;
    int id=NATIVE(0x1003bc3c, int, const void *)(&task);
    if (id<0) {
        state->status=Z72_SLAVE_TRANSFER_FAILED;
    } else if (NATIVE(0x1003c2f0, int, int, u32)(id,0)<0) {
        state->status=Z72_SLAVE_TRANSFER_FAILED;
    }
    z72_clean_to_poc(state,sizeof(*state));
    return 1;
}
