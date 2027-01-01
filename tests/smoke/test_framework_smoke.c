/* SPDX-License-Identifier: MIT */
/* Self-test proving the host C runner, z72_test.h macros, ILP32 ABI, and mocks work cleanly. */
#include "z72_test.h"
#include "z72.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <time.h>

static int cmp_u32(const void *a, const void *b)
{
    uint32_t va = *(const uint32_t *)a;
    uint32_t vb = *(const uint32_t *)b;
    return (va > vb) - (va < vb);
}

__attribute__((noinline))
static uint32_t exercise_large_stack_frame(uint32_t seed)
{
    /* >4 KiB stack allocation verifies Windows _chkstk linkage. */
    volatile uint32_t scratch[4096];
    scratch[0] = seed;
    scratch[4095] = seed ^ 0xa5a5a5a5u;
    return scratch[0] + scratch[4095];
}

Z72_TEST(test_ilp32_abi_and_runtime)
{
    Z72_ASSERT_EQ(Z72_HOST_TEST, 1);
    Z72_ASSERT_EQ(sizeof(z72_u32), 4u);
#if defined(__i386__) || defined(_M_IX86)
    /* Default Windows test arch is i686 ILP32 matching ARM32 Cortex-A7/A9 pointers. */
    Z72_ASSERT_EQ(sizeof(void *), 4u);
    Z72_ASSERT_EQ(sizeof(uintptr_t), 4u);
#endif

    /* C99 snprintf formatting and truncation behavior */
    char buf[16];
    int full = snprintf(buf, sizeof(buf), "%" PRIu64 ":%s", 1234567890123ULL, "ok");
    Z72_ASSERT_EQ(full, 16);
    Z72_ASSERT_STR_EQ(buf, "1234567890123:o"); /* NUL-terminated at buf[15] */
    int measure = snprintf(NULL, 0, "hello %u", 42u);
    Z72_ASSERT_EQ(measure, 8);

    /* 64-bit integer div/mod/shift (exercises ntdll 64-bit helpers on i686) */
    volatile uint64_t a = 1000000000000ULL;
    volatile uint64_t b = 7ULL;
    volatile int64_t sa = -1000000000000LL;
    volatile int64_t sb = 7LL;
    Z72_ASSERT_EQ(a / b, 142857142857ULL);
    Z72_ASSERT_EQ(a % b, 1ULL);
    Z72_ASSERT_EQ(sa / sb, -142857142857LL);
    Z72_ASSERT_EQ(sa % sb, -1LL);
    Z72_ASSERT_EQ((a >> 10), 976562500ULL);

    /* Atomics */
    uint32_t lock = 0u;
    Z72_ASSERT_EQ(__atomic_exchange_n(&lock, 1u, __ATOMIC_ACQ_REL), 0u);
    Z72_ASSERT_EQ(__atomic_load_n(&lock, __ATOMIC_ACQUIRE), 1u);
    uint32_t expected = 1u;
    Z72_ASSERT(__atomic_compare_exchange_n(&lock, &expected, 2u, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE));
    Z72_ASSERT_EQ(__atomic_fetch_or(&lock, 4u, __ATOMIC_ACQ_REL), 2u);
    Z72_ASSERT_EQ(lock, 6u);

    /* Heap, qsort, ctype, math, stack probe */
    uint32_t *vals = (uint32_t *)calloc(4u, sizeof(uint32_t));
    Z72_ASSERT_PTR_NE(vals, NULL);
    vals[0] = 30u;
    vals[1] = 10u;
    vals[2] = 40u;
    vals[3] = 20u;
    qsort(vals, 4u, sizeof(uint32_t), cmp_u32);
    const uint32_t sorted[4] = {10u, 20u, 30u, 40u};
    Z72_ASSERT_MEM_EQ(vals, sorted, sizeof(sorted));
    free(vals);

    Z72_ASSERT(isdigit('7') && isxdigit('f') && tolower('Z') == 'z');
    Z72_ASSERT_NEAR(sqrtf(9.0f), 3.0f, 1e-6);
    Z72_ASSERT_NEAR(fabsf(-2.5f), 2.5f, 1e-6);
    Z72_ASSERT_EQ(exercise_large_stack_frame(0x1111u), 0x1111u + (0x1111u ^ 0xa5a5a5a5u));

    errno = 0;
    Z72_ASSERT_EQ(errno, 0);
    Z72_ASSERT_GE(time(NULL), 0);
}

Z72_TEST(test_assert_macros)
{
    uint32_t u = 5u;
    int s = 5;
    int neg = -1;
    uint32_t big = 0xffffffffu;

    /* Mixed signed/unsigned equality compiles cleanly under -Wall -Wextra -Werror */
    Z72_ASSERT_EQ(u, s);
    Z72_ASSERT_EQ(u, 5);
    Z72_ASSERT_NE(neg, big); /* -1 != 4294967295 */
    Z72_ASSERT_LT(neg, u);
    Z72_ASSERT_GT(big, u);
    Z72_ASSERT_LE(u, 5);
    Z72_ASSERT_GE(u, 5);

    int x = 123;
    int *px = &x;
    Z72_ASSERT_PTR_EQ(px, &x);
    Z72_ASSERT_PTR_NE(px, NULL);
    Z72_ASSERT_STR_EQ("Z72", "Z72");
}

Z72_TEST(test_cache_mock_partial_line_and_neighbor)
{
    /* 1. Demonstrate catching an unaligned cross-line cache loop truncation bug */
    const uintptr_t base = 0x1000001cu; /* offset 28 within 32B line */
    const size_t len = 8u;              /* spans [0x1000001c..0x10000024): two 32B lines */

    z72_mock_cache_reset();
    for (size_t i = 0; i < len; i += 32u) {
        Z72_MOCK_CACHE_CLEAN(base + i);
    }
    /* Buggy loop misses the trailing line 0x10000020 */
    uintptr_t missed = 0u;
    Z72_ASSERT_EQ(z72_mock_cache_first_uncovered_line(Z72_CACHE_MASK_CLEAN, base, len, 32u, &missed), 1);
    Z72_ASSERT_EQ(missed, 0x10000020u);

    /* Aligned loop covers both lines */
    z72_mock_cache_reset();
    for (uintptr_t p = base & ~31u; p < base + len; p += 32u) {
        Z72_MOCK_CACHE_CLEAN(p);
    }
    Z72_ASSERT_CACHE_COVERED(Z72_CACHE_MASK_CLEAN, base, len, 32u);
    Z72_ASSERT_CACHE_COVERED(Z72_CACHE_MASK_CLEAN, base, len, 64u);

    /* 2. Demonstrate catching destructive DCIMVAC on a shared 64B Cortex-A7 cache line */
    const uintptr_t neighbor_stock_data = 0xc1017d40u; /* 32B stock .data in [0xc1017d40..0xc1017d5f] */
    const uintptr_t slave_state_addr = 0xc1017d60u;    /* 12B state in same 64B line */

    z72_mock_cache_reset();
    Z72_MOCK_CACHE_INVALIDATE(slave_state_addr);
    Z72_ASSERT_EQ(z72_mock_cache_hits_range(Z72_CACHE_MASK_INVALIDATE, neighbor_stock_data, 32u, 64u), 1u);

    /* Clean-only (DCCMVAC) does NOT trigger an invalidate hit on the neighbor */
    z72_mock_cache_reset();
    Z72_MOCK_CACHE_CLEAN(slave_state_addr);
    Z72_ASSERT_CACHE_NO_HIT(Z72_CACHE_MASK_INVALIDATE, neighbor_stock_data, 32u, 64u);
    Z72_ASSERT_CACHE_COVERED(Z72_CACHE_MASK_CLEAN, slave_state_addr, 12u, 64u);
}

static void signal_on_first_wait(int event_id, uint32_t wait_bits, int wait_forever,
                                 uint32_t timeout_ms, uint32_t call_index, void *ctx)
{
    (void)timeout_ms;
    (void)wait_forever;
    int *triggered = (int *)ctx;
    if (call_index == 0u) {
        *triggered = 1;
        z72_mock_event_set(event_id, wait_bits);
    }
}

static void release_lock_on_second_sleep(uint32_t ms, uint32_t call_index, void *ctx)
{
    (void)ms;
    uint32_t *busy = (uint32_t *)ctx;
    if (call_index == 1u) *busy = 0u;
}

Z72_TEST(test_rtos_mock_zero_hz_idle_and_doorbell)
{
    z72_mock_rtos_reset();

    /* Event-driven 0-Hz idle wait + external signal delivery */
    int ev = z72_mock_event_create(0u);
    Z72_ASSERT_GT(ev, 0);

    int producer_ran = 0;
    z72_mock_rtos.on_wait_block = signal_on_first_wait;
    z72_mock_rtos.on_wait_block_ctx = &producer_ran;

    uint32_t got_bits = 0u;
    int rc = z72_mock_event_wait(ev, 1u, 1, 0u, &got_bits);
    Z72_ASSERT_EQ(rc, Z72_MOCK_RTOS_E_OK);
    Z72_ASSERT_EQ(producer_ran, 1);
    Z72_ASSERT_EQ(got_bits, 1u);
    Z72_ASSERT_EQ(z72_mock_rtos.event_wait_forever_calls, 1u);
    Z72_ASSERT_ZERO_IDLE_POLLING();

    Z72_ASSERT_EQ(z72_mock_event_clear_bits(ev, 1u), Z72_MOCK_RTOS_E_OK);
    Z72_ASSERT_EQ(z72_mock_event_bits(ev), 0u);

    /* Per-task wake isolation (e.g. slave doorbell routing) */
    z72_mock_rtos_wake_task(102);
    z72_mock_rtos_wake_task(102);
    Z72_ASSERT_EQ(z72_mock_rtos_task_wake_count(101), 0u);
    Z72_ASSERT_EQ(z72_mock_rtos_task_wake_count(102), 2u);
    Z72_ASSERT_EQ(z72_mock_rtos_task_wake_count(103), 0u);

    /* Bounded retry sleep hook simulation */
    uint32_t busy = 1u;
    z72_mock_rtos.on_sleep = release_lock_on_second_sleep;
    z72_mock_rtos.on_sleep_ctx = &busy;
    while (busy) {
        z72_mock_rtos_sleep(5u);
    }
    Z72_ASSERT_EQ(z72_mock_rtos.sleep_calls, 2u);
    Z72_ASSERT_EQ(z72_mock_rtos.sleep_total_ms, 10u);
    Z72_ASSERT_EQ(z72_mock_rtos.now_ms, 10u);

    /* Event create failure injection */
    z72_mock_rtos.fail_event_create = 1;
    Z72_ASSERT_LT(z72_mock_event_create(0u), 0);
}

int main(void)
{
    Z72_RUN(test_ilp32_abi_and_runtime);
    Z72_RUN(test_assert_macros);
    Z72_RUN(test_cache_mock_partial_line_and_neighbor);
    Z72_RUN(test_rtos_mock_zero_hz_idle_and_doorbell);
    return z72_test_summary();
}
