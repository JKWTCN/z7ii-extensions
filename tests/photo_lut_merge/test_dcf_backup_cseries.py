# SPDX-License-Identifier: MIT
"""Red->Green tests for:
- Item 5b: extensions/sdk/storage/dcf_jpeg.c NOTICE_COPYING race
- Item 5e: extensions/sdk/core/jpeg_backup.h Slave null-check
- Item 5c: c_series/release.h + series_switch.h restore_silent persistence across reboot
- Item 6d: c_series/burst.c & lens_exif/service.c 0 Hz idle waits via task_wake.h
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


class TestDcfBackupCSeriesLensExif(unittest.TestCase):
    def test_5b_dcf_jpeg_notice_copying_race(self) -> None:
        """Item 5b: dcf_store() must wait out NOTICE_COPYING after clearing notice_id=0 so notices are never dropped."""
        dcf_src = (REPO_ROOT / "extensions/sdk/storage/dcf_jpeg.c").read_text(encoding="utf-8")
        with tempfile.TemporaryDirectory(prefix="z72-dcf-jpeg-") as td:
            tmp = Path(td)
            mod = dcf_src.replace("#define CALL Z72_CARD_CALL", "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))mock_call((u32)(a)))")
            # Allow host stack/static payload pointer in dcf_jpeg_defer_image
            mod = mod.replace(
                "argument<0xb0000000u || argument>0xc0000000u-sizeof(notice_payload)",
                "argument==0",
            )
            mod = mod.replace(
                "(u32)source<0xb0000000u || (u32)source>0xc0000000u-sizeof(path)",
                "source==0",
            )
            (tmp / "dcf_jpeg_under_test.c").write_text(mod, encoding="utf-8")

            harness = r"""
#include "z72_test.h"
#include "z72.h"
#include <string.h>

static void *mock_call(z72_u32 a);
#define Z72_CARD_CALL(a,r,...) ((r (*)(__VA_ARGS__))mock_call((z72_u32)(a)))
static int mock_inject_copying_race = 0;
static unsigned mock_sleep_calls = 0;
static z72_u32 mock_notice_src[5] = { (100u << 19) | (1u << 5), 0x1111u, 0x2222u, 0x3333u, 0x4444u };
static char mock_path[32] = "A:\\DCIM\\100NCZ_7\\DSC_0001.JPG";

#include "dcf_jpeg_under_test.c"

/* Stubs for SDK calls linked by dcf_jpeg.c */
int z72_photo_capture_hooks_active(void) { return 1; }
int z72_buffer_acquire(struct z72_buffer *b, z72_u32 bytes, z72_u32 flags) {
    (void)b; (void)bytes; (void)flags; return 0;
}
void z72_buffer_release(struct z72_buffer *b) { (void)b; }

static z72_u32 fn_zero2(void *a, const void *b) { (void)a; (void)b; return 0; }
static z72_u32 fn_reserve(z72_u32 card, z72_u32 op, void *fl, void *dt, void *sp, void *res) {
    (void)card; (void)op; (void)fl; (void)dt; (void)sp;
    z72_u32 *r = (z72_u32 *)res;
    r[0] = 1; r[1] = 1; r[2] = (100u << 19) | (1u << 5); /* folder 100, number 1, card 0, JPEG */
    return FS_OK;
}
static z72_u32 fn_one1(z72_u32 a) { (void)a; return 1; }
static z72_u32 fn_obj(z72_u32 id) { return id; }
static const char *fn_path(z72_u32 obj) { (void)obj; return mock_path; }
static void fn_file_init(z72_u32 *f, const char *p) { (void)f; (void)p; }
static z72_u32 fn_file_open_missing(z72_u32 *f, z72_u32 a, z72_u32 b) { (void)f; (void)a; (void)b; return FILE_MISSING; }
static z72_u32 fn_open_ok(z72_u32 obj) { (void)obj; return FS_OK; }
static z72_u32 fn_write_ok(z72_u32 obj, const void *req, z72_u32 n, z72_u32 *act) {
    (void)obj; (void)req; *act = n; return FS_OK;
}
static z72_u32 fn_finalize_ok(z72_u32 obj, z72_u32 err, void *rec) { (void)obj; (void)err; (void)rec; return 0; }
static void fn_noop1(z72_u32 a) { (void)a; }
static z72_u32 fn_reparse(z72_u32 id) {
    (void)id;
    if (mock_inject_copying_race) {
        /* Simulate the exact concurrent race: another task enters dcf_jpeg_defer_image(),
         * transitions notice_state to NOTICE_COPYING, and is mid-copy right when dcf_store()
         * clears notice_id = 0! */
        __atomic_store_n(&notice_state, NOTICE_COPYING, __ATOMIC_RELEASE);
    }
    return 1;
}
static void fn_sleep(z72_u32 ms) {
    (void)ms;
    ++mock_sleep_calls;
    /* Simulate the concurrent notice callback finishing its 5-word copy and publishing NOTICE_READY! */
    if (__atomic_load_n(&notice_state, __ATOMIC_ACQUIRE) == NOTICE_COPYING) {
        for (unsigned i = 0; i < 5; ++i) notice_payload[i] = mock_notice_src[i];
        __atomic_store_n(&notice_state, NOTICE_READY, __ATOMIC_RELEASE);
    }
}
static z72_u32 fn_tick(void) { return 1000u; }

static void *mock_call(z72_u32 a) {
    switch (a) {
    case 0x10509b5bu: return (void *)fn_zero2;
    case 0x10507991u: return (void *)fn_reserve;
    case 0x105094e5u: return (void *)fn_one1;
    case 0x10567c09u: return (void *)fn_obj;
    case 0x10567f61u: return (void *)fn_path;
    case 0x104d3c01u: return (void *)fn_file_init;
    case 0x104d3c05u: return (void *)fn_file_open_missing;
    case 0x10567cafu: return (void *)fn_open_ok;
    case 0x10567dadu: return (void *)fn_write_ok;
    case 0x104ef467u: return (void *)fn_finalize_ok;
    case 0x10567fffu: case 0x1056788bu: case 0x105070fdu: return (void *)fn_noop1;
    case 0x1055e1a1u: return (void *)fn_reparse;
    case 0x103dc539u: return (void *)fn_sleep;
    case 0x1062e59du: return (void *)fn_tick;
    default: return (void *)fn_zero2;
    }
}

static int mock_allowed(const struct dcf_jpeg *j, int g) { (void)j; (void)g; return 1; }
static const void *mock_stage(const void *d, z72_u32 n) { (void)n; return d; }

Z72_TEST(test_notice_copying_waited_out_and_not_dropped) {
    unsigned char dummy[8] = {0};
    unsigned char ctx[32] = {0};
    struct dcf_jpeg_state st = {0};
    struct dcf_jpeg job = {
        .drive = 'A', .context = ctx, .state = &st,
        .allowed = mock_allowed, .stage = mock_stage,
    };
    struct merge_metadata meta = { .job = &job };
    struct jpeg_segment segs[6] = { {dummy, 4}, {dummy, 4}, {dummy, 4}, {dummy, 4}, {dummy, 4}, {dummy, 4} };

    mock_inject_copying_race = 1;
    mock_sleep_calls = 0;
    int ok = dcf_store(&job, &meta, segs);
    Z72_ASSERT_EQ(ok, 1);
    Z72_ASSERT_EQ(st.stage, DCF_JPEG_READY);
    /* MUST have waited out NOTICE_COPYING and captured the deferred notice! */
    Z72_ASSERT_GT(mock_sleep_calls, 0u);
    Z72_ASSERT_EQ(st.noticed, 1u);
    Z72_ASSERT_EQ(st.notice[0], (100u << 19) | (1u << 5));
    Z72_ASSERT_EQ(st.notice[1], 0x1111u);
}

Z72_TEST(test_late_defer_after_disarm_returns_zero) {
    /* After dcf_store finishes and disarms, a late arrival must NOT be swallowed (must return 0). */
    z72_u32 payload[5] = { (100u << 19) | (2u << 5), 1, 2, 3, 4 };
    int deferred = dcf_jpeg_defer_image(DCF_JPEG_EVENT, (z72_u32)(uintptr_t)payload);
    Z72_ASSERT_EQ(deferred, 0);
}

int main(void) {
    Z72_RUN(test_notice_copying_waited_out_and_not_dropped);
    Z72_RUN(test_late_defer_after_disarm_returns_zero);
    return z72_test_summary();
}
"""
            ok, out = _run_host_c(
                harness, tmp, "test_dcf_jpeg_notice_race",
                include_dirs=(tmp, REPO_ROOT / "extensions/sdk/storage", REPO_ROOT / "extensions/plugins/pixel_merge"),
                flags=("-Wno-unused-variable", "-Wno-unused-parameter"),
            )
            self.assertTrue(ok, f"dcf_jpeg NOTICE_COPYING race test failed:\n{out}")

    def test_5e_jpeg_backup_slave_null_check(self) -> None:
        """Item 5e: Slave z72_jpeg_backup_release() must null-check backup and *backup before freeing."""
        hdr = (REPO_ROOT / "extensions/sdk/core/jpeg_backup.h").read_text(encoding="utf-8")
        with tempfile.TemporaryDirectory(prefix="z72-jpeg-backup-") as td:
            tmp = Path(td)
            mod = hdr.replace("((void (*)(void *))0x10069e07u)(*backup);", "mock_slave_free(*backup);")
            mod = mod.replace("unsigned char *(*alloc)(unsigned,unsigned)=(void *)0x10069db9u;",
                              "unsigned char *(*alloc)(unsigned,unsigned)=mock_slave_alloc;")
            (tmp / "jpeg_backup_test.h").write_text(mod, encoding="utf-8")
            harness = """
#include "z72_test.h"
static unsigned free_calls = 0;
static unsigned null_free_calls = 0;
static void *last_freed = 0;
static unsigned char dummy_blk[64];
static unsigned char *mock_slave_alloc(unsigned bytes, unsigned pool) { (void)bytes; (void)pool; return dummy_blk; }
static void mock_slave_free(void *p) {
    ++free_calls;
    if (!p) ++null_free_calls;
    last_freed = p;
}
#define Z72_ISP_SLAVE_SERVICE 1
#include "jpeg_backup_test.h"

Z72_TEST(test_slave_backup_release_null_safe) {
    z72_jpeg_backup b = 0;
    z72_jpeg_backup_release(&b);
    Z72_ASSERT_EQ(null_free_calls, 0u);
    Z72_ASSERT_EQ(free_calls, 0u);

    z72_jpeg_backup_release(0);
    Z72_ASSERT_EQ(null_free_calls, 0u);
    Z72_ASSERT_EQ(free_calls, 0u);

    unsigned char *p = z72_jpeg_backup_acquire(&b, 64);
    Z72_ASSERT(p == dummy_blk);
    z72_jpeg_backup_release(&b);
    Z72_ASSERT_EQ(free_calls, 1u);
    Z72_ASSERT_PTR_EQ(last_freed, dummy_blk);
    Z72_ASSERT_PTR_EQ(b, 0);
}

int main(void) {
    Z72_RUN(test_slave_backup_release_null_safe);
    return z72_test_summary();
}
"""
            ok, out = _run_host_c(harness, tmp, "test_jpeg_backup_null", include_dirs=(tmp,))
            self.assertTrue(ok, f"jpeg_backup Slave null-check test failed:\n{out}")

    def test_5c_and_6d_c_series_silent_persist_and_0hz_idle(self) -> None:
        """Item 5c: c_series must persist restore_silent across reboot; Item 6d: worker must wait 0 Hz when idle."""
        burst_src = (REPO_ROOT / "extensions/plugins/c_series/burst.c").read_text(encoding="utf-8")
        with tempfile.TemporaryDirectory(prefix="z72-cseries-") as td:
            tmp = Path(td)
            (tmp / "feature_registry.h").write_text(
                "#define Z72_FEATURE_COUNT 1u\n#define Z72_MODULE_COUNT 1u\n",
                encoding="ascii",
            )
            (tmp / "dcim_index.h").write_text(
                """
#ifndef Z72_DCIM_INDEX_H
#define Z72_DCIM_INDEX_H
#include "z72.h"
#include "dcim_catalog.h"
enum { DCIM_PATH_BYTES = 64, DCIM_MEDIA_JPEG = 1, DCIM_MEDIA_NEF = 2 };
int dcim_file_path(z72_u32 id, char out[DCIM_PATH_BYTES]);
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
            (tmp / "card_read.h").write_text(
                """
#ifndef Z72_CARD_READ_H
#define Z72_CARD_READ_H
#include "z72.h"
#define FS_OK 0x043a0080u
#ifndef Z72_CARD_CALL
#define Z72_CARD_CALL(a,r,...) ((r (*)(__VA_ARGS__))mock_call((z72_u32)(a)))
#endif
static inline void publish(volatile void *p, z72_u32 s) { (void)p;(void)s; }
static inline void invalidate(const void *p, z72_u32 s) { (void)p;(void)s; }
static inline int valid_path(const char *p, int local) { (void)p;(void)local; return 1; }
int card_open(z72_u32 *f, const char *p);
int card_close(z72_u32 *f);
int card_read(z72_u32 *f, void *b, z72_u32 cap, z72_u32 n, z72_u32 eof);
#endif
""",
                encoding="utf-8",
            )
            (tmp / "module_ids.h").write_text(
                "enum { Z72_INDEX_open_gate = 0 };\n",
                encoding="ascii",
            )
            (tmp / "dcim_catalog.h").write_text(
                """
#ifndef Z72_DCIM_CATALOG_H
#define Z72_DCIM_CATALOG_H
#include "z72.h"
static inline z72_u32 dcim_id_card(z72_u32 id) { return id >> 29; }
static inline z72_u32 dcim_id_folder(z72_u32 id) { return (id >> 19) & 0x3ffu; }
static inline int dcim_card_id(z72_u32 id) { return id != 0; }
#endif
""",
                encoding="utf-8",
            )
            (tmp / "display_state.h").write_text(
                """
#ifndef Z72_DISPLAY_STATE_H
#define Z72_DISPLAY_STATE_H
#include "z72.h"
static volatile unsigned char mock_disp_bytes[256];
#define Z72_DISPLAY_BYTE(a) (mock_disp_bytes[(a) & 255u])
static inline int z72_live_display_state(z72_u32 mode) { (void)mode; return 0; }
#endif
""",
                encoding="utf-8",
            )
            (tmp / "af_mode.h").write_text(
                """
#ifndef Z72_AF_MODE_H
#define Z72_AF_MODE_H
#include "z72.h"
enum { Z72_AF_PHOTO = 0, Z72_AF_MOVIE = 1, Z72_AF_CONTINUOUS = 1, Z72_AF_FULL_TIME = 2 };
static inline z72_u32 z72_af_focus(z72_u32 bank) { (void)bank; return 0; }
static inline z72_u32 z72_af_area(z72_u32 bank) { (void)bank; return 0; }
static inline int z72_af_write(z72_u32 id, z72_u32 value) { (void)id;(void)value; return 1; }
#endif
""",
                encoding="utf-8",
            )
            for p in (REPO_ROOT / "extensions/plugins/c_series").glob("*.h"):
                txt = p.read_text(encoding="utf-8")
                if p.name == "release.h":
                    # Replace naked ARM thunks with stubs for host compilation.
                    txt = re.sub(
                        r"__attribute__\(\(naked\)\)\s+static [^\n]+\r?\n\{.*?\r?\n\}",
                        lambda m: m.group(0).split("{")[0].replace("__attribute__((naked))", "") + "{ return 0; }",
                        txt,
                        flags=re.DOTALL,
                    )
                    txt = txt.replace("static void native_details_hint(u32 cursor,u32 visible)\n{ return 0; }",
                                      "static void native_details_hint(u32 cursor,u32 visible) { (void)cursor; (void)visible; }")
                    txt = txt.replace("static void native_details_hint(u32 cursor,u32 visible)\r\n{ return 0; }",
                                      "static void native_details_hint(u32 cursor,u32 visible) { (void)cursor; (void)visible; }")
                    # Fix any unused params in replaced naked stubs
                    txt = txt.replace("static u32 native_columns(u32 row)\n{ return 0; }",
                                      "static u32 native_columns(u32 row) { (void)row; return 0; }")
                    txt = txt.replace("static u32 native_columns(u32 row)\r\n{ return 0; }",
                                      "static u32 native_columns(u32 row) { (void)row; return 0; }")
                    txt = txt.replace("static u32 native_dial(u32 a,u32 key,u32 c,u32 d,u32 *steps)\n{ return 0; }",
                                      "static u32 native_dial(u32 a,u32 key,u32 c,u32 d,u32 *steps) { (void)a;(void)key;(void)c;(void)d;(void)steps; return 0; }")
                    txt = txt.replace("static u32 native_dial(u32 a,u32 key,u32 c,u32 d,u32 *steps)\r\n{ return 0; }",
                                      "static u32 native_dial(u32 a,u32 key,u32 c,u32 d,u32 *steps) { (void)a;(void)key;(void)c;(void)d;(void)steps; return 0; }")
                (tmp / p.name).write_text(txt, encoding="utf-8")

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
    if (timeout_ms == Z72_WAKE_FOREVER) { extern unsigned mock_forever_waits; ++mock_forever_waits; return 1; }
    extern unsigned mock_timed_waits; ++mock_timed_waits; return 0;
}
#endif
""",
                encoding="utf-8",
            )

            mod = burst_src
            mod = mod.replace("#define WORD(a) (*(volatile u32 *)(a))", "#define WORD(a) mock_words[((z72_u32)(a) >> 2) & 1023u]")
            mod = mod.replace("#define BYTE(a) (*(const volatile unsigned char *)(a))", "#define BYTE(a) ((unsigned char)0)")
            mod = mod.replace("#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))", "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))mock_call((u32)(a)))")
            mod = mod.replace("for (;;) {\n        if (LOAD(state)==IDLE", "for (unsigned _iter = 0; _iter < mock_iters; ++_iter) {\n        if (LOAD(state)==IDLE")
            mod = mod.replace("for (;;) {\r\n        if (LOAD(state)==IDLE", "for (unsigned _iter = 0; _iter < mock_iters; ++_iter) {\n        if (LOAD(state)==IDLE")
            (tmp / "burst_under_test.c").write_text(mod, encoding="utf-8")

            harness = r"""
#include "z72_test.h"
#include "z72.h"
#include <string.h>

static volatile z72_u32 mock_words[1024];
static unsigned mock_sleep_calls = 0;
unsigned mock_forever_waits = 0;
unsigned mock_timed_waits = 0;
unsigned mock_wake_signals = 0;
static unsigned mock_iters = 4;

/* Simulated persistent NVRAM photo properties & card extension_settings */
static z72_u32 mock_nvram_silent = 0;
static z72_u32 mock_nvram_props[0x2000];
static struct { char stem[9]; z72_u32 value; int present; } mock_cfg[8];
static unsigned mock_cfg_count = 0;

static void fn_sleep(z72_u32 ms) { (void)ms; ++mock_sleep_calls; }
static void fn_now(unsigned long long *out) { *out = 1000000ull; }
static z72_u32 fn_zero(void) { return 0; }
static void *mock_call(z72_u32 a) {
    if (a == 0x103dc539u) return (void *)fn_sleep;
    if (a == 0x103a30f1u) return (void *)fn_now;
    return (void *)fn_zero;
}

/* Mock SDK headers/functions */
#define Z72_NATIVE_TASK_H
static unsigned char mock_tmpl[28];
static inline const unsigned char *z72_native_task_template(void) { return mock_tmpl; }
static inline int z72_native_task_start(const unsigned char *o, unsigned char *d, z72_u32 *c,
                                        void (*w)(void *), unsigned char core) {
    (void)o;(void)d;(void)w;(void)core; c[0] = 1; return 1;
}

#include "burst_under_test.c"

int extension_settings_select(struct extension_settings_file *f) {
    for (unsigned i = 0; i < mock_cfg_count; ++i)
        if (memcmp(mock_cfg[i].stem, f->stem, 8) == 0 && mock_cfg[i].present)
            return (int)mock_cfg[i].value;
    return -1;
}
int extension_settings_save(const struct extension_settings_file *f, z72_u32 value) {
    for (unsigned i = 0; i < mock_cfg_count; ++i)
        if (memcmp(mock_cfg[i].stem, f->stem, 8) == 0) {
            mock_cfg[i].value = value; mock_cfg[i].present = 1; return 1;
        }
    if (mock_cfg_count < 8) {
        memcpy(mock_cfg[mock_cfg_count].stem, f->stem, 8);
        mock_cfg[mock_cfg_count].value = value;
        mock_cfg[mock_cfg_count].present = 1;
        ++mock_cfg_count;
        return 1;
    }
    return 0;
}

z72_u32 z72_photo_property(z72_u32 p) {
    if (p == Z72_PHOTO_SILENT) return mock_nvram_silent;
    return p < 0x2000u ? mock_nvram_props[p] : 0;
}
int z72_photo_set_property(z72_u32 p, z72_u32 v) {
    if (p == Z72_PHOTO_SILENT) { mock_nvram_silent = v; return 1; }
    if (p < 0x2000u) mock_nvram_props[p] = v;
    return 1;
}
int z72_photo_capture_idle(void) { return 1; }
int z72_photo_powering_off(void) { return 0; }
int z72_photo_capture_owned(const struct z72_feature *f) { (void)f; return 0; }
int z72_movie_capture_owned(void) { return 0; }
int z72_photo_capture_hooks_active(void) { return 1; }
int z72_shutter_input_install(void) { return 1; }
enum z72_inline_result z72_raw_input_install(void) { return Z72_INLINE_READY; }
void z72_photo_menu_refresh_status(const struct z72_feature_setup *s) { (void)s; }
enum z72_inline_result z72_live_layout_install(z72_u32 a, void (*b)(z72_u32)) { (void)a;(void)b; return Z72_INLINE_READY; }
enum z72_inline_result z72_inline_call_install(const struct z72_inline_site *s, z72_u32 fn) { (void)s;(void)fn; return Z72_INLINE_READY; }
enum z72_inline_result z72_inline_entry_install(const struct z72_inline_site *s, z72_u32 fn) { (void)s;(void)fn; return Z72_INLINE_READY; }
enum z72_inline_result z72_inline_replace_install(const struct z72_inline_site *s, z72_u32 fn) { (void)s;(void)fn; return Z72_INLINE_READY; }
int z72_buffer_acquire_local(struct z72_buffer *b, z72_u32 s, z72_u32 a, z72_u32 r) { (void)b;(void)s;(void)a;(void)r; return 0; }
void z72_buffer_release(struct z72_buffer *b) { (void)b; }
int z72_og_burst_start(z72_u32 f) { (void)f; return 0; }
int z72_og_burst_ready(void) { return 0; }
int z72_og_burst_retire(void) { return 1; }
int z72_og_burst_source_valid(z72_u32 y, z72_u32 g) { (void)y;(void)g; return 0; }
void z72_diagnostics_u32(struct z72_diagnostic_log *l, const char *k, z72_u32 v) { (void)l;(void)k;(void)v; }
z72_u32 z72_setup_menu_open(const z72_u32 *h, const z72_u32 *c) { (void)h;(void)c; return 0; }
int z72_feature_registered(z72_u32 id) { (void)id; return 1; }
int card_open(z72_u32 *f, const char *p) { (void)f;(void)p; return 0; }
int card_read(z72_u32 *f, void *b, z72_u32 cap, z72_u32 n, z72_u32 eof) { (void)f;(void)b;(void)cap;(void)n;(void)eof; return 0; }
int card_close(z72_u32 *f) { (void)f; return 1; }

Z72_TEST(test_item5c_restore_silent_persists_across_reboot) {
    mock_nvram_silent = 0; /* Silent initially OFF */
    mock_cfg_count = 0;
    restore_silent = 0;
    enabled = 0;
    selected = 0;

    /* User selects C30 (index = FIRST_C = 4) -> Silent flips 0 -> 1. */
    Z72_ASSERT_EQ(choose_release(FIRST_C), 1);
    Z72_ASSERT_EQ(mock_nvram_silent, 1u);
    Z72_ASSERT_EQ(restore_silent, 1u);

    /* Simulate CAMERA POWER-OFF & REBOOT: RAM state is wiped, only NVRAM (mock_nvram_silent==1)
     * and card extension_settings (mock_cfg) survive! */
    restore_silent = 0;
    enabled = 0;
    selected = 0;
    state = IDLE;
    series_on = 0;

    /* Next boot: z72_c_series_switch.load_settings() then live-view idle hook! */
    load_series();
    if (z72_c_series_switch.after_live_idle) z72_c_series_switch.after_live_idle();
    else if (z72_c_series_switch.after_live) z72_c_series_switch.after_live();
    else if (z72_c_series.after_live_idle) z72_c_series.after_live_idle();

    /* Silent Photography MUST be restored back to OFF (0), NOT stranded ON (1)! */
    Z72_ASSERT_EQ(mock_nvram_silent, 0u);
}

Z72_TEST(test_item6d_c_series_worker_0hz_idle) {
    z72_mock_rtos_reset();
    state = IDLE;
    selected = 0;
    request = 0;
    mock_sleep_calls = mock_forever_waits = mock_timed_waits = mock_wake_signals = 0;
    mock_iters = 4;
    worker(0);
    Z72_ASSERT_EQ(mock_sleep_calls, 0u);
    Z72_ASSERT_EQ(mock_forever_waits, 4u);

    /* Selecting C30 must signal worker_wake immediately! */
    mock_wake_signals = 0;
    mock_nvram_silent = 1;
    Z72_ASSERT_EQ(choose_release(FIRST_C), 1);
    Z72_ASSERT_GT(mock_wake_signals, 0u);
}

int main(void) {
    Z72_RUN(test_item5c_restore_silent_persists_across_reboot);
    Z72_RUN(test_item6d_c_series_worker_0hz_idle);
    return z72_test_summary();
}
"""
            ok, out = _run_host_c(
                harness, tmp, "test_c_series_gen",
                include_dirs=(tmp, REPO_ROOT / "extensions/plugins/c_series"),
                flags=("-Wno-unused-variable", "-Wno-unused-parameter", "-Wno-sign-compare", "-Wno-int-conversion"),
            )
            self.assertTrue(ok, f"c_series test failed:\n{out}")

    def test_6d_lens_exif_service_0hz_idle(self) -> None:
        """Item 6d: lens_exif/service.c lx_worker must wait at 0 Hz via task_wake.h when queue is empty."""
        svc_src = (REPO_ROOT / "extensions/plugins/lens_exif/service.c").read_text(encoding="utf-8")
        with tempfile.TemporaryDirectory(prefix="z72-lens-exif-") as td:
            tmp = Path(td)
            (tmp / "feature_registry.h").write_text(
                "#define Z72_FEATURE_COUNT 1u\n#define Z72_MODULE_COUNT 1u\n",
                encoding="ascii",
            )
            (tmp / "dcim_index.h").write_text(
                """
#ifndef Z72_DCIM_INDEX_H
#define Z72_DCIM_INDEX_H
#include "z72.h"
#include "dcim_catalog.h"
enum { DCIM_PATH_BYTES = 64, DCIM_MEDIA_JPEG = 1, DCIM_MEDIA_NEF = 2 };
int dcim_file_path(z72_u32 id, char out[DCIM_PATH_BYTES]);
#endif
""",
                encoding="utf-8",
            )
            (tmp / "photo_capture_state.h").write_text(
                """
#ifndef Z72_PHOTO_CAPTURE_STATE_H
#define Z72_PHOTO_CAPTURE_STATE_H
#include "z72.h"
int z72_photo_powering_off(void);
int z72_photo_capture_idle(void);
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
    if (timeout_ms == Z72_WAKE_FOREVER) { extern unsigned mock_forever_waits; ++mock_forever_waits; return 1; }
    extern unsigned mock_timed_waits; ++mock_timed_waits; return 0;
}
#endif
""",
                encoding="utf-8",
            )
            mod = svc_src
            mod = mod.replace("#define LX_CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))",
                              "#define LX_CALL(a,r,...) ((r (*)(__VA_ARGS__))mock_lx_call((u32)(a)))")
            mod = mod.replace("for (;;) {\n        u32 read=lx_load(&lx_read);",
                              "for (unsigned _iter = 0; _iter < mock_iters; ++_iter) {\n        u32 read=lx_load(&lx_read);")
            mod = mod.replace("for (;;) {\r\n        u32 read=lx_load(&lx_read);",
                              "for (unsigned _iter = 0; _iter < mock_iters; ++_iter) {\n        u32 read=lx_load(&lx_read);")
            (tmp / "service_under_test.c").write_text(mod, encoding="utf-8")

            harness = r"""
#include "z72_test.h"
#include "z72.h"

static unsigned mock_sleep_calls = 0;
unsigned mock_forever_waits = 0;
unsigned mock_timed_waits = 0;
unsigned mock_wake_signals = 0;
static unsigned mock_iters = 4;

static void fn_sleep(z72_u32 ms) { (void)ms; ++mock_sleep_calls; }
static void *mock_lx_call(z72_u32 a) { (void)a; return (void *)fn_sleep; }

#define Z72_NATIVE_TASK_H
static unsigned char mock_tmpl[28];
static inline const unsigned char *z72_native_task_template(void) { return mock_tmpl; }
static inline int z72_native_task_start(const unsigned char *o, unsigned char *d, z72_u32 *c,
                                        void (*w)(void *), unsigned char core) {
    (void)o;(void)d;(void)w;(void)core; c[0] = 1; return 1;
}

#include "service_under_test.c"

const struct z72_feature_setup lens_exif_menu = {0};
int lens_exif_enabled(void) { return 1; }
void lens_exif_load(void) {}
enum lens_exif_result lens_exif_rewrite(const char *p, int (*s)(void)) { (void)p;(void)s; return LENS_EXIF_WRITTEN; }
enum lens_exif_result lens_exif_rewrite_jpeg(const char *p, int (*s)(void)) { (void)p;(void)s; return LENS_EXIF_WRITTEN; }
int z72_photo_capture_hooks_active(void) { return 1; }
int z72_photo_powering_off(void) { return 0; }
int z72_photo_capture_owned(const struct z72_feature *f) { (void)f; return 0; }
int z72_photo_capture_idle(void) { return 1; }
int dcim_file_path(z72_u32 id, char out[DCIM_PATH_BYTES]) { (void)id; strcpy(out, "A:\\DCIM\\100NCZ_7\\DSC_0001.JPG"); return DCIM_MEDIA_JPEG; }

Z72_TEST(test_lens_exif_0hz_idle_and_signal) {
    z72_mock_rtos_reset();
    Z72_ASSERT_EQ(lens_exif_start(), 1);
    lx_read = lx_write = 0;
    mock_sleep_calls = mock_forever_waits = mock_timed_waits = mock_wake_signals = 0;
    mock_iters = 4;
    lx_worker(0);
    Z72_ASSERT_EQ(mock_sleep_calls, 0u);
    Z72_ASSERT_EQ(mock_forever_waits, 4u);

    /* Enqueueing an image notice via lx_image_after() must signal lx_wake! */
    lx_notices[0].busy = 1;
    lx_notices[0].id = 0x10020u;
    mock_wake_signals = 0;
    lx_image_after(1);
    Z72_ASSERT_GT(mock_wake_signals, 0u);
    Z72_ASSERT_EQ(lx_write, 1u);
}

int main(void) {
    Z72_RUN(test_lens_exif_0hz_idle_and_signal);
    return z72_test_summary();
}
"""
            ok, out = _run_host_c(
                harness, tmp, "test_lens_exif_0hz",
                include_dirs=(tmp, REPO_ROOT / "extensions/plugins/lens_exif"),
                flags=("-Wno-unused-variable", "-Wno-unused-parameter"),
            )
            self.assertTrue(ok, f"lens_exif 0Hz idle test failed:\n{out}")


if __name__ == "__main__":
    unittest.main()
