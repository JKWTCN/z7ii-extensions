/* SPDX-License-Identifier: MIT */
/* Host C test suite for runtime.c (slave + main), code_copy.h, slave_peer.h,
 * card_peer.c, usb_ptp.c, startup.c, task_wake.h, host/card_slave.c, and
 * subject_af_slave.c doorbell wake routing.
 *
 * Driven by test_sdk_core.py using write_wrapped_source() with line-preserving
 * token transforms (-DZ72_WRAPPED_BUILD=1 -DZ72_RT_PART=1..5) so llvm-cov maps
 * 100% of executed lines directly to real repo files with zero ghost temp paths.
 * When run standalone via run_tests.py --c-only, verifies ABI/header contracts. */

#include "z72_test.h"
#include "z72_mock_mmio.h"
#include <setjmp.h>

#if defined(Z72_WRAPPED_BUILD) && Z72_RT_PART == 1
/* ==========================================================================
 * Part 1: runtime.c (Slave), code_copy.h, slave_peer.h, dual_host.h, task_wake.h
 * ========================================================================== */

#include <stdint.h>

typedef unsigned int z72_u32;
enum { OP_DCCMVAC = 1, OP_DCIMVAC = 2, OP_DCCIMVAC = 3, OP_DCCMVAU = 4 };
static int g_rec_ops[1024];
static uint32_t g_rec_addrs[1024];
static int g_rec_count;
static int g_sync_code_calls;

static void test_record_mcr(int op, uint32_t addr)
{
    if (g_rec_count < 1024) {
        g_rec_ops[g_rec_count] = op;
        g_rec_addrs[g_rec_count] = addr;
    }
    g_rec_count++;
}

static void reset_mcr(void)
{
    g_rec_count = 0;
    g_sync_code_calls = 0;
}

/* Mock state for slave_peer.h */
struct mock_boot_state {
    uint32_t request;
    int status;
    uint32_t image;
};
static struct mock_boot_state g_boot_state;
static uint32_t g_notify_res, g_notify_cmd, g_notify_calls;
static int g_notify_ret = 1;

static int mock_notify_ring(uint32_t res, uint32_t cmd, uint32_t a, const void *b)
{
    (void)a;
    (void)b;
    g_notify_res = res;
    g_notify_cmd = cmd;
    g_notify_calls++;
    return g_notify_ret;
}

/* Mock state for task_wake.h */
static int g_tw_fail_create, g_tw_next_id = 42;
static z72_u32 g_tw_flag_bits;
static int g_tw_cre_calls, g_tw_set_calls, g_tw_clr_calls;
static int g_tw_wai_forever_calls, g_tw_wai_timeout_calls, g_tw_dly_calls;
static z72_u32 g_tw_last_timeout, g_tw_last_dly;
static int g_tw_spurious_zero;
static int g_tw_exit_calls;
static jmp_buf g_tw_exit_env;

static void mock_cre_flg(z72_u32 *ev)
{
    g_tw_cre_calls++;
    *ev = g_tw_fail_create ? 0u : (z72_u32)(g_tw_next_id++);
}
static void mock_set_flg(z72_u32 *ev, z72_u32 bits)
{
    (void)ev;
    g_tw_set_calls++;
    g_tw_flag_bits |= bits;
}
static void mock_clr_flg(z72_u32 *ev, z72_u32 bits)
{
    (void)ev;
    g_tw_clr_calls++;
    g_tw_flag_bits &= ~bits;
}
static void mock_wai_forever(z72_u32 *ev, z72_u32 pattern, z72_u32 *out)
{
    (void)ev;
    g_tw_wai_forever_calls++;
    if (out) *out = g_tw_spurious_zero ? 0u : (g_tw_flag_bits & pattern);
}
static int mock_wai_timeout(z72_u32 *ev, z72_u32 pattern, z72_u32 *out, z72_u32 tmo)
{
    (void)ev;
    g_tw_wai_timeout_calls++;
    g_tw_last_timeout = tmo;
    z72_u32 hit = g_tw_flag_bits & pattern;
    if (out) *out = hit;
    return hit != 0u;
}
static void mock_dly_tsk(z72_u32 ms)
{
    g_tw_dly_calls++;
    g_tw_last_dly = ms;
}
static void mock_ext_tsk(void)
{
    g_tw_exit_calls++;
    longjmp(g_tw_exit_env, 1);
}

#define Z72_SUBJECT_AF_SLAVE 1
#include "runtime_slave_wrapped.c"
#include "code_copy_wrapped.h"
#include "slave_peer_wrapped.h"
#include "dual_host_wrapped.h"
#include "task_wake_wrapped.h"

Z72_TEST(test_runtime_slave_memclr_and_memcpy)
{
    static const uint32_t sizes[] = {
        0, 1, 2, 3, 4, 5, 7, 8, 15, 16, 28, 31, 32, 33,
        63, 64, 65, 99, 128, 255, 256, 4096, 4099
    };
    unsigned char buf[4099 + 192];
    unsigned char src[4099 + 192];

    for (uint32_t off = 0; off < 4u; ++off) {
        for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
            uint32_t sz = sizes[i];
            memset(buf, 0xa5, sizeof(buf));
            __aeabi_memclr8(buf + 64u + off, sz);
            for (uint32_t k = 0; k < 64u + off; ++k) Z72_ASSERT_EQ(buf[k], 0xa5);
            for (uint32_t k = 0; k < sz; ++k) Z72_ASSERT_EQ(buf[64u + off + k], 0x00);
            for (uint32_t k = 64u + off + sz; k < 128u + off + sz; ++k) Z72_ASSERT_EQ(buf[k], 0xa5);

            memset(buf, 0x5a, sizeof(buf));
            for (uint32_t k = 0; k < sz; ++k) src[64u + off + k] = (unsigned char)(k * 37u + 13u);
            __aeabi_memcpy4(buf + 64u + off, src + 64u + off, sz);
            for (uint32_t k = 0; k < 64u + off; ++k) Z72_ASSERT_EQ(buf[k], 0x5a);
            if (sz) Z72_ASSERT_MEM_EQ(buf + 64u + off, src + 64u + off, sz);
            for (uint32_t k = 64u + off + sz; k < 128u + off + sz; ++k) Z72_ASSERT_EQ(buf[k], 0x5a);
        }
    }
    /* Exercise mixed alignment (aligned dst, unaligned src) */
    memset(buf, 0x33, 256);
    for (uint32_t k = 0; k < 100u; ++k) src[k + 1u] = (unsigned char)(k ^ 0x77u);
    __aeabi_memcpy4(buf + 64u, src + 1u, 100u);
    Z72_ASSERT_MEM_EQ(buf + 64u, src + 1u, 100u);
    /* Exercise alias entry points */
    memset(buf, 0xff, 128);
    __aeabi_memclr4(buf, 40u);
    for (uint32_t k = 0; k < 40u; ++k) Z72_ASSERT_EQ(buf[k], 0u);
    __aeabi_memcpy8(buf, src + 1u, 40u);
    Z72_ASSERT_MEM_EQ(buf, src + 1u, 40u);
}

Z72_TEST(test_code_copy_helpers)
{
    unsigned char src[16] = { 0x10, 0x20, 0x30, 0x40, 0x55, 0xaa, 0x01, 0x02 };
    unsigned char dst[16] = {0};
    z72_u32 hash = 2166136261u;
    for (z72_u32 i = 0; i < 8u; ++i) hash = (hash ^ src[i]) * 16777619u;

    Z72_ASSERT_EQ(copy_code(dst, (z72_u32)(uintptr_t)src, 8u, hash ^ 1u), 1u);
    Z72_ASSERT_EQ(copy_code(dst, (z72_u32)(uintptr_t)src, 8u, hash), 0u);
    Z72_ASSERT_MEM_EQ(dst, src, 8u);
    Z72_ASSERT_EQ(copy_code(dst, (z72_u32)(uintptr_t)src, 0u, 2166136261u), 0u);

    alignas(4) unsigned char stub[8] = {0};
    alignas(4) unsigned char site[4] = {0};
    write_stub((z72_u32)(uintptr_t)stub, 0xac201235u);
    z72_u32 w0 = 0, w1 = 0;
    memcpy(&w0, stub, 4);
    memcpy(&w1, stub + 4, 4);
    Z72_ASSERT_EQ(w0, 0xf000f8dfu);
    Z72_ASSERT_EQ(w1, 0xac201235u);

    write_call((z72_u32)(uintptr_t)site, (z72_u32)(uintptr_t)stub, 0xac205555u);
    unsigned short hw0 = 0, hw1 = 0;
    memcpy(&hw0, site, 2);
    memcpy(&hw1, site + 2, 2);
    Z72_ASSERT_EQ(hw0 & 0xfc00u, 0xf000u);
    Z72_ASSERT_EQ(hw1 & 0xf800u, 0xf800u);

    reset_mcr();
    sync_code();
    Z72_ASSERT_EQ(g_sync_code_calls, 1);
}

static void check_cache_vectors(int which, int expected_op)
{
    static const uint32_t vecs[][2] = {
        { 0x42c00000u, 0u },
        { 0x42c00000u, 4u },
        { 0x42c00000u, 32u },
        { 0x42c00000u, 64u },
        { 0x42c0001cu, 8u },
        { 0x42c0003cu, 8u },
        { 0x42c00014u, 244u },
        { 0xac20001eu, 6u },
        { 0xffffffe0u, 32u },
        { 0xffffffc4u, 0x100u },
    };
    for (size_t i = 0; i < sizeof(vecs) / sizeof(vecs[0]); ++i) {
        uint32_t addr = vecs[i][0], size = vecs[i][1];
        reset_mcr();
        void *p = (void *)(uintptr_t)addr;
        switch (which) {
        case 0: z72_slave_peer_clean(p, size); break;
        case 1: z72_slave_peer_invalidate(p, size); break;
        case 2: z72_slave_peer_clean_invalidate(p, size); break;
        case 3: z72_clean_to_poc(p, size); break;
        case 4: z72_invalidate_from_poc(p, size); break;
        case 5: clean_code((unsigned char *)p, size); break;
        default: break;
        }
        if (size == 0u) {
            Z72_ASSERT_EQ(g_rec_count, 0);
            continue;
        }
        Z72_ASSERT_GT(g_rec_count, 0);
        Z72_ASSERT_LT(g_rec_count, 256);
        uint32_t last = (size - 1u > ~0u - addr) ? ~0u : (addr + size - 1u);
        uint32_t first_line = addr & ~31u;
        uint32_t last_line = last & ~31u;
        uint32_t expected_lines = ((last_line - first_line) / 32u) + 1u;
        Z72_ASSERT_EQ((uint32_t)g_rec_count, expected_lines);
        for (int k = 0; k < g_rec_count; ++k) {
            Z72_ASSERT_EQ(g_rec_ops[k], expected_op);
            Z72_ASSERT_EQ(g_rec_addrs[k] & ~31u, first_line + (uint32_t)k * 32u);
        }
    }
}

Z72_TEST(test_cache_loops_and_slave_peer)
{
    check_cache_vectors(0, OP_DCCMVAC);
    check_cache_vectors(1, OP_DCIMVAC);
    check_cache_vectors(2, OP_DCCIMVAC);
    check_cache_vectors(3, OP_DCCMVAC);
    check_cache_vectors(4, OP_DCIMVAC);
    check_cache_vectors(5, OP_DCCMVAU);

    /* z72_slave_peer_alias bounds */
    Z72_ASSERT_PTR_EQ(z72_slave_peer_alias(0xc0000004u, 64u), NULL);
    Z72_ASSERT_PTR_EQ(z72_slave_peer_alias(0xc0000000u, Z72_SLAVE_RAM_BYTES + 1u), NULL);
    Z72_ASSERT_PTR_EQ(z72_slave_peer_alias(0xbfffffc0u, 64u), NULL);
    Z72_ASSERT_PTR_EQ(z72_slave_peer_alias(0xcfffffc0u, 128u), NULL);
    Z72_ASSERT_EQ((uintptr_t)z72_slave_peer_alias(0xc0100000u, 64u), 0x40100000u);

    /* z72_slave_peer_image: bad request alignment, out-of-range, nonzero status, valid */
    g_boot_state.request = 0x40000004u;
    g_boot_state.status = 0;
    g_boot_state.image = 0xc0100000u;
    Z72_ASSERT_PTR_EQ(z72_slave_peer_image(), NULL);
    g_boot_state.request = 0x50000000u;
    Z72_ASSERT_PTR_EQ(z72_slave_peer_image(), NULL);
    g_boot_state.request = 0x40000000u;
    g_boot_state.status = -1;
    Z72_ASSERT_PTR_EQ(z72_slave_peer_image(), NULL);
    g_boot_state.status = 0;
    Z72_ASSERT_EQ((uintptr_t)z72_slave_peer_image(), 0x40100000u);

    /* z72_slave_peer_wake_supported */
    struct z72_isp_peer_directory dir;
    memset(&dir, 0, sizeof(dir));
    Z72_ASSERT_EQ(z72_slave_peer_wake_supported((const void *)&dir), 0);
    dir.marker = ISP_PEER_DIRECTORY_MAGIC;
    Z72_ASSERT_EQ(z72_slave_peer_wake_supported((const void *)&dir), 0);
    dir.wake_command = Z72_SLAVE_WAKE_COMMAND;
    Z72_ASSERT_EQ(z72_slave_peer_wake_supported((const void *)&dir), 1);

    /* notify helpers */
    g_notify_calls = 0u;
    g_notify_ret = 1;
    Z72_ASSERT_EQ(z72_slave_peer_notify(), 1);
    Z72_ASSERT_EQ(g_notify_res, 8u);
    Z72_ASSERT_EQ(g_notify_cmd, Z72_SLAVE_WAKE_COMMAND);
    Z72_ASSERT_EQ(z72_slave_peer_notify_command(Z72_SLAVE_WAKE_LUT), 1);
    Z72_ASSERT_EQ(g_notify_cmd, Z72_SLAVE_WAKE_LUT);
    Z72_ASSERT_EQ(z72_slave_peer_notify_command(Z72_SLAVE_WAKE_MERGE), 1);
    Z72_ASSERT_EQ(g_notify_cmd, Z72_SLAVE_WAKE_MERGE);
}

Z72_TEST(test_task_wake_full_paths)
{
    struct z72_task_wake w = {0};
    g_tw_fail_create = 0; g_tw_next_id = 42; g_tw_flag_bits = 0u;
    g_tw_cre_calls = g_tw_set_calls = g_tw_clr_calls = 0;
    g_tw_wai_forever_calls = g_tw_wai_timeout_calls = g_tw_dly_calls = 0;
    g_tw_spurious_zero = 0; g_tw_exit_calls = 0;

    /* NULL guards */
    Z72_ASSERT_EQ(z72_task_wake_init(NULL), 0);
    z72_task_wake_signal(NULL);
    Z72_ASSERT_EQ(z72_task_wake_wait(NULL, 10u), 0);
    Z72_ASSERT_EQ(g_tw_dly_calls, 1);
    Z72_ASSERT_EQ(g_tw_last_dly, 10u);

    /* Idempotent init */
    Z72_ASSERT_EQ(z72_task_wake_init(&w), 1);
    Z72_ASSERT_EQ(w.event, 42u);
    Z72_ASSERT_EQ(g_tw_cre_calls, 1);
    Z72_ASSERT_EQ(z72_task_wake_init(&w), 1);
    Z72_ASSERT_EQ(g_tw_cre_calls, 1);

    /* Signal + FOREVER wait */
    z72_task_wake_signal(&w);
    Z72_ASSERT_EQ(g_tw_set_calls, 1);
    Z72_ASSERT_EQ(g_tw_flag_bits, 1u);
    Z72_ASSERT_EQ(z72_task_wake_wait(&w, Z72_WAKE_FOREVER), 1);
    Z72_ASSERT_EQ(g_tw_wai_forever_calls, 1);
    Z72_ASSERT_EQ(g_tw_clr_calls, 1);
    Z72_ASSERT_EQ(g_tw_flag_bits, 0u);
    Z72_ASSERT_EQ(g_tw_dly_calls, 1);

    /* Spurious zero bits on FOREVER wait does not clear */
    g_tw_spurious_zero = 1;
    Z72_ASSERT_EQ(z72_task_wake_wait(&w, Z72_WAKE_FOREVER), 0);
    Z72_ASSERT_EQ(g_tw_clr_calls, 1);
    g_tw_spurious_zero = 0;

    /* Bounded wait timeout and signaled */
    Z72_ASSERT_EQ(z72_task_wake_wait(&w, 100u), 0);
    Z72_ASSERT_EQ(g_tw_last_timeout, 100u);
    Z72_ASSERT_EQ(g_tw_clr_calls, 1);
    z72_task_wake_signal(&w);
    Z72_ASSERT_EQ(z72_task_wake_wait(&w, 250u), 1);
    Z72_ASSERT_EQ(g_tw_last_timeout, 250u);
    Z72_ASSERT_EQ(g_tw_clr_calls, 2);

    /* Create failure fallback: bounded sleep <= 50ms, signal is no-op, 0ms skips dly */
    struct z72_task_wake bad = {0};
    g_tw_fail_create = 1;
    Z72_ASSERT_EQ(z72_task_wake_init(&bad), 0);
    z72_task_wake_signal(&bad);
    Z72_ASSERT_EQ(g_tw_set_calls, 2);
    Z72_ASSERT_EQ(z72_task_wake_wait(&bad, Z72_WAKE_FOREVER), 0);
    Z72_ASSERT_EQ(g_tw_dly_calls, 2);
    Z72_ASSERT_EQ(g_tw_last_dly, 50u);
    Z72_ASSERT_EQ(z72_task_wake_wait(&bad, 0u), 0);
    Z72_ASSERT_EQ(g_tw_dly_calls, 2);
    Z72_ASSERT_EQ(z72_task_wake_wait(&bad, 15u), 0);
    Z72_ASSERT_EQ(g_tw_dly_calls, 3);
    Z72_ASSERT_EQ(g_tw_last_dly, 15u);

    /* Exit trap */
    if (setjmp(g_tw_exit_env) == 0) {
        z72_native_task_exit();
    }
    Z72_ASSERT_EQ(g_tw_exit_calls, 1);
}

int main(void)
{
    Z72_RUN(test_runtime_slave_memclr_and_memcpy);
    Z72_RUN(test_code_copy_helpers);
    Z72_RUN(test_cache_loops_and_slave_peer);
    Z72_RUN(test_task_wake_full_paths);
    return Z72_TEST_SUMMARY();
}

#elif defined(Z72_WRAPPED_BUILD) && Z72_RT_PART == 2
/* ==========================================================================
 * Part 2: runtime.c (Main), card_peer.c, usb_ptp.c
 * ========================================================================== */

#include "z72.h"

/* Mock for runtime.c main mode */
static void *g_rt_memcpy_dst;
static const void *g_rt_memcpy_src;
static z72_u32 g_rt_memcpy_size;
static void *g_rt_memclr_ptr;
static z72_u32 g_rt_memclr_size;

static void *mock_rt_memcpy(void *d, const void *s, z72_u32 n)
{
    g_rt_memcpy_dst = d; g_rt_memcpy_src = s; g_rt_memcpy_size = n;
    return d;
}
static void mock_rt_memclr(void *p, z72_u32 n)
{
    g_rt_memclr_ptr = p; g_rt_memclr_size = n;
}

/* Mock for card_peer.c */
#define Z72_FEATURES_H
typedef void (*z72_card_peer_handler)(z72_u32 event, z72_u32 packet);
struct z72_feature {
    void (*before_card_peer)(z72_u32 event, z72_u32 packet);
    void (*route_card_peer)(z72_u32 event, z72_u32 packet, z72_card_peer_handler native);
};
#define Z72_FEATURE_COUNT 3u
static z72_u32 g_cp_slot;
static int g_cp_obs_calls, g_cp_r1_calls, g_cp_r2_calls, g_cp_nat_calls;
static void mock_cp_native(z72_u32 e, z72_u32 p) { (void)e; (void)p; g_cp_nat_calls++; }
static void mock_cp_obs(z72_u32 e, z72_u32 p) { (void)e; (void)p; g_cp_obs_calls++; }
static void mock_cp_r1(z72_u32 e, z72_u32 p, z72_card_peer_handler n) { g_cp_r1_calls++; n(e, p); }
static void mock_cp_r2(z72_u32 e, z72_u32 p, z72_card_peer_handler n) { g_cp_r2_calls++; n(e, p); }
static const struct z72_feature g_f_empty = {0, 0};
static const struct z72_feature g_f_obs = { mock_cp_obs, 0 };
static const struct z72_feature g_f_r1 = { 0, mock_cp_r1 };
static const struct z72_feature g_f_r2 = { 0, mock_cp_r2 };
static const struct z72_feature *z72_feature_registry[Z72_FEATURE_COUNT] = { &g_f_obs, &g_f_r1, &g_f_r2 };

/* Mock for usb_ptp.c */
static z72_u32 g_ptp_cmd_slot, g_ptp_table_cache, g_ptp_transport;
static z72_u32 g_ptp_pkt[4];
static int g_ptp_pkt_null;
static int g_ptp_nat_calls, g_ptp_nat_mutates_cache;
static int g_ptp_disc_calls, g_ptp_active_ret = 1;
static void mock_ptp_native(void *task, z72_u32 events)
{
    (void)task; (void)events;
    g_ptp_nat_calls++;
    if (g_ptp_nat_mutates_cache) g_ptp_table_cache = 0x55555555u;
}
static const z72_u32 *mock_ptp_packet(void) { return g_ptp_pkt_null ? NULL : g_ptp_pkt; }
static void mock_ptp_disconnect(void) { g_ptp_disc_calls++; }
static int mock_ptp_active(void) { return g_ptp_active_ret; }

static volatile z72_u32 *ptp_word_ptr(z72_u32 addr)
{
    if (addr == 0xb188b778u) return &g_ptp_cmd_slot;
    if (addr == 0xb2a4e220u) return &g_ptp_table_cache;
    if (addr == 0xb18118b4u) return &g_ptp_transport;
    return z72_mock_word_ptr(addr);
}
#define WORD(a) (*ptp_word_ptr((z72_u32)(a)))

#include "runtime_main_wrapped.c"
#include "card_peer_wrapped.c"
#include "usb_ptp_wrapped.c"

Z72_TEST(test_runtime_main_delegates)
{
    unsigned char a[8], b[8];
    __aeabi_memcpy4(a, b, 12u);
    Z72_ASSERT_PTR_EQ(g_rt_memcpy_dst, a);
    Z72_ASSERT_PTR_EQ(g_rt_memcpy_src, b);
    Z72_ASSERT_EQ(g_rt_memcpy_size, 12u);
    __aeabi_memcpy8(a, b, 24u);
    Z72_ASSERT_EQ(g_rt_memcpy_size, 24u);

    __aeabi_memclr8(a, 16u);
    Z72_ASSERT_PTR_EQ(g_rt_memclr_ptr, a);
    Z72_ASSERT_EQ(g_rt_memclr_size, 16u);
    __aeabi_memclr4(a, 8u);
    Z72_ASSERT_EQ(g_rt_memclr_size, 8u);
}

Z72_TEST(test_card_peer_install_and_dispatch)
{
    /* No observers or routers -> leaves slot untouched */
    router = NULL;
    g_cp_slot = CARD_PEER_NATIVE;
    z72_feature_registry[0] = &g_f_empty;
    z72_feature_registry[1] = &g_f_empty;
    z72_feature_registry[2] = &g_f_empty;
    z72_card_peer_install();
    Z72_ASSERT_EQ(z72_card_peer_active(), 0);

    /* Observer only -> installs and calls native directly */
    z72_feature_registry[0] = &g_f_obs;
    g_cp_obs_calls = g_cp_nat_calls = 0;
    z72_card_peer_install();
    Z72_ASSERT_EQ(z72_card_peer_active(), 1);
    card_peer_dispatch(1u, 2u);
    Z72_ASSERT_EQ(g_cp_obs_calls, 1);
    Z72_ASSERT_EQ(g_cp_nat_calls, 1);

    /* Duplicate routers: keeps first router AND installs hook */
    router = NULL;
    g_cp_slot = CARD_PEER_NATIVE;
    z72_feature_registry[0] = &g_f_obs;
    z72_feature_registry[1] = &g_f_r1;
    z72_feature_registry[2] = &g_f_r2;
    g_cp_obs_calls = g_cp_r1_calls = g_cp_r2_calls = g_cp_nat_calls = 0;
    z72_card_peer_install();
    Z72_ASSERT_EQ(z72_card_peer_active(), 1);
    card_peer_dispatch(0x1111u, 0x2222u);
    Z72_ASSERT_EQ(g_cp_obs_calls, 1);
    Z72_ASSERT_EQ(g_cp_r1_calls, 1);
    Z72_ASSERT_EQ(g_cp_r2_calls, 0);
    Z72_ASSERT_EQ(g_cp_nat_calls, 1);
}

Z72_TEST(test_usb_ptp_register_and_command)
{
    static const struct z72_ptp_operation op0 = {
        .opcode = 0x9001u, .active = mock_ptp_active, .disconnect = mock_ptp_disconnect
    };
    static const struct z72_ptp_operation op1 = { .opcode = 0x9002u };
    static const struct z72_ptp_operation op_bad = { .opcode = 0x9999u };

    clients[0] = NULL; clients[1] = NULL;
    g_ptp_cmd_slot = COMMAND_NATIVE;

    /* Bounds checks */
    Z72_ASSERT_EQ(z72_ptp_register(Z72_PTP_CLIENTS, &op_bad), 0);
    Z72_ASSERT_EQ(z72_ptp_register(0xffffffffu, &op_bad), 0);
    Z72_ASSERT_EQ(g_ptp_cmd_slot, COMMAND_NATIVE);

    /* Contended slot rejected */
    g_ptp_cmd_slot = 0xdeadbeefu;
    Z72_ASSERT_EQ(z72_ptp_register(Z72_PTP_AF, &op0), 0);
    g_ptp_cmd_slot = COMMAND_NATIVE;

    /* Valid registration & idempotent re-register */
    Z72_ASSERT_EQ(z72_ptp_register(Z72_PTP_AF, &op0), 1);
    Z72_ASSERT_EQ(g_ptp_cmd_slot, (z72_u32)(uintptr_t)command);
    Z72_ASSERT_EQ(z72_ptp_register(Z72_PTP_AF, &op0), 1);
    Z72_ASSERT_EQ(z72_ptp_register(Z72_PTP_LOG, &op1), 1);

    /* command(): matching opcode active, restores TABLE_CACHE */
    g_ptp_transport = USB;
    g_ptp_pkt_null = 0;
    g_ptp_pkt[1] = (0x9001u << 16) | 1u;
    g_ptp_table_cache = 0x11111111u;
    g_ptp_active_ret = 1;
    g_ptp_nat_mutates_cache = 0;
    g_ptp_nat_calls = g_ptp_disc_calls = 0;
    command(NULL, 8u);
    Z72_ASSERT_EQ(g_ptp_nat_calls, 1);
    Z72_ASSERT_EQ(g_ptp_table_cache, 0x11111111u);
    Z72_ASSERT_EQ(g_ptp_disc_calls, 0);

    /* command(): native mutates TABLE_CACHE -> keep mutated value */
    g_ptp_nat_mutates_cache = 1;
    command(NULL, 8u);
    Z72_ASSERT_EQ(g_ptp_table_cache, 0x55555555u);
    g_ptp_nat_mutates_cache = 0;

    /* command(): disconnect via event mask and via CloseSession (0x1003) */
    g_ptp_pkt[1] = (0x1003u << 16) | 1u;
    command(NULL, 8u);
    Z72_ASSERT_EQ(g_ptp_disc_calls, 1);
    command(NULL, 0x100u);
    Z72_ASSERT_EQ(g_ptp_disc_calls, 2);

    /* command(): inactive op & NULL client slot skipped */
    clients[1] = NULL;
    g_ptp_active_ret = 0;
    g_ptp_pkt[1] = (0x9001u << 16) | 1u;
    g_ptp_table_cache = 0x22222222u;
    command(NULL, 8u);
    Z72_ASSERT_EQ(g_ptp_table_cache, 0x22222222u);
}

int main(void)
{
    Z72_RUN(test_runtime_main_delegates);
    Z72_RUN(test_card_peer_install_and_dispatch);
    Z72_RUN(test_usb_ptp_register_and_command);
    return Z72_TEST_SUMMARY();
}

#elif defined(Z72_WRAPPED_BUILD) && Z72_RT_PART == 3
/* ==========================================================================
 * Part 3: extensions/sdk/core/startup.c (full lifecycle + failure paths)
 * ========================================================================== */

#include "card_load_metrics.h"

/* Pre-define header guards for startup.c's 28 included subsystem headers. */
#define Z72_FEATURES_H
#define Z72_EXTENSION_DIAGNOSTICS_H
#define Z72_MODULES_H
#define Z72_JPEG_PIPELINE_H
#define Z72_EXTENSION_SETTINGS_H
#define Z72_USER_SETTINGS_H
#define Z72_LIVE_HOOKS_H
#define Z72_LIVE_DRAW_H
#define Z72_FEATURE_LABELS_H
#define Z72_MENU_INPUT_H
#define Z72_SETUP_SWITCH_H
#define Z72_MOVIE_MENU_H
#define Z72_MY_MENU_H
#define Z72_PHOTO_MENU_H
#define Z72_PHOTO_CAPTURE_HOOKS_H
#define Z72_PHOTO_AF_H
#define Z72_I_MENU_H
#define Z72_F2_MENU_H
#define Z72_PLAYBACK_H
#define Z72_PLAYBACK_MENU_H
#define Z72_PLAYBACK_I_H
#define Z72_GRAPHICS_H
#define Z72_PHOTO_STATUS_H
#define Z72_WIRELESS_H
#define Z72_HOST_VERSION_H
#define Z72_NATIVE_TASK_H
#define Z72_SLAVE_PEER_H
#define Z72_TASK_WAKE_H

enum {
    Z72_SETUP_GROUP = 1, Z72_SETUP_BOTTOM_GROUP = 2,
    Z72_MENU_ROWS = 4, Z72_MENU_EVENTS = 1, Z72_FIRST_FEATURE_LABEL = 10,
    Z72_ACTIVE_OUTPUT_BITS = 1, SETUP_PAGE = 0,
    Z72_HOST_UNKNOWN = 0, Z72_HOST_R5 = 7
};

struct z72_menu_storage { z72_u32 rows[16][8]; z72_u32 maps[16]; };
struct z72_menu_row { z72_u32 id; };
struct z72_menu_page { z72_u32 header; z72_u32 callbacks; };
struct z72_feature_setup {
    z72_u32 group;
    z72_u32 (*value)(void);
    z72_u32 (*value_text_slot)(void);
};
struct z72_feature {
    int (*consume_live_key)(z72_u32 key, z72_u32 *result);
    void (*before_live_idle)(void);
    void (*after_live_idle)(void);
    int show_capture_review;
    int movie_status_icon;
};
struct z72_slave_peer_header { z72_u32 magic; };

#define Z72_FEATURE_COUNT 2u
static z72_u32 g_st_display_word = 3u;
static z72_u32 g_st_display_state = 1u;
static z72_u32 g_st_live_key_slot, g_st_live_idle_slot, g_st_live_idle_other_slot;
#define Z72_DISPLAY_WORD(x) ((x) == Z72_ACTIVE_OUTPUT_BITS ? g_st_display_word : g_st_display_state)
#define Z72_LIVE_KEY_SLOT g_st_live_key_slot
#define Z72_LIVE_KEY_NATIVE ((z72_u32 (*)(z72_u32, z72_u32, z72_u32, z72_u32))(uintptr_t)mock_live_key_native)
#define Z72_LIVE_IDLE_SLOT g_st_live_idle_slot
#define Z72_LIVE_IDLE_OTHER_SLOT g_st_live_idle_other_slot
#define Z72_LIVE_IDLE_NATIVE ((z72_u32 (*)(z72_u32, z72_u32, z72_u32, z72_u32))(uintptr_t)mock_live_idle_native)
#define Z72_LIVE_UPDATE_NATIVE mock_live_update_native

/* Controllable prepare/hook counters and failure flags */
static int g_st_fail_mask, g_st_fail_menu_mask;
static int g_st_review_active, g_st_key_consume_ret, g_st_full_load_rel;
static int g_st_setup_slot_busy, g_st_menu_prep_rc, g_st_leading_rows, g_st_bottom_rows;
static int g_st_host_rev;
static int g_st_has_template;
static int g_st_task_started;
static int g_st_status_set_calls;
static z72_u32 g_st_last_status_val;
static int g_st_live_calls, g_st_idle_calls, g_st_status_upd_calls;
static int g_st_sleep_calls, g_st_exit_calls, g_st_notify_calls;
static int g_st_peer_hdr_after, g_st_peer_wake_supp, g_st_peer_notify_after;
static struct z72_slave_peer_header g_st_fake_hdr;
static jmp_buf g_st_exit_env;
static void (*g_st_last_worker)(void *);
static z72_u32 (*g_st_live_cb)(z72_u32, z72_u32, z72_u32, z72_u32);
static z72_u32 (*g_st_input_cb)(z72_u32, z72_u32, z72_u32, z72_u32);

static z72_u32 mock_live_key_native(z72_u32 k, z72_u32 a, z72_u32 b, z72_u32 c) { (void)k;(void)a;(void)b;(void)c; return 0x77u; }
static z72_u32 mock_live_idle_native(z72_u32 a, z72_u32 b, z72_u32 c, z72_u32 d) { (void)a;(void)b;(void)c;(void)d; g_st_idle_calls++; return 0x88u; }
static z72_u32 mock_live_update_native(z72_u32 a, z72_u32 b, z72_u32 c, z72_u32 d) { (void)a;(void)b;(void)c;(void)d; g_st_live_calls++; return 0x99u; }
static int mock_consume_key(z72_u32 k, z72_u32 *r) { (void)k; if (g_st_key_consume_ret) { *r = 0x55u; return 1; } return 0; }
static void mock_idle_hook(void) { g_st_idle_calls++; }
static z72_u32 mock_val_fn(void) { return 7u; }
static z72_u32 mock_val_text_fn(void) { return g_st_key_consume_ret ? 0u : 13u; }
static const struct z72_feature g_st_f0 = { mock_consume_key, mock_idle_hook, mock_idle_hook, 0, 0 };
static const struct z72_feature g_st_f1 = { 0, 0, 0, 0, 0 };
static const struct z72_feature *z72_feature_registry[Z72_FEATURE_COUNT] = { &g_st_f0, &g_st_f1 };
static const struct z72_feature_setup g_st_s0 = { Z72_SETUP_GROUP, mock_val_fn, NULL };
static const struct z72_feature_setup g_st_s1 = { Z72_SETUP_BOTTOM_GROUP, mock_val_fn, mock_val_text_fn };

static const struct z72_feature_setup *z72_feature_visible_menu(z72_u32 i) { return i == 0u ? &g_st_s0 : &g_st_s1; }
static void setup_set_row_status(int p, z72_u32 *slot, z72_u32 row, z72_u32 v) { (void)p;(void)slot;(void)row; g_st_status_set_calls++; g_st_last_status_val = v; }
static void extension_settings_init(void) {}
static void z72_modules_register(void) {}
static int z72_input_hook_ready(void) { return !(g_st_fail_mask & (1 << 0)); }
static int z72_live_update_hook_ready(void) { return !(g_st_fail_mask & (1 << 1)); }
static int z72_movie_ui_prepare(void) { return !(g_st_fail_mask & (1 << 2)); }
static int z72_movie_dispatch_prepare(void) { return !(g_st_fail_mask & (1 << 3)); }
static int z72_photo_capture_hooks_ready(void) { return !(g_st_fail_mask & (1 << 4)); }
static int z72_features_prepare_hooks(void) { return !(g_st_fail_mask & (1 << 5)); }
static int z72_menu_input_prepare(void) { return !(g_st_fail_mask & (1 << 6)); }
static int z72_display_packets_ready(void) { return !(g_st_fail_mask & (1 << 7)); }
static int z72_playback_prepare(void) { return !(g_st_fail_mask & (1 << 8)); }
static int z72_graphics_prepare(void) { return !(g_st_fail_mask & (1 << 9)); }
static int full_load_release(void) { return g_st_full_load_rel; }
static int z72_user_settings_load(void) { return !(g_st_fail_mask & (1 << 10)); }
static void z72_features_load_settings(void) {}
static z72_u32 z72_features_menu_rows(z72_u32 g, struct z72_menu_row *r) { (void)r; return g == Z72_SETUP_GROUP ? (z72_u32)g_st_leading_rows : (z72_u32)g_st_bottom_rows; }
static int setup_switch_slot_busy(void) { return g_st_setup_slot_busy; }
static int z72_menu_prepare_groups(struct z72_menu_storage *m, struct z72_menu_row *r, z72_u32 l, z72_u32 c) { (void)m;(void)r;(void)l;(void)c; return g_st_menu_prep_rc; }
static void z72_setup_menu_open(void) {}
static int z72_movie_menu_prepare(struct z72_menu_page *p) { (void)p; return !(g_st_fail_menu_mask & (1 << 0)); }
static int z72_playback_menu_prepare(void (*cb)(void), struct z72_menu_page *p) { (void)cb;(void)p; return !(g_st_fail_menu_mask & (1 << 1)); }
static int z72_photo_menu_prepare(void (*cb)(void), struct z72_menu_page *p) { (void)cb;(void)p; return !(g_st_fail_menu_mask & (1 << 2)); }
static int z72_playback_i_prepare(void) { return !(g_st_fail_menu_mask & (1 << 3)); }
static int z72_photo_af_prepare(void) { return !(g_st_fail_menu_mask & (1 << 4)); }
static int z72_i_menu_prepare(void) { return !(g_st_fail_menu_mask & (1 << 5)); }
static int z72_f2_prepare(struct z72_menu_page *p) { if (!(g_st_fail_menu_mask & (1 << 6))) { p->header = 1u; return 1; } return 0; }
static int z72_feature_labels_install(void) { return !(g_st_fail_menu_mask & (1 << 7)); }
static struct z72_menu_page z72_features_menu_bind(z72_u32 g, z72_u32 (*r)[8], z72_u32 *m, z72_u32 e, z72_u32 b, z72_u32 f, void (*cb)(void)) { (void)g;(void)r;(void)m;(void)e;(void)b;(void)f;(void)cb; return (struct z72_menu_page){1u, 2u}; }
static void z72_setup_menu_publish_choice(z72_u32 h, z72_u32 c) { (void)h;(void)c; }
static void z72_menu_publish_rows(struct z72_menu_storage *m, z72_u32 c) { (void)m;(void)c; }
static void z72_playback_menu_publish(void) {}
static void z72_playback_i_publish(void) {}
static void z72_movie_menu_publish(void) {}
static void z72_photo_menu_publish(void) {}
static void z72_my_menu_install(void) {}
static void z72_movie_ui_install(void) {}
static void z72_photo_capture_hooks_install(void) {}
static void z72_movie_dispatch_install(void) {}
static void z72_features_install_hooks(void) {}
static void z72_wifi_idle_install(void) {}
static void z72_photo_af_publish(void) {}
static void z72_i_menu_publish(void) {}
static void z72_f2_install(void) {}
static void z72_playback_publish(void) {}
static void z72_graphics_publish(void) {}
static void z72_card_peer_install(void) {}
static void z72_user_settings_publish(void) {}
static void z72_menu_input_install(void) {}
static void z72_display_packets_install(void) {}
static void z72_live_update_hook_install(z72_u32 (*fn)(z72_u32, z72_u32, z72_u32, z72_u32)) { g_st_live_cb = fn; }
static void z72_input_hook_install(z72_u32 (*fn)(z72_u32, z72_u32, z72_u32, z72_u32)) { g_st_input_cb = fn; }
static void z72_f2_observe_input(z72_u32 p) { (void)p; }
static z72_u32 z72_f2_route_input(z72_u32 p, z72_u32 a, z72_u32 b, z72_u32 c) { (void)a;(void)b;(void)c; return p + 1u; }
static int z72_features_show_capture_review(void) { return g_st_review_active; }
static void z72_user_settings_update(void) {}
static void z72_photo_af_dial_update(void) {}
static void z72_features_update_live(void) {}
static void z72_photo_af_hud_before(void) {}
static void z72_live_draw_begin(void) {}
static void z72_live_draw_end(void) {}
static void z72_photo_af_hud_after(void) {}
static void full_update_release(void) {}
static void z72_features_after_live(void) {}
static void z72_live_status_update(z72_u32 o) { (void)o; g_st_status_upd_calls++; }
static int z72_host_detect(void) { return g_st_host_rev; }
static const unsigned char *z72_native_task_template(void) { static unsigned char t[28]; return g_st_has_template ? t : NULL; }
static void z72_native_task_start(const unsigned char *o, unsigned char *d, z72_u32 *c, void (*w)(void *), unsigned char core) { (void)o;(void)d;(void)c;(void)core; g_st_task_started++; g_st_last_worker = w; }
static const volatile struct z72_slave_peer_header *z72_slave_peer_image(void) { return (g_st_sleep_calls >= g_st_peer_hdr_after) ? &g_st_fake_hdr : NULL; }
static int z72_slave_peer_wake_supported(const volatile struct z72_slave_peer_header *h) { (void)h; return g_st_peer_wake_supp; }
static int z72_slave_peer_notify(void) { g_st_notify_calls++; return (g_st_sleep_calls >= g_st_peer_notify_after); }
static void mock_startup_sleep(z72_u32 ms) { (void)ms; g_st_sleep_calls++; }
static __attribute__((noreturn)) void z72_native_task_exit(void) { g_st_exit_calls++; longjmp(g_st_exit_env, 1); }

#include "startup_wrapped.c"

static void reset_startup_mocks(void)
{
    memset(&menu, 0, sizeof(menu));
    card_load_stats = NULL;
    has_live_keys = has_live_idle = 0;
    g_st_live_key_slot = (z72_u32)(uintptr_t)mock_live_key_native;
    g_st_live_idle_slot = (z72_u32)(uintptr_t)mock_live_idle_native;
    g_st_live_idle_other_slot = (z72_u32)(uintptr_t)mock_live_idle_native;
    g_st_fail_mask = g_st_fail_menu_mask = 0;
    g_st_review_active = g_st_key_consume_ret = g_st_full_load_rel = 0;
    g_st_setup_slot_busy = g_st_menu_prep_rc = 0;
    g_st_leading_rows = 1; g_st_bottom_rows = 1;
    g_st_host_rev = Z72_HOST_R5; g_st_has_template = 1;
    g_st_task_started = g_st_status_set_calls = 0;
    g_st_last_status_val = 0u;
    g_st_live_calls = g_st_idle_calls = g_st_status_upd_calls = 0;
    g_st_sleep_calls = g_st_exit_calls = g_st_notify_calls = 0;
    g_st_peer_hdr_after = 0; g_st_peer_wake_supp = 1; g_st_peer_notify_after = 0;
    g_st_last_worker = NULL; g_st_live_cb = NULL; g_st_input_cb = NULL;
    g_st_display_state = 1u;
}

Z72_TEST(test_startup_main_validation_and_success)
{
    reset_startup_mocks();
    struct z72_card_load_api api = {
        .base = { Z72_ABI, sizeof(api), Z72_TARGET, NULL, NULL },
        .format = Z72_CARD_LOAD_METRICS_V1,
    };

    /* API rejects */
    Z72_ASSERT_EQ(z72_main(NULL), 1u);
    api.base.abi = 0u; Z72_ASSERT_EQ(z72_main(&api.base), 1u); api.base.abi = Z72_ABI;
    api.base.size = 4u; Z72_ASSERT_EQ(z72_main(&api.base), 1u); api.base.size = sizeof(api);
    api.base.target = 0u; Z72_ASSERT_EQ(z72_main(&api.base), 1u); api.base.target = Z72_TARGET;

    /* Prepare failure branches */
    for (int bit = 0; bit <= 10; ++bit) {
        reset_startup_mocks();
        g_st_fail_mask = 1 << bit;
        Z72_ASSERT_EQ(z72_main(&api.base), 1u);
    }
    /* Busy live key/idle slots */
    reset_startup_mocks(); g_st_live_key_slot = 0x999u; Z72_ASSERT_EQ(z72_main(&api.base), 1u);
    reset_startup_mocks(); g_st_live_idle_slot = 0x999u; Z72_ASSERT_EQ(z72_main(&api.base), 1u);
    reset_startup_mocks(); g_st_live_idle_other_slot = 0x999u; Z72_ASSERT_EQ(z72_main(&api.base), 1u);

    /* Menu prepare failures */
    reset_startup_mocks(); g_st_setup_slot_busy = 1; Z72_ASSERT_EQ(z72_main(&api.base), 1u);
    reset_startup_mocks(); g_st_menu_prep_rc = 1; Z72_ASSERT_EQ(z72_main(&api.base), 1u);
    for (int bit = 0; bit <= 7; ++bit) {
        reset_startup_mocks();
        g_st_fail_menu_mask = 1 << bit;
        Z72_ASSERT_EQ(z72_main(&api.base), 1u);
    }

    /* Full R5 success path with leading+bottom menu rows and card load stats */
    reset_startup_mocks();
    Z72_ASSERT_EQ(z72_main(&api.base), 0u);
    Z72_ASSERT_PTR_EQ(z72_card_load_stats(), &api);
    Z72_ASSERT_EQ(g_st_task_started, 1);
    Z72_ASSERT_PTR_EQ(g_st_last_worker, negotiate_slave_wake);
    Z72_ASSERT_PTR_NE(g_st_live_cb, NULL);
    Z72_ASSERT_PTR_NE(g_st_input_cb, NULL);
    Z72_ASSERT_EQ(g_st_live_key_slot, (z72_u32)(uintptr_t)dispatch_live_key);
    Z72_ASSERT_EQ(g_st_live_idle_slot, (z72_u32)(uintptr_t)dispatch_live_idle);

    /* Non-R5 host does not spawn worker */
    reset_startup_mocks();
    g_st_host_rev = Z72_HOST_UNKNOWN;
    Z72_ASSERT_EQ(z72_main(&api.base), 0u);
    Z72_ASSERT_EQ(g_st_task_started, 0);
}

Z72_TEST(test_startup_dispatchers_menu_and_negotiate)
{
    reset_startup_mocks();

    /* z72_setup_menu_refresh_status: top group, bottom value_text_slot=0 and nonzero */
    z72_setup_menu_refresh_status(&g_st_s0);
    Z72_ASSERT_EQ(g_st_status_set_calls, 1);
    Z72_ASSERT_EQ(g_st_last_status_val, 7u);
    menu.rows[Z72_MENU_ROWS + 1][4] = 8u;
    g_st_key_consume_ret = 1;
    z72_setup_menu_refresh_status(&g_st_s1);
    Z72_ASSERT_EQ(g_st_status_set_calls, 1);
    g_st_key_consume_ret = 0;
    z72_setup_menu_refresh_status(&g_st_s1);
    Z72_ASSERT_EQ(g_st_status_set_calls, 2);
    Z72_ASSERT_EQ(g_st_last_status_val, 13u);

    /* dispatch_live_key: consumed vs native */
    g_st_key_consume_ret = 1;
    Z72_ASSERT_EQ(dispatch_live_key(1u, 0u, 0u, 0u), 0x55u);
    g_st_key_consume_ret = 0;
    Z72_ASSERT_EQ(dispatch_live_key(1u, 0u, 0u, 0u), 0x77u);
    Z72_ASSERT_EQ(dispatch_input(10u, 0u, 0u, 0u), 11u);

    /* dispatch_live & dispatch_live_idle */
    g_st_review_active = 1;
    Z72_ASSERT_EQ(dispatch_live(0u, 0u, 0u, 0u), 0u);
    Z72_ASSERT_EQ(dispatch_live_idle(0u, 0u, 0u, 0u), 0u);
    g_st_review_active = 0;
    Z72_ASSERT_EQ(dispatch_live(0u, 0u, 0u, 0u), 0x99u);
    Z72_ASSERT_EQ(g_st_live_calls, 1);
    Z72_ASSERT_EQ(dispatch_live_idle(0u, 0u, 0u, 0u), 0x88u);
    Z72_ASSERT_EQ(g_st_status_upd_calls, 2);
    g_st_display_state = 0u;
    Z72_ASSERT_EQ(dispatch_live_idle(0u, 0u, 0u, 0u), 0x88u);
    Z72_ASSERT_EQ(g_st_status_upd_calls, 2);

    /* negotiate_slave_wake: retry-then-succeed, unsupported break, 200-attempt exhaust */
    g_st_peer_hdr_after = 2; g_st_peer_wake_supp = 1; g_st_peer_notify_after = 4;
    if (setjmp(g_st_exit_env) == 0) negotiate_slave_wake(NULL);
    Z72_ASSERT_EQ(g_st_sleep_calls, 4);
    Z72_ASSERT_EQ(g_st_exit_calls, 1);

    g_st_sleep_calls = g_st_notify_calls = 0;
    g_st_peer_hdr_after = 0; g_st_peer_wake_supp = 0;
    if (setjmp(g_st_exit_env) == 0) negotiate_slave_wake(NULL);
    Z72_ASSERT_EQ(g_st_sleep_calls, 0);
    Z72_ASSERT_EQ(g_st_notify_calls, 0);

    g_st_sleep_calls = g_st_notify_calls = 0;
    g_st_peer_hdr_after = 999; g_st_peer_wake_supp = 1;
    if (setjmp(g_st_exit_env) == 0) negotiate_slave_wake(NULL);
    Z72_ASSERT_EQ(g_st_sleep_calls, 199);
}

int main(void)
{
    Z72_RUN(test_startup_main_validation_and_success);
    Z72_RUN(test_startup_dispatchers_menu_and_negotiate);
    return Z72_TEST_SUMMARY();
}

#elif defined(Z72_WRAPPED_BUILD) && Z72_RT_PART == 4
/* ==========================================================================
 * Part 4: host/card_slave.c dirty stock .data cache-line preservation
 * ========================================================================== */

#include <stdint.h>
typedef unsigned int z72_slave_u32;
typedef z72_slave_u32 u32;
#define Z72_SLAVE_ABI 1u
#define Z72_SLAVE_TARGET 0x01700072u
#define Z72_HOST_HEADER 64u
#define Z72_PEER_BASE 0x40000000u
#define Z72_PEER_SIZE 0x10000000u
#define Z72_SLAVE_RECEIVING (-2)
#define Z72_SLAVE_PRIVATE_BASE 0xc0100000u
#define FAKE_BOOTSTRAP_VA 0xc1200040u
enum z72_slave_status { Z72_SLAVE_LOADED = 0, Z72_SLAVE_ENTRY_FAILED = 5 };
struct z72_slave_api { u32 abi, size, target; };
struct z72_slave_state { volatile unsigned int request; volatile int status; volatile unsigned int image; };

struct shared_cache_line {
    uint32_t stock_data[8];
    struct z72_slave_state state;
    uint32_t pad[5];
};
static struct shared_cache_line g_line_cache;
static uint32_t g_line_dram_stock[8];
static struct z72_slave_state *state = &g_line_cache.state;
static u32 request;
static int g_dcimvac_on_line, g_dccmvac_on_line, g_ext_called, g_task_started;

static void z72_invalidate_from_poc(const volatile void *data, unsigned int size)
{
    (void)size;
    if ((const volatile char *)data >= (const volatile char *)&g_line_cache &&
        (const volatile char *)data < (const volatile char *)(&g_line_cache + 1)) {
        g_dcimvac_on_line++;
        for (int i = 0; i < 8; ++i) g_line_cache.stock_data[i] = g_line_dram_stock[i];
    }
}
static inline void z72_clean_to_poc(const volatile void *data, unsigned int size)
{
    (void)size;
    if ((const volatile char *)data >= (const volatile char *)&g_line_cache &&
        (const volatile char *)data < (const volatile char *)(&g_line_cache + 1)) {
        g_dccmvac_on_line++;
        for (int i = 0; i < 8; ++i) g_line_dram_stock[i] = g_line_cache.stock_data[i];
    }
}
static enum z72_slave_status load_private(void) { return Z72_SLAVE_LOADED; }
static void mock_sleep(u32 ms) { (void)ms; }
static void mock_ext_tsk(void) { g_ext_called++; }
static int mock_cre_tsk(const void *t) { (void)t; return 7; }
static int mock_sta_tsk(int id, u32 a) { (void)a; if (id == 7) g_task_started = 1; return 0; }

#include "card_slave_tail_wrapped.c"

Z72_TEST(test_card_slave_preserves_dirty_stock_data)
{
    for (int i = 0; i < 8; ++i) {
        g_line_dram_stock[i] = 0xdead0000u + (uint32_t)i;
        g_line_cache.stock_data[i] = 0xcafe0000u + (uint32_t)i;
    }
    g_dcimvac_on_line = g_dccmvac_on_line = g_ext_called = g_task_started = 0;
    state->request = 0x42000000u;
    state->status = Z72_SLAVE_RECEIVING;
    state->image = FAKE_BOOTSTRAP_VA - Z72_HOST_HEADER;
    struct z72_slave_api api = { Z72_SLAVE_ABI, sizeof(api), Z72_SLAVE_TARGET };
    Z72_ASSERT_EQ(z72_main(&api), 1u);
    Z72_ASSERT_EQ(g_task_started, 1);

    state->image = FAKE_BOOTSTRAP_VA;
    state->status = Z72_SLAVE_ENTRY_FAILED;
    finish();
    Z72_ASSERT_EQ(g_dcimvac_on_line, 0);
    Z72_ASSERT_EQ(g_line_cache.stock_data[0], 0xcafe0000u);
    Z72_ASSERT_GE(g_dccmvac_on_line, 2);
    Z72_ASSERT_EQ(state->image, 0xc0100000u);
    Z72_ASSERT_EQ(state->status, 0);
    Z72_ASSERT_EQ(g_ext_called, 1);
}

int main(void)
{
    Z72_RUN(test_card_slave_preserves_dirty_stock_data);
    return Z72_TEST_SUMMARY();
}

#elif defined(Z72_WRAPPED_BUILD) && Z72_RT_PART == 5
/* ==========================================================================
 * Part 5: subject_af_slave.c per-service doorbell wake routing
 * ========================================================================== */

#include <stdint.h>
typedef uint32_t u32;
#define Z72_SLAVE_WAKE_COMMAND 0x5a373257u
#define Z72_SLAVE_WAKE_LUT     0x5a373258u
#define Z72_SLAVE_WAKE_MERGE   0x5a373259u
#define PEER_PACKET_EVENT      0x42070001u
#define CARD_SERVICE_RING      0xc14873d8u
#define CARD_SERVICE_NATIVE    0x100b5d23u
#define MOCK_RECEIVE_WAKE_TAG  0x12345678u

static struct { struct { u32 wake_command; } base; } peer;
static u32 g_mock_ring_slot = CARD_SERVICE_RING;
static u32 g_mock_callback_slot = CARD_SERVICE_NATIVE;
static int g_wup_ids[16], g_wup_count, g_native_count;

static int mock_wup_tsk(int id)
{
    if (g_wup_count < 16) g_wup_ids[g_wup_count] = id;
    g_wup_count++;
    return id > 0 ? 0 : -1;
}
static void mock_native(u32 event, const u32 *packet)
{
    (void)event;
    (void)packet;
    g_native_count++;
}

#include "subject_af_slave_wake_wrapped.c"

Z72_TEST(test_slave_doorbell_per_service_wake)
{
    install_wake(101);
    Z72_ASSERT_EQ(peer.base.wake_command, Z72_SLAVE_WAKE_COMMAND);
    Z72_ASSERT_EQ(g_mock_callback_slot, MOCK_RECEIVE_WAKE_TAG);
    Z72_ASSERT_EQ(z72_slave_wake_armed(), 0);

    /* Unregistered LUT doorbell must not wake 0 or forward to native */
    u32 pkt_lut[2] = { Z72_SLAVE_WAKE_LUT, 8u };
    receive_wake(PEER_PACKET_EVENT, pkt_lut);
    Z72_ASSERT_EQ(g_wup_count, 0);
    Z72_ASSERT_EQ(g_native_count, 0);

    z72_slave_wake_register_lut(202);
    z72_slave_wake_register_merge(303);

    u32 pkt_af[2] = { Z72_SLAVE_WAKE_COMMAND, 0x00000008u };
    receive_wake(PEER_PACKET_EVENT, pkt_af);
    Z72_ASSERT_EQ(g_wup_count, 1);
    Z72_ASSERT_EQ(g_wup_ids[0], 101);
    Z72_ASSERT_EQ(z72_slave_wake_armed(), 1);

    receive_wake(PEER_PACKET_EVENT, pkt_lut);
    Z72_ASSERT_EQ(g_wup_count, 2);
    Z72_ASSERT_EQ(g_wup_ids[1], 202);

    u32 pkt_merge[2] = { Z72_SLAVE_WAKE_MERGE, 0x0000ff08u };
    receive_wake(PEER_PACKET_EVENT, pkt_merge);
    Z72_ASSERT_EQ(g_wup_count, 3);
    Z72_ASSERT_EQ(g_wup_ids[2], 303);

    /* Unknown command and wrong packet[1] forward to native */
    u32 pkt_other[2] = { 0x11223344u, 8u };
    receive_wake(PEER_PACKET_EVENT, pkt_other);
    Z72_ASSERT_EQ(g_wup_count, 3);
    Z72_ASSERT_EQ(g_native_count, 1);

    u32 pkt_badlen[2] = { Z72_SLAVE_WAKE_LUT, 0x00010008u };
    receive_wake(PEER_PACKET_EVENT, pkt_badlen);
    Z72_ASSERT_EQ(g_wup_count, 3);
    Z72_ASSERT_EQ(g_native_count, 2);
}

int main(void)
{
    Z72_RUN(test_slave_doorbell_per_service_wake);
    return Z72_TEST_SUMMARY();
}

#else /* Standalone run_tests.py --c-only mode */

#include "z72.h"
#include "card_load_metrics.h"
#include "usb_ptp.h"

Z72_TEST(test_runtime_core_abi_contracts)
{
    Z72_ASSERT_EQ(Z72_ABI, 1u);
    Z72_ASSERT_EQ(Z72_TARGET, 0x01700072u);
    Z72_ASSERT_EQ(Z72_PTP_CLIENTS, 2);
    Z72_ASSERT_EQ(Z72_CARD_LOAD_METRICS_V1, 0x314d4c43u);
}

int main(void)
{
    Z72_RUN(test_runtime_core_abi_contracts);
    return Z72_TEST_SUMMARY();
}

#endif
