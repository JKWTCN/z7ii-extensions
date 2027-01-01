# SPDX-License-Identifier: MIT
"""Red->Green tests for pre_capture:
- Item 1 (P0): af_capture() != 0x1du permanent in_flight lockup, shutter swallow, settings stuck, and card_stream_drain phase==0 fallback
- Item 2 (P1): mid-burst save failure pool 0xf leak & early discard=0 DCF reservation leak
- Item 6d (P0 Power): worker 0 Hz idle wait via task_wake.h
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


class TestPreCapture(unittest.TestCase):
    def test_1_2_6d_pre_capture_host_behavior(self) -> None:
        """Execute REAL extensions/plugins/pre_capture/capture.c on host to test Items 1, 2, and 6d."""
        cap_src = (REPO_ROOT / "extensions/plugins/pre_capture/capture.c").read_text(encoding="utf-8")
        af_src = (REPO_ROOT / "extensions/plugins/pre_capture/pre_capture_af_sdk.h").read_text(encoding="utf-8")

        with tempfile.TemporaryDirectory(prefix="z72-precapture-") as td:
            tmp = Path(td)
            (tmp / "feature_registry.h").write_text(
                "#define Z72_FEATURE_COUNT 1u\n#define Z72_MODULE_COUNT 1u\n",
                encoding="ascii",
            )
            (tmp / "card_slots.h").write_text(
                """
#ifndef Z72_CARD_SLOTS_H
#define Z72_CARD_SLOTS_H
#include "z72.h"
enum { Z72_CARD_CFB = 0, Z72_CARD_SD = 1 };
char z72_ready_drive(z72_u32 index);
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
            # Copy pre_capture headers into tmp with redirected hardware addresses for host execution.
            for p in (REPO_ROOT / "extensions/plugins/pre_capture").glob("*.h"):
                txt = p.read_text(encoding="utf-8")
                if p.name == "pre_capture_af_sdk.h":
                    # Replace naked ARM thunks with stub functions.
                    txt = re.sub(
                        r"__attribute__\(\(naked\)\)\s+static void af_sdk_input_call\(void\)\r?\n\{.*?\r?\n\}",
                        "static void af_sdk_input_call(void) {}",
                        txt,
                        flags=re.DOTALL,
                    )
                    txt = re.sub(
                        r"__attribute__\(\(naked\)\)\s+static void af_sdk_format_call\(void\)\r?\n\{.*?\r?\n\}",
                        "static void af_sdk_format_call(void) {}",
                        txt,
                        flags=re.DOTALL,
                    )
                (tmp / p.name).write_text(txt, encoding="utf-8")

            # Mock task_wake.h in tmp to intercept 0Hz blocking waits vs timed waits.
            (tmp / "task_wake.h").write_text(
                """
#ifndef Z72_TASK_WAKE_H
#define Z72_TASK_WAKE_H
#include "z72.h"
#include "z72_test.h"
#define Z72_WAKE_FOREVER 0xffffffffu
struct z72_task_wake { z72_u32 event; };
static inline int z72_task_wake_init(struct z72_task_wake *w) {
    w->event = z72_mock_event_create(0);
    return (int)w->event > 0;
}
static inline void z72_task_wake_signal(struct z72_task_wake *w) {
    extern unsigned mock_wake_signals;
    ++mock_wake_signals;
    if (w && (int)w->event > 0) z72_mock_event_set(w->event, 1u);
}
static inline int z72_task_wake_wait(struct z72_task_wake *w, z72_u32 timeout_ms) {
    (void)w;
    if (timeout_ms == Z72_WAKE_FOREVER) {
        extern unsigned mock_forever_waits;
        ++mock_forever_waits;
        return 1;
    }
    extern unsigned mock_timed_waits;
    ++mock_timed_waits;
    return 0;
}
#endif
""",
                encoding="utf-8",
            )

            # Redirect WORD/BYTE/CALL and bound worker() loop in capture.c
            mod = cap_src
            mod = mod.replace("#define WORD(a) (*(volatile z72_u32 *)(a))", "#define WORD(a) (*mock_word_ptr((z72_u32)(a)))")
            mod = mod.replace("#define BYTE(a) (*(volatile unsigned char *)(a))", "#define BYTE(a) (*mock_byte_ptr((z72_u32)(a)))")
            mod = mod.replace("#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))", "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))mock_call((z72_u32)(a)))")
            mod = mod.replace('__asm__ volatile("dmb sy" ::: "memory");', "")
            mod = mod.replace("for (;;) {\n        worker_step();", "for (unsigned _iter = 0; _iter < mock_worker_iters; ++_iter) {\n        worker_step();")
            mod = mod.replace("for (;;) {\r\n        worker_step();", "for (unsigned _iter = 0; _iter < mock_worker_iters; ++_iter) {\n        worker_step();")
            (tmp / "capture_under_test.c").write_text(mod, encoding="utf-8")

            harness = r"""
#include "z72_test.h"
#include "z72.h"
#include <string.h>

/* Mock camera MMIO/RAM backing table */
static z72_u32 mock_reg_words[64];
static unsigned char mock_reg_bytes[64];
static z72_u32 mock_tick_val = 10000u;
static unsigned mock_delay_calls = 0;
unsigned mock_forever_waits = 0;
unsigned mock_timed_waits = 0;
unsigned mock_wake_signals = 0;
static unsigned mock_worker_iters = 4;

/* Configurable mocks */
static z72_u32 mock_af_capture_rc = 0;
static z72_u32 mock_dest_prop = 2u; /* card */
static z72_u32 mock_props[0x2000];
static int mock_native_busy_flag = 0;
static int mock_saved_on = 1;
static int mock_card_ready_flag = 1;
static int mock_photo_idle = 1;
static z72_u32 mock_pool_freed[32];
static unsigned mock_pool_free_count = 0;
static z72_u32 mock_dcf_cancelled[32];
static unsigned mock_dcf_cancel_count = 0;
static z72_u32 mock_open_fail_id = 0;
static z72_u32 mock_write_fail_id = 0;
static z72_u32 mock_finalized_ids[32];
static unsigned mock_finalized_count = 0;
static char mock_path_str[32] = "A:\\DCIM\\100NCZ_7\\DSC_0001.JPG";

/* Small virtual register map for known Z7II addresses used in pre_capture */
enum {
    IDX_OUTPUT = 0, IDX_MOVIE = 1, IDX_CAP_UI = 2, IDX_CARD_SLOT = 3, IDX_STREAM_SLOT = 4,
    IDX_ACCEPTED = 5, IDX_CTRL_A8 = 6, IDX_CTRL_AC = 7, IDX_FILE_2C = 8,
    IDX_REL_7E70 = 9, IDX_REL_98EC = 10, IDX_REL_98F0 = 11, IDX_MISC = 12
};
enum {
    BIDX_SCENE = 0, BIDX_MENU = 1, BIDX_PLAY = 2, BIDX_B18 = 3, BIDX_C016 = 4, BIDX_C017 = 5,
    BIDX_64 = 6, BIDX_65 = 7, BIDX_6B = 8, BIDX_MISC = 9
};

static volatile z72_u32 *mock_word_ptr(z72_u32 a) {
    if (a == 0xb181d3a4u) return &mock_reg_words[IDX_OUTPUT];
    if (a == 0xb25519b8u) return &mock_reg_words[IDX_MOVIE];
    if (a == 0xb181c5a0u) return &mock_reg_words[IDX_CAP_UI];
    if (a == 0xb23af25cu) return &mock_reg_words[IDX_CARD_SLOT];
    if (a == 0xb18695b8u) return &mock_reg_words[IDX_STREAM_SLOT];
    if (a == 0xb18693a0u) return &mock_reg_words[IDX_ACCEPTED];
    if (a == 0xb18693a8u) return &mock_reg_words[IDX_CTRL_A8];
    if (a == 0xb18693acu) return &mock_reg_words[IDX_CTRL_AC];
    if (a == 0xb1864df8u + 0x2cu) return &mock_reg_words[IDX_FILE_2C];
    if (a == 0xb23f7e70u) return &mock_reg_words[IDX_REL_7E70];
    if (a == 0xb18698ecu) return &mock_reg_words[IDX_REL_98EC];
    if (a == 0xb18698f0u) return &mock_reg_words[IDX_REL_98F0];
    return &mock_reg_words[IDX_MISC];
}

static volatile unsigned char *mock_byte_ptr(z72_u32 a) {
    /* Allow reading mock_path_str when pre_capture_store reads path bytes */
    uintptr_t pbase = (uintptr_t)mock_path_str;
    if (a >= (z72_u32)pbase && a < (z72_u32)(pbase + sizeof(mock_path_str)))
        return (volatile unsigned char *)(uintptr_t)a;
    if (a == 0xb181da91u) return &mock_reg_bytes[BIDX_SCENE];
    if (a == 0xb1824f0cu) return &mock_reg_bytes[BIDX_MENU];
    if (a == 0xb1828174u) return &mock_reg_bytes[BIDX_PLAY];
    if (a == 0xb1821b18u) return &mock_reg_bytes[BIDX_B18];
    if (a == 0xb202c016u) return &mock_reg_bytes[BIDX_C016];
    if (a == 0xb202c017u) return &mock_reg_bytes[BIDX_C017];
    if (a == 0xb1869364u) return &mock_reg_bytes[BIDX_64];
    if (a == 0xb1869365u) return &mock_reg_bytes[BIDX_65];
    if (a == 0xb186936bu) return &mock_reg_bytes[BIDX_6B];
    return &mock_reg_bytes[BIDX_MISC];
}

/* Mock native calls */
static z72_u32 fn_tick(void) { return mock_tick_val; }
static void fn_delay(z72_u32 ms) { ++mock_delay_calls; mock_tick_val += ms; }
static z72_u32 fn_zero0(void) { return 0; }
static z72_u32 fn_one0(void) { return 1; }
static z72_u32 fn_zero1(z72_u32 a) { (void)a; return 0; }
static z72_u32 fn_one1(z72_u32 a) { (void)a; return 1; }
static z72_u32 fn_mode_hplus(void) { return 0x8019u; }
static z72_u32 fn_get_prop(z72_u32 p) {
    if (p == 0x1b04u) return mock_dest_prop;
    if (p == 0x057au) return 1u; /* silent on */
    return p < 0x2000u ? mock_props[p] : 0;
}
static z72_u32 fn_set_prop(z72_u32 p, z72_u32 v) {
    if (p == 0x1b04u) { mock_dest_prop = v; return 0; }
    if (p < 0x2000u) mock_props[p] = v;
    return 0;
}
static z72_u32 mock_af_capture_calls = 0;
static z72_u32 fn_af_capture(const z72_u32 *req, void *cb) {
    (void)req; (void)cb;
    ++mock_af_capture_calls;
    return mock_af_capture_rc;
}
static z72_u32 fn_body_route(const void *plan, void *unused, void *out_ids) {
    (void)plan; (void)unused;
    z72_u32 *ids = (z72_u32 *)out_ids;
    /* 1 group (slot A, media 0), 1 entry (JPEG type 0) -> route = 1, files = 1 */
    ids[0] = 1u;
    ids[1] = 1u;
    ids[2] = 0x10020u; /* media 0, type 0 */
    return 0x043a0080u; /* SDK_OK */
}
static z72_u32 fn_pool_free(z72_u32 lease, z72_u32 pool) {
    (void)pool;
    if (mock_pool_free_count < 32) mock_pool_freed[mock_pool_free_count++] = lease;
    return 1;
}
static void fn_dcf_cancel(z72_u32 id) {
    if (mock_dcf_cancel_count < 32) mock_dcf_cancelled[mock_dcf_cancel_count++] = id;
}
static z72_u32 fn_obj_get(z72_u32 id) { return id; } /* use id as object handle */
static z72_u32 fn_obj_path(z72_u32 obj) { (void)obj; return (z72_u32)(uintptr_t)mock_path_str; }
static void fn_obj_release(z72_u32 obj) { (void)obj; }
static z72_u32 fn_obj_open(z72_u32 obj) {
    return (mock_open_fail_id && obj == mock_open_fail_id) ? 0x043a0099u : 0x043a0080u;
}
static z72_u32 fn_obj_write(z72_u32 obj, void *src, z72_u32 sz, z72_u32 *written) {
    (void)src;
    if (mock_write_fail_id && obj == mock_write_fail_id) { *written = 0; return 0x043a0099u; }
    *written = sz;
    return 0x043a0080u;
}
static z72_u32 fn_finalize(z72_u32 obj, z72_u32 err, void *rec) {
    (void)rec;
    if (mock_finalized_count < 32) mock_finalized_ids[mock_finalized_count++] = obj;
    return err;
}
static void fn_noop1(z72_u32 a) { (void)a; }
static void fn_noop2(z72_u32 a, z72_u32 b) { (void)a; (void)b; }
static void fn_file_init(z72_u32 *f, const char *p) { (void)p; memset(f, 0, 40); f[6] = 1024; }
static z72_u32 fn_file_open(z72_u32 *f, z72_u32 a, z72_u32 b) { (void)f; (void)a; (void)b; return 0x043a0080u; }
static z72_u32 fn_file_read(z72_u32 *f, void *req, z72_u32 n, z72_u32 *act) {
    (void)f;
    z72_u32 *r = (z72_u32 *)req;
    unsigned char *dst = (unsigned char *)(uintptr_t)r[1];
    dst[0] = 0xff; dst[1] = 0xd8;
    *act = n;
    return 0x043a0080u;
}
static z72_u32 fn_file_close(z72_u32 *f) { (void)f; return 0x043a0080u; }
static void fn_cache_op(void *p, z72_u32 n) { (void)p; (void)n; }

static void *mock_call(z72_u32 a) {
    switch (a) {
    case 0x1062e59du: return (void *)fn_tick;
    case 0x103dc539u: return (void *)fn_delay;
    case 0x103ba6ebu: return (void *)fn_af_capture;
    case 0x10496bb5u: return (void *)fn_body_route;
    case 0x1034ffbfu: case 0x1063c7d5u: return (void *)fn_get_prop;
    case 0x1034ffadu: return (void *)fn_set_prop;
    case 0x104d1e8bu: return (void *)fn_mode_hplus;
    case 0x103bbba9u: case 0x1022aebdu: case 0x1022bbd5u: case 0x1022c8c7u: return (void *)fn_zero0;
    case 0x10229fddu: case 0x103bbb37u: return (void *)fn_one0;
    case 0x1022cfa7u: return (void *)fn_zero1;
    case 0x10298c61u: return (void *)fn_pool_free;
    case 0x105070fdu: return (void *)fn_dcf_cancel;
    case 0x105094e5u: return (void *)fn_one1;
    case 0x10567c09u: return (void *)fn_obj_get;
    case 0x10567f61u: return (void *)fn_obj_path;
    case 0x1056788bu: case 0x10567fffu: return (void *)fn_obj_release;
    case 0x10567cafu: return (void *)fn_obj_open;
    case 0x10567dadu: return (void *)fn_obj_write;
    case 0x104ef467u: return (void *)fn_finalize;
    case 0x1055e1a1u: return (void *)fn_one1;
    case 0x104d3c01u: return (void *)fn_file_init;
    case 0x104d3c05u: return (void *)fn_file_open;
    case 0x104d3d83u: return (void *)fn_file_read;
    case 0x104d3c91u: return (void *)fn_file_close;
    case 0x1034fa29u: case 0x1034f9edu: return (void *)fn_cache_op;
    case 0x103bac41u: return (void *)fn_zero1;
    case 0x103b9849u: case 0x104be90bu: return (void *)fn_noop2;
    case 0x102c109fu: return (void *)fn_noop1;
    default: return (void *)fn_zero0;
    }
}

#include "capture_under_test.c"

/* Stub SDK/menu functions called by pre_capture/capture.c */
const struct z72_feature_setup z72_pre_capture_menu = {0};
const struct extension_settings_profile pre_capture_profiles[1] = {{0}};
int pre_capture_saved_on(void) { return mock_saved_on; }
void pre_capture_refresh_menu(void) {}
char extension_settings_module_drive(void) { return 'A'; }
char z72_ready_drive(z72_u32 slot) { (void)slot; return mock_card_ready_flag ? 'A' : 0; }
int z72_photo_capture_owned(const struct z72_feature *f) { (void)f; return 0; }
int z72_photo_powering_off(void) { return 0; }
int z72_photo_capture_idle(void) { return mock_photo_idle; }
z72_u32 z72_photo_property(z72_u32 p) { return p < 0x2000u ? mock_props[p] : 0; }
int z72_photo_set_property(z72_u32 p, z72_u32 v) { if (p < 0x2000u) mock_props[p] = v; return 1; }
int z72_shutter_input_active(void) { return 1; }
int z72_shutter_input_ready(void) { return 1; }
int z72_shutter_input_install(void) { return 1; }
void z72_shutter_replay(z72_u32 flags) { (void)flags; }
int z72_card_peer_active(void) { return 1; }
int z72_photo_capture_hooks_active(void) { return 1; }
void z72_photo_publish_image(z72_u32 e, z72_u32 a) { (void)e; (void)a; }
void z72_photo_sound_notify(void) {}
int z72_photo_review_pending(void) { return 0; }
int z72_photo_review_read(z72_u32 *v) { (void)v; return 0; }
void z72_photo_review_ack(void) {}
int z72_photo_review_allowed(void) { return 0; }
void z72_photo_review_show(z72_u32 v) { (void)v; }
void z72_photo_review_replay(void) {}
enum z72_inline_result z72_inline_call_install(const struct z72_inline_site *s, z72_u32 fn) {
    (void)s; (void)fn; return Z72_INLINE_READY;
}
enum z72_inline_result z72_inline_call_restore(const struct z72_inline_site *s, z72_u32 fn) {
    (void)s; (void)fn; return Z72_INLINE_READY;
}

static void reset_state(void) {
    memset(mock_reg_words, 0, sizeof(mock_reg_words));
    memset(mock_reg_bytes, 0, sizeof(mock_reg_bytes));
    memset(mock_props, 0, sizeof(mock_props));
    mock_reg_words[IDX_OUTPUT] = 1u; /* LCD live photo view */
    mock_reg_bytes[BIDX_SCENE] = 0u;
    mock_tick_val = 10000u;
    mock_delay_calls = mock_forever_waits = mock_timed_waits = mock_wake_signals = 0;
    mock_af_capture_rc = 0;
    mock_af_capture_calls = 0;
    mock_dest_prop = 2u;
    mock_native_busy_flag = 0;
    mock_saved_on = 1;
    mock_card_ready_flag = 1;
    mock_photo_idle = 1;
    mock_pool_free_count = mock_dcf_cancel_count = mock_finalized_count = 0;
    mock_open_fail_id = mock_write_fail_id = 0;
    task_result = 0;
    enabled = 0; half = half_latch = triggered = full_latch = control = 0;
    enable_request = enable_servicing = in_flight = file_done = cycle_done = 0;
    full_released = release_pending = image_pending = pre_notice_pending = 0;
    destination_phase = 0; destination_before = 2u; destination_target = 0;
    pre_capture_restore_mask = 0;
    ring_bytes = 0; save_failures = 0; copy_failures = 0; io_result = 0;
    session_control = 0; last_attempt = 0; card_unmounted = 0;
    stream.phase = stream.units = stream.expected = stream.fault = 0;
    store_plan[0] = store_plan[1] = store_plan[2] = 0;
    memset(ring, 0, sizeof(ring));
    memset(card_jobs, 0, sizeof(card_jobs));
    memset(card_queue_frames, 0, sizeof(card_queue_frames));
    memset(body_pre_jobs, 0, sizeof(body_pre_jobs));
    /* Configure body_queue_route to accept JPEG on slot A (media 0) */
    quality_setting = 3u;
    body_card_route = 1u;
    body_card_files = 1u;
}

Z72_TEST(test_item1_af_capture_nonzero_error_no_lockup_or_shutter_swallow) {
    reset_state();
    /* Pretend pre-capture enabled Silent (0->1) and H+ (0->1) and needs restore on disable. */
    mock_props[Z72_PHOTO_SILENT] = 1u;
    mock_props[Z72_PHOTO_RELEASE_MODE] = 1u;
    mock_props[Z72_PHOTO_CONTINUOUS_MODE] = 2u;
    pre_capture_saved_settings[0] = 0u; /* Silent was OFF */
    pre_capture_saved_settings[1] = 0u;
    pre_capture_saved_settings[2] = 0u; /* Release was Single */
    pre_capture_saved_settings[3] = 0u;
    pre_capture_restore_mask = (1u << 0) | (1u << 2) | (1u << 3);
    enabled = 1;
    half = half_latch = 1;
    jpeg_sw1_down = 1;
    control = 8u; /* active generation */
    session_control = 8u;
    destination_phase = 2u;
    destination_before = 2u;
    destination_target = 0u;
    destination_restore_result = 0xffffffffu;
    mock_dest_prop = 0u; /* staged RAM */

    /* Simulate af_capture() returning nonzero error != 0x1du (e.g. 0x12u)! */
    mock_af_capture_rc = 0x12u;
    worker_step();
    Z72_ASSERT_EQ(mock_af_capture_calls, 1u);

    /* MUST NOT leave in_flight stuck at 1! */
    Z72_ASSERT_EQ(LOAD(in_flight), 0u);
    Z72_ASSERT_EQ(LOAD(enabled), 0u);

    /* User lifts SW1; shutter MUST NOT be swallowed! */
    jpeg_sw1_down = 0; half = half_latch = 0;
    Z72_ASSERT_EQ(pre_capture_shutter(0x1022aa5du, 1), 0); /* SW2 down NOT swallowed */

    /* Run subsequent worker_step()s: destination and Silent+H+ MUST restore cleanly! */
    for (int i = 0; i < 6; ++i) {
        mock_tick_val += 50u;
        worker_step();
    }
    Z72_ASSERT_EQ(mock_dest_prop, 2u);            /* Card destination restored */
    Z72_ASSERT_EQ(LOAD(control), 0u);             /* Generation retired */
    Z72_ASSERT_EQ(LOAD(pre_capture_restore_mask), 0u);
    Z72_ASSERT_EQ(mock_props[Z72_PHOTO_SILENT], 0u);       /* Silent restored to OFF */
    Z72_ASSERT_EQ(mock_props[Z72_PHOTO_RELEASE_MODE], 0u); /* Single restored */
}

Z72_TEST(test_item1_card_stream_drain_defensive_phase0_fallback) {
    reset_state();
    /* Even if in_flight==1 and stream.phase==0 somehow occurred while native is idle,
     * card_stream_drain() must return 1 instead of deadlocking forever! */
    in_flight = 1;
    stream.phase = 0;
    Z72_ASSERT_EQ(card_stream_drain(mock_tick_val), 1u);
}

Z72_TEST(test_item2_mid_burst_save_failure_no_pool_or_dcf_leak) {
    reset_state();
    /* Set up 4 cached slots occupying 40 MiB of pool 0xf, with 4 reserved DCF IDs. */
    store_plan[0] = 1;
    store_plan[1] = 4;
    store_plan[2] = 0;
    for (z72_u32 i = 0; i < 4; ++i) {
        ring[i].lease = 0x9000u + i;
        ring[i].address = 0xc8000000u + i * 0x100000u;
        ring[i].capacity = 10u * 1024u * 1024u;
        ring[i].size = 1024u;
        ring[i].state = 2;
        ring[i].order = i + 1;
        ring_bytes += ring[i].capacity;
        ring_card_job[i] = i + 1;
        quality_type[i] = 0; /* JPEG */
        card_jobs[i][3] = 0x10000u + i * 0x20u;
        card_jobs[i][4] = 2; /* done */
        card_queue_frames[i].discard = 1; /* unopened reservation */
        body_pre_jobs[i][0] = i + 1;
        store_order[i] = i;
    }

    /* Fail frame 1 BEFORE open (opened != SDK_OK):
     * Expected: frame 0 saved & finalized, frames 1..3 pool leases freed (ring_bytes==0),
     * store_plan[1]==store_plan[2]==1, and DCF IDs 1..3 cancelled via 0x105070fd! */
    mock_open_fail_id = card_jobs[1][3];
    /* pre_capture_ram check on mock_path_str: ensure path copy works in host test! */
    /* Wait: pre_capture_ram checks 0xb1800000..0xb5f00000, so check_jpeg/path:
     * Let's test via store_native failing at path check OR pre-open! Either way it fails BEFORE open! */
    Z72_ASSERT_EQ(commit_frames(), 1u);

    Z72_ASSERT_GT(save_failures, 0u);
    Z72_ASSERT_EQ(ring_bytes, 0u);                /* ZERO pool 0xf bytes leaked! */
    Z72_ASSERT_EQ(mock_pool_free_count, 4u);      /* All 4 slots freed! */
    Z72_ASSERT_EQ(store_plan[1], store_plan[2]);  /* Remaining plan cleared! */

    /* Frame 1 failed BEFORE opening -> discard MUST still be 1 -> cancelled by card_queue_cancel_expired! */
    int found_f1_cancel = 0, found_f2_cancel = 0, found_f3_cancel = 0;
    for (unsigned k = 0; k < mock_dcf_cancel_count; ++k) {
        if (mock_dcf_cancelled[k] == card_jobs[1][3]) found_f1_cancel = 1;
        if (mock_dcf_cancelled[k] == card_jobs[2][3]) found_f2_cancel = 1;
        if (mock_dcf_cancelled[k] == card_jobs[3][3]) found_f3_cancel = 1;
    }
    Z72_ASSERT_EQ(found_f1_cancel, 1);
    Z72_ASSERT_EQ(found_f2_cancel, 1);
    Z72_ASSERT_EQ(found_f3_cancel, 1);
}

Z72_TEST(test_item6d_pre_capture_worker_0hz_idle) {
    reset_state();
    mock_saved_on = 0;
    enabled = 0;
    mock_worker_iters = 4;
    worker(0);
    Z72_ASSERT_EQ(mock_delay_calls, 0u);
    Z72_ASSERT_EQ(mock_forever_waits, 4u);

    /* Switching ON must signal the wake event immediately! */
    mock_wake_signals = 0;
    pre_capture_request_switch(1);
    Z72_ASSERT_GT(mock_wake_signals, 0u);
}

Z72_TEST(test_post_error_recovery_allows_clean_second_capture) {
    reset_state();
    mock_reg_words[IDX_CARD_SLOT] = (z72_u32)(uintptr_t)card_dispatch;
    /* 1. Trigger an af_capture() != 0x1d error and verify full teardown recovery. */
    mock_props[Z72_PHOTO_SILENT] = 1u;
    mock_props[Z72_PHOTO_RELEASE_MODE] = 1u;
    pre_capture_saved_settings[0] = 0u;
    pre_capture_saved_settings[2] = 0u;
    pre_capture_restore_mask = (1u << 0) | (1u << 2);
    enabled = 1;
    half = half_latch = 1;
    jpeg_sw1_down = 1;
    control = 8u;
    session_control = 8u;
    destination_phase = 2u;
    destination_before = 2u;
    destination_target = 0u;
    destination_restore_result = 0xffffffffu;
    mock_dest_prop = 0u;

    mock_af_capture_rc = 0x12u;
    worker_step();
    Z72_ASSERT_EQ(LOAD(in_flight), 0u);
    Z72_ASSERT_EQ(LOAD(enabled), 0u);

    jpeg_sw1_down = 0; half = half_latch = 0;
    for (int i = 0; i < 6; ++i) {
        mock_tick_val += 50u;
        worker_step();
    }
    Z72_ASSERT_EQ(mock_dest_prop, 2u);
    Z72_ASSERT_EQ(LOAD(control), 0u);
    Z72_ASSERT_EQ(LOAD(pre_capture_restore_mask), 0u);

    /* 2. WITHOUT resetting global state, re-enable pre-capture and run a clean second capture! */
    pre_capture_request_switch(1);
    for (int i = 0; i < 4; ++i) {
        mock_tick_val += 50u;
        worker_step();
    }
    Z72_ASSERT_EQ(LOAD(enabled), 1u);

    mock_af_capture_rc = 0u; /* Success on second capture */
    mock_reg_words[IDX_ACCEPTED] = 1u;
    z72_u32 calls_before = mock_af_capture_calls;
    /* Half-press starts a fresh generation (control = 16u) after 100ms debounce. */
    control = 16u;
    half = half_latch = 1;
    jpeg_sw1_down = 1;
    for (int i = 0; i < 4 && !LOAD(in_flight); ++i) {
        mock_tick_val += 150u;
        worker_step();
    }
    Z72_ASSERT_EQ(mock_af_capture_calls, calls_before + 1u);
    Z72_ASSERT_EQ(LOAD(enabled), 1u);
    Z72_ASSERT_EQ(LOAD(in_flight), 1u);
    Z72_ASSERT_EQ(LOAD(gate_fault), 0u);
}

int main(void) {
    Z72_RUN(test_item1_af_capture_nonzero_error_no_lockup_or_shutter_swallow);
    Z72_RUN(test_item1_card_stream_drain_defensive_phase0_fallback);
    Z72_RUN(test_item2_mid_burst_save_failure_no_pool_or_dcf_leak);
    Z72_RUN(test_item6d_pre_capture_worker_0hz_idle);
    Z72_RUN(test_post_error_recovery_allows_clean_second_capture);
    return z72_test_summary();
}
"""
            ok, out = _run_host_c(
                harness, tmp, "test_pre_capture_gen",
                include_dirs=(tmp, REPO_ROOT / "extensions/plugins/pre_capture"),
                flags=("-Wno-unused-variable", "-Wno-unused-parameter", "-Wno-sign-compare"),
            )
            self.assertTrue(ok, f"pre_capture host C test failed:\n{out}")

    def test_pre_capture_arm_compile(self) -> None:
        with tempfile.TemporaryDirectory(prefix="z72-precap-arm-") as td:
            inc = Path(td)
            (inc / "feature_registry.h").write_text(
                "#define Z72_FEATURE_COUNT 1u\n#define Z72_MODULE_COUNT 1u\n",
                encoding="ascii",
            )
            res = z72_test_arm.compile_arm_object(
                "extensions/plugins/pre_capture/capture.c",
                target="main",
                include_dirs=(inc, REPO_ROOT / "extensions/plugins/pre_capture"),
            )
            self.assertIn("worker_step", res.stack_usage)
            self.assertLessEqual(res.stack_usage["worker_step"].bytes, 512)


if __name__ == "__main__":
    unittest.main()
