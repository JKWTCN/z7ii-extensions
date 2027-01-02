/* SPDX-License-Identifier: MIT */
/* z72-test: flags=-Wno-sign-compare */
/* Host C test harness compiled by test_dev_host.py against real host/dev_restart.c. */
#include "z72.h"
#include "z72_test.h"

typedef z72_u32 u32;
typedef unsigned char u8;

static void *harness_call(u32 address);
static void *harness_memory(uintptr_t address);

/* Mock headers before dev_restart.c includes them. */
#define Z72_DEV_PAIR_H
static int mock_dev_mode_on = 1;
static int z72_dev_mode_enabled(void) { return mock_dev_mode_on; }

#define Z72_PHOTO_CAPTURE_STATE_H
static int mock_powering_off;
static u32 mock_photo_prop;
static int z72_photo_powering_off(void) { return mock_powering_off; }
static u32 z72_photo_property(u32 prop) { (void)prop; return mock_photo_prop; }

#define Z72_NATIVE_TASK_H
static int mock_template_ok = 1;
static unsigned char mock_template[28];
static void (*mock_worker_fn)(void *);
static int mock_task_spawns;
static int mock_task_start_fail;

static inline const unsigned char *z72_native_task_template(void)
{
    return mock_template_ok ? mock_template : 0;
}

static inline int z72_native_task_start(const unsigned char *original, unsigned char *descriptor,
                                        z72_u32 *control, void (*worker)(void *), unsigned char core)
{
    (void)original; (void)descriptor; (void)core;
    if (mock_task_start_fail) {
        control[0] = 0;
        return 0;
    }
    control[0] = (z72_u32)(++mock_task_spawns);
    mock_worker_fn = worker;
    z72_mock_rtos_task_spawn();
    return 1;
}

#include "inline_call.h"
static int mock_hook_installed;
static int mock_hook_install_calls;
static int mock_hook_restore_calls;

enum z72_inline_result z72_inline_call_install(const struct z72_inline_site *s, z72_u32 fn)
{
    (void)s; (void)fn;
    ++mock_hook_install_calls;
    mock_hook_installed = 1;
    return Z72_INLINE_READY;
}

enum z72_inline_result z72_inline_call_restore(const struct z72_inline_site *s, z72_u32 fn)
{
    (void)s; (void)fn;
    ++mock_hook_restore_calls;
    mock_hook_installed = 0;
    return Z72_INLINE_READY;
}

/* Include preprocessed real host/dev_restart.c */
static int worker_stop_code;
#include "dev_restart_under_test.c"

/* ----------------------------------------------------------- memory & FW mocks */
static u32 mem_transport;
static u8 mem_b20984e4;
static u8 mem_b2098508;
static u8 mem_zero_byte;
static u32 mem_zero_word;
static u32 mem_hook_108;
static u32 mem_hook_138;
static u32 mem_code_10204f4c;
static u32 mem_code_1020f498;

static void *harness_memory(uintptr_t address)
{
    switch ((u32)address) {
    case 0xb18118b4u: return &mem_transport;
    case 0xb20984e4u: return &mem_b20984e4;
    case 0xb2098508u: return &mem_b2098508;
    case 0xb23f6a81u: case 0xb1869364u: case 0xb1869365u: case 0xb186936bu:
        return &mem_zero_byte;
    case 0xb18693a8u: case 0xb18693acu: case 0xb25519b8u: case 0xb2379800u:
        return &mem_zero_word;
    case 0xb1818bd0u + 0x108u: return &mem_hook_108;
    case 0xb1818bd0u + 0x138u: return &mem_hook_138;
    case 0x10204f4cu: return &mem_code_10204f4c;
    case 0x1020f498u: return &mem_code_1020f498;
    default:
        /* Real host stack/heap pointers (e.g. WORD(p + 20) in send_power). */
        return (void *)address;
    }
}

static int mock_shutdown_posts;
static int mock_send_power_calls;
static int mock_60s_sleep_calls;
static int mock_100ms_sleep_calls;
static int mock_tk_ext_tsk_calls;
static u8 last_power_packet[32];

static int fw_get_time(void *zone, struct date *now)
{
    (void)zone;
    now->year = 2027; now->month = 1; now->day = 2;
    now->hour = 12; now->minute = 0; now->second = 0;
    return 1;
}

static void fw_add_seconds(const struct date *in, u32 sec, struct date *out)
{
    *out = *in;
    out->second = (u8)(out->second + sec);
}

static u32 fw_send_power_native(u8 *p)
{
    ++mock_send_power_calls;
    memcpy(last_power_packet, p, sizeof(last_power_packet));
    return 0;
}

static u32 fw_zero(void) { return 0; }
static int fw_no_alarm(void *p) { (void)p; return 0; }

static void fw_post_shutdown(u32 code, u32 arg)
{
    (void)arg;
    if (code == 0x05030002u) ++mock_shutdown_posts;
}

static void fw_sleep(u32 ms)
{
    z72_mock_rtos_sleep(ms);
    if (ms == 100u) {
        ++mock_100ms_sleep_calls;
        if (mock_100ms_sleep_calls >= 3) worker_stop_code = 2;
    }
    if (ms == 60000u) {
        ++mock_60s_sleep_calls;
        worker_stop_code = 3;
    }
}

static void fw_tk_ext_tsk(void)
{
    ++mock_tk_ext_tsk_calls;
    z72_mock_rtos_task_exit();
    worker_stop_code = 1;
}

static void *harness_call(u32 address)
{
    switch (address) {
    case 0x103dbfd7u: return (void *)fw_get_time;
    case 0x103dc287u: return (void *)fw_add_seconds;
    case 0x102482efu: return (void *)fw_send_power_native;
    case 0x1022aebdu: case 0x1022c8c7u: return (void *)fw_zero;
    case 0x102481efu: return (void *)fw_no_alarm;
    case 0x10204f4du: return (void *)fw_post_shutdown;
    case 0x103dc539u: return (void *)fw_sleep;
    case 0x101045f1u: return (void *)fw_tk_ext_tsk;
    default:
        fprintf(stderr, "Unstubbed dev_restart call 0x%08x\n", address);
        abort();
    }
}

static void reset_restart(void)
{
    z72_mock_rtos_reset();
    state = IDLE;
    memset(control, 0, sizeof(control));
    memset(descriptor, 0, sizeof(descriptor));
    mock_dev_mode_on = 1;
    mock_powering_off = 0;
    mock_photo_prop = 0;
    mock_template_ok = 1;
    mock_task_start_fail = 0;
    mock_worker_fn = 0;
    mock_task_spawns = 0;
    mock_hook_installed = 0;
    mock_hook_install_calls = 0;
    mock_hook_restore_calls = 0;
    mock_shutdown_posts = 0;
    mock_send_power_calls = 0;
    mock_60s_sleep_calls = 0;
    mock_100ms_sleep_calls = 0;
    mock_tk_ext_tsk_calls = 0;
    memset(last_power_packet, 0, sizeof(last_power_packet));

    mem_transport = USB;
    mem_b20984e4 = 1;
    mem_b2098508 = 0;
    mem_zero_byte = 0;
    mem_zero_word = 0;
    mem_hook_108 = 0x10204f4du;
    mem_hook_138 = 0x1042ebc7u;
    mem_code_10204f4c = 0x48054603u;
    mem_code_1020f498 = 0x4604b510u;
}

static int run_worker_to_stop(void)
{
    if (!mock_worker_fn) return -1;
    worker_stop_code = 0;
    mock_worker_fn(0);
    return worker_stop_code;
}

/* -------------------------------------------------------------------- tests */
Z72_TEST(test_restart_ready_does_not_spawn_idle_polling_worker)
{
    reset_restart();
    /* Calling z72_restart_ready() (e.g. Z72_DEV_RESTART_CHECK / install / remove)
     * must validate template & hook WITHOUT spawning a 10 Hz polling worker! */
    Z72_ASSERT_EQ(z72_restart_ready(), 1);
    Z72_ASSERT_EQ(mock_hook_installed, 1);
    Z72_ASSERT_EQ(mock_task_spawns, 0);
    Z72_ASSERT_EQ(z72_restart_pending(), 0);
    /* Second ready check stays idempotent with zero task spawns. */
    Z72_ASSERT_EQ(z72_restart_ready(), 1);
    Z72_ASSERT_EQ(mock_task_spawns, 0);
    Z72_ASSERT_ZERO_IDLE_POLLING();
}

Z72_TEST(test_cancelled_restart_exits_via_tk_ext_tsk)
{
    reset_restart();
    Z72_ASSERT_EQ(z72_restart_ready(), 1);
    z72_restart_request();
    Z72_ASSERT_EQ(z72_restart_pending(), 1);
    Z72_ASSERT_EQ(mock_task_spawns, 1);

    /* Simulate user disabling dev mode during the 2s window => restart cancelled. */
    mock_dev_mode_on = 0;
    int rc = run_worker_to_stop();

    /* rc == 1 means tk_ext_tsk was called (rc == 3 means old delay(60000) loop!). */
    Z72_ASSERT_EQ(rc, 1);
    Z72_ASSERT_EQ(mock_tk_ext_tsk_calls, 1);
    Z72_ASSERT_EQ(mock_60s_sleep_calls, 0);
    Z72_ASSERT_EQ(mock_100ms_sleep_calls, 0);
    Z72_ASSERT_EQ(mock_shutdown_posts, 0);
    Z72_ASSERT_EQ(mock_hook_installed, 0);
    Z72_ASSERT_EQ(z72_restart_pending(), 0);
}

Z72_TEST(test_armed_restart_programs_alarm_once)
{
    reset_restart();
    Z72_ASSERT_EQ(z72_restart_ready(), 1);
    z72_restart_request();
    Z72_ASSERT_EQ(mock_task_spawns, 1);

    int rc = run_worker_to_stop();
    Z72_ASSERT_EQ(rc, 1);
    Z72_ASSERT_EQ(mock_shutdown_posts, 1);

    /* Test send_power when ARMED (simulate mid-shutdown before timeout). */
    reset_restart();
    Z72_ASSERT_EQ(z72_restart_ready(), 1);
    STORE(state, ARMED);
    mem_b2098508 = 2;
    u8 pkt[32];
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 1;
    send_power(pkt);
    Z72_ASSERT_EQ(mock_send_power_calls, 1);
    Z72_ASSERT_EQ(*(u32 *)(last_power_packet + 20), 1u);
    Z72_ASSERT_EQ(last_power_packet[24], 27u);
    Z72_ASSERT_EQ(last_power_packet[29], 12u);

    /* Second manual power-off must NOT re-arm RTC alarm. */
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 1;
    send_power(pkt);
    Z72_ASSERT_EQ(*(u32 *)(last_power_packet + 20), 0u);
}

Z72_TEST(test_restart_request_task_start_failure_restores_hook)
{
    reset_restart();
    Z72_ASSERT_EQ(z72_restart_ready(), 1);
    Z72_ASSERT_EQ(mock_hook_installed, 1);

    mock_task_start_fail = 1;
    z72_restart_request();
    Z72_ASSERT_EQ(z72_restart_pending(), 0);
    Z72_ASSERT_EQ(mock_hook_installed, 0);
    Z72_ASSERT_EQ(z72_restart_ready(), 0); /* FINISHED: one-shot safety preserved */
    z72_restart_request();
    Z72_ASSERT_EQ(z72_restart_pending(), 0);
}

int main(void)
{
    Z72_RUN(test_restart_ready_does_not_spawn_idle_polling_worker);
    Z72_RUN(test_cancelled_restart_exits_via_tk_ext_tsk);
    Z72_RUN(test_armed_restart_programs_alarm_once);
    Z72_RUN(test_restart_request_task_start_failure_restores_hook);
    return z72_test_summary();
}
