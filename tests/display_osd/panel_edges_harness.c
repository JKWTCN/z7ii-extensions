/* SPDX-License-Identifier: MIT */
/* z72-test: arch=i686 */
/* z72-test: flags=-Wno-sign-compare -Wno-missing-field-initializers -Wno-unused-parameter -Wno-pointer-to-int-cast -Wno-int-to-pointer-cast */
/* z72-test: include=extensions/plugins/control_panel_battery */
/* z72-test: include=extensions/sdk/display */
/* z72-test: include=extensions/sdk/core */
/* z72-test: include=extensions/sdk/abi */
/* Loaded via test_panel_edges.py using z72_host_harness.write_wrapped_source. */
/* Standalone host-C tests for control_panel_battery/panel.c PR #95 diff lines [167,324-331,344-347]. */

#include <setjmp.h>

#include "z72.h"
#include "z72_test.h"
#include "z72_mock_mmio.h"

#define Z72_DISPLAY_WORD(a) z72_mock_word((z72_u32)(a))
#define Z72_DISPLAY_BYTE(a) z72_mock_byte((z72_u32)(a))
#define WORD(a) z72_mock_word((z72_u32)(a))
#define BYTE(a) z72_mock_byte((z72_u32)(a))
static void *pb_mock_call(z72_u32 addr);
#define CALL(a, r, ...) ((r (*)(__VA_ARGS__))pb_mock_call((z72_u32)(a)))

#define Z72_FEATURES_H
struct z72_diagnostics_source;
struct z72_feature {
    void (*load_settings)(void);
    void (*install_hooks)(void);
    const struct z72_diagnostics_source *diagnostics;
};
#define Z72_DIAGNOSTICS_H
struct z72_diagnostic_log;
static void z72_diagnostics_text(struct z72_diagnostic_log *l, const char *k, const char *v) { (void)l; (void)k; (void)v; }
static void z72_diagnostics_u32(struct z72_diagnostic_log *l, const char *k, z72_u32 v) { (void)l; (void)k; (void)v; }

#define Z72_INLINE_CALL_H
enum z72_inline_result { Z72_INLINE_BUSY = 0, Z72_INLINE_READY = 1, Z72_INLINE_MISMATCH = 2 };
struct z72_inline_site { z72_u32 site, original, continuation, island; };
static enum z72_inline_result z72_inline_call_install(const struct z72_inline_site *s, z72_u32 d) { (void)s; (void)d; return Z72_INLINE_READY; }
static enum z72_inline_result z72_inline_call_restore(const struct z72_inline_site *s, z72_u32 d) { (void)s; (void)d; return Z72_INLINE_READY; }

#define Z72_HOST_VERSION_H
enum z72_host { Z72_HOST_UNKNOWN = 0, Z72_HOST_R5 = 1 };
static enum z72_host z72_host_detect(void) { return Z72_HOST_R5; }

#define Z72_PHOTO_CAPTURE_STATE_H
static int z72_photo_powering_off(void) { return 0; }
static int z72_photo_capture_idle(void) { return 1; }

#define Z72_NATIVE_TASK_H
static unsigned char g_mock_tpl[28];
static int g_tpl_ok = 1;
static int g_start_ok = 1;
static inline const unsigned char *z72_native_task_template(void) { return g_tpl_ok ? g_mock_tpl : 0; }
static inline int z72_native_task_start(const unsigned char *o, unsigned char *d, z72_u32 *c,
                                        void (*fn)(void *), unsigned char core)
{
    (void)o; (void)d; (void)fn; (void)core;
    c[0] = g_start_ok ? 1u : 0u;
    return g_start_ok;
}

#define Z72_TASK_WAKE_H
enum { Z72_WAKE_FOREVER = 0 };
struct z72_task_wake { z72_u32 event; };
static jmp_buf g_worker_jmp;
static z72_u32 g_last_wait_ms;
static z72_u32 g_wake_signals;
static void z72_task_wake_init(struct z72_task_wake *w) { w->event = 1u; }
static void z72_task_wake_signal(struct z72_task_wake *w) { (void)w; ++g_wake_signals; }
static void z72_task_wake_wait(struct z72_task_wake *w, z72_u32 ms)
{
    (void)w;
    g_last_wait_ms = ms;
    longjmp(g_worker_jmp, 1);
}

static int g_panel_on = 1;
int panel_enabled(void) { return g_panel_on; }
int panel_supported(void) { return 1; }
void panel_load_settings(void) {}

static unsigned long long g_us_now = 1000000ull;
static void mock_us_clock(unsigned long long *out) { *out = g_us_now; }
static void mock_battery_info(z72_u32 *info)
{
    memset(info, 0, 20u * sizeof(z72_u32));
    ((unsigned char *)info)[0x08 + 2] = 1;
    info[(0x08 + 16) / 4] = 80u;
}
static z72_u32 mock_ex_queue(z72_u32 ch, void *out, z72_u32 c, z72_u32 d)
{
    (void)ch; (void)out; (void)c; (void)d;
    return 1u;
}
static z72_u32 mock_zero(void) { return 0; }
static void *pb_mock_call(z72_u32 addr)
{
    switch (addr) {
    case 0x103a30f1u: return (void *)mock_us_clock;
    case 0x103f9a2bu: return (void *)mock_battery_info;
    case 0x10205699u: return (void *)mock_ex_queue;
    case 0x10205633u: return (void *)mock_zero;
    case 0x1061d463u: return (void *)mock_zero;
    case 0x1052e48du: return (void *)mock_zero;
    case 0x1061d3b7u: return (void *)mock_zero;
    default: return (void *)mock_zero;
    }
}

static unsigned char g_snap_mem[0x70u];
#include "panel_wrapped.c"

static z72_u32 g_active_outputs;
static unsigned char g_capture_phase;
static z72_u32 g_queue_drops;
static z72_u32 g_shoot_mode;
static struct ex_out g_snap_pkt;

static void pb_reset(void)
{
    z72_mock_mmio_reset_all();
    g_active_outputs = 0u;
    g_capture_phase = PHASE_STOPPED;
    g_queue_drops = 0u;
    g_shoot_mode = 0u;
    g_panel_on = 1;
    g_tpl_ok = 1;
    g_start_ok = 1;
    g_last_wait_ms = 9999u;
    g_wake_signals = 0u;
    g_us_now = 5000000ull;
    status = PENDING;
    hooks_active = 0u;
    resend_available = 0u;
    resend_pending = 0u;
    install_failures = 0u;
    worker_state = WORKER_IDLE;
    standby_waiting = 0u;
    memset(&g_snap_pkt, 0, sizeof(g_snap_pkt));
    memset(g_snap_mem, 0, sizeof(g_snap_mem));
    z72_mock_mem_map(Z72_ACTIVE_OUTPUT_BITS, &g_active_outputs, sizeof(g_active_outputs));
    z72_mock_mem_map(CAPTURE_PHASE, &g_capture_phase, sizeof(g_capture_phase));
    z72_mock_mem_map(EX_QUEUE_DROPS, &g_queue_drops, sizeof(g_queue_drops));
    z72_mock_mem_map(SHOOTING_MODE, &g_shoot_mode, sizeof(g_shoot_mode));
    z72_mock_mem_map(SNAPSHOT, g_snap_mem, sizeof(g_snap_mem));
}

Z72_TEST(test_worker_standby_active_waits_and_ensure_worker_failure)
{
    pb_reset();
    /* ensure_worker() failure sets TASK_UNAVAILABLE and returns worker_state to IDLE (344-347). */
    g_tpl_ok = 0;
    ensure_worker();
    Z72_ASSERT_EQ(status, (z72_u32)TASK_UNAVAILABLE);
    Z72_ASSERT_EQ(worker_state, (z72_u32)WORKER_IDLE);
    g_tpl_ok = 1;

    /* Worker in standby with hooks active waits 1000ms and sets standby_waiting=1 (324-327). */
    hooks_active = 1u;
    resend_available = 1u;
    g_active_outputs = 0u;
    g_capture_phase = PHASE_STOPPED;
    if (setjmp(g_worker_jmp) == 0) {
        worker(0);
    }
    Z72_ASSERT_EQ(g_last_wait_ms, 1000u);
    Z72_ASSERT_EQ(standby_waiting, 1u);

    /* queue_hook() waking from standby when display turns active signals wake (line 167). */
    g_snap_pkt.buffer = SNAPSHOT;
    g_snap_pkt.length = SNAPSHOT_BYTES;
    g_snap_pkt.route = SNAPSHOT_ROUTE;
    g_snap_pkt.tag = SNAPSHOT_TAG;
    g_active_outputs = 1u;
    g_capture_phase = 2u;
    g_wake_signals = 0u;
    (void)queue_hook(0u, &g_snap_pkt, 0u, 0u);
    Z72_ASSERT_EQ(g_wake_signals, 1u);

    /* Worker when display active waits WORKER_MS (250ms) and clears standby_waiting (329-330). */
    if (setjmp(g_worker_jmp) == 0) {
        worker(0);
    }
    Z72_ASSERT_EQ(g_last_wait_ms, (z72_u32)WORKER_MS);
    Z72_ASSERT_EQ(standby_waiting, 0u);
    Z72_ASSERT_NO_MMIO_FAULTS();
}

int main(void)
{
    Z72_RUN(test_worker_standby_active_waits_and_ensure_worker_failure);
    return z72_test_summary();
}
