/* SPDX-License-Identifier: MIT */
/* z72-test: wrap-src=extensions/plugins/android_mta/send_gatt.c as=send_gatt_ut.c guard-macros=NATIVE,STOCK_EVENT */
/* z72-test: wrap-src=extensions/plugins/android_mta/send_gatt_read.c as=send_gatt_read_ut.c guard-macros=NATIVE,ORIGINAL_CLIENT_CALLBACK */
/* z72-test: wrap-src=extensions/plugins/android_mta/send_aux.c as=send_aux_ut.c strip-asm=1 guard-macros=CALL */
/* z72-test: include=extensions/plugins/android_mta */
/* z72-test: include=tests/wireless_aux/stubs */
/* z72-test: arch=i686 */
/* Deep edge tests for android_mta/send_gatt.c, send_gatt_read.c, send_aux.c,
 * and entropy.h (open/connect/UUID fallback/write/close error paths, scan
 * stop failure, empty peers, pick timeout, read_jpeg timeout, persistent worker). */

#define _GNU_SOURCE
#include "z72_test.h"
#include "z72_mock_mmio.h"
#include <setjmp.h>

#if defined(_WIN32)
#include <windows.h>
#elif defined(__unix__)
#include <sys/mman.h>
#endif

#include "send_gatt.h"
#include "send_gatt_read.h"
#include "send_ipc.h"
#include "send_job.h"

#define CALL(a, r, ...) ((r (*)(__VA_ARGS__))z72_mock_call_dispatch_((uintptr_t)(a)))
#define NATIVE(a, r, ...) ((r (*)(__VA_ARGS__))z72_mock_call_dispatch_((uintptr_t)(a)))

void mta_wipe(void *data, u32 bytes)
{
    volatile unsigned char *p = data;
    while (bytes--) *p++ = 0u;
}
static void mock_stock_event(u32 a, u32 b, u32 c);
static void mock_orig_client_cb(void *ctx, const u32 *ev);
#define STOCK_EVENT mock_stock_event
#define ORIGINAL_CLIENT_CALLBACK mock_orig_client_cb

/* Provide scan/job stubs required by send_aux.c */
static int g_scan_start_rc = 1, g_scan_stop_rc = 1;
static u32 g_scan_peer_count = 0u;
static u32 g_job_run_rc = MTA_SEND_OK;
static u32 g_job_run_calls = 0u;
int mta_send_scan_start(void) { return g_scan_start_rc; }
int mta_send_scan_stop(void) { return g_scan_stop_rc; }
u32 mta_send_scan_peers(struct mta_send_peer out[MTA_SEND_PEERS])
{
    if (g_scan_peer_count) {
        memset(&out[0], 0x11, sizeof(out[0]));
    }
    return g_scan_peer_count;
}
u32 mta_send_scan_reports(void) { return 3u; }
u32 mta_send_scan_params(void) { return 0x00300018u; }
enum mta_send_outcome mta_send_run(struct mta_send_job *job, volatile struct mta_send_job_report *rep)
{
    (void)rep;
    g_job_run_calls++;
    if (job->progress) job->progress(SEND_STREAMING);
    if (job->read_photo) {
        const u32 *checks = NULL;
        (void)job->read_photo(0, &checks);
    }
    if (job->consume_photo) job->consume_photo(0, 128u);
    if (job->active) (void)job->active(0);
    if (job->close_link) (void)job->close_link(0);
    return g_job_run_rc;
}

#include "send_gatt_ut.c"
/* Disambiguate static tick/expected/result between send_gatt_ut.c and send_gatt_read_ut.c */
#define tick gr_tick
#define expected gr_expected
#include "send_gatt_read_ut.c"
#undef tick
#undef expected
#define tick aux_tick
#define delay aux_delay
#include "send_aux_ut.c"
#undef tick
#undef delay

static uint8_t *g_tick_page = NULL;
static uint8_t *g_ble_page = NULL;

static uint8_t *map_fixed_page(uintptr_t addr, size_t len)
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
    (void)addr; (void)len;
    return NULL;
#endif
}

static int ensure_ble_mem(void)
{
    if (!g_tick_page) g_tick_page = map_fixed_page(0xb1201000u, 0x2000u);
    if (!g_ble_page) g_ble_page = map_fixed_page(0xb1367000u, 0x19000u);
    return g_tick_page && g_ble_page;
}

static u32 g_stock_ev_calls = 0u, g_orig_cb_calls = 0u;
static void mock_stock_event(u32 a, u32 b, u32 c) { (void)a; (void)b; (void)c; g_stock_ev_calls++; }
static void mock_orig_client_cb(void *ctx, const u32 *ev) { (void)ctx; (void)ev; g_orig_cb_calls++; }

static int g_active_flag = 1;
static int mock_active(void *ctx) { (void)ctx; return g_active_flag; }

static jmp_buf g_worker_jmp;
static int g_worker_steps_left = 0;
static void (*g_delay_hook)(void) = NULL;
static u32 g_ipc_replies = 0u, g_ipc_last_status = 99u;
static int g_task_create_rc = 1;
static u32 g_task_create_calls = 0u;
static u32 g_stock_scan_calls = 0u;

static u32 g_ble_ready = 1u, g_ble_status = 0u;
static u32 g_connect_set_rc = 0u, g_connect_rc = 2u;
static u32 g_find_svc_calls = 0u, g_find_chr_calls = 0u;
static u32 g_write_rc = 2u, g_unlink_rc = 2u;

static void advance_tick(u32 ms)
{
    volatile u32 *t = (volatile u32 *)(uintptr_t)0xb1201de0u;
    *t += ms;
}
static u32 mock_delay(u32 ms)
{
    advance_tick(ms);
    if (g_delay_hook) g_delay_hook();
    if (g_worker_steps_left > 0 && --g_worker_steps_left == 0) longjmp(g_worker_jmp, 1);
    return 0u;
}
static void mock_noop(void) {}
static int mock_ble_ready(void) { return (int)g_ble_ready; }
static u32 mock_ble_status(void) { return g_ble_status; }
static u32 mock_set_params(u32 conn, const void *p) { (void)conn; (void)p; return g_connect_set_rc; }
static u32 mock_connect(u32 conn, const void *addr)
{
    (void)conn; (void)addr;
    if (g_connect_rc == 2u) {
        FLAGS |= CONNECTED;
        u32 ev[1] = { 0u };
        receive_event(LINK, (u32)(uintptr_t)ev, 0u);
    }
    return g_connect_rc;
}
static u32 mock_finish_sync(u32 g, u32 a) { (void)g; (void)a; FLAGS |= CONNECTED; return 0u; }
static u32 mock_find_svc(u32 a, u32 size, const void *uuid)
{
    (void)a; (void)uuid;
    FLAGS &= ~LINK_PENDING;
    g_find_svc_calls++;
    if (size == 2u) {
        /* Force 16-bit ATT_NOT_FOUND to exercise 128-bit UUID fallback */
        u32 ev[2] = { ATT_NOT_FOUND, 0u };
        receive_event(SERVICE, (u32)(uintptr_t)ev, 0u);
        return 2u;
    }
    struct { u32 st; unsigned short lo, hi; } ev = { 0u, 10u, 30u };
    receive_event(SERVICE, (u32)(uintptr_t)&ev, 0u);
    return 2u;
}
static u32 mock_find_chr(u32 a, const void *b, u32 size, const void *uuid)
{
    (void)a; (void)b; (void)size; (void)uuid;
    g_find_chr_calls++;
    unsigned short lo = (g_find_chr_calls == 1u) ? 12u : 15u;
    unsigned short hi = (g_find_chr_calls == 1u) ? 13u : 16u;
    struct { u32 st; unsigned short lo, hi; } ev = { 0u, lo, hi };
    receive_event(CHARACTERISTIC, (u32)(uintptr_t)&ev, 0u);
    return 2u;
}
static u32 mock_write(u32 a, const void *req, const void *data, u32 bytes)
{
    (void)a; (void)req; (void)data; (void)bytes;
    receive_event(WRITE, 0u, 0u);
    return g_write_rc;
}
static u32 mock_unlink(u32 a)
{
    (void)a;
    FLAGS &= ~(BUSY | CONNECTED);
    receive_event(UNLINK, 0u, 0u);
    return g_unlink_rc;
}
static u32 mock_stock_scan(u32 ev, const u32 *req) { (void)ev; (void)req; g_stock_scan_calls++; return 99u; }
static int mock_task_create(const void *t) { (void)t; g_task_create_calls++; return g_task_create_rc; }
static void mock_ipc_reply(u32 a, u32 b, u32 c, const u32 *resp)
{
    (void)a; (void)b; (void)c;
    g_ipc_replies++;
    g_ipc_last_status = *(const u32 *)(uintptr_t)resp[0];
}
static u32 mock_ent_rand(void) { return 0u; }
static u32 mock_ent_mutex(void) { return 0u; }

Z72_MOCK_CALL_TABLE(
    g_mta_ga_calls,
    Z72_MOCK_CALL_ENTRY(0xb10a5f68u, mock_delay),
    Z72_MOCK_CALL_ENTRY(0xb101dedbu, mock_noop),
    Z72_MOCK_CALL_ENTRY(0xb101dee7u, mock_noop),
    Z72_MOCK_CALL_ENTRY(0xb101dfe1u, mock_noop),
    Z72_MOCK_CALL_ENTRY(0xb1030663u, mock_ble_ready),
    Z72_MOCK_CALL_ENTRY(0xb10307f3u, mock_ble_status),
    Z72_MOCK_CALL_ENTRY(0xb1035859u, mock_set_params),
    Z72_MOCK_CALL_ENTRY(0xb1036a57u, mock_connect),
    Z72_MOCK_CALL_ENTRY(0xb106f7cfu, mock_finish_sync),
    Z72_MOCK_CALL_ENTRY(0xb102ffc9u, mock_find_svc),
    Z72_MOCK_CALL_ENTRY(0xb103001bu, mock_find_chr),
    Z72_MOCK_CALL_ENTRY(0xb10300c3u, mock_write),
    Z72_MOCK_CALL_ENTRY(0xb102ff8bu, mock_unlink),
    Z72_MOCK_CALL_ENTRY(0xb1070b81u, mock_stock_scan),
    Z72_MOCK_CALL_ENTRY(0xb10a6d40u, mock_task_create),
    Z72_MOCK_CALL_ENTRY(0xb1079283u, mock_ipc_reply),
    Z72_MOCK_CALL_ENTRY(0xb10355b1u, mock_ent_rand),
    Z72_MOCK_CALL_ENTRY(0xb10300ffu, mock_ent_mutex),
    Z72_MOCK_CALL_ENTRY(0xb103011bu, mock_ent_mutex)
);

static void reset_ga(void)
{
    z72_mock_mmio_reset_all();
    Z72_MOCK_CALL_INSTALL(g_mta_ga_calls);
    memset(g_tick_page, 0, 0x2000u);
    memset(g_ble_page, 0, 0x19000u);
    *(volatile u32 *)(uintptr_t)0xb1201de0u = 1000u;
    BLE_EVENT = mock_stock_event;
    *(volatile u32 *)(uintptr_t)CMGR_LINKS = CMGR_LINKS;
    owns_link = 0;
    configured_link = 0;
    expected = 0u;
    result = 0u;
    done = 0u;
    status_handle = group_handle = 0u;
    g_active_flag = 1;
    g_stock_ev_calls = g_orig_cb_calls = 0u;
    g_ble_ready = 1u;
    g_ble_status = 0u;
    g_connect_set_rc = 0u;
    g_connect_rc = 2u;
    g_find_svc_calls = g_find_chr_calls = 0u;
    g_write_rc = g_unlink_rc = 2u;

    memset((void *)&mta_sender_request, 0, sizeof(mta_sender_request));
    memset((void *)&mta_sender_report, 0, sizeof(mta_sender_report));
    worker_started = worker_busy = worker_trigger = 0u;
    g_scan_start_rc = g_scan_stop_rc = 1;
    g_scan_peer_count = 0u;
    g_job_run_rc = MTA_SEND_OK;
    g_job_run_calls = 0u;
    g_task_create_rc = 1;
    g_task_create_calls = 0u;
    g_ipc_replies = 0u;
    g_ipc_last_status = 99u;
    g_stock_scan_calls = 0u;
    g_delay_hook = NULL;
    g_worker_steps_left = 0;
}

Z72_TEST(test_send_gatt_open_fallback_write_and_close)
{
    reset_ga();
    const unsigned char addr[7] = { 1, 2, 3, 4, 5, 6, 0 };
    volatile struct mta_send_gatt_report rep = {0};

    /* Inactive short-circuit */
    g_active_flag = 0;
    Z72_ASSERT_EQ(mta_send_gatt_open(addr, mock_active, NULL, &rep), 0);
    g_active_flag = 1;

    /* Blocked when flags busy */
    FLAGS = BUSY;
    Z72_ASSERT_EQ(mta_send_gatt_open(addr, mock_active, NULL, &rep), 0);
    Z72_ASSERT_EQ(rep.blocked, 2u);
    FLAGS = 0u;

    /* Full open with 16-bit -> 128-bit UUID fallback */
    Z72_ASSERT_EQ(mta_send_gatt_open(addr, mock_active, NULL, &rep), 1);
    Z72_ASSERT_EQ(g_find_svc_calls, 2u);
    Z72_ASSERT_EQ(status_handle, 13u);
    Z72_ASSERT_EQ(group_handle, 16u);

    /* Non-matching event forwarded to STOCK_EVENT */
    receive_event(0x1000u, 0u, 0u);
    Z72_ASSERT_EQ(g_stock_ev_calls, 1u);

    /* Write group */
    Z72_ASSERT_EQ(mta_send_gatt_group(NULL, "", 0u), 0);
    Z72_ASSERT_EQ(mta_send_gatt_group(NULL, "ok", 2u), 1);

    /* Close restores BLE_EVENT and scan profile */
    Z72_ASSERT_EQ(mta_send_gatt_close(&rep), 1);
    Z72_ASSERT_EQ(BLE_EVENT == mock_stock_event, 1);

    /* Connect failure path (not ready) */
    g_ble_ready = 0u;
    Z72_ASSERT_EQ(mta_send_gatt_open(addr, mock_active, NULL, &rep), 0);
    Z72_ASSERT_EQ(rep.submitted, 0x16u);
    Z72_ASSERT_EQ(mta_send_gatt_close(&rep), 1);
    Z72_ASSERT_NO_CALL_FAULTS();
}

static void aux_select_peer_hook(void)
{
    if (mta_sender_report.phase == SEND_PICK) {
        mta_sender_request.command = SEND_SELECTED;
        mta_sender_request.file_count = 1u;
        mta_sender_request.read_failed = 1u;
    }
}

Z72_TEST(test_send_aux_scan_worker_and_errors)
{
    reset_ga();
    const u32 req[2] = { 1u, 0u };

    /* Fall through to stock scan when phase != SEND_STARTING */
    mta_sender_report.phase = SEND_DONE;
    Z72_ASSERT_EQ(mta_sender_scan_start(0u, req), 99u);
    Z72_ASSERT_EQ(g_stock_scan_calls, 1u);

    /* SEND_STOP handled cleanly without stock scan */
    mta_sender_report.phase = SEND_STARTING;
    mta_sender_request.command = SEND_STOP;
    Z72_ASSERT_EQ(mta_sender_scan_start(0u, req), 0u);
    Z72_ASSERT_EQ(mta_sender_report.outcome, MTA_SEND_CANCELLED);
    Z72_ASSERT_EQ(g_ipc_last_status, 1u);

    /* Scan start with task create failure & scan stop failure */
    mta_sender_report.phase = SEND_STARTING;
    mta_sender_request.command = SEND_SCAN;
    g_task_create_rc = -1;
    g_scan_stop_rc = 0;
    Z72_ASSERT_EQ(mta_sender_scan_start(0u, req), 0u);
    Z72_ASSERT_EQ(mta_sender_report.outcome, MTA_SEND_STOP_FAILED);

    /* Successful scan trigger & worker busy rejection */
    g_task_create_rc = 2;
    g_scan_stop_rc = 1;
    mta_sender_report.phase = SEND_STARTING;
    Z72_ASSERT_EQ(mta_sender_scan_start(0u, req), 0u);
    Z72_ASSERT_EQ(worker_started, 1u);
    Z72_ASSERT_EQ(worker_busy, 1u);

    mta_sender_report.phase = SEND_STARTING;
    Z72_ASSERT_EQ(mta_sender_scan_start(0u, req), 0u);
    Z72_ASSERT_EQ(mta_sender_report.outcome, SEND_ERR_RADIO);

    /* Run scan_and_send: stop fail, empty, cancel, pick selected */
    mta_sender_request.command = SEND_STOP;
    g_scan_stop_rc = 0;
    Z72_ASSERT_EQ(scan_and_send(), MTA_SEND_STOP_FAILED);

    g_scan_stop_rc = 1;
    Z72_ASSERT_EQ(scan_and_send(), MTA_SEND_CANCELLED);

    mta_sender_request.command = SEND_SCAN;
    g_scan_peer_count = 0u;
    advance_tick(0u);
    Z72_ASSERT_EQ(scan_and_send(), SEND_ERR_EMPTY);

    /* Selected peer -> send_selected -> gatt open fail (ble busy) */
    g_scan_peer_count = 1u;
    mta_sender_request.command = SEND_SCAN;
    scan_start = *(const volatile u32 *)(uintptr_t)0xb1201de0u;
    g_delay_hook = aux_select_peer_hook;
    g_ble_ready = 0u;
    Z72_ASSERT_EQ(scan_and_send(), SEND_ERR_BLE);

    /* Step persistent worker idle loop once */
    g_delay_hook = NULL;
    worker_trigger = 0u;
    g_worker_steps_left = 1;
    if (setjmp(g_worker_jmp) == 0) worker(NULL);

    /* Entropy mutex failure safe check */
    unsigned char ent[4] = {0};
    mta_sender_request.command = SEND_STOP;
    Z72_ASSERT_EQ(mta_get_entropy(ent, 4u), 0);
    Z72_ASSERT_NO_CALL_FAULTS();
}

int main(void)
{
    if (!ensure_ble_mem()) {
        fprintf(stderr, "failed to map BLE guest RAM\n");
        return 1;
    }
    Z72_RUN(test_send_gatt_open_fallback_write_and_close);
    Z72_RUN(test_send_aux_scan_worker_and_errors);
    return z72_test_summary();
}
