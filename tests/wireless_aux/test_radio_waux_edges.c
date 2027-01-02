/* SPDX-License-Identifier: MIT */
/* z72-test: wrap-src=extensions/sdk/network/wireless_aux.c as=wireless_aux_ut.c guard-macros=WORD,CALL */
/* z72-test: wrap-src=extensions/plugins/wifi_settings/radio.c as=radio_ut.c guard-macros=WORD,BYTE,CALL */
/* z72-test: include=extensions/sdk/network */
/* z72-test: include=extensions/sdk/core */
/* z72-test: include=extensions/sdk/menu */
/* z72-test: include=extensions/sdk/movie */
/* z72-test: include=extensions/sdk/display */
/* z72-test: include=extensions/sdk/abi */
/* z72-test: include=extensions/plugins/wifi_settings */
/* z72-test: include=tests/wireless_aux/stubs */
/* z72-test: arch=i686 */
/* Deep edge tests for extensions/sdk/network/wireless_aux.c and
 * extensions/plugins/wifi_settings/radio.c. Uses setjmp/longjmp inside the
 * sleep stub to step aux_watch_task() without altering production loops. */

#include "z72_test.h"
#include "z72_mock_mmio.h"
#include <setjmp.h>

#define WORD(a) z72_mock_word(a)
#define BYTE(a) z72_mock_byte(a)
#define CALL(a, r, ...) ((r (*)(__VA_ARGS__))z72_mock_call_dispatch_((uintptr_t)(a)))

#include "wireless_aux.h"
#include "wifi_settings.h"
#include "wireless.h"
#include "services.h"

/* Mock wireless_aux client table */
static u32 g_c0_calls = 0u, g_c0_prev = 0u, g_c0_mode = 0u;
static int g_c0_start = -1;
static u32 g_c1_calls = 0u;

static void client0_changed(u32 prev, u32 mode, int start)
{
    g_c0_calls++;
    g_c0_prev = prev;
    g_c0_mode = mode;
    g_c0_start = start;
}

static void client1_changed(u32 prev, u32 mode, int start)
{
    (void)prev;
    (void)mode;
    (void)start;
    g_c1_calls++;
}

static const struct z72_aux_network_client g_client0 = { .changed = client0_changed };
static const struct z72_aux_network_client g_client1 = { .changed = client1_changed };
const struct z72_aux_network_client *const z72_aux_clients[] = {
    &g_client0, &g_client1, NULL
};

static u32 g_native_ap_ret = 11u;
static u32 g_native_sta_ret = 22u;
static u32 g_next_ap_state = 0u;
static u32 g_next_sta_ctx = 0u;

u32 z72_wifi_aux_ap(u32 event, volatile u32 *request)
{
    (void)event;
    (void)request;
    WORD(0xb12007f0u) = g_next_ap_state;
    return g_native_ap_ret;
}

u32 z72_wifi_aux_sta(u32 event, volatile u32 *request)
{
    (void)event;
    (void)request;
    WORD(0xb1200820u) = g_next_sta_ctx;
    return g_native_sta_ret;
}

/* Mock wireless.h + wifi_settings.h hooks for radio.c */
static int g_wireless_avail = 1;
static u32 g_notify_calls = 0u;
static u32 g_mark_pc_init_calls = 0u;
static u32 g_wifi_opts = 0u;
const struct z72_feature_setup wifi_settings_menu = {0};

int z72_wireless_available(void) { return g_wireless_avail; }
void z72_wireless_notify_network(void) { g_notify_calls++; }
void z72_wireless_mark_pc_init_hooked(void) { g_mark_pc_init_calls++; }
u32 wifi_settings_options(void) { return g_wifi_opts; }
void wifi_settings_load(void) {}

#define z72_main wireless_aux_z72_main
#include "wireless_aux_ut.c"
#undef z72_main
#include "radio_ut.c"

/* Backing memory for mock MMIO windows */
Z72_MOCK_MEM_DEFINE_REGION(g_aux_mmio, 0x100u);
Z72_MOCK_MEM_DEFINE_REGION(g_radio_slots, 0x40u);
Z72_MOCK_MEM_DEFINE_REGION(g_radio_flags, 0x20u);

static jmp_buf g_watch_jmp;
static int g_watch_steps_left = 0;
static u32 g_sleep_log[16];
static int g_sleep_count = 0;
static int g_task_create_rc = 1;
static u32 g_task_create_calls = 0u;
static u32 g_radio_native_init_calls = 0u, g_radio_native_init_rc = 55u;
static u32 g_radio_country_rc = 1u;
static u32 g_radio_submit_rc = 1u;
static u32 g_radio_submit_calls = 0u;
static u32 g_radio_last_country_ok = 0u;

static u32 mock_aux_sleep(u32 ms)
{
    if (g_sleep_count < 16) g_sleep_log[g_sleep_count++] = ms;
    if (--g_watch_steps_left <= 0) longjmp(g_watch_jmp, 1);
    return 0u;
}

static int mock_aux_task_create(const void *task)
{
    (void)task;
    g_task_create_calls++;
    return g_task_create_rc;
}

static u32 mock_aux_init_native(u32 ev, volatile u32 *req) { (void)ev; (void)req; return 33u; }
static u32 mock_aux_radio_stop_native(u32 ev, volatile u32 *req)
{
    (void)ev;
    (void)req;
    WORD(0xb12007f0u) = 0u;
    WORD(0xb1200820u) = 0u;
    return 44u;
}
static u32 mock_aux_ap_stop_native(u32 ev, volatile u32 *req)
{
    (void)ev;
    (void)req;
    WORD(0xb12007f0u) = 0u;
    return 55u;
}

static u32 mock_radio_init_native(void) { g_radio_native_init_calls++; return g_radio_native_init_rc; }
static u32 mock_radio_cb(u32 fn) { (void)fn; return 0u; }
static u32 mock_radio_country(u32 *out) { out[0] = 0x5553u; return g_radio_country_rc; }
static u32 mock_radio_submit(const void *req, u32 cb)
{
    (void)cb;
    g_radio_submit_calls++;
    struct {
        u32 first, second, country_enabled;
        const unsigned char *country;
        u32 revision, context;
    } const *r = req;
    g_radio_last_country_ok = (r && r->country_enabled == 1u && r->country != NULL);
    return g_radio_submit_rc;
}

Z72_MOCK_CALL_TABLE(
    g_rw_calls,
    Z72_MOCK_CALL_ENTRY(0xb10a5f68u, mock_aux_sleep),
    Z72_MOCK_CALL_ENTRY(0xb10a6d40u, mock_aux_task_create),
    Z72_MOCK_CALL_ENTRY(0xb107149du, mock_aux_init_native),
    Z72_MOCK_CALL_ENTRY(0xb10715fbu, mock_aux_radio_stop_native),
    Z72_MOCK_CALL_ENTRY(0xb1071a7du, mock_aux_ap_stop_native),
    Z72_MOCK_CALL_ENTRY(INIT_NATIVE, mock_radio_init_native),
    Z72_MOCK_CALL_ENTRY(0x1047b403u, mock_radio_cb),
    Z72_MOCK_CALL_ENTRY(0x1047b445u, mock_radio_cb),
    Z72_MOCK_CALL_ENTRY(0x103a49fdu, mock_radio_country),
    Z72_MOCK_CALL_ENTRY(0x1047b475u, mock_radio_submit)
);

static void reset_rw(void)
{
    z72_mock_mmio_reset_all();
    memset(g_aux_mmio, 0, sizeof(g_aux_mmio));
    memset(g_radio_slots, 0, sizeof(g_radio_slots));
    memset(g_radio_flags, 0, sizeof(g_radio_flags));
    z72_mock_mem_map(0xb12007f0u, g_aux_mmio, sizeof(g_aux_mmio));
    z72_mock_mem_map(INIT_SLOT_0, g_radio_slots, sizeof(g_radio_slots));
    z72_mock_mem_map(0xb29a1980u, g_radio_flags, sizeof(g_radio_flags));
    Z72_MOCK_CALL_INSTALL(g_rw_calls);

    wifi_aux_services_enabled = 0u;
    aux_watch_started = 0;
    aux_watch_delay = 500u;
    g_c0_calls = g_c0_prev = g_c0_mode = 0u;
    g_c0_start = -1;
    g_c1_calls = 0u;
    g_next_ap_state = 0u;
    g_next_sta_ctx = 0u;
    g_sleep_count = 0;
    memset(g_sleep_log, 0, sizeof(g_sleep_log));
    g_task_create_rc = 1;
    g_task_create_calls = 0u;

    g_wireless_avail = 1;
    g_notify_calls = 0u;
    g_mark_pc_init_calls = 0u;
    g_wifi_opts = Z72_WIFI_REGION_US;
    g_radio_native_init_calls = 0u;
    g_radio_country_rc = 1u;
    g_radio_submit_rc = 1u;
    g_radio_submit_calls = 0u;
    g_radio_last_country_ok = 0u;
}

Z72_TEST(test_wireless_aux_modes_events_and_backoff)
{
    reset_rw();
    Z72_ASSERT_EQ(wireless_aux_z72_main(NULL), 0u);

    /* Mode decoding */
    WORD(0xb12007f0u) = 0u;
    Z72_ASSERT_EQ(z72_aux_network_mode(), 0u);
    WORD(0xb12007f0u) = 2u;
    Z72_ASSERT_EQ(z72_aux_network_mode(), 1u);
    WORD(0xb12007f0u) = 3u;
    Z72_ASSERT_EQ(z72_aux_network_mode(), 1u);
    WORD(0xb12007f0u) = 6u;
    Z72_ASSERT_EQ(z72_aux_network_mode(), 2u);
    WORD(0xb12007f0u) = 1u;
    WORD(0xb1200820u) = 0x1234u;
    Z72_ASSERT_EQ(z72_aux_network_mode(), 2u);
    WORD(0xb1200820u) = 0u;
    Z72_ASSERT_EQ(z72_aux_network_mode(), 0u);

    /* Disabled services -> notify is a no-op */
    volatile u32 req[2] = { 1u, 0x5555u };
    WORD(0xb12007f0u) = 0u;
    g_next_ap_state = 2u;
    Z72_ASSERT_EQ(wifi_aux_ap(1u, req), g_native_ap_ret);
    Z72_ASSERT_EQ(g_c0_calls, 0u);
    Z72_ASSERT_EQ(g_task_create_calls, 0u);

    /* Enable only client 0; task spawn failure then success + idempotency */
    wifi_aux_services_enabled = 1u;
    g_task_create_rc = -1;
    Z72_ASSERT_EQ(wifi_aux_ap(1u, req), g_native_ap_ret);
    Z72_ASSERT_EQ(g_c0_calls, 1u);
    Z72_ASSERT_EQ(g_c0_mode, 1u);
    Z72_ASSERT_EQ(g_c0_start, 1);
    Z72_ASSERT_EQ(g_c1_calls, 0u);
    Z72_ASSERT_EQ(aux_watch_started, 0);

    g_task_create_rc = 2;
    req[0] = 0xffffffffu; /* non-start request */
    Z72_ASSERT_EQ(wifi_aux_ap(1u, req), g_native_ap_ret);
    Z72_ASSERT_EQ(g_c0_start, 0);
    Z72_ASSERT_EQ(aux_watch_started, 0);

    /* STA start path */
    req[0] = 1u;
    req[1] = 0xabcd0000u;
    WORD(0xb12007f0u) = 1u;
    WORD(0xb1200820u) = 0u;
    g_next_sta_ctx = 0xabcd0000u;
    Z72_ASSERT_EQ(wifi_aux_sta(2u, req), g_native_sta_ret);
    Z72_ASSERT_EQ(g_c0_mode, 2u);
    Z72_ASSERT_EQ(g_c0_start, 1);
    Z72_ASSERT_EQ(aux_watch_started, 1);

    /* Second start sees aux_watch_started==1 */
    Z72_ASSERT_EQ(wifi_aux_init(3u, req), 33u);
    Z72_ASSERT_EQ(g_task_create_calls, 2u);

    /* Stop routes preserve previous mode */
    Z72_ASSERT_EQ(wifi_aux_ap_stop(4u, req), 55u);
    Z72_ASSERT_EQ(g_c0_prev, 2u);
    Z72_ASSERT_EQ(g_c0_mode, 0u);
    WORD(0xb12007f0u) = 2u;
    Z72_ASSERT_EQ(wifi_aux_radio_stop(5u, req), 44u);
    Z72_ASSERT_EQ(g_c0_prev, 1u);
    Z72_ASSERT_EQ(g_c0_mode, 0u);

    /* Step aux_watch_task: idle backoff 500 -> 1000 -> 2000 -> 4000 -> 4000 */
    aux_watch_delay = 100u; /* clamp < 500 */
    WORD(0xb12007f0u) = 0u;
    g_watch_steps_left = 5;
    if (setjmp(g_watch_jmp) == 0) aux_watch_task(0u);
    Z72_ASSERT_EQ(g_sleep_count, 5);
    Z72_ASSERT_EQ(g_sleep_log[0], 500u);
    Z72_ASSERT_EQ(g_sleep_log[1], 1000u);
    Z72_ASSERT_EQ(g_sleep_log[2], 2000u);
    Z72_ASSERT_EQ(g_sleep_log[3], 4000u);
    Z72_ASSERT_EQ(g_sleep_log[4], 4000u);

    /* Active mode notifies enabled clients and resets delay to 500 */
    wifi_aux_services_enabled = 3u;
    WORD(0xb12007f0u) = 2u;
    g_c0_calls = g_c1_calls = 0u;
    g_sleep_count = 0;
    g_watch_steps_left = 1;
    if (setjmp(g_watch_jmp) == 0) aux_watch_task(0u);
    Z72_ASSERT_EQ(g_c0_calls, 1u);
    Z72_ASSERT_EQ(g_c1_calls, 1u);
    Z72_ASSERT_EQ(aux_watch_delay, 500u);
    Z72_ASSERT_EQ(g_sleep_log[0], 500u);
    Z72_ASSERT_NO_MMIO_FAULTS();
    Z72_ASSERT_NO_CALL_FAULTS();
}

Z72_TEST(test_wifi_settings_radio_install_and_init)
{
    reset_rw();
    struct z72_services svcs = {0};
    register_services(&svcs);
    Z72_ASSERT_EQ(svcs.wifi_options == wifi_settings_options, 1);

    /* Install fails when slot mismatch or wireless unavailable */
    WORD(INIT_SLOT_0) = INIT_NATIVE;
    WORD(INIT_SLOT_1) = 0xdeadbeefu;
    wifi_install();
    Z72_ASSERT_EQ(WORD(INIT_SLOT_0), INIT_NATIVE);
    Z72_ASSERT_EQ(g_mark_pc_init_calls, 0u);

    WORD(INIT_SLOT_1) = INIT_NATIVE;
    g_wireless_avail = 0;
    wifi_install();
    Z72_ASSERT_EQ(g_mark_pc_init_calls, 0u);

    /* Clean install */
    g_wireless_avail = 1;
    wifi_install();
    Z72_ASSERT_EQ(WORD(INIT_SLOT_0), (u32)(uintptr_t)wifi_init);
    Z72_ASSERT_EQ(WORD(INIT_SLOT_1), (u32)(uintptr_t)wifi_init);
    Z72_ASSERT_EQ(g_mark_pc_init_calls, 1u);

    /* REGION_BODY delegates to native */
    g_wifi_opts = Z72_WIFI_REGION_BODY;
    Z72_ASSERT_EQ(wifi_init(), 55u);
    Z72_ASSERT_EQ(g_radio_native_init_calls, 1u);
    Z72_ASSERT_EQ(g_notify_calls, 1u);

    /* Already-initialized flag delegates to native */
    g_wifi_opts = Z72_WIFI_REGION_MAINLAND;
    BYTE(0xb29a198du) = 1u;
    Z72_ASSERT_EQ(wifi_init(), 55u);
    Z72_ASSERT_EQ(g_radio_native_init_calls, 2u);
    BYTE(0xb29a198du) = 0u;

    /* Country prerequisite failure returns 0 without submit */
    g_radio_country_rc = 0u;
    Z72_ASSERT_EQ(wifi_init(), 0u);
    Z72_ASSERT_EQ(g_radio_submit_calls, 0u);

    /* Submit failure does not set flag */
    g_radio_country_rc = 1u;
    g_radio_submit_rc = 0u;
    Z72_ASSERT_EQ(wifi_init(), 0u);
    Z72_ASSERT_EQ(g_radio_submit_calls, 1u);
    Z72_ASSERT_EQ(BYTE(0xb29a198cu), 0u);

    /* Submit success sets flag and passes valid country pointer */
    g_radio_submit_rc = 1u;
    g_wifi_opts = Z72_WIFI_REGION_US;
    Z72_ASSERT_EQ(wifi_init(), 1u);
    Z72_ASSERT_EQ(g_radio_last_country_ok, 1u);
    Z72_ASSERT_EQ(BYTE(0xb29a198cu), 1u);
    Z72_ASSERT_NO_MMIO_FAULTS();
    Z72_ASSERT_NO_CALL_FAULTS();
}

int main(void)
{
    Z72_RUN(test_wireless_aux_modes_events_and_backoff);
    Z72_RUN(test_wifi_settings_radio_install_and_init);
    return z72_test_summary();
}
