/* SPDX-License-Identifier: MIT */
#include "inline_call.h"

typedef z72_u32 u32;
#define WORD(a) (*(volatile u32 *)(a))
#define HALF(a) (*(volatile unsigned short *)(a))

enum { EXEC_BASE=0x10000000u, WRITE_BASE=0xbaa00000u, CODE_BYTES=0x900000u,
       TABLE=0xb2b74000u, LOAD_PC=0xf000f8dfu, SPIN_LIMIT=600000u };
enum { WAITING=1, PARKED, RELEASE, FINISHED };
static u32 busy,sequence,state;

static u32 core_id(void)
{
    u32 value;
    __asm__ volatile("mrc p15,0,%0,c0,c0,5" : "=r"(value));
    return value&255u;
}

static u32 mask_interrupts(void)
{
    u32 saved;
    __asm__ volatile("mrs %0,cpsr\n cpsid if\n isb sy" : "=r"(saved) :: "memory");
    return saved;
}

static void restore_interrupts(u32 saved)
{
    __asm__ volatile("msr cpsr_c,%0\n isb sy" :: "r"(saved) : "memory");
}

static int code_table(void)
{
    u32 ttbr,ttbcr,sctlr,dacr;
    __asm__ volatile("mrc p15,0,%0,c2,c0,0\n mrc p15,0,%1,c2,c0,2\n"
                     "mrc p15,0,%2,c1,c0,0\n mrc p15,0,%3,c3,c0,0"
                     : "=r"(ttbr),"=r"(ttbcr),"=r"(sctlr),"=r"(dacr));
    return !ttbcr && (ttbr&~0x3fffu)==TABLE && (sctlr&1u) && (dacr&12u)==4u;
}

static u32 alias(u32 address) { return WRITE_BASE+address-EXEC_BASE; }

static int mapped(u32 address)
{
    if (address<EXEC_BASE || address>=EXEC_BASE+CODE_BYTES) return 0;
    const volatile u32 *table=(const volatile u32 *)TABLE;
    u32 physical=alias(address)&~0xfffffu;
    return table[address>>20]==(physical|0xc426u) &&
           table[physical>>20]==(physical|0x14426u);
}

static void sync_fetch(void)
{
    u32 zero=0;
    __asm__ volatile("dsb sy\n mcr p15,0,%0,c7,c5,0\n mcr p15,0,%0,c7,c5,6\n dsb sy\n isb sy"
                     :: "r"(zero) : "memory");
}

static void publish(u32 address,u32 bytes)
{
    /* A halfword-aligned Thumb-2 entry can straddle two cache lines. */
    for (u32 line=address&~31u;line<address+bytes;line+=32u)
        __asm__ volatile("mcr p15,0,%0,c7,c10,1" :: "r"(line) : "memory");
    sync_fetch();
}

static int change(u32 previous,u32 next)
{
    return __atomic_compare_exchange_n(&state,&previous,next,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
}

static void park_peer(void *argument)
{
    u32 saved=mask_interrupts(),token=(u32)argument;
    if (code_table() && change(token|WAITING,token|PARKED)) {
        while (__atomic_load_n(&state,__ATOMIC_ACQUIRE)==(token|PARKED)) {}
        sync_fetch();
        __atomic_store_n(&state,token|FINISHED,__ATOMIC_RELEASE);
    }
    restore_interrupts(saved);
}

static int park(u32 token)
{
    u32 core=core_id();
    if (core>=2 || ((u32 (*)(void))0x1011ff88u)()!=(1u<<(core^1u))) return 0;
    __atomic_store_n(&state,token|WAITING,__ATOMIC_RELEASE);
    /* The native sender waits for acceptance. The callback remains parked
     * until the writer completes publication or rolls back. */
    ((void (*)(void (*)(void *),void *,u32,u32))0x1011fec0u)(park_peer,(void *)token,0,0);
    for (u32 i=0;i<SPIN_LIMIT;++i)
        if (__atomic_load_n(&state,__ATOMIC_ACQUIRE)==(token|PARKED)) return 1;
    return !change(token|WAITING,0);
}

static u32 branch(u32 site,u32 destination,int link)
{
    u32 delta=destination-site-4,sign=(delta>>24)&1u;
    return (0xf000u|(sign<<10)|((delta>>12)&0x3ffu)) |
        (((link ? 0xd000u : 0x9000u)|((1u^((delta>>23)&1u)^sign)<<13)|((1u^((delta>>22)&1u)^sign)<<11)|
          ((delta>>1)&0x7ffu))<<16);
}

static u32 code_word(u32 address)
{
    if (!(address&3u)) return WORD(address);
    return (u32)HALF(address)|((u32)HALF(address+2u)<<16);
}

static int same(u32 address,u32 value)
{
    return code_word(address)==value && code_word(alias(address))==value;
}

static void write_site(u32 address,u32 value)
{
    u32 writable=alias(address);
    /* Both cores are in the patch transaction, with interrupts masked. */
    if (writable&3u) {
        HALF(writable)=(unsigned short)value;
        HALF(writable+2u)=(unsigned short)(value>>16);
    } else {
        WORD(writable)=value;
    }
    publish(writable,4);
}

/* Runs change_code with interrupts masked and the other core parked, so
 * neither core executes the code being changed. */
static enum z72_inline_result with_peer_parked(enum z72_inline_result (*change_code)(const void *),
                                               const void *context)
{
    if (__atomic_exchange_n(&busy,1,__ATOMIC_ACQUIRE)) return Z72_INLINE_BUSY;
    u32 saved=mask_interrupts();
    u32 token=(++sequence)<<3;
    enum z72_inline_result result=Z72_INLINE_BUSY;
    if (park(token)) {
        result=change_code(context);
        /* A branch island lives with its callback. A peer interrupted after
         * taking the branch can still finish it after restoration. */
        __atomic_store_n(&state,token|RELEASE,__ATOMIC_RELEASE);
        while (__atomic_load_n(&state,__ATOMIC_ACQUIRE)!=(token|FINISHED)) {}
    }
    restore_interrupts(saved);
    __atomic_store_n(&busy,0,__ATOMIC_RELEASE);
    return result;
}

struct branch_change {
    const struct z72_inline_site *patch;
    u32 target,previous,next;
    int install;
};

static enum z72_inline_result change_branch(const void *context)
{
    const struct branch_change *change=context;
    const u32 site=change->patch->site,island=change->patch->island,target=change->target;
    int bridge=same(island,LOAD_PC) && same(island+4u,target);
    if (!same(site,change->previous) || !same(site+4u,change->patch->continuation) ||
        !(bridge || (change->install && same(island,0) && same(island+4u,0))))
        return Z72_INLINE_MISMATCH;
    if (!bridge) {
        WORD(alias(island+4u))=target;
        WORD(alias(island))=LOAD_PC;
        publish(alias(island),8);
        if (!same(island,LOAD_PC) || !same(island+4u,target)) return Z72_INLINE_MISMATCH;
    }
    write_site(site,change->next);
    if (same(site,change->next)) return Z72_INLINE_READY;
    write_site(site,change->previous);
    return Z72_INLINE_MISMATCH;
}

static enum z72_inline_result modify(const struct z72_inline_site *patch,u32 target,int install,int link)
{
    const u32 site=patch->site,island=patch->island;
    const u32 branch_kind=patch->original&0xd000f800u;
    const int narrow_prologue=(patch->original&0xff00ff00u)==0x4600b500u;
    if (!(target&1u) || (site&1u) || (island&7u) || !code_table() ||
        !mapped(site) || !mapped(site+7u) || !mapped(island) || !mapped(island+7u) ||
        (link ? branch_kind!=0xd000f000u :
         ((patch->original&0xffffu)!=0xe92du && !narrow_prologue)))
        return Z72_INLINE_MISMATCH;

    /* The entire checked code cache fits within the signed branch range. */
    const u32 redirect=branch(site,island,link);
    const struct branch_change change={
        patch,target,install ? patch->original : redirect,install ? redirect : patch->original,install
    };
    return with_peer_parked(change_branch,&change);
}

struct word_change { u32 address,expected,value; };

static enum z72_inline_result change_word(const void *context)
{
    const struct word_change *change=context;
    if (!same(change->address,change->expected)) return Z72_INLINE_MISMATCH;
    write_site(change->address,change->value);
    if (same(change->address,change->value)) return Z72_INLINE_READY;
    write_site(change->address,change->expected);
    return Z72_INLINE_MISMATCH;
}

enum z72_inline_result z72_inline_code_install(u32 address,u32 expected,u32 value)
{
    if ((address&1u) || !code_table() || !mapped(address) || !mapped(address+3u)) return Z72_INLINE_MISMATCH;
    if (same(address,value)) return Z72_INLINE_READY;
    const struct word_change change={address,expected,value};
    return with_peer_parked(change_word,&change);
}

/* A literal-pool word is read as data, so one aligned store through the
 * writable alias replaces it atomically; no core needs parking. */
enum z72_inline_result z72_inline_literal_install(u32 address,u32 expected,u32 value)
{
    if ((address&3u) || !code_table() || !mapped(address)) return Z72_INLINE_MISMATCH;
    if (same(address,value)) return Z72_INLINE_READY;
    if (!same(address,expected)) return Z72_INLINE_MISMATCH;
    __atomic_store_n(&WORD(alias(address)),value,__ATOMIC_RELEASE);
    publish(alias(address),4);
    return same(address,value) ? Z72_INLINE_READY : Z72_INLINE_MISMATCH;
}

enum z72_inline_result z72_inline_call_install(const struct z72_inline_site *site,u32 target)
{
    return modify(site,target,1,1);
}

enum z72_inline_result z72_inline_call_restore(const struct z72_inline_site *site,u32 target)
{
    return modify(site,target,0,1);
}

enum z72_inline_result z72_inline_entry_install(const struct z72_inline_site *site,u32 target)
{
    return modify(site,target,1,0);
}

enum z72_inline_result z72_inline_entry_restore(const struct z72_inline_site *site,u32 target)
{
    return modify(site,target,0,0);
}
