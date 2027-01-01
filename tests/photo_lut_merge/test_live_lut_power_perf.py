# SPDX-License-Identifier: MIT
"""Red->Green tests for live_lut & flexible_color:
- Item 5d: full_master.c full_guard_shutter() must not permanently swallow shutter when save_release_backup() fails
- Item 6a: full_master.c assist0/assist1 0 Hz idle and ~500ms lease heartbeat (eliminating 666Hz/40Hz polling)
- Item 6b: still_jpeg.c warm_worker 0 Hz idle via Z72_SLAVE_WAKE_LUT + Master doorbell
- Item 7b: master_grain.c wake assist via task_wake.h and remove redundant SMP full_tile_sync()
- Item 7c: still_jpeg.c wbwa_begin() before apply_glow(), non-volatile adapt_columns, non-volatile z72_style_copy
"""

from __future__ import annotations

from pathlib import Path
import re
import sys
import tempfile
import unittest

TESTS_DIR = Path(__file__).resolve().parents[1]
REPO_ROOT = TESTS_DIR.parent
if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))

import run_tests  # noqa: E402
import z72_test_arm  # noqa: E402


def _run_host_c(code: str, tmp: Path, name: str, *, include_dirs=(), defines=(), flags=()) -> tuple[bool, str]:
    toolchain = run_tests.detect_host_toolchain(default_arch="i686")
    src = tmp / f"{name}.c"
    header = []
    for d in include_dirs:
        header.append(f"/* z72-test: include={d} */")
    for df in defines:
        header.append(f"/* z72-test: define={df} */")
    for fl in flags:
        header.append(f"/* z72-test: flags={fl} */")
    src.write_text("\n".join(header) + "\n" + code, encoding="utf-8")
    shim_cache = run_tests.WindowsUcrtShimCache(toolchain, tmp) if toolchain.kind == "llvm-ucrt" else None
    ok, _dt, out = run_tests.run_c_test(src, toolchain, shim_cache, tmp, timeout=30, arch_override="i686")
    return ok, out


class TestLiveLutPowerAndPerf(unittest.TestCase):
    def test_5d_and_6a_full_master_shutter_and_assist_power(self) -> None:
        """Items 5d & 6a: test REAL live_lut/full_master.c shutter guard on backup failure & 0Hz assist workers."""
        fm_src = (REPO_ROOT / "extensions/plugins/live_lut/full_master.c").read_text(encoding="utf-8")
        with tempfile.TemporaryDirectory(prefix="z72-full-master-") as td:
            tmp = Path(td)
            (tmp / "feature_registry.h").write_text(
                "#define Z72_FEATURE_COUNT 1u\n#define Z72_MODULE_COUNT 1u\n",
                encoding="ascii",
            )
            (tmp / "module_ids.h").write_text(
                "enum { z72_module_date_stamp = 0, z72_module_skin_softening = 1, z72_module_photo_crop = 2 };\n",
                encoding="ascii",
            )
            (tmp / "full_unpack.h").write_text(
                """
#ifndef Z72_FULL_UNPACK_H
#define Z72_FULL_UNPACK_H
#include <stdint.h>
static inline uint32_t unpack_raw_main(uint32_t *out, const unsigned char *in, uint32_t hash) {
    (void)out;(void)in; return hash;
}
#endif
""",
                encoding="utf-8",
            )
            (tmp / "photo_capture_state.h").write_text(
                """
#ifndef Z72_PHOTO_CAPTURE_STATE_H
#define Z72_PHOTO_CAPTURE_STATE_H
#include "z72.h"
enum {
    Z72_PHOTO_SELF_TIMER=0x0008, Z72_PHOTO_RELEASE_MODE=0x0209, Z72_PHOTO_CONTINUOUS_MODE=0x020a,
    Z72_PHOTO_SILENT=0x057a, Z72_PHOTO_BRACKETING_TYPE=0x056f,
    Z72_PHOTO_FLASH_BRACKETING=2, Z72_PHOTO_BRACKETING_COUNT=0x0570, Z72_PHOTO_BRACKETING_PROGRAM=0x057d
};
int z72_photo_powering_off(void);
int z72_photo_capture_idle(void);
z72_u32 z72_photo_property(z72_u32 property);
int z72_photo_set_property(z72_u32 property, z72_u32 value);
#endif
""",
                encoding="utf-8",
            )
            (tmp / "host_version.h").write_text(
                """
#ifndef Z72_HOST_VERSION_H
#define Z72_HOST_VERSION_H
enum z72_host_revision { Z72_HOST_UNKNOWN = 0, Z72_HOST_R5 = 5 };
static inline enum z72_host_revision z72_host_detect(void) { return Z72_HOST_R5; }
#endif
""",
                encoding="utf-8",
            )
            (tmp / "card_read.h").write_text(
                """
#ifndef Z72_CARD_READ_H
#define Z72_CARD_READ_H
#include "z72.h"
#define FS_OK 0x043a0080u
#define Z72_CARD_CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))
int card_open(z72_u32 *f, const char *p);
int card_close(z72_u32 *f);
int card_read(z72_u32 *f, void *b, z72_u32 cap, z72_u32 n, z72_u32 eof);
#endif
""",
                encoding="utf-8",
            )
            # Stub ARM/hardware headers in tmp
            (tmp / "full_copy.h").write_text(
                """
#ifndef Z72_FULL_COPY_H
#define Z72_FULL_COPY_H
#include <string.h>
static inline unsigned full_cache_stride(void) { return 32u; }
static inline void full_tile_sync(unsigned char *d, unsigned b, int c) { (void)d;(void)b;(void)c; }
static inline void full_copy_aligned(unsigned char *d, const unsigned char *s, unsigned b) { memcpy(d, s, b); }
#endif
""",
                encoding="utf-8",
            )
            (tmp / "direct64.h").write_text(
                """
#ifndef Z72_LUT_DIRECT64_H
#define Z72_LUT_DIRECT64_H
static struct { uint32_t lease, physical, mapped; } loan;
static uint32_t direct_state;
static inline int direct_context(void) { return 1; }
static inline int direct_valid(void) { return loan.lease != 0; }
static inline void direct_close(void) { loan.lease = 0; direct_state = 0; }
static inline void direct_columns(uint32_t *o, const uint32_t *t, unsigned b, unsigned f, unsigned e) {
    (void)o;(void)t;(void)b;(void)f;(void)e;
}
static inline void direct_begin(const uint32_t *t, unsigned b, int (*k)(void)) {
    (void)t;(void)b;(void)k; loan.lease = 1; direct_state = 9;
}
#endif
""",
                encoding="utf-8",
            )
            (tmp / "full_domain0.h").write_text(
                """
#ifndef Z72_FULL_DOMAIN0_H
#define Z72_FULL_DOMAIN0_H
enum { LUT_DMA_UNCONFIRMED = -1, LUT_DMA_CPU = 0, LUT_DMA_OK = 1 };
static inline int lut_dma_drained(void) { return 1; }
static inline int lut_domain0_copy(unsigned char *d, const unsigned char *s) { (void)d;(void)s; return LUT_DMA_CPU; }
#endif
""",
                encoding="utf-8",
            )
            (tmp / "slave_peer.h").write_text(
                """
#ifndef Z72_SLAVE_PEER_H
#define Z72_SLAVE_PEER_H
#include <stdint.h>
enum {
    Z72_SLAVE_RAM = 0xc0000000u, Z72_SLAVE_RAM_BYTES = 0x10000000u,
    Z72_SLAVE_ALIAS = 0x40000000u, Z72_SLAVE_MAX_IMAGE = 12u << 20,
    ISP_PEER_DIRECTORY_MAGIC = 0x49535044u,
    Z72_SLAVE_WAKE_COMMAND = 0x5a373257u,
    Z72_SLAVE_WAKE_LUT = 0x5a373258u,
    Z72_SLAVE_WAKE_MERGE = 0x5a373259u
};
struct z72_slave_peer_header { uint32_t protocol, version, bytes; const void *mailbox; };
struct z72_isp_peer_directory {
    struct z72_slave_peer_header subject_af;
    uint32_t marker;
    struct z72_slave_peer_header isp, jpeg;
    uint32_t exception_magic;
    const void *exception;
    uint32_t wake_command;
};
static inline void z72_slave_peer_clean(const volatile void *d, uint32_t b) { (void)d;(void)b; }
static inline void z72_slave_peer_invalidate(const volatile void *d, uint32_t b) { (void)d;(void)b; }
static inline void z72_slave_peer_clean_invalidate(const volatile void *d, uint32_t b) { (void)d;(void)b; }
static inline void *z72_slave_peer_alias(uint32_t l, uint32_t b) { (void)b; return (void *)(uintptr_t)l; }
static inline const volatile struct z72_slave_peer_header *z72_slave_peer_image(void) { return 0; }
static inline int z72_slave_peer_notify_command(uint32_t cmd) {
    extern uint32_t mock_last_slave_wake_cmd;
    extern unsigned mock_slave_wake_count;
    mock_last_slave_wake_cmd = cmd;
    ++mock_slave_wake_count;
    return 1;
}
static inline int z72_slave_peer_notify(void) { return z72_slave_peer_notify_command(Z72_SLAVE_WAKE_COMMAND); }
#endif
""",
                encoding="utf-8",
            )
            (tmp / "task_wake.h").write_text(
                """
#ifndef Z72_TASK_WAKE_H
#define Z72_TASK_WAKE_H
#include "z72.h"
#include "z72_test.h"
#define Z72_WAKE_FOREVER 0xffffffffu
struct z72_task_wake { z72_u32 event; };
static inline int z72_task_wake_init(struct z72_task_wake *w) { w->event = z72_mock_event_create(0); return 1; }
static inline void z72_task_wake_signal(struct z72_task_wake *w) {
    extern unsigned mock_wake_signals; ++mock_wake_signals;
    if (w && (int)w->event > 0) z72_mock_event_set(w->event, 1u);
}
static inline int z72_task_wake_wait(struct z72_task_wake *w, z72_u32 timeout_ms) {
    (void)w;
    extern z72_u32 mock_last_wait_ms;
    mock_last_wait_ms = timeout_ms;
    if (timeout_ms == Z72_WAKE_FOREVER) { extern unsigned mock_forever_waits; ++mock_forever_waits; return 1; }
    extern unsigned mock_timed_waits; ++mock_timed_waits; return 0;
}
#endif
""",
                encoding="utf-8",
            )

            mod = fm_src
            # Replace naked native_release_write and FN / Z72_CARD_CALL macros
            mod = re.sub(
                r"__attribute__\(\(naked,noinline\)\)\s+static u32 native_release_write\(u32 property,u32 value\)\r?\n\{.*?\r?\n\}",
                "static u32 native_release_write(u32 property, u32 value) { return (u32)z72_photo_set_property(property, value); }",
                mod,
                flags=re.DOTALL,
            )
            mod = mod.replace("FN(0x1062e59du,u32,void)()", "mock_tick()")
            mod = mod.replace("FN(0x103dc539u,void,u32)(", "mock_delay(")
            mod = mod.replace("Z72_CARD_CALL(0x103dc539u,void,u32)(", "mock_delay(")
            mod = mod.replace("FN(0x103d5919u,void,u32 *)(cloud_style_mutex);", "(void)0;")
            mod = mod.replace("FN(0x103d58fbu,void,u32 *)(cloud_style_mutex);", "(void)0;")
            mod = mod.replace("u32 (*pressed)(u32)=FN(0x1022cfa7u,u32,u32);", "u32 (*pressed)(u32)=mock_pressed;")
            mod = mod.replace("Z72_CARD_CALL(0x10360facu,void,void *,const void *,u32)(", "memcpy(")
            mod = mod.replace('__asm__ volatile("dmb sy" ::: "memory");', "")
            mod = mod.replace("for(;;) {\n        if(index && service_stream_copy())",
                              "for(unsigned _iter = 0; _iter < mock_assist_iters; ++_iter) {\n        if(index && service_stream_copy())")
            mod = mod.replace("for(;;) {\r\n        if(index && service_stream_copy())",
                              "for(unsigned _iter = 0; _iter < mock_assist_iters; ++_iter) {\n        if(index && service_stream_copy())")
            (tmp / "full_master_under_test.c").write_text(mod, encoding="utf-8")

            harness = r"""
#include "z72_test.h"
#include "z72.h"
#include <stdlib.h>
#include <string.h>

static z72_u32 mock_tick_val = 5000u;
static unsigned mock_delay_calls = 0;
unsigned mock_forever_waits = 0;
unsigned mock_timed_waits = 0;
unsigned mock_wake_signals = 0;
z72_u32 mock_last_wait_ms = 0;
uint32_t mock_last_slave_wake_cmd = 0;
unsigned mock_slave_wake_count = 0;
static unsigned mock_assist_iters = 4;
static int mock_save_record_ok = 1;
static int mock_photo_mode = 1;
static z72_u32 mock_props[0x2000];

static z72_u32 mock_tick(void) { return mock_tick_val; }
static void mock_delay(z72_u32 ms) { ++mock_delay_calls; mock_tick_val += ms; }
static z72_u32 mock_pressed(z72_u32 k) { (void)k; return 0; }

#include "full_master_under_test.c"

/* Stub dependencies */
z72_u32 cloud_style_mutex[2];
int z72_color_photo_mode(void) { return mock_photo_mode; }
int z72_photo_powering_off(void) { return 0; }
int z72_photo_capture_idle(void) { return 1; }
int z72_photo_capture_owned(const struct z72_feature *f) { (void)f; return 0; }
z72_u32 z72_photo_property(z72_u32 p) { return p < 0x2000u ? mock_props[p] : 0; }
int z72_photo_set_property(z72_u32 p, z72_u32 v) { if (p < 0x2000u) mock_props[p] = v; return 1; }
int z72_shutter_input_ready(void) { return 1; }
int z72_shutter_input_install(void) { return 1; }
enum z72_inline_result z72_inline_entry_install(const struct z72_inline_site *s, z72_u32 fn) {
    (void)s;(void)fn; return Z72_INLINE_READY;
}
int z72_subject_af_start_task(struct z72_subject_af_task *t, z72_u32 core, void (*fn)(void *)) {
    (void)t;(void)core;(void)fn; return 1;
}
int z72_isp_peer_connect(void) { return 1; }
int full_master_grain_install(void) { return 1; }
int z72_film_master_preview_install(void) { return 1; }
int full_master_grain_worker(unsigned idx) { (void)idx; return 0; }
int full_master_grain_busy(void) { return 0; }
int full_master_glow_only(void) { return 0; }
z72_u32 cloud_picker_is_active(void) { return 0; }
z72_u32 cloud_lut_strength(void) { return 10u; }
char extension_settings_module_drive(void) { return 'A'; }
int card_open(z72_u32 *f, const char *p) { (void)f;(void)p; return 0; }
int card_read(z72_u32 *f, void *b, z72_u32 c, z72_u32 n, z72_u32 e) { (void)f;(void)b;(void)c;(void)n;(void)e; return 0; }
int card_close(z72_u32 *f) { (void)f; return 1; }
int z72_buffer_acquire(struct z72_buffer *b, z72_u32 s, z72_u32 fl) { (void)b;(void)s;(void)fl; return 0; }
int z72_buffer_acquire_local(struct z72_buffer *b, z72_u32 s, z72_u32 a, z72_u32 r) { (void)b;(void)s;(void)a;(void)r; return 0; }
void z72_buffer_release(struct z72_buffer *b) { (void)b; }
z72_u32 extension_settings_load_record(struct extension_settings_file *s, z72_u32 *w, z72_u32 cap, extension_record_valid v) {
    (void)s;(void)w;(void)cap;(void)v; return 0;
}
int extension_settings_save_record(const struct extension_settings_file *s, const z72_u32 *w, z72_u32 n, extension_record_valid v) {
    (void)s;(void)w;(void)n;(void)v;
    return mock_save_record_ok;
}

Z72_TEST(test_item5d_shutter_not_swallowed_when_backup_fails) {
    /* Camera is in Continuous H (RELEASE_CONTINUOUS=1) while Film Grain is enabled (full_requires_single()==1).
     * Card is write-protected/full so save_release_backup() FAILS! */
    memset(mock_props, 0, sizeof(mock_props));
    mock_props[Z72_PHOTO_RELEASE_MODE] = RELEASE_CONTINUOUS;
    mock_props[Z72_PHOTO_CONTINUOUS_MODE] = 2u; /* H+ */
    mock_props[TIMER_SHOT_COUNT] = 1u;
    mock_photo_mode = 1;
    release_hook = Z72_INLINE_READY;
    blocked_full_press = 0;
    base_paused = 0;
    lut_selected = 0;
    grain_enabled = 1;
    glow_mode = 0;
    saved_release[0] = saved_release[1] = 0;
    release_retry_after = 0;
    mock_save_record_ok = 0; /* Simulate card full / write-protected! */

    full_update_release();
    /* Property stayed CONTINUOUS because save_release_backup failed. */
    Z72_ASSERT_EQ(mock_props[Z72_PHOTO_RELEASE_MODE], RELEASE_CONTINUOUS);

    /* User presses FULL_DOWN (0x1022aa5du): MUST NOT permanently swallow shutter! */
    int swallowed = full_guard_shutter(0x1022aa5du);
    Z72_ASSERT_EQ(swallowed, 0);

    /* Now card becomes writable and retry window passes -> limit_release succeeds and switches to SINGLE! */
    mock_save_record_ok = 1;
    mock_tick_val += 2000u;
    full_update_release();
    Z72_ASSERT_EQ(mock_props[Z72_PHOTO_RELEASE_MODE], RELEASE_SINGLE);
}

Z72_TEST(test_item6a_assist0_assist1_0hz_idle_and_slow_lease_heartbeat) {
    z72_mock_rtos_reset();
    struct lut_peer *peer = (struct lut_peer *)calloc(1, sizeof(struct lut_peer));
    Z72_ASSERT(peer != 0);
    remote = peer;
    remote_wake_supported = 1;
    worker_mask = 0;
    worker_starting = 0;
    start_workers();

    /* 1. Completely IDLE (LUT off, grain off, no lease): BOTH assist(0) and assist(1) MUST wait Z72_WAKE_FOREVER (0 Hz)! */
    enabled = 0;
    lookup_wanted = 0;
    servicing = 0;
    grain_enabled = 0;
    assist_kick[0] = assist_kick[1] = 0;
    lut_slave_wake = 0;
    mock_assist_iters = 4;

    mock_delay_calls = mock_forever_waits = mock_timed_waits = 0;
    assist(0);
    Z72_ASSERT_EQ(mock_delay_calls, 0u);
    Z72_ASSERT_EQ(mock_forever_waits, 4u);

    mock_delay_calls = mock_forever_waits = mock_timed_waits = 0;
    assist(1);
    Z72_ASSERT_EQ(mock_delay_calls, 0u);
    Z72_ASSERT_EQ(mock_forever_waits, 4u);

    /* 2. Live view with LUT ENABLED and resident lease held:
     *    - assist(1) MUST STILL be 0 Hz (Z72_WAKE_FOREVER)!
     *    - assist(0) MUST use slow heartbeat timeout (>= 250ms, ~500ms), NOT 3ms polling! */
    enabled = 1;
    lookup_wanted = 1;
    servicing = 1;
    loan.lease = 1;
    direct_state = 9;
    peer->resident.held = 1;
    peer->control.bytes = FULL_BYTES;

    mock_delay_calls = mock_forever_waits = mock_timed_waits = mock_last_wait_ms = 0;
    assist(1);
    Z72_ASSERT_EQ(mock_delay_calls, 0u);
    Z72_ASSERT_EQ(mock_forever_waits, 4u);

    mock_delay_calls = mock_forever_waits = mock_timed_waits = mock_last_wait_ms = 0;
    assist(0);
    Z72_ASSERT_EQ(mock_delay_calls, 0u);
    Z72_ASSERT_GE(mock_last_wait_ms, 250u);
    Z72_ASSERT_LE(mock_last_wait_ms, 1000u);

    /* 3. Disabling LUT wakes Slave via Z72_SLAVE_WAKE_LUT when heartbeat drops 1->0! */
    lookup_wanted = 0;
    mock_slave_wake_count = 0;
    mock_last_slave_wake_cmd = 0;
    mock_assist_iters = 1;
    assist(0);
    Z72_ASSERT_GT(mock_slave_wake_count, 0u);
    Z72_ASSERT_EQ(mock_last_slave_wake_cmd, Z72_SLAVE_WAKE_LUT);

    free(peer);
    remote = 0;
}

int main(void) {
    Z72_RUN(test_item5d_shutter_not_swallowed_when_backup_fails);
    Z72_RUN(test_item6a_assist0_assist1_0hz_idle_and_slow_lease_heartbeat);
    return z72_test_summary();
}
"""
            ok, out = _run_host_c(
                harness, tmp, "test_full_master_gen",
                include_dirs=(tmp, REPO_ROOT / "extensions/plugins/live_lut", REPO_ROOT / "extensions/plugins/flexible_color"),
                flags=("-Wno-unused-variable", "-Wno-unused-parameter", "-Wno-sign-compare"),
            )
            self.assertTrue(ok, f"full_master 5d/6a test failed:\n{out}")

    def test_6b_and_7c_still_jpeg_warm_worker_wbwa_and_adapt_columns(self) -> None:
        """Items 6b & 7c: warm_worker 0Hz via Z72_SLAVE_WAKE_LUT, wbwa_begin before apply_glow, non-volatile adapt_columns."""
        sj_src = (REPO_ROOT / "extensions/plugins/live_lut/still_jpeg.c").read_text(encoding="utf-8")

        # 1. ARM disassembly check on still_jpeg.c:
        #    - z72_jpeg_reserve must reference z72_slave_wake_register_lut
        #    - warm_worker must reference z72_slave_wake_armed and tk_slp_tsk (0x1003edd0)
        #    - adapt_columns must not have a volatile clear loop (should call __aeabi_memclr4 / no volatile cast)
        res = z72_test_arm.compile_arm_object(
            "extensions/plugins/live_lut/still_jpeg.c",
            target="slave",
            defines=("Z72_ISP_SLAVE_SERVICE",),
            include_dirs=(REPO_ROOT / "extensions/plugins/live_lut",),
        )
        undefs = res.undefined_symbols()
        self.assertIn(
            "z72_slave_wake_register_lut",
            undefs,
            "still_jpeg.c:z72_jpeg_reserve() must call z72_slave_wake_register_lut(id)!",
        )
        self.assertIn(
            "z72_slave_wake_armed",
            undefs,
            "still_jpeg.c:warm_worker() must check z72_slave_wake_armed() for 0Hz tk_slp_tsk(-1)!",
        )

        # 2. Check adapt_columns does not use ((volatile unsigned *)frequency)
        m_adapt = re.search(r"static void adapt_columns\([^\n]*\)\r?\n\{.*?\r?\n\}", sj_src, re.DOTALL)
        self.assertIsNotNone(m_adapt)
        self.assertNotIn("volatile", m_adapt.group(0), "still_jpeg.c:adapt_columns still has volatile loop!")
        # Verify ARM code uses __aeabi_memclr4 or non-volatile clear
        if "adapt_columns" in res.functions:
            adapt_asm = res.function_disasm("adapt_columns")
            self.assertIn("__aeabi_memclr4", adapt_asm, f"adapt_columns should clear frequency via __aeabi_memclr4!\n{adapt_asm}")

        # 3. Check wbwa_begin() is called BEFORE apply_glow() in grade_lut_surfaces() AND grade_capture()!
        m_gls = re.search(r"static int grade_lut_surfaces\([^\n]*\)\r?\n\{.*?\r?\n\}", sj_src, re.DOTALL)
        self.assertIsNotNone(m_gls)
        gls_body = m_gls.group(0)
        pos_wbwa = gls_body.find("wbwa_begin(")
        pos_glow = gls_body.find("apply_glow(")
        self.assertGreater(pos_wbwa, 0)
        self.assertGreater(pos_glow, 0)
        self.assertLess(pos_wbwa, pos_glow, "still_jpeg.c:grade_lut_surfaces() must call wbwa_begin() BEFORE apply_glow()!")

        # 4. Host simulation of warm_worker() proving 0 Hz idle (tk_slp_tsk(-1)) when !loan.lease and bounded wait when loan.lease!=0!
        m_warm = re.search(r"static void warm_worker\(void\)\r?\n\{.*?\r?\n\}", sj_src, re.DOTALL)
        m_resv = re.search(r"void z72_jpeg_reserve\(void\)\r?\n\{.*?\r?\n\}", sj_src, re.DOTALL)
        self.assertIsNotNone(m_warm)
        self.assertIsNotNone(m_resv)
        # Also include warm_wait helper if defined right above warm_worker
        m_wait = re.search(r"static void warm_wait\([^\n]*\)\r?\n\{.*?\r?\n\}", sj_src, re.DOTALL)
        warm_wait_src = m_wait.group(0) if m_wait else ""

        warm_src = m_warm.group(0).replace("for(;;)", "for(unsigned _iter = 0; _iter < mock_iters; ++_iter)")
        with tempfile.TemporaryDirectory(prefix="z72-warm-worker-") as td:
            tmp = Path(td)
            harness = f"""
#include "z72_test.h"
#include <stdint.h>

typedef uint32_t u32;
enum {{ RAW_BYTES = 3 * 256 * 256 * 256 }};
static struct {{
    struct {{ u32 enabled, workers, generation, bytes, ticket, weight; }} control;
    struct {{ u32 ticket, sent, seed, checksum; }} stream;
    struct {{ u32 ticket, received, ready; }} ack;
    struct {{ u32 held, release_cause; }} resident;
    u32 heartbeat;
}} shared;
static struct {{ u32 lease; }} loan;
static u32 direct_ready, direct_state, lease_guard, processing, raw_ticket, last_beat, heartbeat_tick;
static u32 *jpeg_table;
static unsigned mock_iters = 4;
static unsigned mock_dly_calls = 0;
static unsigned mock_slp_forever = 0;
static unsigned mock_slp_timed = 0;
static int mock_last_slp_tmo = 0;
static int mock_wake_armed = 1;

static void z72_slave_peer_invalidate(const volatile void *d, u32 b) {{ (void)d;(void)b; }}
static void z72_slave_peer_clean(const volatile void *d, u32 b) {{ (void)d;(void)b; }}
static int z72_slave_wake_armed(void) {{ return mock_wake_armed; }}
static void check_lease_owner(void) {{}}
static int raw_live(void) {{ return 0; }}
static int still_selected(void) {{ return shared.control.enabled != 0; }}
static void direct_begin(const u32 *t, u32 b, int (*k)(void)) {{ (void)t;(void)b;(void)k; }}
static u32 heartbeat_now(void) {{ return 0; }}
static void publish_lease(void) {{}}
static void raw_finish(int ok) {{ (void)ok; }}

static int mock_dly(u32 ms) {{ (void)ms; ++mock_dly_calls; return 0; }}
static int mock_slp(int tmout) {{
    mock_last_slp_tmo = tmout;
    if (tmout == -1) ++mock_slp_forever;
    else ++mock_slp_timed;
    return 0;
}}
static void *mock_dispatch(u32 a) {{
    if (a == 0x10036009u) return (void *)mock_dly;
    if (a == 0x1003edd0u) return (void *)mock_slp;
    return 0;
}}
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))mock_dispatch((u32)(a)))

{warm_wait_src}
{warm_src}

Z72_TEST(test_warm_worker_0hz_idle_and_bounded_lease_wait) {{
    /* 1. Idle (no lease, no stream, LUT off) -> 0 tk_dly_tsk calls, 4 tk_slp_tsk(-1) calls! */
    memset(&shared, 0, sizeof(shared));
    loan.lease = 0;
    mock_dly_calls = mock_slp_forever = mock_slp_timed = 0;
    mock_iters = 4;
    warm_worker();
    Z72_ASSERT_EQ(mock_dly_calls, 0u);
    Z72_ASSERT_EQ(mock_slp_forever, 4u);

    /* 2. Resident lease active (loan.lease != 0) -> bounded timeout wait (NOT -1 and NOT 25ms busy poll!) */
    loan.lease = 1;
    mock_dly_calls = mock_slp_forever = mock_slp_timed = 0;
    mock_last_slp_tmo = 0;
    mock_iters = 3;
    warm_worker();
    Z72_ASSERT_EQ(mock_slp_forever, 0u);
    Z72_ASSERT_EQ(mock_slp_timed, 3u);
    Z72_ASSERT_GE(mock_last_slp_tmo, 100);
}}

int main(void) {{
    Z72_RUN(test_warm_worker_0hz_idle_and_bounded_lease_wait);
    return z72_test_summary();
}}
"""
            ok, out = _run_host_c(harness, tmp, "test_warm_worker_0hz")
            self.assertTrue(ok, f"still_jpeg warm_worker 0Hz test failed:\n{out}")

    def test_7b_master_grain_wakes_assist_and_drops_redundant_smp_sync(self) -> None:
        """Item 7b: master_grain.c must wake assist via full_assist_wake() and remove redundant full_tile_sync()."""
        with tempfile.TemporaryDirectory(prefix="z72-mgrain-arm-") as td:
            inc = Path(td)
            (inc / "feature_registry.h").write_text(
                "#define Z72_FEATURE_COUNT 1u\n#define Z72_MODULE_COUNT 1u\n",
                encoding="ascii",
            )
            (inc / "module_ids.h").write_text(
                "enum { z72_module_date_stamp = 0, z72_module_skin_softening = 1, z72_module_photo_crop = 2 };\n",
                encoding="ascii",
            )
            res = z72_test_arm.compile_arm_object(
                "extensions/plugins/live_lut/master_grain.c",
                target="main",
                include_dirs=(inc, REPO_ROOT / "extensions/plugins/live_lut"),
            )
            # 1. full_master_grain_worker must NOT emit any cache maintenance (DCIMVAC/DCCMVAC) — Cortex-A9 SMP is SCU-coherent!
            self.assertFalse(
                res.has_instruction(z72_test_arm.ARM_DCIMVAC_RE, "full_master_grain_worker"),
                "master_grain.c:full_master_grain_worker still emits redundant SMP DCIMVAC!",
            )
            self.assertFalse(
                res.has_instruction(z72_test_arm.ARM_DCCMVAC_RE, "full_master_grain_worker"),
                "master_grain.c:full_master_grain_worker still emits redundant SMP DCCMVAC!",
            )
            # 2. master_grain must wake assist workers (via full_assist_wake) when queueing tiles!
            self.assertIn(
                "full_assist_wake",
                res.undefined_symbols(),
                "master_grain.c must call full_assist_wake() when queueing tiles to eliminate 50ms stall!",
            )

    def test_7c_flexible_style_copy_non_volatile_and_correct(self) -> None:
        """Item 7c: flexible_style_tables.h:z72_style_copy must not use volatile and must emit multi-word bursts."""
        hdr = (REPO_ROOT / "extensions/plugins/flexible_color/flexible_style_tables.h").read_text(encoding="utf-8")
        m_copy = re.search(r"static inline void z72_style_copy\([^\n]*\)\r?\n\{.*?\r?\n\}", hdr, re.DOTALL)
        self.assertIsNotNone(m_copy)
        self.assertIsNone(
            re.search(r"\bvolatile\b(?!\s*\()", m_copy.group(0)),
            "z72_style_copy still has volatile pointer casts preventing burst optimization!",
        )

        # Verify ARM code emits multi-word ldm/stm (or __aeabi_memcpy4) when copying aligned structs!
        snippet = """
#include "flexible_style_tables.h"
void test_copy_state(struct z72_style_state *dst, const struct z72_style_state *src) {
    z72_style_copy(dst, src, sizeof(*dst));
}
"""
        for target in ("main", "slave"):
            res = z72_test_arm.compile_arm_object(
                snippet,
                is_code=True,
                target=target,
                include_dirs=(REPO_ROOT / "extensions/plugins/flexible_color",),
            )
            asm = res.function_disasm("test_copy_state")
            has_burst = (
                res.has_instruction(z72_test_arm.ARM_LDMIA_RE, "test_copy_state")
                and res.has_instruction(z72_test_arm.ARM_STMIA_RE, "test_copy_state")
            ) or ("__aeabi_memcpy4" in asm)
            self.assertTrue(has_burst, f"z72_style_copy ({target}) did not emit burst ldm/stm or __aeabi_memcpy4!\n{asm}")

        # Verify exact byte correctness across aligned & unaligned sizes on host
        with tempfile.TemporaryDirectory(prefix="z72-style-copy-") as td:
            tmp = Path(td)
            harness = """
#include "z72_test.h"
#include "flexible_style_tables.h"

Z72_TEST(test_style_copy_exact) {
    unsigned char src[256], dst[256];
    for (unsigned i = 0; i < sizeof(src); ++i) src[i] = (unsigned char)(i * 37u + 13u);
    const unsigned sizes[] = { 0, 1, 3, 4, 7, 15, 16, 17, 31, 32, 33, 64, 176, 255 };
    for (unsigned s = 0; s < sizeof(sizes) / sizeof(sizes[0]); ++s) {
        unsigned n = sizes[s];
        /* Aligned */
        memset(dst, 0xCC, sizeof(dst));
        z72_style_copy(dst, src, n);
        Z72_ASSERT_MEM_EQ(dst, src, n);
        if (n < sizeof(dst)) Z72_ASSERT_EQ(dst[n], 0xCCu);
        /* Unaligned */
        if (n + 3 < sizeof(dst)) {
            memset(dst, 0xDD, sizeof(dst));
            z72_style_copy(dst + 1, src + 3, n);
            Z72_ASSERT_MEM_EQ(dst + 1, src + 3, n);
            Z72_ASSERT_EQ(dst[0], 0xDDu);
            Z72_ASSERT_EQ(dst[1 + n], 0xDDu);
        }
    }
}

int main(void) {
    Z72_RUN(test_style_copy_exact);
    return z72_test_summary();
}
"""
            ok, out = _run_host_c(
                harness, tmp, "test_style_copy_host",
                include_dirs=(REPO_ROOT / "extensions/plugins/flexible_color",),
            )
            self.assertTrue(ok, f"z72_style_copy host test failed:\n{out}")


if __name__ == "__main__":
    unittest.main()
