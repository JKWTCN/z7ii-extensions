/* SPDX-License-Identifier: MIT */
/* z72-test: wrap-src=extensions/sdk/network/wifi_idle.c as=wifi_idle_ut.c guard-macros=WORD,CALL */
/* z72-test: wrap-src=extensions/sdk/network/wireless.c as=wireless_ut.c strip-asm=1 guard-macros=WORD,CALL */
/* z72-test: include=extensions/sdk/network */
/* z72-test: include=extensions/sdk/core */
/* z72-test: include=extensions/sdk/menu */
/* z72-test: include=extensions/sdk/movie */
/* z72-test: include=extensions/sdk/display */
/* z72-test: include=extensions/sdk/abi */
/* z72-test: include=tests/wireless_aux/stubs */
/* z72-test: arch=i686 */
/* Comprehensive host C tests for extensions/sdk/network/wifi_idle.c and
 * extensions/sdk/network/wireless.c:
 * - multi-feature holds_wifi refcount semantics
 * - AP/connected/PC idle postpone, shutdown event bypass, partial mask forwarding
 * - network state notifications and 4-slot wake registration / deduplication
 * - wifi_idle hook install paths (no holder, mismatched slots, idempotent re-install)
 * - wireless_acquire pool fallback & shared-RAM bounds enforcement
 * - wireless install route check, cache-invalidate rollback, relocation, options publish */

#define _GNU_SOURCE
#include "z72_test.h"
#include "z72_mock_mmio.h"

#if defined(_WIN32)
#include <windows.h>
#elif defined(__unix__)
#include <sys/mman.h>
#endif

typedef uint32_t u32;
#define WORD(a) z72_mock_word(a)
#define CALL(a, r, ...) ((r (*)(__VA_ARGS__))z72_mock_call_dispatch_((uintptr_t)(a)))

#include "wireless.h"
#include "features.h"
#include "services.h"
#define Z72_TASK_WAKE_H
struct z72_task_wake { z72_u32 event; };
static u32 g_wake_signals[6];
static int g_wake_idx = 0;
static u32 g_ev_set_calls = 0u;
static inline void z72_task_wake_signal(struct z72_task_wake *w)
{
    g_ev_set_calls++;
    if (w && g_wake_idx < 6) g_wake_signals[g_wake_idx++] = w->event;
}
#include "tcp_send_buffer.h"
#include "work_buffer.h"

/* Guest windows used by wifi_idle.c and wireless.c */
enum {
    ROUTE_WIN_BASE   = 0xb10d6000u,
    ROUTE_WIN_SIZE   = 0x00001000u,
    WIFI_WIN_BASE    = 0xb297b000u,
    WIFI_WIN_SIZE    = 0x00280000u,
    SHARED_WIN_BASE  = 0xb1600000u,
    SHARED_WIN_SIZE  = 0x00010000u,

    ADDR_POSTPONE_AP = 0x103bf215u,
    ADDR_AP_NATIVE   = 0x1045680du,
    ADDR_CONN_NATIVE = 0x1045659fu,
    ADDR_PC_POSTPONE = 0x10476a93u,
    ADDR_PC_NATIVE   = 0x1045d081u,
    ADDR_PC_INIT_NAT = 0x10476fcdu,
    ADDR_DCACHE_PUB  = 0x1034f9edu,
    ADDR_ICACHE_INV  = 0x104ba045u,
    ADDR_AUX_READY   = 0x104a1385u
};

/* Feature registry & services definitions required by wifi_idle.c & wireless.c */
static int g_feat0_hold = 0;
static int g_feat1_hold = 0;
static int feat0_holds_wifi(void) { return g_feat0_hold; }
static int feat1_holds_wifi(void) { return g_feat1_hold; }

static struct z72_feature g_feat0 = {0};
static struct z72_feature g_feat1 = {0};
static struct z72_feature g_feat2 = {0};

const struct z72_feature *z72_feature_registry[Z72_FEATURE_COUNT] = {
    &g_feat0, &g_feat1, &g_feat2
};

static u32 g_wifi_opts_value = 0x12u;
static u32 mock_wifi_options(void) { return g_wifi_opts_value; }
static struct z72_services g_mock_services = { .wifi_options = mock_wifi_options };
const struct z72_services *const z72_services = &g_mock_services;

/* Mock work_buffer layer */
static int g_wb_fail_pool[2];
static unsigned char *g_wb_ret_addr[2];
static u32 g_wb_acquire_calls = 0u;
static u32 g_wb_release_calls = 0u;

int z72_buffer_acquire_native(struct z72_buffer *buffer, z72_u32 bytes, z72_u32 alignment,
                              z72_u32 pool, z72_u32 keep)
{
    (void)bytes;
    (void)alignment;
    (void)keep;
    g_wb_acquire_calls++;
    if (pool >= 2u || g_wb_fail_pool[pool]) return 0;
    buffer->data = g_wb_ret_addr[pool];
    buffer->owner = buffer;
    buffer->source = Z72_BUFFER_GENERAL;
    return buffer->data != NULL;
}

void z72_buffer_release(struct z72_buffer *buffer)
{
    g_wb_release_calls++;
    buffer->data = NULL;
    buffer->owner = NULL;
    buffer->source = Z72_BUFFER_NONE;
}

/* Include wrapped production sources after mock declarations */
#include "wifi_idle_ut.c"
#include "wireless_ut.c"

static z72_u32 *g_last_ev_ptr = NULL;

static u32 g_postpone_ap_calls = 0u, g_postpone_ap_ctx = 0u, g_postpone_ap_delay = 0u;
static u32 g_ap_native_calls = 0u, g_ap_native_events = 0u;
static u32 g_conn_native_calls = 0u, g_conn_native_events = 0u;
static u32 g_pc_postpone_calls = 0u, g_pc_postpone_delay = 0u;
static u32 g_pc_native_calls = 0u;
static u32 g_pc_init_native_calls = 0u, g_pc_init_native_rc = 77u;
static u32 g_dcache_pub_calls = 0u;
static u32 g_aux_ready_rc = 1u;
static u32 g_icache_call_idx = 0u;
static u32 g_icache_rc[4] = {0u, 0u, 0u, 0u};

static void mock_postpone_ap(u32 ctx, u32 delay)
{
    g_postpone_ap_calls++;
    g_postpone_ap_ctx = ctx;
    g_postpone_ap_delay = delay;
}

static void mock_ap_native(u32 ctx, u32 events)
{
    (void)ctx;
    g_ap_native_calls++;
    g_ap_native_events = events;
}

static void mock_conn_native(u32 ctx, u32 events)
{
    (void)ctx;
    g_conn_native_calls++;
    g_conn_native_events = events;
}

static void mock_pc_postpone(u32 delay)
{
    g_pc_postpone_calls++;
    g_pc_postpone_delay = delay;
}

static void mock_pc_native(void) { g_pc_native_calls++; }
static u32 mock_pc_init_native(void) { g_pc_init_native_calls++; return g_pc_init_native_rc; }
static void mock_dcache_pub(void *p, u32 n) { (void)p; (void)n; g_dcache_pub_calls++; }
static u32 mock_aux_ready(void) { return g_aux_ready_rc; }
static u32 mock_icache_inv(u32 a, u32 b, void *req, u32 c)
{
    (void)a;
    (void)b;
    (void)req;
    (void)c;
    u32 idx = g_icache_call_idx++;
    return idx < 4u ? g_icache_rc[idx] : 0u;
}

Z72_MOCK_CALL_TABLE(
    g_wifi_calls,
    Z72_MOCK_CALL_ENTRY(ADDR_POSTPONE_AP, mock_postpone_ap),
    Z72_MOCK_CALL_ENTRY(ADDR_AP_NATIVE,   mock_ap_native),
    Z72_MOCK_CALL_ENTRY(ADDR_CONN_NATIVE, mock_conn_native),
    Z72_MOCK_CALL_ENTRY(ADDR_PC_POSTPONE, mock_pc_postpone),
    Z72_MOCK_CALL_ENTRY(ADDR_PC_NATIVE,   mock_pc_native),
    Z72_MOCK_CALL_ENTRY(ADDR_PC_INIT_NAT, mock_pc_init_native),
    Z72_MOCK_CALL_ENTRY(ADDR_DCACHE_PUB,  mock_dcache_pub),
    Z72_MOCK_CALL_ENTRY(ADDR_ICACHE_INV,  mock_icache_inv),
    Z72_MOCK_CALL_ENTRY(ADDR_AUX_READY,   mock_aux_ready)
);

static uint8_t *g_route_mem = NULL;
static uint8_t *g_wifi_mem = NULL;
static uint8_t *g_shared_mem = NULL;

static uint8_t *map_fixed(uintptr_t addr, size_t len)
{
#if defined(_WIN32)
    return (uint8_t *)VirtualAlloc((void *)addr, len, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#elif defined(__unix__)
    int flags = MAP_PRIVATE | MAP_ANONYMOUS;
#ifdef MAP_FIXED_NOREPLACE
    flags |= MAP_FIXED_NOREPLACE;
#else
    flags |= MAP_FIXED;
#endif
    void *p = mmap((void *)addr, len, PROT_READ | PROT_WRITE, flags, -1, 0);
    return p == MAP_FAILED ? NULL : (uint8_t *)p;
#else
    (void)addr;
    (void)len;
    return NULL;
#endif
}

static int ensure_guest_windows(void)
{
    if (!g_route_mem) g_route_mem = map_fixed(ROUTE_WIN_BASE, ROUTE_WIN_SIZE);
    if (!g_wifi_mem) g_wifi_mem = map_fixed(WIFI_WIN_BASE, WIFI_WIN_SIZE);
    if (!g_shared_mem) g_shared_mem = map_fixed(SHARED_WIN_BASE, SHARED_WIN_SIZE);
    return g_route_mem && g_wifi_mem && g_shared_mem;
}

static void reset_wifi_env(void)
{
    z72_mock_mmio_reset_all();
    z72_mock_mem_map(ROUTE_WIN_BASE, g_route_mem, ROUTE_WIN_SIZE);
    z72_mock_mem_map(WIFI_WIN_BASE, g_wifi_mem, WIFI_WIN_SIZE);
    z72_mock_mem_map(SHARED_WIN_BASE, g_shared_mem, SHARED_WIN_SIZE);
    Z72_MOCK_CALL_INSTALL(g_wifi_calls);

    memset(g_route_mem, 0, ROUTE_WIN_SIZE);
    memset(g_wifi_mem, 0, WIFI_WIN_SIZE);
    memset(g_shared_mem, 0, SHARED_WIN_SIZE);

    g_feat0.holds_wifi = NULL;
    g_feat1.holds_wifi = NULL;
    g_feat2.holds_wifi = NULL;
    g_feat0_hold = 0;
    g_feat1_hold = 0;

    memset(wireless_wakes, 0, sizeof(wireless_wakes));
    wireless_network_hint = 0u;
    wireless_pc_init_hooked = 0u;
    wireless_wakeup_armed = 0u;
    wifi_aux = NULL;
    installed = 0u;

    g_wb_fail_pool[0] = 0;
    g_wb_fail_pool[1] = 0;
    g_wb_ret_addr[0] = g_shared_mem;
    g_wb_ret_addr[1] = g_shared_mem + 0x2000u;
    g_wb_acquire_calls = 0u;
    g_wb_release_calls = 0u;

    g_ev_set_calls = 0u;
    g_last_ev_ptr = NULL;
    g_wake_idx = 0;
    memset(g_wake_signals, 0, sizeof(g_wake_signals));

    g_postpone_ap_calls = 0u;
    g_postpone_ap_ctx = 0u;
    g_postpone_ap_delay = 0u;
    g_ap_native_calls = 0u;
    g_ap_native_events = 0u;
    g_conn_native_calls = 0u;
    g_conn_native_events = 0u;
    g_pc_postpone_calls = 0u;
    g_pc_postpone_delay = 0u;
    g_pc_native_calls = 0u;
    g_pc_init_native_calls = 0u;
    g_pc_init_native_rc = 77u;
    g_dcache_pub_calls = 0u;
    g_aux_ready_rc = 1u;
    g_icache_call_idx = 0u;
    memset(g_icache_rc, 0, sizeof(g_icache_rc));
    g_mock_services.wifi_options = mock_wifi_options;
    g_wifi_opts_value = 0x12u;
}

static void seed_routes(void)
{
    for (u32 i = 0u; i < sizeof(routes) / sizeof(*routes); ++i) {
        WORD(routes[i].address - 4u) = routes[i].command;
        WORD(routes[i].address) = routes[i].original;
    }
}

static void seed_native_idle_slots(void)
{
    WORD(AP_HANDLER) = AP_NATIVE;
    WORD(CONNECTED_HANDLER) = CONNECTED_NATIVE;
    WORD(PC_IDLE_HANDLER) = PC_IDLE_NATIVE;
    WORD(PC_INIT_SLOT_0) = PC_INIT_NATIVE;
    WORD(PC_INIT_SLOT_1) = PC_INIT_NATIVE;
}

Z72_TEST(test_wifi_idle_multi_feature_and_postpone)
{
    reset_wifi_env();
    Z72_ASSERT_EQ(holds_wifi(), 0);

    g_feat0.holds_wifi = feat0_holds_wifi;
    g_feat1.holds_wifi = feat1_holds_wifi;
    Z72_ASSERT_EQ(holds_wifi(), 0);

    /* Feature 1 holds Wi-Fi while Feature 0 does not */
    g_feat1_hold = 1;
    Z72_ASSERT_EQ(holds_wifi(), 1);
    g_feat0_hold = 1;
    Z72_ASSERT_EQ(holds_wifi(), 1);
    g_feat1_hold = 0;
    Z72_ASSERT_EQ(holds_wifi(), 1);
    g_feat0_hold = 0;
    Z72_ASSERT_EQ(holds_wifi(), 0);

    /* AP / connected idle postponement checks */
    *(volatile unsigned char *)(uintptr_t)(LS_WIFI + 0x75u) = 2u;
    WORD(LS_WIFI + 0x60u) = 180000u;

    /* Wrong context */
    g_feat0_hold = 1;
    Z72_ASSERT_EQ(postpone_ap_idle(LS_WIFI + 4u, IDLE_EVENT), IDLE_EVENT);
    /* Missing IDLE_EVENT */
    Z72_ASSERT_EQ(postpone_ap_idle(LS_WIFI, 0x10u), 0x10u);
    /* Shutdown events bypass postponement */
    Z72_ASSERT_EQ(postpone_ap_idle(LS_WIFI, IDLE_EVENT | 0x002u), IDLE_EVENT | 0x002u);
    Z72_ASSERT_EQ(postpone_ap_idle(LS_WIFI, IDLE_EVENT | 0x040u), IDLE_EVENT | 0x040u);
    Z72_ASSERT_EQ(postpone_ap_idle(LS_WIFI, IDLE_EVENT | 0x200u), IDLE_EVENT | 0x200u);
    /* State != 2 */
    *(volatile unsigned char *)(uintptr_t)(LS_WIFI + 0x75u) = 1u;
    Z72_ASSERT_EQ(postpone_ap_idle(LS_WIFI, IDLE_EVENT), IDLE_EVENT);
    *(volatile unsigned char *)(uintptr_t)(LS_WIFI + 0x75u) = 2u;
    /* No holder */
    g_feat0_hold = 0;
    Z72_ASSERT_EQ(postpone_ap_idle(LS_WIFI, IDLE_EVENT), IDLE_EVENT);
    Z72_ASSERT_EQ(g_postpone_ap_calls, 0u);

    /* Active hold postpones AP idle and strips IDLE_EVENT */
    g_feat1_hold = 1;
    ap_event(LS_WIFI, IDLE_EVENT);
    Z72_ASSERT_EQ(g_postpone_ap_calls, 1u);
    Z72_ASSERT_EQ(g_postpone_ap_ctx, LS_WIFI + 0x54u);
    Z72_ASSERT_EQ(g_postpone_ap_delay, 180000u);
    Z72_ASSERT_EQ(g_ap_native_calls, 0u);
    Z72_ASSERT_EQ(z72_wireless_network_hint(), 1u);

    /* Mixed IDLE + non-idle forwards remainder to native handler */
    connected_event(LS_WIFI, IDLE_EVENT | 0x10u);
    Z72_ASSERT_EQ(g_postpone_ap_calls, 2u);
    Z72_ASSERT_EQ(g_conn_native_calls, 1u);
    Z72_ASSERT_EQ(g_conn_native_events, 0x10u);
    Z72_ASSERT_EQ(z72_wireless_network_hint(), 2u);

    /* Shutdown event forwards untouched */
    ap_event(LS_WIFI, IDLE_EVENT | 0x200u);
    Z72_ASSERT_EQ(g_ap_native_calls, 1u);
    Z72_ASSERT_EQ(g_ap_native_events, IDLE_EVENT | 0x200u);

    /* Connected pure idle does not invoke native handler */
    connected_event(LS_WIFI, IDLE_EVENT);
    Z72_ASSERT_EQ(g_conn_native_calls, 1u);

    /* PC idle: state != 2, delay != 300000, !holds_wifi, and valid hold */
    *(volatile unsigned char *)(uintptr_t)PC_CONNECTION_STATE = 1u;
    WORD(PC_WIFI + 0x4cu) = 300000u;
    pc_idle();
    Z72_ASSERT_EQ(g_pc_native_calls, 1u);
    Z72_ASSERT_EQ(g_pc_postpone_calls, 0u);

    *(volatile unsigned char *)(uintptr_t)PC_CONNECTION_STATE = 2u;
    WORD(PC_WIFI + 0x4cu) = 60000u;
    pc_idle();
    Z72_ASSERT_EQ(g_pc_native_calls, 2u);

    WORD(PC_WIFI + 0x4cu) = 300000u;
    g_feat1_hold = 0;
    pc_idle();
    Z72_ASSERT_EQ(g_pc_native_calls, 3u);

    g_feat0_hold = 1;
    pc_idle();
    Z72_ASSERT_EQ(g_pc_postpone_calls, 1u);
    Z72_ASSERT_EQ(g_pc_postpone_delay, 300000u);
    Z72_ASSERT_EQ(g_pc_native_calls, 3u);

    /* pc_init_wake increments hint and forwards native return */
    u32 before_hint = z72_wireless_network_hint();
    Z72_ASSERT_EQ(pc_init_wake(), 77u);
    Z72_ASSERT_EQ(g_pc_init_native_calls, 1u);
    Z72_ASSERT_EQ(z72_wireless_network_hint(), before_hint + 1u);
    Z72_ASSERT_NO_MMIO_FAULTS();
    Z72_ASSERT_NO_CALL_FAULTS();
}

Z72_TEST(test_wifi_idle_install_paths)
{
    reset_wifi_env();
    seed_native_idle_slots();

    /* No feature has holds_wifi -> no hooks installed */
    z72_wifi_idle_install();
    Z72_ASSERT_EQ(WORD(AP_HANDLER), AP_NATIVE);
    Z72_ASSERT_EQ(z72_wireless_pc_init_hooked(), 0);
    Z72_ASSERT_EQ(z72_wireless_network_wakeup_armed(), 0);

    /* Mismatched PC_INIT_SLOT_1 leaves wakeup unarmed */
    g_feat1.holds_wifi = feat1_holds_wifi;
    WORD(PC_INIT_SLOT_1) = 0xdeadbeefu;
    z72_wifi_idle_install();
    Z72_ASSERT_EQ(WORD(AP_HANDLER), (u32)(uintptr_t)ap_event);
    Z72_ASSERT_EQ(WORD(CONNECTED_HANDLER), (u32)(uintptr_t)connected_event);
    Z72_ASSERT_EQ(WORD(PC_IDLE_HANDLER), (u32)(uintptr_t)pc_idle);
    Z72_ASSERT_EQ(z72_wireless_pc_init_hooked(), 0);
    Z72_ASSERT_EQ(z72_wireless_network_wakeup_armed(), 0);

    /* Full clean install arms pc_init_hooked and wakeup_armed */
    seed_native_idle_slots();
    z72_wifi_idle_install();
    Z72_ASSERT_EQ(WORD(PC_INIT_SLOT_0), (u32)(uintptr_t)pc_init_wake);
    Z72_ASSERT_EQ(WORD(PC_INIT_SLOT_1), (u32)(uintptr_t)pc_init_wake);
    Z72_ASSERT_EQ(z72_wireless_pc_init_hooked(), 1);
    Z72_ASSERT_EQ(z72_wireless_network_wakeup_armed(), 1);

    /* Calling install again when already hooked does not re-arm (ap_ok=0) */
    wireless_wakeup_armed = 0u;
    z72_wifi_idle_install();
    Z72_ASSERT_EQ(z72_wireless_network_wakeup_armed(), 0);
    Z72_ASSERT_NO_MMIO_FAULTS();
    Z72_ASSERT_NO_CALL_FAULTS();
}

Z72_TEST(test_wireless_wake_registry_and_acquire)
{
    reset_wifi_env();
    struct z72_task_wake w[5] = { {11u}, {12u}, {13u}, {14u}, {15u} };

    z72_wireless_register_wake(NULL);
    z72_wireless_register_wake(&w[0]);
    z72_wireless_register_wake(&w[0]); /* duplicate ignored */
    z72_wireless_register_wake(&w[1]);
    z72_wireless_register_wake(&w[2]);
    z72_wireless_register_wake(&w[3]);
    z72_wireless_register_wake(&w[4]); /* 5th slot dropped */

    z72_wireless_notify_network();
    Z72_ASSERT_EQ(z72_wireless_network_hint(), 1u);
    Z72_ASSERT_EQ(g_ev_set_calls, 4u);
    Z72_ASSERT_EQ(g_wake_signals[0], 11u);
    Z72_ASSERT_EQ(g_wake_signals[3], 14u);

    /* z72_wireless_acquire guards */
    struct z72_buffer buf = {0};
    Z72_ASSERT_EQ(z72_wireless_acquire(&buf, (TCP_SHARED_RAM_END - TCP_SHARED_RAM_MIN) + 1u, 0u), 0);

    /* Pool 0 out of range (below min) -> released; pool 1 succeeds */
    g_wb_ret_addr[0] = (unsigned char *)(uintptr_t)(TCP_SHARED_RAM_MIN - 64u);
    g_wb_ret_addr[1] = g_shared_mem + 0x1000u;
    Z72_ASSERT_EQ(z72_wireless_acquire(&buf, 256u, 1024u), 1);
    Z72_ASSERT_EQ(g_wb_release_calls, 1u);
    Z72_ASSERT_EQ((uintptr_t)buf.data, (uintptr_t)(g_shared_mem + 0x1000u));

    /* Both pools fail or out of range (above end - bytes) */
    g_wb_fail_pool[0] = 1;
    g_wb_ret_addr[1] = (unsigned char *)(uintptr_t)(TCP_SHARED_RAM_END - 64u);
    Z72_ASSERT_EQ(z72_wireless_acquire(&buf, 256u, 1024u), 0);
    Z72_ASSERT_EQ(g_wb_release_calls, 2u);
    Z72_ASSERT_NO_MMIO_FAULTS();
    Z72_ASSERT_NO_CALL_FAULTS();
}

Z72_TEST(test_wireless_install_and_rollback)
{
    reset_wifi_env();
    seed_routes();

    /* publish while wifi_aux is NULL is a safe no-op */
    z72_wireless_set_options(0x99u);
    Z72_ASSERT_EQ(g_dcache_pub_calls, 0u);
    Z72_ASSERT_EQ(z72_wireless_shared(0u) == NULL, 1);

    /* aux_ready == 0 aborts install */
    g_aux_ready_rc = 0u;
    install();
    Z72_ASSERT_EQ(z72_wireless_available(), 0);
    g_aux_ready_rc = 1u;

    /* route signature mismatch aborts install */
    WORD(routes[2].address) = 0xdeadbeefu;
    install();
    Z72_ASSERT_EQ(z72_wireless_available(), 0);
    seed_routes();

    /* acquire failure aborts install */
    g_wb_fail_pool[0] = 1;
    g_wb_fail_pool[1] = 1;
    install();
    Z72_ASSERT_EQ(z72_wireless_available(), 0);
    g_wb_fail_pool[0] = 0;
    g_wb_fail_pool[1] = 0;

    /* icache invalidate failure rolls back all 5 routes */
    g_icache_rc[1] = 1u;
    install();
    Z72_ASSERT_EQ(z72_wireless_available(), 0);
    for (u32 i = 0u; i < sizeof(routes) / sizeof(*routes); ++i) {
        Z72_ASSERT_EQ(WORD(routes[i].address), routes[i].original);
    }

    /* Success path reuses already-allocated wifi_aux buffer */
    g_icache_call_idx = 0u;
    g_icache_rc[1] = 0u;
    g_wb_acquire_calls = 0u;
    install();
    Z72_ASSERT_EQ(z72_wireless_available(), 1);
    Z72_ASSERT_EQ(g_wb_acquire_calls, 0u);
    Z72_ASSERT_EQ(WORD((u32)(uintptr_t)g_shared_mem + WIFI_AUX_CONTROL_OFFSET), g_wifi_opts_value);
    Z72_ASSERT_EQ(WORD((u32)(uintptr_t)g_shared_mem + WIFI_AUX_ENABLE_OFFSET), Z72_AUX_CLIENT_MASK);
    Z72_ASSERT_EQ(WORD((u32)(uintptr_t)g_shared_mem + 24u), 0x10u + (u32)(uintptr_t)g_shared_mem);
    Z72_ASSERT_EQ(z72_wireless_shared(WIFI_AUX_CONTROL_OFFSET) == (g_shared_mem + WIFI_AUX_CONTROL_OFFSET), 1);
    Z72_ASSERT_EQ(z72_wireless_shared(WIFI_AUX_BYTES) == NULL, 1);
    for (u32 i = 0u; i < sizeof(routes) / sizeof(*routes); ++i) {
        Z72_ASSERT_EQ(WORD(routes[i].address), ((u32)(uintptr_t)g_shared_mem + routes[i].offset) | 1u);
    }

    /* Install with wifi_options == NULL preserves default Z72_WIFI_REGION_BODY */
    seed_routes();
    g_mock_services.wifi_options = NULL;
    installed = 0u;
    install();
    Z72_ASSERT_EQ(z72_wireless_available(), 1);
    Z72_ASSERT_EQ(WORD((u32)(uintptr_t)g_shared_mem + WIFI_AUX_CONTROL_OFFSET), Z72_WIFI_REGION_BODY);
    Z72_ASSERT_NO_MMIO_FAULTS();
    Z72_ASSERT_NO_CALL_FAULTS();
}

int main(void)
{
    if (!ensure_guest_windows()) {
        fprintf(stderr, "failed to map guest RAM windows\n");
        return 1;
    }
    Z72_RUN(test_wifi_idle_multi_feature_and_postpone);
    Z72_RUN(test_wifi_idle_install_paths);
    Z72_RUN(test_wireless_wake_registry_and_acquire);
    Z72_RUN(test_wireless_install_and_rollback);
    return z72_test_summary();
}
