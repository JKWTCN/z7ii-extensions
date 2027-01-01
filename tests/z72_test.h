/* SPDX-License-Identifier: MIT */
/* Lightweight zero-dependency C test harness and firmware mock primitives for Z7II tests. */
#ifndef Z72_TEST_H
#define Z72_TEST_H

#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef Z72_TEST_EXTERN
#define Z72_TEST_LINK_ extern
#elif defined(Z72_TEST_EXPORT)
#define Z72_TEST_LINK_
#else
#define Z72_TEST_LINK_ static
#endif

struct z72_test_state {
    int tests_run;
    int tests_failed;
    int current_failed;
    const char *current_name;
};

#ifndef Z72_TEST_EXTERN
Z72_TEST_LINK_ struct z72_test_state z72_test_state_ = {0, 0, 0, "(none)"};
#else
extern struct z72_test_state z72_test_state_;
#endif

#define Z72_TEST(name) static void name(void)

static inline void z72_test_fail_loc_(const char *file, int line, const char *fmt, ...)
{
    va_list ap;
    z72_test_state_.current_failed = 1;
    fprintf(stderr, "  FAIL %s:%d [%s]: ", file, line,
            z72_test_state_.current_name ? z72_test_state_.current_name : "?");
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    fflush(stderr);
}

#define Z72_FAIL(fmt, ...) \
    do { \
        z72_test_fail_loc_(__FILE__, __LINE__, fmt, ##__VA_ARGS__); \
        return; \
    } while (0)

#define Z72_CHECK(cond) \
    do { \
        if (!(cond)) { \
            z72_test_fail_loc_(__FILE__, __LINE__, "assertion failed: %s", #cond); \
        } \
    } while (0)

#define Z72_ASSERT(cond) \
    do { \
        if (!(cond)) { \
            z72_test_fail_loc_(__FILE__, __LINE__, "assertion failed: %s", #cond); \
            return; \
        } \
    } while (0)

#define Z72_ASSERT_MSG(cond, fmt, ...) \
    do { \
        if (!(cond)) { \
            z72_test_fail_loc_(__FILE__, __LINE__, fmt, ##__VA_ARGS__); \
            return; \
        } \
    } while (0)

#define Z72_IS_SIGNED_(x) _Generic((x), \
    signed char: 1, \
    short: 1, \
    int: 1, \
    long: 1, \
    long long: 1, \
    char: ((int)(char)-1 < 0), \
    default: 0)

static inline int z72_int_cmp_(int a_signed, long long a_s, unsigned long long a_u,
                               int b_signed, long long b_s, unsigned long long b_u)
{
    int a_neg = a_signed && a_s < 0;
    int b_neg = b_signed && b_s < 0;
    if (a_neg != b_neg) return a_neg ? -1 : 1;
    if (a_neg) return (a_s < b_s) ? -1 : (a_s > b_s) ? 1 : 0;
    return (a_u < b_u) ? -1 : (a_u > b_u) ? 1 : 0;
}

static inline void z72_fmt_int_(char *buf, size_t n, int is_signed,
                                long long s_val, unsigned long long u_val)
{
    if (is_signed && s_val < 0) {
        snprintf(buf, n, "%lld (0x%llx)", s_val, (unsigned long long)s_val);
    } else {
        snprintf(buf, n, "%llu (0x%llx)", u_val, u_val);
    }
}

#define Z72_ASSERT_INT_CMP_(actual, expected, op_str, want_cond) \
    do { \
        __typeof__(actual) _z72_a = (actual); \
        __typeof__(expected) _z72_e = (expected); \
        int _z72_as = Z72_IS_SIGNED_(_z72_a); \
        int _z72_es = Z72_IS_SIGNED_(_z72_e); \
        int _z72_cmp = z72_int_cmp_(_z72_as, (long long)_z72_a, (unsigned long long)_z72_a, \
                                    _z72_es, (long long)_z72_e, (unsigned long long)_z72_e); \
        if (!(_z72_cmp want_cond)) { \
            char _z72_ab[64], _z72_eb[64]; \
            z72_fmt_int_(_z72_ab, sizeof(_z72_ab), _z72_as, (long long)_z72_a, (unsigned long long)_z72_a); \
            z72_fmt_int_(_z72_eb, sizeof(_z72_eb), _z72_es, (long long)_z72_e, (unsigned long long)_z72_e); \
            z72_test_fail_loc_(__FILE__, __LINE__, "expected (%s) %s (%s), got %s vs %s", \
                               #actual, op_str, #expected, _z72_ab, _z72_eb); \
            return; \
        } \
    } while (0)

#define Z72_ASSERT_EQ(actual, expected) Z72_ASSERT_INT_CMP_(actual, expected, "==", == 0)
#define Z72_ASSERT_NE(actual, expected) Z72_ASSERT_INT_CMP_(actual, expected, "!=", != 0)
#define Z72_ASSERT_LT(actual, expected) Z72_ASSERT_INT_CMP_(actual, expected, "<", < 0)
#define Z72_ASSERT_LE(actual, expected) Z72_ASSERT_INT_CMP_(actual, expected, "<=", <= 0)
#define Z72_ASSERT_GT(actual, expected) Z72_ASSERT_INT_CMP_(actual, expected, ">", > 0)
#define Z72_ASSERT_GE(actual, expected) Z72_ASSERT_INT_CMP_(actual, expected, ">=", >= 0)

#define Z72_ASSERT_PTR_EQ(actual, expected) \
    do { \
        const volatile void *_z72_pa = (const volatile void *)(actual); \
        const volatile void *_z72_pe = (const volatile void *)(expected); \
        if (_z72_pa != _z72_pe) { \
            z72_test_fail_loc_(__FILE__, __LINE__, "expected %s == %s, got %p vs %p", \
                               #actual, #expected, (const void *)(uintptr_t)_z72_pa, \
                               (const void *)(uintptr_t)_z72_pe); \
            return; \
        } \
    } while (0)

#define Z72_ASSERT_PTR_NE(actual, expected) \
    do { \
        const volatile void *_z72_pa = (const volatile void *)(actual); \
        const volatile void *_z72_pe = (const volatile void *)(expected); \
        if (_z72_pa == _z72_pe) { \
            z72_test_fail_loc_(__FILE__, __LINE__, "expected %s != %s, both were %p", \
                               #actual, #expected, (const void *)(uintptr_t)_z72_pa); \
            return; \
        } \
    } while (0)

#define Z72_ASSERT_STR_EQ(actual, expected) \
    do { \
        const char *_z72_sa = (actual); \
        const char *_z72_se = (expected); \
        if (!_z72_sa || !_z72_se || strcmp(_z72_sa, _z72_se) != 0) { \
            z72_test_fail_loc_(__FILE__, __LINE__, "expected %s == %s, got \"%s\" vs \"%s\"", \
                               #actual, #expected, _z72_sa ? _z72_sa : "(null)", \
                               _z72_se ? _z72_se : "(null)"); \
            return; \
        } \
    } while (0)

#define Z72_ASSERT_MEM_EQ(actual, expected, bytes) \
    do { \
        const unsigned char *_z72_ma = (const unsigned char *)(actual); \
        const unsigned char *_z72_me = (const unsigned char *)(expected); \
        size_t _z72_mn = (size_t)(bytes); \
        for (size_t _z72_mi = 0; _z72_mi < _z72_mn; ++_z72_mi) { \
            if (_z72_ma[_z72_mi] != _z72_me[_z72_mi]) { \
                z72_test_fail_loc_(__FILE__, __LINE__, \
                                   "memory mismatch in %s vs %s at offset %zu: 0x%02x != 0x%02x", \
                                   #actual, #expected, _z72_mi, _z72_ma[_z72_mi], _z72_me[_z72_mi]); \
                return; \
            } \
        } \
    } while (0)

#define Z72_ASSERT_NEAR(actual, expected, tol) \
    do { \
        double _z72_fa = (double)(actual); \
        double _z72_fe = (double)(expected); \
        double _z72_ft = (double)(tol); \
        double _z72_fd = fabs(_z72_fa - _z72_fe); \
        if (!(_z72_fd <= _z72_ft)) { \
            z72_test_fail_loc_(__FILE__, __LINE__, \
                               "expected |%s - %s| <= %g, got %.9g vs %.9g (diff %.9g)", \
                               #actual, #expected, _z72_ft, _z72_fa, _z72_fe, _z72_fd); \
            return; \
        } \
    } while (0)

static inline void z72_test_run_fn_(const char *name, void (*fn)(void))
{
    z72_test_state_.current_name = name;
    z72_test_state_.current_failed = 0;
    z72_test_state_.tests_run++;
    fn();
    if (z72_test_state_.current_failed) {
        z72_test_state_.tests_failed++;
        printf("[FAIL] %s\n", name);
    } else {
        printf("[PASS] %s\n", name);
    }
    fflush(stdout);
}

#define Z72_RUN(fn) z72_test_run_fn_(#fn, (fn))

static inline int z72_test_summary(void)
{
    int passed = z72_test_state_.tests_run - z72_test_state_.tests_failed;
    printf("z72_test: %d/%d passed\n", passed, z72_test_state_.tests_run);
    fflush(stdout);
    if (z72_test_state_.tests_run == 0) {
        fprintf(stderr, "z72_test: no tests were executed\n");
        fflush(stderr);
        return 1;
    }
    return z72_test_state_.tests_failed == 0 ? 0 : 1;
}

#define Z72_TEST_SUMMARY() z72_test_summary()

/* =========================================================================
 * Reusable Firmware Mock 1: Cortex-A7 / Cortex-A9 Cache Maintenance Recorder
 * ========================================================================= */

#ifndef Z72_MOCK_CACHE_MAX_OPS
#define Z72_MOCK_CACHE_MAX_OPS 4096u
#endif

enum z72_cache_op_kind {
    Z72_CACHE_OP_CLEAN            = 1u << 0, /* DCCMVAC  (mcr p15,0,r,c7,c10,1) */
    Z72_CACHE_OP_INVALIDATE       = 1u << 1, /* DCIMVAC  (mcr p15,0,r,c7,c6,1)  */
    Z72_CACHE_OP_CLEAN_INVALIDATE = 1u << 2, /* DCCIMVAC (mcr p15,0,r,c7,c14,1) */
    Z72_CACHE_OP_CLEAN_POU        = 1u << 3, /* DCCMVAU  (mcr p15,0,r,c7,c11,1) */
    Z72_CACHE_OP_ICACHE_ALL       = 1u << 4, /* ICIALLU  (mcr p15,0,r,c7,c1,0)  */
    Z72_CACHE_OP_DSB              = 1u << 5,
    Z72_CACHE_OP_ISB              = 1u << 6,
    Z72_CACHE_OP_DMB              = 1u << 7
};

enum {
    Z72_CACHE_MASK_ANY              = 0xffu,
    Z72_CACHE_MASK_CLEAN            = Z72_CACHE_OP_CLEAN,
    Z72_CACHE_MASK_INVALIDATE       = Z72_CACHE_OP_INVALIDATE,
    Z72_CACHE_MASK_CLEAN_INVALIDATE = Z72_CACHE_OP_CLEAN_INVALIDATE,
    Z72_CACHE_MASK_CLEAN_POU        = Z72_CACHE_OP_CLEAN_POU,
    Z72_CACHE_MASK_CLEAN_TO_POC     = Z72_CACHE_OP_CLEAN | Z72_CACHE_OP_CLEAN_INVALIDATE,
    Z72_CACHE_MASK_INVAL_FROM_POC   = Z72_CACHE_OP_INVALIDATE | Z72_CACHE_OP_CLEAN_INVALIDATE
};

struct z72_mock_cache_entry {
    uint32_t op;
    uintptr_t mva;
};

struct z72_mock_cache_log {
    struct z72_mock_cache_entry entries[Z72_MOCK_CACHE_MAX_OPS];
    uint32_t count;
    uint32_t total_ops;
    int overflow;
};

#ifndef Z72_TEST_EXTERN
Z72_TEST_LINK_ struct z72_mock_cache_log z72_mock_cache = {0};
#else
extern struct z72_mock_cache_log z72_mock_cache;
#endif

static inline void z72_mock_cache_reset(void)
{
    memset(&z72_mock_cache, 0, sizeof(z72_mock_cache));
}

static inline void z72_mock_cache_record(uint32_t op, uintptr_t mva)
{
    z72_mock_cache.total_ops++;
    if (z72_mock_cache.count < Z72_MOCK_CACHE_MAX_OPS) {
        z72_mock_cache.entries[z72_mock_cache.count].op = op;
        z72_mock_cache.entries[z72_mock_cache.count].mva = mva;
        z72_mock_cache.count++;
    } else {
        z72_mock_cache.overflow = 1;
    }
}

static inline uint32_t z72_mock_cache_count(uint32_t op_mask)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < z72_mock_cache.count; ++i) {
        if (z72_mock_cache.entries[i].op & op_mask) n++;
    }
    return n;
}

static inline int z72_mock_cache_is_pow2_(uint32_t v)
{
    return v != 0u && (v & (v - 1u)) == 0u;
}

/* Returns 1 if an uncovered cache line exists in [addr, addr + bytes) (setting *out_line),
 * or 0 if every line overlapping the span was covered by at least one op matching op_mask. */
static inline int z72_mock_cache_first_uncovered_line(uint32_t op_mask, uintptr_t addr,
                                                      size_t bytes, uint32_t line_bytes,
                                                      uintptr_t *out_line)
{
    if (bytes == 0u) return 0;
    if (!z72_mock_cache_is_pow2_(line_bytes)) {
        if (out_line) *out_line = addr;
        return 1;
    }
    uint64_t mask = (uint64_t)line_bytes - 1u;
    uint64_t start = (uint64_t)addr & ~mask;
    uint64_t end = (uint64_t)addr + (uint64_t)bytes;
    for (uint64_t line = start; line < end; line += line_bytes) {
        int covered = 0;
        for (uint32_t i = 0; i < z72_mock_cache.count; ++i) {
            const struct z72_mock_cache_entry *e = &z72_mock_cache.entries[i];
            if (!(e->op & op_mask)) continue;
            if (((uint64_t)e->mva & ~mask) == line) {
                covered = 1;
                break;
            }
        }
        if (!covered) {
            if (out_line) *out_line = (uintptr_t)line;
            return 1;
        }
    }
    return 0;
}

static inline int z72_mock_cache_span_covered(uint32_t op_mask, uintptr_t addr,
                                              size_t bytes, uint32_t line_bytes)
{
    return !z72_mock_cache_first_uncovered_line(op_mask, addr, bytes, line_bytes, NULL);
}

/* Counts recorded ops matching op_mask whose affected hardware cache line
 * [mva & ~(line_bytes-1), mva_line + line_bytes) overlaps [addr, addr + bytes). */
static inline uint32_t z72_mock_cache_hits_range(uint32_t op_mask, uintptr_t addr,
                                                 size_t bytes, uint32_t line_bytes)
{
    if (bytes == 0u || !z72_mock_cache_is_pow2_(line_bytes)) return 0u;
    uint64_t mask = (uint64_t)line_bytes - 1u;
    uint64_t lo = (uint64_t)addr;
    uint64_t hi = lo + (uint64_t)bytes;
    uint32_t hits = 0u;
    for (uint32_t i = 0; i < z72_mock_cache.count; ++i) {
        const struct z72_mock_cache_entry *e = &z72_mock_cache.entries[i];
        if (!(e->op & op_mask)) continue;
        uint64_t line_lo = (uint64_t)e->mva & ~mask;
        uint64_t line_hi = line_lo + (uint64_t)line_bytes;
        if (line_lo < hi && line_hi > lo) hits++;
    }
    return hits;
}

static inline int z72_mock_cache_first_hit(uint32_t op_mask, uintptr_t addr,
                                           size_t bytes, uint32_t line_bytes,
                                           uintptr_t *out_mva)
{
    if (bytes == 0u || !z72_mock_cache_is_pow2_(line_bytes)) return 0;
    uint64_t mask = (uint64_t)line_bytes - 1u;
    uint64_t lo = (uint64_t)addr;
    uint64_t hi = lo + (uint64_t)bytes;
    for (uint32_t i = 0; i < z72_mock_cache.count; ++i) {
        const struct z72_mock_cache_entry *e = &z72_mock_cache.entries[i];
        if (!(e->op & op_mask)) continue;
        uint64_t line_lo = (uint64_t)e->mva & ~mask;
        uint64_t line_hi = line_lo + (uint64_t)line_bytes;
        if (line_lo < hi && line_hi > lo) {
            if (out_mva) *out_mva = e->mva;
            return 1;
        }
    }
    return 0;
}

/* Convenience hook macros for firmware cache-op stubs */
#define Z72_MOCK_CACHE_CLEAN(ptr)            z72_mock_cache_record(Z72_CACHE_OP_CLEAN, (uintptr_t)(ptr))
#define Z72_MOCK_CACHE_INVALIDATE(ptr)       z72_mock_cache_record(Z72_CACHE_OP_INVALIDATE, (uintptr_t)(ptr))
#define Z72_MOCK_CACHE_CLEAN_INVALIDATE(ptr) z72_mock_cache_record(Z72_CACHE_OP_CLEAN_INVALIDATE, (uintptr_t)(ptr))
#define Z72_MOCK_CACHE_CLEAN_POU(ptr)        z72_mock_cache_record(Z72_CACHE_OP_CLEAN_POU, (uintptr_t)(ptr))
#define Z72_MOCK_CACHE_ICACHE_ALL()          z72_mock_cache_record(Z72_CACHE_OP_ICACHE_ALL, 0u)
#define Z72_MOCK_CACHE_DSB()                 z72_mock_cache_record(Z72_CACHE_OP_DSB, 0u)
#define Z72_MOCK_CACHE_ISB()                 z72_mock_cache_record(Z72_CACHE_OP_ISB, 0u)
#define Z72_MOCK_CACHE_DMB()                 z72_mock_cache_record(Z72_CACHE_OP_DMB, 0u)

#define Z72_ASSERT_CACHE_COVERED(op_mask, addr, bytes, line_bytes) \
    do { \
        uintptr_t _z72_miss = 0u; \
        if (z72_mock_cache_first_uncovered_line((op_mask), (uintptr_t)(addr), (size_t)(bytes), \
                                                (uint32_t)(line_bytes), &_z72_miss)) { \
            z72_test_fail_loc_(__FILE__, __LINE__, \
                               "cache span [0x%llx..0x%llx) (line=%u) missed line 0x%llx (op_mask=0x%x)", \
                               (unsigned long long)(uintptr_t)(addr), \
                               (unsigned long long)((uint64_t)(uintptr_t)(addr) + (uint64_t)(size_t)(bytes)), \
                               (unsigned)(line_bytes), (unsigned long long)_z72_miss, (unsigned)(op_mask)); \
            return; \
        } \
    } while (0)

#define Z72_ASSERT_CACHE_NO_HIT(op_mask, addr, bytes, line_bytes) \
    do { \
        uintptr_t _z72_hit_mva = 0u; \
        if (z72_mock_cache_first_hit((op_mask), (uintptr_t)(addr), (size_t)(bytes), \
                                     (uint32_t)(line_bytes), &_z72_hit_mva)) { \
            z72_test_fail_loc_(__FILE__, __LINE__, \
                               "unexpected cache op (mask=0x%x) at MVA 0x%llx overlapped protected range [0x%llx..0x%llx) (line=%u)", \
                               (unsigned)(op_mask), (unsigned long long)_z72_hit_mva, \
                               (unsigned long long)(uintptr_t)(addr), \
                               (unsigned long long)((uint64_t)(uintptr_t)(addr) + (uint64_t)(size_t)(bytes)), \
                               (unsigned)(line_bytes)); \
            return; \
        } \
    } while (0)

/* =========================================================================
 * Reusable Firmware Mock 2: RTOS Sleep / Event-Flag / Task Wakeup Counters
 * ========================================================================= */

enum {
    Z72_MOCK_RTOS_MAX_EVENTS = 32,
    Z72_MOCK_RTOS_MAX_WAKES  = 256,
    Z72_MOCK_RTOS_E_OK       = 0,
    Z72_MOCK_RTOS_E_ID       = -18,
    Z72_MOCK_RTOS_E_LIMIT    = -34,
    Z72_MOCK_RTOS_E_TMOUT    = -50
};

typedef void (*z72_mock_sleep_hook_fn)(uint32_t ms, uint32_t call_index, void *ctx);
typedef void (*z72_mock_wait_hook_fn)(int event_id, uint32_t wait_bits, int wait_forever,
                                      uint32_t timeout_ms, uint32_t call_index, void *ctx);

struct z72_mock_rtos_event {
    int active;
    uint32_t bits;
};

struct z72_mock_rtos_state {
    uint32_t now_ms;
    uint32_t sleep_calls;
    uint32_t sleep_total_ms;
    uint32_t poll_wakeups;
    uint32_t event_create_calls;
    uint32_t event_set_calls;
    uint32_t event_clear_calls;
    uint32_t event_wait_calls;
    uint32_t event_wait_forever_calls;
    uint32_t event_wait_timeouts;
    uint32_t task_spawn_calls;
    uint32_t task_exit_calls;
    uint32_t task_wake_calls;
    int woke_task_ids[Z72_MOCK_RTOS_MAX_WAKES];
    uint32_t woke_task_recorded;
    int fail_event_create;
    struct z72_mock_rtos_event events[Z72_MOCK_RTOS_MAX_EVENTS];
    z72_mock_sleep_hook_fn on_sleep;
    void *on_sleep_ctx;
    z72_mock_wait_hook_fn on_wait_block;
    void *on_wait_block_ctx;
};

#ifndef Z72_TEST_EXTERN
Z72_TEST_LINK_ struct z72_mock_rtos_state z72_mock_rtos = {0};
#else
extern struct z72_mock_rtos_state z72_mock_rtos;
#endif

static inline void z72_mock_rtos_reset(void)
{
    memset(&z72_mock_rtos, 0, sizeof(z72_mock_rtos));
}

static inline void z72_mock_rtos_advance_ms(uint32_t ms)
{
    z72_mock_rtos.now_ms += ms;
}

static inline void z72_mock_rtos_sleep(uint32_t ms)
{
    uint32_t idx = z72_mock_rtos.sleep_calls++;
    z72_mock_rtos.sleep_total_ms += ms;
    z72_mock_rtos.now_ms += ms;
    if (z72_mock_rtos.on_sleep) {
        z72_mock_rtos.on_sleep(ms, idx, z72_mock_rtos.on_sleep_ctx);
    }
}

static inline void z72_mock_rtos_poll_wakeup(void)
{
    z72_mock_rtos.poll_wakeups++;
}

static inline void z72_mock_rtos_task_spawn(void)
{
    z72_mock_rtos.task_spawn_calls++;
}

static inline void z72_mock_rtos_task_exit(void)
{
    z72_mock_rtos.task_exit_calls++;
}

static inline int z72_mock_rtos_wake_task(int task_id)
{
    z72_mock_rtos.task_wake_calls++;
    if (z72_mock_rtos.woke_task_recorded < Z72_MOCK_RTOS_MAX_WAKES) {
        z72_mock_rtos.woke_task_ids[z72_mock_rtos.woke_task_recorded++] = task_id;
    }
    return Z72_MOCK_RTOS_E_OK;
}

static inline uint32_t z72_mock_rtos_task_wake_count(int task_id)
{
    uint32_t n = 0u;
    for (uint32_t i = 0; i < z72_mock_rtos.woke_task_recorded; ++i) {
        if (z72_mock_rtos.woke_task_ids[i] == task_id) n++;
    }
    return n;
}

static inline int z72_mock_event_create(uint32_t init_bits)
{
    z72_mock_rtos.event_create_calls++;
    if (z72_mock_rtos.fail_event_create) return Z72_MOCK_RTOS_E_LIMIT;
    for (int i = 0; i < Z72_MOCK_RTOS_MAX_EVENTS; ++i) {
        if (!z72_mock_rtos.events[i].active) {
            z72_mock_rtos.events[i].active = 1;
            z72_mock_rtos.events[i].bits = init_bits;
            return i + 1; /* Positive T-Kernel style IDs: 1..N */
        }
    }
    return Z72_MOCK_RTOS_E_LIMIT;
}

static inline int z72_mock_event_set(int id, uint32_t bits)
{
    z72_mock_rtos.event_set_calls++;
    if (id < 1 || id > Z72_MOCK_RTOS_MAX_EVENTS || !z72_mock_rtos.events[id - 1].active) {
        return Z72_MOCK_RTOS_E_ID;
    }
    z72_mock_rtos.events[id - 1].bits |= bits;
    return Z72_MOCK_RTOS_E_OK;
}

/* T-Kernel tk_clr_flg convention: bits &= and_mask */
static inline int z72_mock_event_clear_mask(int id, uint32_t and_mask)
{
    z72_mock_rtos.event_clear_calls++;
    if (id < 1 || id > Z72_MOCK_RTOS_MAX_EVENTS || !z72_mock_rtos.events[id - 1].active) {
        return Z72_MOCK_RTOS_E_ID;
    }
    z72_mock_rtos.events[id - 1].bits &= and_mask;
    return Z72_MOCK_RTOS_E_OK;
}

/* Convenience helper: bits &= ~bits_to_clear */
static inline int z72_mock_event_clear_bits(int id, uint32_t bits_to_clear)
{
    return z72_mock_event_clear_mask(id, ~bits_to_clear);
}

static inline uint32_t z72_mock_event_bits(int id)
{
    if (id < 1 || id > Z72_MOCK_RTOS_MAX_EVENTS || !z72_mock_rtos.events[id - 1].active) return 0u;
    return z72_mock_rtos.events[id - 1].bits;
}

static inline int z72_mock_event_wait(int id, uint32_t wait_bits, int wait_forever,
                                      uint32_t timeout_ms, uint32_t *out_bits)
{
    uint32_t idx = z72_mock_rtos.event_wait_calls++;
    if (wait_forever) z72_mock_rtos.event_wait_forever_calls++;
    if (id < 1 || id > Z72_MOCK_RTOS_MAX_EVENTS || !z72_mock_rtos.events[id - 1].active) {
        return Z72_MOCK_RTOS_E_ID;
    }
    struct z72_mock_rtos_event *ev = &z72_mock_rtos.events[id - 1];
    if ((ev->bits & wait_bits) != 0u) {
        if (out_bits) *out_bits = ev->bits;
        return Z72_MOCK_RTOS_E_OK;
    }
    if (z72_mock_rtos.on_wait_block) {
        z72_mock_rtos.on_wait_block(id, wait_bits, wait_forever, timeout_ms, idx,
                                    z72_mock_rtos.on_wait_block_ctx);
        if ((ev->bits & wait_bits) != 0u) {
            if (out_bits) *out_bits = ev->bits;
            return Z72_MOCK_RTOS_E_OK;
        }
    }
    if (!wait_forever) {
        z72_mock_rtos.now_ms += timeout_ms;
    }
    z72_mock_rtos.event_wait_timeouts++;
    if (out_bits) *out_bits = ev->bits;
    return Z72_MOCK_RTOS_E_TMOUT;
}

#define Z72_ASSERT_ZERO_IDLE_POLLING() \
    do { \
        Z72_ASSERT_EQ(z72_mock_rtos.sleep_calls, 0u); \
        Z72_ASSERT_EQ(z72_mock_rtos.poll_wakeups, 0u); \
    } while (0)

#endif /* Z72_TEST_H */
