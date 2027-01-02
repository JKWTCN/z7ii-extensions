/* SPDX-License-Identifier: MIT */
/* z72-test: wrap-src=extensions/sdk/core/work_buffer.c as=work_buffer_wrapped.c guard-macros=CALL */
/* z72-test: flags=-pthread */
/* Comprehensive host C tests for extensions/sdk/core/work_buffer.c.
 *
 * When invoked by test_sdk_core.py with -DZ72_WRAPPED_BUILD=1 and line-preserving
 * write_wrapped_source transforms, every branch of work_buffer.c (including
 * local_end(), mapped(), 32-slot exhaustion, first-fit fragmentation, concurrent
 * release/reclaim, and native pool queries/fallbacks) executes directly.
 * When invoked standalone by run_tests.py --c-only, safe validation and release
 * paths execute against the wrap-src copy with zero stubs skipped. */

#include "z72_test.h"
#include "z72_mock_mmio.h"

#if defined(__unix__)
#include <pthread.h>
#endif

#define CALL(a, r, ...) ((r (*)(__VA_ARGS__))z72_mock_call_dispatch_((uintptr_t)(a)))

#ifdef Z72_WRAPPED_BUILD

#include "z72.h"

/* Mock backing state referenced by line-preserving transforms on work_buffer_wrapped.c. */
static z72_u32 g_wb_module_base;
static z72_u32 g_wb_memory_end;
static alignas(4) z72_u32 g_wb_mmu_table[4096];
static alignas(4) z72_u32 g_wb_pool_ids[16];

#include "work_buffer_wrapped.c"

enum {
    ADDR_POOL_INFO  = 0x10104788u,
    ADDR_POOL_ALLOC = 0x1034fe31u,
    ADDR_POOL_FREE  = 0x1034fe7fu
};

struct mock_pool_cfg {
    int info_rc;
    z72_u32 info[4];
    unsigned char *alloc_ret;
    z72_u32 last_alloc_bytes;
    z72_u32 last_alloc_pool;
    z72_u32 alloc_calls;
    z72_u32 free_calls;
    void *last_free_ptr;
};

static struct mock_pool_cfg g_pool[2];
static alignas(64) unsigned char g_pool_backing[2][4096];

static int mock_pool_info(z72_u32 id, z72_u32 *out)
{
    int idx = (id == g_wb_pool_ids[5]) ? 1 : 0;
    memcpy(out, g_pool[idx].info, sizeof(g_pool[idx].info));
    return g_pool[idx].info_rc;
}

static void *mock_pool_alloc(z72_u32 bytes, z72_u32 pool)
{
    z72_u32 idx = pool & 1u;
    g_pool[idx].alloc_calls++;
    g_pool[idx].last_alloc_bytes = bytes;
    g_pool[idx].last_alloc_pool = pool;
    return g_pool[idx].alloc_ret;
}

static void mock_pool_free(void *ptr)
{
    g_pool[0].free_calls++;
    g_pool[0].last_free_ptr = ptr;
}

Z72_MOCK_CALL_TABLE(
    g_wb_calls,
    Z72_MOCK_CALL_ENTRY(ADDR_POOL_INFO,  mock_pool_info),
    Z72_MOCK_CALL_ENTRY(ADDR_POOL_ALLOC, mock_pool_alloc),
    Z72_MOCK_CALL_ENTRY(ADDR_POOL_FREE,  mock_pool_free)
);

static void map_range_valid(z72_u32 start, z72_u32 end)
{
    for (z72_u32 page = start >> 20; page <= (end - 1u) >> 20; ++page) {
        g_wb_mmu_table[page] = (page << 20) | 0x14426u;
    }
}

static void reset_wb(z72_u32 mod_base, z72_u32 mem_end)
{
    z72_mock_mmio_reset_all();
    Z72_MOCK_CALL_INSTALL(g_wb_calls);
    memset(slots, 0, sizeof(slots));
    allocating = 0;
    memset(g_wb_mmu_table, 0, sizeof(g_wb_mmu_table));
    memset(g_wb_pool_ids, 0, sizeof(g_wb_pool_ids));
    memset(g_pool, 0, sizeof(g_pool));
    g_wb_module_base = mod_base;
    g_wb_memory_end = mem_end;
    g_wb_pool_ids[0] = 11u;
    g_wb_pool_ids[5] = 22u;
    g_pool[0].info[2] = 16u << 20;
    g_pool[0].info[3] = 16u << 20;
    g_pool[0].alloc_ret = g_pool_backing[0] + 13u; /* intentionally unaligned */
    g_pool[1].info[2] = 16u << 20;
    g_pool[1].info[3] = 16u << 20;
    g_pool[1].alloc_ret = g_pool_backing[1] + 5u;  /* intentionally unaligned */
}

Z72_TEST(test_wb_local_validation_and_bases)
{
    struct z72_buffer b = {0};

    /* Unknown module base -> local_end() returns 0 */
    reset_wb(0x12340000u, 0x12350000u);
    Z72_ASSERT_EQ(z72_buffer_acquire_local(&b, 64u, 64u, 0u), 0);

    /* Alternate card loader base 0xad000000u -> end 0xae000000u */
    reset_wb(0xad000000u, 0xad100000u);
    map_range_valid(0xad100000u, 0xae000000u);
    Z72_ASSERT_EQ(z72_buffer_acquire_local(&b, 64u, 64u, 0u), 1);
    Z72_ASSERT_EQ((z72_u32)(uintptr_t)b.data, 0xad100000u);
    Z72_ASSERT_EQ(b.source, Z72_BUFFER_LOCAL);
    z72_buffer_release(&b);
    Z72_ASSERT_PTR_EQ(b.data, NULL);

    /* Invalid buffers, bytes, alignments, overflow, keep, bounds, contention */
    reset_wb(0xac200000u, 0xac400000u);
    map_range_valid(0xac400000u, 0xaf100000u);
    Z72_ASSERT_EQ(z72_buffer_acquire_local(NULL, 64u, 64u, 0u), 0);
    struct z72_buffer busy_buf = { (unsigned char *)1, NULL, Z72_BUFFER_LOCAL };
    Z72_ASSERT_EQ(z72_buffer_acquire_local(&busy_buf, 64u, 64u, 0u), 0);
    Z72_ASSERT_EQ(z72_buffer_acquire_local(&b, 0u, 64u, 0u), 0);
    Z72_ASSERT_EQ(z72_buffer_acquire_local(&b, 64u, 32u, 0u), 0);
    Z72_ASSERT_EQ(z72_buffer_acquire_local(&b, 64u, 96u, 0u), 0);
    Z72_ASSERT_EQ(z72_buffer_acquire_local(&b, 64u, 2u << 20, 0u), 0);
    Z72_ASSERT_EQ(z72_buffer_acquire_local(&b, 0xffffffe0u, 64u, 0u), 0);
    Z72_ASSERT_EQ(z72_buffer_acquire_local(&b, 64u, 64u, 0xaf100000u), 0);
    Z72_ASSERT_EQ(z72_buffer_acquire_local(&b, 0x04000000u, 64u, 0u), 0);

    /* start <= __module_base */
    g_wb_memory_end = 0xac200000u;
    Z72_ASSERT_EQ(z72_buffer_acquire_local(&b, 64u, 64u, 0u), 0);
    /* start >= end */
    g_wb_memory_end = 0xaf100000u;
    Z72_ASSERT_EQ(z72_buffer_acquire_local(&b, 64u, 64u, 0u), 0);
    /* allocating flag contention */
    g_wb_memory_end = 0xac400000u;
    allocating = 1u;
    Z72_ASSERT_EQ(z72_buffer_acquire_local(&b, 64u, 64u, 0u), 0);
    allocating = 0u;
    Z72_ASSERT_NO_CALL_FAULTS();
}

Z72_TEST(test_wb_first_fit_exhaustion_and_mmu)
{
    reset_wb(0xac200000u, 0xac400000u);
    map_range_valid(0xac400000u, 0xaf100000u);

    /* Alignment rounding and 64B size rounding */
    struct z72_buffer a = {0}, b = {0}, c = {0};
    Z72_ASSERT_EQ(z72_buffer_acquire_local(&a, 10u, 64u, 0u), 1);
    Z72_ASSERT_EQ((z72_u32)(uintptr_t)a.data, 0xac400000u);
    Z72_ASSERT_EQ(z72_buffer_acquire_local(&b, 128u, 4096u, 0u), 1);
    Z72_ASSERT_EQ((z72_u32)(uintptr_t)b.data, 0xac401000u);
    /* Release first slot and verify gap reuse via first-fit */
    z72_buffer_release(&a);
    Z72_ASSERT_EQ(z72_buffer_acquire_local(&c, 64u, 64u, 0u), 1);
    Z72_ASSERT_EQ((z72_u32)(uintptr_t)c.data, 0xac400000u);
    z72_buffer_release(&c);
    z72_buffer_release(&b);

    /* 32-slot exhaustion: 33rd fails, releasing one allows reclaim */
    struct z72_buffer pool[33];
    memset(pool, 0, sizeof(pool));
    for (int i = 0; i < 32; ++i) {
        Z72_ASSERT_EQ(z72_buffer_acquire_local(&pool[i], 64u, 64u, 0u), 1);
    }
    Z72_ASSERT_EQ(z72_buffer_acquire_local(&pool[32], 64u, 64u, 0u), 0);
    z72_buffer_release(&pool[5]);
    Z72_ASSERT_EQ(z72_buffer_acquire_local(&pool[32], 64u, 64u, 0u), 1);
    Z72_ASSERT_EQ((z72_u32)(uintptr_t)pool[32].data, 0xac400000u + 5u * 64u);
    for (int i = 0; i < 33; ++i) z72_buffer_release(&pool[i]);

    /* Unmapped MMU page rejection */
    g_wb_mmu_table[0xac500000u >> 20] = 0u;
    struct z72_buffer big = {0};
    Z72_ASSERT_EQ(z72_buffer_acquire_local(&big, 0x00200000u, 64u, 0u), 0);
    Z72_ASSERT_PTR_EQ(big.data, NULL);
    /* Page still mapped at 0xac400000 succeeds */
    Z72_ASSERT_EQ(z72_buffer_acquire_local(&big, 0x00080000u, 64u, 0u), 1);
    z72_buffer_release(&big);
    Z72_ASSERT_NO_CALL_FAULTS();
}

Z72_TEST(test_wb_invalid_owner_and_double_release)
{
    reset_wb(0xac200000u, 0xac400000u);
    map_range_valid(0xac400000u, 0xaf100000u);

    /* NULL and empty releases are safe no-ops */
    z72_buffer_release(NULL);
    struct z72_buffer empty = {0};
    z72_buffer_release(&empty);

    /* Acquire, copy handle to wrong owner, verify stolen release leaves slot owned */
    struct z72_buffer real = {0};
    Z72_ASSERT_EQ(z72_buffer_acquire_local(&real, 64u, 64u, 0u), 1);
    struct z72_buffer impostor = real;
    z72_buffer_release(&impostor);
    Z72_ASSERT_PTR_NE(impostor.data, NULL);
    struct allocation *slot = real.owner;
    Z72_ASSERT_PTR_EQ(slot->owner, &real);

    /* Real release clears both handle and slot; double release is a no-op */
    z72_buffer_release(&real);
    Z72_ASSERT_PTR_EQ(real.data, NULL);
    Z72_ASSERT_PTR_EQ(slot->owner, NULL);
    z72_buffer_release(&real);
    Z72_ASSERT_PTR_EQ(slot->owner, NULL);
}

Z72_TEST(test_wb_native_and_acquire_flags)
{
    reset_wb(0xac200000u, 0xac400000u);
    map_range_valid(0xac400000u, 0xaf100000u);
    struct z72_buffer b = {0};

    /* Invalid native args */
    Z72_ASSERT_EQ(z72_buffer_acquire_native(&b, 64u, 32u, 0u, 0u), 0);
    Z72_ASSERT_EQ(z72_buffer_acquire_native(&b, 64u, 64u, 2u, 0u), 0);

    /* Pool ID <= 0, info fail, info[1] != 0, insufficient max/free/keep, alloc NULL */
    g_wb_pool_ids[0] = 0u;
    Z72_ASSERT_EQ(z72_buffer_acquire_native(&b, 64u, 64u, 0u, 0u), 0);
    g_wb_pool_ids[0] = 11u;
    g_pool[0].info_rc = -1;
    Z72_ASSERT_EQ(z72_buffer_acquire_native(&b, 64u, 64u, 0u, 0u), 0);
    g_pool[0].info_rc = 0;
    g_pool[0].info[1] = 1u;
    Z72_ASSERT_EQ(z72_buffer_acquire_native(&b, 64u, 64u, 0u, 0u), 0);
    g_pool[0].info[1] = 0u;
    g_pool[0].info[3] = 10u;
    Z72_ASSERT_EQ(z72_buffer_acquire_native(&b, 64u, 64u, 0u, 0u), 0);
    g_pool[0].info[3] = 16u << 20;
    g_pool[0].info[2] = 10u;
    Z72_ASSERT_EQ(z72_buffer_acquire_native(&b, 64u, 64u, 0u, 0u), 0);
    g_pool[0].info[2] = 200u;
    Z72_ASSERT_EQ(z72_buffer_acquire_native(&b, 64u, 64u, 0u, 150u), 0);
    g_pool[0].info[2] = 16u << 20;
    g_pool[0].alloc_ret = NULL;
    Z72_ASSERT_EQ(z72_buffer_acquire_native(&b, 64u, 64u, 0u, 0u), 0);

    /* Aligned native allocation (general pool 0 and heap pool 1) */
    g_pool[0].alloc_ret = g_pool_backing[0] + 13u;
    Z72_ASSERT_EQ(z72_buffer_acquire_native(&b, 64u, 64u, 0u, 1024u), 1);
    Z72_ASSERT_EQ(b.source, Z72_BUFFER_GENERAL);
    Z72_ASSERT_EQ((z72_u32)(uintptr_t)b.data & 63u, 0u);
    Z72_ASSERT_PTR_EQ(b.owner, g_pool[0].alloc_ret);
    z72_buffer_release(&b);
    Z72_ASSERT_EQ(g_pool[0].free_calls, 1u);
    Z72_ASSERT_PTR_EQ(g_pool[0].last_free_ptr, g_pool[0].alloc_ret);

    /* z72_buffer_acquire flags */
    Z72_ASSERT_EQ(z72_buffer_acquire(&b, 64u, 99u), 0);
    Z72_ASSERT_EQ(z72_buffer_acquire(&b, 64u, Z72_LOCAL_ONLY), 1);
    Z72_ASSERT_EQ(b.source, Z72_BUFFER_LOCAL);
    z72_buffer_release(&b);

    /* Local failure under Z72_LOCAL_ONLY does not fall back to native */
    g_wb_module_base = 0u;
    Z72_ASSERT_EQ(z72_buffer_acquire(&b, 64u, Z72_LOCAL_ONLY), 0);
    Z72_ASSERT_EQ(g_pool[1].alloc_calls, 0u);

    /* Local failure under Z72_ALLOW_NATIVE falls back to heap (1), then general (0) */
    Z72_ASSERT_EQ(z72_buffer_acquire(&b, 64u, Z72_ALLOW_NATIVE), 1);
    Z72_ASSERT_EQ(b.source, Z72_BUFFER_HEAP);
    z72_buffer_release(&b);

    g_pool[1].alloc_ret = NULL;
    Z72_ASSERT_EQ(z72_buffer_acquire(&b, 64u, Z72_NATIVE_ONLY), 1);
    Z72_ASSERT_EQ(b.source, Z72_BUFFER_GENERAL);
    z72_buffer_release(&b);

    g_pool[0].alloc_ret = NULL;
    Z72_ASSERT_EQ(z72_buffer_acquire(&b, 64u, Z72_NATIVE_ONLY), 0);
    Z72_ASSERT_NO_CALL_FAULTS();
}

#if defined(__unix__)
struct wb_thread_arg {
    int id;
    int ok_count;
};

static void *wb_stress_worker(void *arg)
{
    struct wb_thread_arg *ta = (struct wb_thread_arg *)arg;
    for (int i = 0; i < 200; ++i) {
        struct z72_buffer b = {0};
        if (z72_buffer_acquire_local(&b, 64u, 64u, 0u)) {
            ta->ok_count++;
            z72_buffer_release(&b);
        }
    }
    return NULL;
}

Z72_TEST(test_wb_concurrent_release_reclaim)
{
    reset_wb(0xac200000u, 0xac400000u);
    map_range_valid(0xac400000u, 0xaf100000u);
    pthread_t th[4];
    struct wb_thread_arg args[4];
    int total_ok = 0;
    for (int i = 0; i < 4; ++i) {
        args[i].id = i;
        args[i].ok_count = 0;
        Z72_ASSERT_EQ(pthread_create(&th[i], NULL, wb_stress_worker, &args[i]), 0);
    }
    for (int i = 0; i < 4; ++i) {
        pthread_join(th[i], NULL);
        total_ok += args[i].ok_count;
    }
    Z72_ASSERT_GT(total_ok, 0);
    for (int i = 0; i < SLOTS; ++i) {
        Z72_ASSERT_PTR_EQ(slots[i].owner, NULL);
    }
}
#endif

int main(void)
{
    Z72_RUN(test_wb_local_validation_and_bases);
    Z72_RUN(test_wb_first_fit_exhaustion_and_mmu);
    Z72_RUN(test_wb_invalid_owner_and_double_release);
    Z72_RUN(test_wb_native_and_acquire_flags);
#if defined(__unix__)
    Z72_RUN(test_wb_concurrent_release_reclaim);
#endif
    return Z72_TEST_SUMMARY();
}

#else /* Standalone run_tests.py --c-only mode (no literal-address transform) */

unsigned char __module_base[1];
unsigned char __memory_end[1];
#include "work_buffer_wrapped.c"

Z72_TEST(test_wb_standalone_validation_and_release)
{
    z72_mock_mmio_reset_all();
    struct z72_buffer b = {0};
    Z72_ASSERT_EQ(z72_buffer_acquire_local(NULL, 64u, 64u, 0u), 0);
    Z72_ASSERT_EQ(z72_buffer_acquire_local(&b, 0u, 64u, 0u), 0);
    Z72_ASSERT_EQ(z72_buffer_acquire_local(&b, 64u, 32u, 0u), 0);
    Z72_ASSERT_EQ(z72_buffer_acquire_local(&b, 64u, 96u, 0u), 0);
    Z72_ASSERT_EQ(z72_buffer_acquire_local(&b, 64u, 2u << 20, 0u), 0);
    Z72_ASSERT_EQ(z72_buffer_acquire_local(&b, 0xffffffe0u, 64u, 0u), 0);
    Z72_ASSERT_EQ(z72_buffer_acquire_local(&b, 64u, 64u, 0u), 0);
    Z72_ASSERT_EQ(z72_buffer_acquire_native(&b, 64u, 64u, 2u, 0u), 0);
    Z72_ASSERT_EQ(z72_buffer_acquire(&b, 64u, 99u), 0);

    /* Release safety: NULL, empty, valid local slot, stolen owner, double release */
    z72_buffer_release(NULL);
    z72_buffer_release(&b);
    struct allocation fake_slot = { &b, 0x1000u, 0x1040u };
    b = (struct z72_buffer){ (unsigned char *)&fake_slot, &fake_slot, Z72_BUFFER_LOCAL };
    struct z72_buffer wrong = b;
    z72_buffer_release(&wrong);
    Z72_ASSERT_PTR_EQ(fake_slot.owner, &b);
    z72_buffer_release(&b);
    Z72_ASSERT_PTR_EQ(b.data, NULL);
    Z72_ASSERT_PTR_EQ(fake_slot.owner, NULL);
    z72_buffer_release(&b);
    Z72_ASSERT_NO_CALL_FAULTS();
}

int main(void)
{
    Z72_RUN(test_wb_standalone_validation_and_release);
    return Z72_TEST_SUMMARY();
}

#endif
