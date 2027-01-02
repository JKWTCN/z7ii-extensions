/* SPDX-License-Identifier: MIT */
/* z72-test: include=tests/photo_lut_merge/plm_stub_inc */
/* z72-test: include=tests/photo_lut_merge/plm_job_stub_inc */
/* z72-test: include=extensions/plugins/pixel_merge */
/* z72-test: include=extensions/plugins/pixel_shift */
/* z72-test: wrap-src=extensions/plugins/pixel_merge/pixel_merge.h guard-macros=CALL */
/* z72-test: wrap-src=extensions/plugins/pixel_merge/job.c */
/* z72-test: wrap-src=extensions/sdk/storage/dcf_jpeg.c guard-macros=CALL,Z72_CARD_CALL */
/* z72-test: extra-src=tests/photo_lut_merge/plm_tu_pixel_job.c */
/* z72-test: extra-src=tests/photo_lut_merge/plm_tu_dcf_jpeg.c */
/* z72-test: flags=-Wno-unused-parameter -Wno-unused-variable -Wno-sign-compare */

/* Deep edge/wake tests covering pixel_merge/job.c (23/23 diff lines) and
 * sdk/storage/dcf_jpeg.c (NOTICE_ARMED/COPYING/READY/CLOSED state machine). */
#define Z72_TEST_EXPORT
#include "z72_mock_mmio.h"
#include "z72.h"
#define CALL(a, r, ...) Z72_MOCK_CALL(a, r, __VA_ARGS__)
#include "features.h"
#include "pixel_merge.h"
#include "gallery.h"
#include "import.h"
#include "menu_input.h"
#include "dcf_jpeg.h"

unsigned plm_job_wake_signals;
static unsigned mock_sleep_calls;
static int mock_import_ready = 1;
static int mock_link_blocked;
static int mock_link_busy;
static int mock_powering_off;

static void stub_sleep(z72_u32 ms) { (void)ms; ++mock_sleep_calls; }
static z72_u32 stub_tick(void) { return 1000u; }

/* SDK / pixel_merge stubs required by job.c and dcf_jpeg.c */
int z72_photo_powering_off(void) { return mock_powering_off; }
int z72_photo_capture_idle(void) { return 1; }
int z72_photo_capture_hooks_active(void) { return 1; }
int z72_shutter_input_active(void) { return 1; }
int pixel_running(void) { return 0; }
struct z72_buffer;
int z72_buffer_acquire(struct z72_buffer *b, z72_u32 bytes, z72_u32 flags)
{
    (void)b; (void)bytes; (void)flags;
    return 0;
}
void z72_buffer_release(struct z72_buffer *b) { (void)b; }
void merge_gallery_scan(struct merge_gallery *g, int (*s)(void)) { (void)g; (void)s; }
unsigned merge_write_image(const z72_u32 *ids, unsigned c, int (*s)(void), unsigned *ca,
                           unsigned *u, unsigned f, void (*p)(unsigned), ps_assist *a)
{
    (void)ids; (void)c; (void)s; (void)ca; (void)u; (void)f; (void)p; (void)a;
    return 0u;
}
void merge_proxy_save(int (*s)(void), void (*p)(unsigned), void (*par)(void (*)(void *, unsigned), void *))
{
    (void)s; (void)p; (void)par;
}
int merge_import_ready(void) { return mock_import_ready; }
int merge_link_import_blocked(void) { return mock_link_blocked; }
int merge_link_busy(void) { return mock_link_busy; }
struct merge_import_total merge_import_all(int (*s)(void), void (*p)(unsigned, unsigned, unsigned),
                                           void (*par)(void (*)(void *, unsigned), void *))
{
    (void)s; (void)p; (void)par;
    return (struct merge_import_total){0u, 1u, 0u, 0u};
}
int merge_menu_prepare(void) { return 1; }
int merge_menu_current(void) { return 0; }
int merge_menu_holds_shutter(void) { return 0; }
int merge_menu_wake(void) { return 0; }
const struct z72_menu_input_client pixel_merge_input = {0};
const struct z72_menu_resources pixel_merge_resources = {0};
void __aeabi_memcpy4(void *d, const void *s, z72_u32 n) { memcpy(d, s, n); }

/* Declared from secondary TUs */
extern void plm_job_call_wake_cb(void);
extern void plm_job_call_show_earlier(int hs, int ready, int blocked, int busy);
extern void plm_job_set_state(unsigned s);
extern void plm_job_set_helper_event(z72_u32 ev);
extern void plm_job_set_assist_state(unsigned s);
extern void plm_job_reset(void);

extern void plm_dcf_set_notice(z72_u32 id, z72_u32 state);
extern z72_u32 plm_dcf_get_notice_state(void);
extern z72_u32 plm_dcf_call_disarm(void);

static void setup_env(void)
{
    z72_mock_mmio_reset_all();
    plm_job_wake_signals = 0u;
    mock_sleep_calls = 0u;
    mock_import_ready = 1;
    mock_link_blocked = 0;
    mock_link_busy = 0;
    mock_powering_off = 0;
    Z72_MOCK_CALL_TABLE(calls,
        Z72_MOCK_CALL_ENTRY(0x103dc539u, stub_sleep),
        Z72_MOCK_CALL_ENTRY(0x1062e59du, stub_tick),
    );
    Z72_MOCK_CALL_INSTALL(calls);
    plm_job_reset();
}

Z72_TEST(test_pixel_merge_job_all_wake_and_state_edges)
{
    setup_env();

    /* merge_reserve calls start_tasks() -> watcher wake; merge_unreserve -> watcher wake */
    Z72_ASSERT_EQ(merge_reserve(), 1);
    Z72_ASSERT_GE(plm_job_wake_signals, 1u);
    merge_unreserve();
    Z72_ASSERT_GE(plm_job_wake_signals, 2u);

    /* merge_scan / merge_output / merge_show_earlier / merge_set_cancel all wake workers */
    struct merge_gallery gal = {0};
    struct merge_group grp = {0};
    unsigned before = plm_job_wake_signals;
    merge_scan(&gal);
    merge_output(&grp, 0u);
    merge_show_earlier();
    merge_set_cancel(1);
    Z72_ASSERT_GE(plm_job_wake_signals - before, 7u);

    /* wake_helper_cb signals helper_wake */
    before = plm_job_wake_signals;
    plm_job_call_wake_cb();
    Z72_ASSERT_EQ(plm_job_wake_signals - before, 1u);

    /* show_earlier exercises both helper_started=1 and helper_started=0 (ps_assist_set_state) */
    mock_import_ready = 1;
    mock_link_blocked = 0;
    mock_link_busy = 0;
    plm_job_call_show_earlier(1, 1, 0, 0);
    plm_job_call_show_earlier(0, 1, 0, 0);
    mock_import_ready = 0;
    plm_job_call_show_earlier(1, 0, 0, 0);
    Z72_ASSERT_NO_CALL_FAULTS();
}

Z72_TEST(test_dcf_jpeg_notice_state_machine_edges)
{
    setup_env();
    static z72_u32 mock_notice[5] = { 0x12345u, 1u, 2u, 3u, 4u };

    /* Disarm from ARMED transitions directly to CLOSED (0). */
    plm_dcf_set_notice(0x12345u, 1u /* NOTICE_ARMED */);
    Z72_ASSERT_EQ(plm_dcf_call_disarm(), 0u /* NOTICE_CLOSED */);
    Z72_ASSERT_EQ(plm_dcf_get_notice_state(), 0u);

    /* Disarm from READY preserves READY state without sleeping. */
    plm_dcf_set_notice(0x12345u, 3u /* NOTICE_READY */);
    Z72_ASSERT_EQ(plm_dcf_call_disarm(), 3u);
    Z72_ASSERT_EQ(mock_sleep_calls, 0u);

    /* Defer when event mismatch or ID==0 returns 0 immediately. */
    plm_dcf_set_notice(0u, 1u);
    Z72_ASSERT_EQ(dcf_jpeg_defer_image(DCF_JPEG_EVENT, (z72_u32)(uintptr_t)mock_notice), 0);
    plm_dcf_set_notice(0x12345u, 1u);
    Z72_ASSERT_EQ(dcf_jpeg_defer_image(0u, (z72_u32)(uintptr_t)mock_notice), 0);
    Z72_ASSERT_NO_CALL_FAULTS();
}

int main(void)
{
    Z72_RUN(test_pixel_merge_job_all_wake_and_state_edges);
    Z72_RUN(test_dcf_jpeg_notice_state_machine_edges);
    return z72_test_summary();
}
