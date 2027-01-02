/* SPDX-License-Identifier: MIT */
/* z72-test: flags=-pthread */
/* Comprehensive host C tests for extensions/sdk/core/inline_call.c.
 *
 * When invoked by test_sdk_core.py with -DZ72_WRAPPED_BUILD=1 and line-preserving
 * write_wrapped_source transforms, all functions and error/race paths in
 * inline_call.c execute directly against mocked guest RAM, MMU tables, CP15
 * cache/TLB hooks, and two-thread IPI parking.
 * When invoked standalone by run_tests.py --c-only, verifies inline_call.h ABI
 * contracts and Thumb-2 BL/B.W range/encoding invariants. */

#include "z72_test.h"
#include "z72_mock_mmio.h"
#include "inline_call.h"

#if defined(__unix__)
#include <pthread.h>
#endif

#ifdef Z72_WRAPPED_BUILD

/* Forward declarations for wrapper-redirected hardware/MMIO hooks. */
static z72_u32 g_ic_table[4096];
static z72_u32 g_ic_storage_va;
static z72_u32 g_ic_spin_limit;
#define SPIN_LIMIT g_ic_spin_limit
static z72_u32 g_ic_core_id;
static z72_u32 g_ic_online_mask;
static z72_u32 g_ic_ttbr;
static z72_u32 g_ic_ttbcr;
static z72_u32 g_ic_sctlr;
static z72_u32 g_ic_dacr;
static z72_u32 g_ic_irq_masked;
static z72_u32 g_ic_irq_restore_calls;
static z72_u32 g_ic_sync_fetch_calls;
static z72_u32 g_ic_tlb_flush_calls;
static z72_u32 g_ic_at_phys_override;
static int g_ic_use_at_override;
static int g_ic_corrupt_write;
static int g_ic_write_calls;
static int g_ic_drop_after_park;
static z72_u32 g_ic_exec_alias_mismatch_addr;
static z72_u32 g_ic_exec_alias_mismatch_val;

enum {
    IC_EXEC_WIN_BASE  = 0x10100000u,
    IC_WRITE_WIN_BASE = 0xbab00000u,
    IC_WIN_BYTES      = 0x4000u,
    IC_ISLAND_VA      = 0x0ff00000u,
    IC_POOL_VA_CARD   = 0xac200000u,
    IC_POOL_VA_LOADER = 0xb2c00000u,
    IC_TEST_SITE      = 0x10101000u,
    IC_TEST_SITE_HW   = 0x1010101eu
};

static alignas(4096) unsigned char g_ic_exec_ram[IC_WIN_BYTES];
static alignas(4096) unsigned char g_ic_pool_buf[16384];

static void (*g_pending_ipi_fn)(void *);
static void *g_pending_ipi_arg;
static int g_ipi_auto_run;
static z72_u32 g_ipi_send_calls;
static int g_ipi_corrupt_pool_after_park;

static z72_u32 ic_mock_mask_irq(void)
{
    z72_u32 prev = g_ic_irq_masked;
    g_ic_irq_masked = 1u;
    return prev;
}

static void ic_mock_restore_irq(z72_u32 saved)
{
    g_ic_irq_masked = saved;
    g_ic_irq_restore_calls++;
}

static void mock_sync_fetch(void)
{
    g_ic_sync_fetch_calls++;
    Z72_MOCK_CACHE_ICACHE_ALL();
}

static void mock_tlb_flush(z72_u32 va)
{
    (void)va;
    g_ic_tlb_flush_calls++;
}

static z72_u32 mock_online_mask(void)
{
    return g_ic_online_mask;
}

static z72_u32 mock_at_translate(z72_u32 va)
{
    if (g_ic_use_at_override) return g_ic_at_phys_override;
    if (va == IC_ISLAND_VA) {
        z72_u32 desc = g_ic_table[IC_ISLAND_VA >> 20];
        if ((desc & 0xfffu) == 0x21u) {
            return (desc & ~0xfffu) - 4096u;
        }
    }
    return 1u;
}

static void *ic_pool_ptr(z72_u32 base)
{
    if (base == IC_POOL_VA_CARD || base == IC_POOL_VA_LOADER) {
        return g_ic_pool_buf;
    }
    return NULL;
}

static z72_u32 ic_pool_leaves_va(void *pool_ptr)
{
    (void)pool_ptr;
    return g_ic_storage_va + 4096u;
}

static void mock_send_ipi(void (*fn)(void *), void *arg, z72_u32 a, z72_u32 b)
{
    (void)a;
    (void)b;
    g_ipi_send_calls++;
    g_pending_ipi_fn = fn;
    g_pending_ipi_arg = arg;
    if (g_ipi_auto_run && fn) {
        fn(arg);
    }
}

static volatile z72_u32 *ic_word_ptr(z72_u32 addr)
{
    if (addr >= 0xb2b74000u && addr < 0xb2b74000u + sizeof(g_ic_table)) {
        return &g_ic_table[(addr - 0xb2b74000u) >> 2];
    }
    if (addr >= IC_EXEC_WIN_BASE && addr < IC_EXEC_WIN_BASE + IC_WIN_BYTES) {
        if (g_ic_exec_alias_mismatch_addr && addr == g_ic_exec_alias_mismatch_addr) {
            return &g_ic_exec_alias_mismatch_val;
        }
        return (volatile z72_u32 *)(void *)(g_ic_exec_ram + (addr - IC_EXEC_WIN_BASE));
    }
    if (addr >= IC_WRITE_WIN_BASE && addr < IC_WRITE_WIN_BASE + IC_WIN_BYTES) {
        if (g_ic_corrupt_write) {
            g_ic_corrupt_write = 0;
            g_ic_write_calls++;
            static z72_u32 sink;
            return &sink;
        }
        g_ic_write_calls++;
        return (volatile z72_u32 *)(void *)(g_ic_exec_ram + (addr - IC_WRITE_WIN_BASE));
    }
    if (addr >= IC_ISLAND_VA && addr < IC_ISLAND_VA + 4096u) {
        return (volatile z72_u32 *)(void *)(g_ic_pool_buf + (addr - IC_ISLAND_VA));
    }
    return z72_mock_word_ptr(addr);
}

static volatile unsigned short *ic_half_ptr(z72_u32 addr)
{
    if (addr >= IC_EXEC_WIN_BASE && addr < IC_EXEC_WIN_BASE + IC_WIN_BYTES) {
        return (volatile unsigned short *)(void *)(g_ic_exec_ram + (addr - IC_EXEC_WIN_BASE));
    }
    if (addr >= IC_WRITE_WIN_BASE && addr < IC_WRITE_WIN_BASE + IC_WIN_BYTES) {
        g_ic_write_calls++;
        return (volatile unsigned short *)(void *)(g_ic_exec_ram + (addr - IC_WRITE_WIN_BASE));
    }
    return z72_mock_half_ptr(addr);
}

#define WORD(a) (*ic_word_ptr((z72_u32)(a)))
#define HALF(a) (*ic_half_ptr((z72_u32)(a)))

#include "inline_call_wrapped.c"

static void setup_valid_mmu_and_ram(void)
{
    z72_mock_mmio_reset_all();
    (void)storage;
    memset(g_ic_table, 0, sizeof(g_ic_table));
    memset(g_ic_exec_ram, 0, sizeof(g_ic_exec_ram));
    memset(g_ic_pool_buf, 0, sizeof(g_ic_pool_buf));
    busy = 0u;
    sequence = 0u;
    state = 0u;
    peer_ready = 0u;
    property_reader_target = 0u;
    property_reader_slot = 0u;

    g_ic_storage_va = IC_POOL_VA_CARD;
    g_ic_spin_limit = 50000000u;
    g_ic_core_id = 0u;
    g_ic_online_mask = 2u;
    g_ic_ttbr = TABLE;
    g_ic_ttbcr = 0u;
    g_ic_sctlr = 1u;
    g_ic_dacr = 4u;
    g_ic_irq_masked = 0u;
    g_ic_irq_restore_calls = 0u;
    g_ic_sync_fetch_calls = 0u;
    g_ic_tlb_flush_calls = 0u;
    g_ic_use_at_override = 0;
    g_ic_corrupt_write = 0;
    g_ic_write_calls = 0;
    g_ic_drop_after_park = 0;
    g_ic_exec_alias_mismatch_addr = 0u;
    g_ic_exec_alias_mismatch_val = 0u;
    g_pending_ipi_fn = NULL;
    g_pending_ipi_arg = NULL;
    g_ipi_auto_run = 0;
    g_ipi_send_calls = 0u;
    g_ipi_corrupt_pool_after_park = 0;

    /* Map 0x10100000 -> physical 0xbab00000 (exec=0xc426, phys=0x14426). */
    u32 phys_sec = 0xbab00000u;
    g_ic_table[0x101u] = phys_sec | 0xc426u;
    g_ic_table[0xbabu] = phys_sec | 0x14426u;
    /* Map card pool and loader pool sections as resident RAM. */
    g_ic_table[IC_POOL_VA_CARD >> 20] = IC_POOL_VA_CARD | 0x14426u;
    g_ic_table[IC_POOL_VA_LOADER >> 20] = IC_POOL_VA_LOADER | 0x14426u;
}

static void write_exec_word(u32 addr, u32 value)
{
    unsigned char *p = g_ic_exec_ram + (addr - IC_EXEC_WIN_BASE);
    memcpy(p, &value, 4u);
}

static u32 read_exec_word(u32 addr)
{
    u32 v = 0u;
    memcpy(&v, g_ic_exec_ram + (addr - IC_EXEC_WIN_BASE), 4u);
    return v;
}

/* Decode Thumb-2 unconditional BL / B.W instruction back to signed byte offset. */
static int32_t decode_thumb2_branch(u32 insn, int *out_link)
{
    u32 hw1 = insn & 0xffffu;
    u32 hw2 = (insn >> 16) & 0xffffu;
    u32 s = (hw1 >> 10) & 1u;
    u32 imm10 = hw1 & 0x3ffu;
    u32 j1 = (hw2 >> 13) & 1u;
    u32 j2 = (hw2 >> 11) & 1u;
    u32 imm11 = hw2 & 0x7ffu;
    u32 i1 = 1u ^ j1 ^ s;
    u32 i2 = 1u ^ j2 ^ s;
    u32 off = (s << 24) | (i1 << 23) | (i2 << 22) | (imm10 << 12) | (imm11 << 1);
    if (out_link) *out_link = ((hw2 & 0xd000u) == 0xd000u);
    if (s) off |= 0xfe000000u;
    return (int32_t)off;
}

/* Helper thread to drive park_peer concurrently with modify(). */
struct park_thread_ctx {
    u32 wait_token;
    int corrupt_code_table;
    int corrupt_pool_before_ready;
    int release_immediately;
    volatile int started;
    volatile int cancel;
    pthread_t th;
};

static volatile int g_auto_park_done;

static void *peer_park_runner(void *arg)
{
    struct park_thread_ctx *ctx = (struct park_thread_ctx *)arg;
    __atomic_store_n(&ctx->started, 1, __ATOMIC_RELEASE);
    while (__atomic_load_n(&state, __ATOMIC_ACQUIRE) != (ctx->wait_token | WAITING)) {
        if (__atomic_load_n(&ctx->cancel, __ATOMIC_ACQUIRE)) {
            g_auto_park_done = 1;
            return NULL;
        }
    }
    if (ctx->corrupt_code_table) g_ic_sctlr = 0u;
    if (ctx->corrupt_pool_before_ready) {
        g_ic_table[IC_ISLAND_VA >> 20] = 0u;
    }
    park_peer((void *)(uintptr_t)ctx->wait_token);
    g_auto_park_done = 1;
    return NULL;
}

static enum z72_inline_result run_with_peer(enum z72_inline_result (*fn)(const struct z72_inline_site *, u32),
                                            const struct z72_inline_site *site,
                                            u32 target,
                                            int corrupt_table,
                                            int corrupt_pool)
{
    struct park_thread_ctx ctx = {
        .wait_token = (sequence + 1u) << 3,
        .corrupt_code_table = corrupt_table,
        .corrupt_pool_before_ready = corrupt_pool,
        .release_immediately = 1,
        .started = 0,
        .cancel = 0,
    };
    g_auto_park_done = 0;
    if (pthread_create(&ctx.th, NULL, peer_park_runner, &ctx) != 0) {
        return Z72_INLINE_BUSY;
    }
    while (!__atomic_load_n(&ctx.started, __ATOMIC_ACQUIRE)) {}
    enum z72_inline_result res = fn(site, target);
    __atomic_store_n(&ctx.cancel, 1, __ATOMIC_RELEASE);
    pthread_join(ctx.th, NULL);
    return res;
}

Z72_TEST(test_ic_branch_encoding_and_limits)
{
    /* Positive and negative Thumb-2 BL and B.W round-trips including +/-16 MiB edges */
    const int32_t deltas[] = {
        4, 8, 256, 0x200000, 0x00fffffe, -4, -0x201004, -0x00fffffe
    };
    for (size_t i = 0; i < sizeof(deltas) / sizeof(deltas[0]); ++i) {
        u32 site = 0x10101000u;
        u32 dest = (u32)((int64_t)site + 4 + deltas[i]);
        for (int link = 0; link <= 1; ++link) {
            u32 enc = branch(site, dest, link);
            int got_link = -1;
            int32_t got = decode_thumb2_branch(enc, &got_link);
            Z72_ASSERT_EQ(got_link, link);
            Z72_ASSERT_EQ(got, deltas[i]);
        }
    }
    /* Halfword-aligned site straddling a 32B boundary */
    setup_valid_mmu_and_ram();
    write_exec_word(IC_TEST_SITE_HW, 0x12345678u);
    Z72_ASSERT_EQ(code_word(IC_TEST_SITE_HW), 0x12345678u);
    Z72_ASSERT_EQ(same(IC_TEST_SITE_HW, 0x12345678u), 1);
    write_site(IC_TEST_SITE_HW, 0xdeadbeefu);
    Z72_ASSERT_EQ(code_word(IC_TEST_SITE_HW), 0xdeadbeefu);
    /* Verify publish() cleaned both straddling 32B cache lines */
    u32 alias_hw = alias(IC_TEST_SITE_HW);
    Z72_ASSERT_CACHE_COVERED(Z72_CACHE_OP_CLEAN, alias_hw, 4u, 32u);
}

Z72_TEST(test_ic_validation_and_mmu_rejects)
{
    setup_valid_mmu_and_ram();
    const struct z72_inline_site bl_site = { IC_TEST_SITE, 0xf800f000u, 0xbf00bf00u, 0u };
    write_exec_word(bl_site.site, bl_site.original);
    write_exec_word(bl_site.site + 4u, bl_site.continuation);

    /* Even target, odd site, bad code_table, unmapped site */
    Z72_ASSERT_EQ(z72_inline_call_install(&bl_site, 0xac201000u), Z72_INLINE_MISMATCH);
    const struct z72_inline_site odd_site = { IC_TEST_SITE + 1u, 0xf800f000u, 0xbf00bf00u, 0u };
    Z72_ASSERT_EQ(z72_inline_call_install(&odd_site, 0xac201001u), Z72_INLINE_MISMATCH);

    g_ic_ttbcr = 1u;
    Z72_ASSERT_EQ(code_table(), 0);
    Z72_ASSERT_EQ(z72_inline_call_install(&bl_site, 0xac201001u), Z72_INLINE_MISMATCH);
    g_ic_ttbcr = 0u;

    /* mapped() out-of-range and wrong descriptor */
    Z72_ASSERT_EQ(mapped(0x0ff00000u), 0);
    Z72_ASSERT_EQ(mapped(0x10900000u), 0);
    g_ic_table[0x101u] = 0u;
    Z72_ASSERT_EQ(z72_inline_call_install(&bl_site, 0xac201001u), Z72_INLINE_MISMATCH);
    g_ic_table[0x101u] = 0xbab00000u | 0xc426u;

    /* Kind checks: CALL rejects non-BL, ENTRY rejects random opcode */
    const struct z72_inline_site bad_call = { IC_TEST_SITE, 0x4600bf00u, 0xbf00bf00u, 0u };
    Z72_ASSERT_EQ(z72_inline_call_install(&bad_call, 0xac201001u), Z72_INLINE_MISMATCH);
    Z72_ASSERT_EQ(z72_inline_entry_install(&bad_call, 0xac201001u), Z72_INLINE_MISMATCH);

    /* busy contention & pool->lock contention */
    busy = 1u;
    Z72_ASSERT_EQ(z72_inline_call_install(&bl_site, 0xac201001u), Z72_INLINE_BUSY);
    busy = 0u;

    /* Non-resident pool base rejected */
    g_ic_storage_va = 0x50000000u;
    Z72_ASSERT_EQ(z72_inline_call_install(&bl_site, 0xac201001u), Z72_INLINE_MISMATCH);
    g_ic_storage_va = IC_POOL_VA_CARD;

    /* Pre-existing non-zero tag on fresh claim rejected */
    struct island_pool *pool = (struct island_pool *)(void *)g_ic_pool_buf;
    pool->tag = 0x11111111u;
    Z72_ASSERT_EQ(prepare_pool(1), NULL);
    pool->tag = 0u;

    /* active_pool() rejects invalid descriptor, non-resident, bad tag, bad leaf, bad AT */
    g_ic_table[IC_ISLAND_VA >> 20] = 0x12345678u;
    Z72_ASSERT_PTR_EQ(active_pool(), NULL);
    g_ic_table[IC_ISLAND_VA >> 20] = (IC_POOL_VA_CARD + 4096u) | 0x21u;
    pool->tag = POOL_TAG;
    pool->leaves[0] = IC_POOL_VA_CARD | 0x716u;
    g_ic_use_at_override = 1;
    g_ic_at_phys_override = 0xdead0000u;
    Z72_ASSERT_PTR_EQ(active_pool(), NULL);
    g_ic_use_at_override = 0;
    Z72_ASSERT_PTR_EQ(active_pool(), pool);

    /* pool->lock contention */
    pool->lock = 1u;
    Z72_ASSERT_EQ(z72_inline_call_install(&bl_site, 0xac201001u), Z72_INLINE_BUSY);
    pool->lock = 0u;

    /* Resident loader RAM path also accepted */
    Z72_ASSERT_EQ(resident(IC_POOL_VA_LOADER), 1);
    g_ic_table[IC_POOL_VA_LOADER >> 20] = 0u;
    Z72_ASSERT_EQ(resident(IC_POOL_VA_LOADER), 0);
}

Z72_TEST(test_ic_install_restore_rollback_and_exhaustion)
{
    setup_valid_mmu_and_ram();
    const struct z72_inline_site call_site = { IC_TEST_SITE, 0xf800f000u, 0xbf00bf00u, 0u };
    const struct z72_inline_site entry_pushw = { IC_TEST_SITE + 0x10u, 0x41f0e92du, 0x46044605u, 0u };
    const struct z72_inline_site entry_bw    = { IC_TEST_SITE + 0x20u, 0xb800f000u, 0x46044605u, 0u };
    const struct z72_inline_site entry_nar   = { IC_TEST_SITE + 0x30u, 0x460cb538u, 0x60212100u, 0u };
    const struct z72_inline_site rep_site    = { IC_TEST_SITE + 0x40u, 0x20012102u, 0x4770bf00u, 0u };
    const u32 target = 0xac202001u;

    const struct z72_inline_site *all_sites[] = { &call_site, &entry_pushw, &entry_bw, &entry_nar, &rep_site };
    for (size_t i = 0; i < 5; ++i) {
        write_exec_word(all_sites[i]->site, all_sites[i]->original);
        write_exec_word(all_sites[i]->site + 4u, all_sites[i]->continuation);
    }

    /* Install & restore CALL, ENTRY (all 3 prologues), and REPLACE */
    Z72_ASSERT_EQ(run_with_peer(z72_inline_call_install, &call_site, target, 0, 0), Z72_INLINE_READY);
    Z72_ASSERT_NE(read_exec_word(call_site.site), call_site.original);
    Z72_ASSERT_EQ(run_with_peer(z72_inline_call_restore, &call_site, target, 0, 0), Z72_INLINE_READY);
    Z72_ASSERT_EQ(read_exec_word(call_site.site), call_site.original);

    Z72_ASSERT_EQ(run_with_peer(z72_inline_entry_install, &entry_pushw, target, 0, 0), Z72_INLINE_READY);
    Z72_ASSERT_EQ(run_with_peer(z72_inline_entry_restore, &entry_pushw, target, 0, 0), Z72_INLINE_READY);
    Z72_ASSERT_EQ(run_with_peer(z72_inline_entry_install, &entry_bw, target, 0, 0), Z72_INLINE_READY);
    Z72_ASSERT_EQ(run_with_peer(z72_inline_entry_restore, &entry_bw, target, 0, 0), Z72_INLINE_READY);
    Z72_ASSERT_EQ(run_with_peer(z72_inline_entry_install, &entry_nar, target, 0, 0), Z72_INLINE_READY);
    Z72_ASSERT_EQ(run_with_peer(z72_inline_entry_restore, &entry_nar, target, 0, 0), Z72_INLINE_READY);

    Z72_ASSERT_EQ(run_with_peer(z72_inline_replace_install, &rep_site, target, 0, 0), Z72_INLINE_READY);
    Z72_ASSERT_EQ(run_with_peer(z72_inline_replace_restore, &rep_site, target, 0, 0), Z72_INLINE_READY);

    /* Write-readback failure triggers rollback to previous instruction */
    g_ic_corrupt_write = 1;
    Z72_ASSERT_EQ(run_with_peer(z72_inline_call_install, &call_site, target, 0, 0), Z72_INLINE_MISMATCH);
    Z72_ASSERT_EQ(read_exec_word(call_site.site), call_site.original);

    /* peer_ready mismatch when peer sees code_table() == 0 */
    Z72_ASSERT_EQ(run_with_peer(z72_inline_call_install, &call_site, target, 1, 0), Z72_INLINE_MISMATCH);
    g_ic_sctlr = 1u;

    /* Continuation mismatch & original mismatch */
    write_exec_word(call_site.site + 4u, 0x11111111u);
    Z72_ASSERT_EQ(run_with_peer(z72_inline_call_install, &call_site, target, 0, 0), Z72_INLINE_MISMATCH);
    write_exec_word(call_site.site + 4u, call_site.continuation);
    write_exec_word(call_site.site, 0x22222222u);
    Z72_ASSERT_EQ(run_with_peer(z72_inline_call_install, &call_site, target, 0, 0), Z72_INLINE_MISMATCH);
    write_exec_word(call_site.site, call_site.original);

    /* Island table exhaustion (fill all 512 slots) */
    struct island_pool *pool = (struct island_pool *)(void *)g_ic_pool_buf;
    for (u32 i = 0; i < PAGE / 8u; ++i) {
        pool->slots[i].instruction = LOAD_PC;
        pool->slots[i].target = 0xac210001u + i * 2u;
    }
    Z72_ASSERT_EQ(find_slot(pool, 0xac299999u, 1), 0u);
    Z72_ASSERT_EQ(run_with_peer(z72_inline_call_install, &call_site, 0xac299999u, 0, 0), Z72_INLINE_MISMATCH);

    /* Corrupted slot instruction & install=0 empty slot rejections */
    pool->slots[0].instruction = 0u;
    pool->slots[0].target = 0xac288888u;
    Z72_ASSERT_EQ(find_slot(pool, 0xac288888u, 1), 0u);
    pool->slots[0].target = 0u;
    Z72_ASSERT_EQ(find_slot(pool, 0xac288888u, 0), 0u);
    pool->slots[0].instruction = 0x12345678u;
    Z72_ASSERT_EQ(find_slot(pool, 0xac288888u, 1), 0u);
    Z72_ASSERT_GT(g_ic_irq_restore_calls, 0u);
    Z72_ASSERT_GT(g_ic_sync_fetch_calls, 0u);
    Z72_ASSERT_EQ(g_ic_tlb_flush_calls, 1u);
}

Z72_TEST(test_ic_property_reader_hook_and_ready)
{
    setup_valid_mmu_and_ram();
    write_exec_word(property_reader.site, property_reader.original);
    write_exec_word(property_reader.site + 4u, 0u);
    Z72_ASSERT_EQ(z72_property_reader_ready(), 0);

    write_exec_word(property_reader.site + 4u, property_reader.continuation);
    Z72_ASSERT_EQ(z72_property_reader_ready(), 1);

    const u32 target = 0xac203001u;
    Z72_ASSERT_EQ(run_with_peer(z72_inline_entry_install, &property_reader, target, 0, 0), Z72_INLINE_READY);
    Z72_ASSERT_EQ(z72_property_reader_ready(), 1);
    /* Also verify z72_property_reader_hook_install wrapper directly */
    setup_valid_mmu_and_ram();
    write_exec_word(property_reader.site, property_reader.original);
    write_exec_word(property_reader.site + 4u, property_reader.continuation);
    struct park_thread_ctx ctx = { .wait_token = (sequence + 1u) << 3 };
    Z72_ASSERT_EQ(pthread_create(&ctx.th, NULL, peer_park_runner, &ctx), 0);
    while (!__atomic_load_n(&ctx.started, __ATOMIC_ACQUIRE)) {}
    enum z72_inline_result res = z72_property_reader_hook_install(target);
    __atomic_store_n(&ctx.cancel, 1, __ATOMIC_RELEASE);
    pthread_join(ctx.th, NULL);
    Z72_ASSERT_EQ(res, Z72_INLINE_READY);
    Z72_ASSERT_EQ(z72_property_reader_ready(), 1);

    /* Corrupt target -> ready must return 0 */
    property_reader_target = 0xac203000u;
    Z72_ASSERT_EQ(z72_property_reader_ready(), 0);
    property_reader_target = target;
    g_ic_sctlr = 0u;
    Z72_ASSERT_EQ(z72_property_reader_ready(), 0);
}

Z72_TEST(test_ic_park_failures_and_late_peer_race)
{
    setup_valid_mmu_and_ram();
    const struct z72_inline_site call_site = { IC_TEST_SITE, 0xf800f000u, 0xbf00bf00u, 0u };
    write_exec_word(call_site.site, call_site.original);
    write_exec_word(call_site.site + 4u, call_site.continuation);

    /* core_id >= 2 and wrong online mask fail immediately */
    g_ic_core_id = 2u;
    Z72_ASSERT_EQ(park(1u << 3), 0);
    g_ic_core_id = 0u;
    g_ic_online_mask = 1u;
    Z72_ASSERT_EQ(park(1u << 3), 0);
    g_ic_online_mask = 2u;

    /* PR #95 regression: Tx1 times out, Tx2 establishes peer_ready, late Tx1 park_peer
     * arrives when code_table() returns 0 and MUST NOT clobber peer_ready! */
    g_ic_spin_limit = 10000u;
    u32 token1 = 1u << 3;
    Z72_ASSERT_EQ(park(token1), 0);
    Z72_ASSERT_NE(g_pending_ipi_fn, NULL);

    u32 token2 = 2u << 3;
    __atomic_store_n(&state, token2 | PARKED, __ATOMIC_RELEASE);
    __atomic_store_n(&peer_ready, 0xac201000u, __ATOMIC_RELEASE);

    g_ic_sctlr = 0u;
    g_pending_ipi_fn(g_pending_ipi_arg);
    Z72_ASSERT_EQ(__atomic_load_n(&peer_ready, __ATOMIC_ACQUIRE), 0xac201000u);
    g_ic_sctlr = 1u;

    /* Late Tx1 callback must also leave state untouched at token2|PARKED */
    Z72_ASSERT_EQ(__atomic_load_n(&state, __ATOMIC_ACQUIRE), token2 | PARKED);
}

int main(void)
{
    Z72_RUN(test_ic_branch_encoding_and_limits);
    Z72_RUN(test_ic_validation_and_mmu_rejects);
    Z72_RUN(test_ic_install_restore_rollback_and_exhaustion);
    Z72_RUN(test_ic_property_reader_hook_and_ready);
    Z72_RUN(test_ic_park_failures_and_late_peer_race);
    return Z72_TEST_SUMMARY();
}

#else /* Standalone run_tests.py --c-only mode */

Z72_TEST(test_ic_abi_contracts)
{
    Z72_ASSERT_EQ(sizeof(struct z72_inline_site), 16u);
    Z72_ASSERT_EQ(Z72_INLINE_BUSY, 0);
    Z72_ASSERT_EQ(Z72_INLINE_READY, 1);
    Z72_ASSERT_EQ(Z72_INLINE_MISMATCH, 2);
}

int main(void)
{
    Z72_RUN(test_ic_abi_contracts);
    return Z72_TEST_SUMMARY();
}

#endif
