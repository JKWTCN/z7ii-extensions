# SPDX-License-Identifier: MIT
"""Red->Green tests for Item 3 (post_slave JPEG buffer overlap), Item 6c (ps_merge_peer 0Hz Slave + wake),
and Item 6d (pixel_merge/job.c 0Hz idle across all 3 tasks)."""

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


class TestPixelMerge(unittest.TestCase):
    def test_3_post_slave_jpeg_buffer_overlap_and_sizing(self) -> None:
        """Item 3: merge_write() must reserve Core 1's trailing post_right_data() bytes during post_jpeg_strip()."""
        post_src = (REPO_ROOT / "extensions/plugins/pixel_merge/post_slave.c").read_text(encoding="utf-8")
        output_src = (REPO_ROOT / "extensions/plugins/pixel_merge/output.c").read_text(encoding="utf-8")

        # Prepare post_slave.c for host execution by stubbing Slave-only headers/barriers.
        with tempfile.TemporaryDirectory(prefix="z72-post-slave-") as td:
            tmp = Path(td)
            # Create stub headers in tmp (prepended to -I) for slave_peer.h, post_window.h, post_parallel.h
            (tmp / "post_window.h").write_text(
                "static inline unsigned char *merge_window_map(uint32_t a, unsigned b) { (void)a; (void)b; return 0; }\n",
                encoding="utf-8",
            )
            (tmp / "post_parallel.h").write_text(
                """
enum { POST_CORES = 2 };
static int post_helper[2];
static struct { unsigned helped; } post_job;
static inline void post_helpers_start(void) {}
static inline void post_sleep(void) {}
static inline void post_barrier(void) {}
static inline void post_parallel(void (*run)(unsigned, unsigned), unsigned count) {
    for (unsigned i = 0; i < count; ++i) run(i, i & 1u);
}
""",
                encoding="utf-8",
            )
            (tmp / "slave_peer.h").write_text(
                """
#include <stdint.h>
static inline void z72_slave_peer_clean(const volatile void *d, uint32_t b) { (void)d; (void)b; }
static inline void z72_slave_peer_invalidate(const volatile void *d, uint32_t b) { (void)d; (void)b; }
static inline void z72_slave_peer_clean_invalidate(const volatile void *d, uint32_t b) { (void)d; (void)b; }
""",
                encoding="utf-8",
            )
            (tmp / "post_slave_under_test.c").write_text(post_src, encoding="utf-8")

            # Also check output.c encoded_bytes formula matches worst reservation!
            m_enc = re.search(r"\.encoded_bytes\s*=\s*jpeg\s*\?\s*([^:}]+):\s*0", output_src)
            self.assertIsNotNone(m_enc, "Could not locate .encoded_bytes sizing in pixel_merge/output.c")
            enc_expr = m_enc.group(1).strip()

            harness = f"""
#include "z72_test.h"
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

void __aeabi_memcpy4(void *dst, const void *src, uint32_t size) {{ memcpy(dst, src, size); }}
#include "post_slave_under_test.c"

static unsigned output_c_encoded_bytes(unsigned width) {{
    return (unsigned)({enc_expr});
}}

Z72_TEST(test_merge_write_cannot_overwrite_right_half_during_strip) {{
    /* Simulate scale=1 (width=MERGE_WIDTH=8256) with a tight encoded buffer where Core 0
     * has already written near encoded_bytes - worst and tries to flush across into post_right_data(). */
    const unsigned width = MERGE_WIDTH;
    const unsigned worst = ((width >> 5) * MERGE_JPEG_RAW_MCU_MAX + 63u) & ~63u;
    const unsigned enc_bytes = output_c_encoded_bytes(width);

    /* Verify output.c sizes encoded_bytes to hold full row worst-case PLUS Core 1's raw right buffer! */
    const unsigned full_row_worst = (width >> 4) * MERGE_JPEG_MCU_MAX + MERGE_JPEG_BUFFER;
    Z72_CHECK(enc_bytes >= full_row_worst + worst);

    /* Allocate a minimal merge_post_buffer with format_bytes + encoded_bytes. */
    struct merge_post_config cfg = {{0}};
    cfg.scale = 1;
    cfg.format = MERGE_JPEG;
    cfg.band_bytes = 0;
    cfg.lookup_bytes = 0;
    cfg.ring_bytes = 0;
    cfg.format_bytes = sizeof(struct merge_jpeg) + width * MERGE_JPEG_ROWS * 3u;
    cfg.encoded_bytes = enc_bytes;
    size_t total = sizeof(struct merge_post_buffer) + cfg.format_bytes + cfg.encoded_bytes + 64u;
    struct merge_post_buffer *buf = (struct merge_post_buffer *)calloc(1, total);
    Z72_ASSERT(buf != 0);
    buf->config = cfg;

    post.buffer = buf;
    post.jpeg = (struct merge_jpeg *)merge_post_format(buf);
    post.jpeg->width = width;
    post.jpeg->rows = MERGE_JPEG_ROWS - 1;
    post.jpeg->used = 0;
    /* Initialize Huffman/quant tables so post_jpeg_strip encodes real MCUs */
    for (unsigned t = 0; t < 2; ++t) {{
        for (unsigned k = 0; k < 64; ++k) post.jpeg->reciprocal[t][k] = 65536u;
        for (unsigned s = 0; s < 256; ++s) {{
            post.jpeg->codes[t][0][s] = (struct merge_jpeg_code){{ 0, 2 }};
            post.jpeg->codes[t][1][s] = (struct merge_jpeg_code){{ 0, 2 }};
        }}
    }}
    ps_copy(&post_jpeg_right, post.jpeg, offsetof(struct merge_jpeg, buffer));

    strip.config = &buf->config;
    strip.band = (unsigned short *)calloc(width * 3u, sizeof(unsigned short));
    Z72_ASSERT(strip.band != 0);
    strip.width = width;
    strip.stride = width * 3u;
    strip.rows = 1;

    /* Fill Core 1's trailing post_right_data() region with sentinel bytes 0xA5. */
    unsigned char *right_buf = post_right_data();
    memset(right_buf, 0xA5, worst);

    /* Position post.encoded only 64 bytes below post_right_data() so Core 0's left-half flush
     * in post_jpeg_strip() MUST hit the boundary and fail cleanly instead of overwriting Core 1's buffer! */
    post.encoded = enc_bytes - worst - 64u;
    /* Fill strip.band with varied data so left half produces > 64 bytes and triggers merge_jpeg_flush! */
    for (unsigned i = 0; i < width * 3u; ++i) strip.band[i] = (unsigned short)(((i * 73u) & 0xffu) << 8);
    for (unsigned i = 0; i < width * (MERGE_JPEG_ROWS - 1) * 3u; ++i)
        post.jpeg->rgb[i] = (unsigned char)((i * 37u) & 0xffu);

    /* Pre-fill jpeg->buffer near flush threshold so the very first MCU in post_jpeg_left flushes > 64 bytes! */
    post.jpeg->used = MERGE_JPEG_BUFFER - MERGE_JPEG_MCU_MAX;
    memset(post.jpeg->buffer, 0x5A, post.jpeg->used);

    int ok = post_jpeg_strip();
    /* Must FAIL because left half tried to write past encoded_bytes - worst! */
    Z72_ASSERT_EQ(ok, 0);
    /* Crucially, Core 0 MUST NOT have written past enc_bytes - worst into post_right_data()! */
    Z72_ASSERT_LE(post.encoded, enc_bytes - worst);
    /* Verify Core 1's unused tail remained untouched 0xA5 and no 64-byte 0x5A run leaked from Core 0. */
    Z72_ASSERT_LE(post_right_bytes, worst);
    for (unsigned i = post_right_bytes; i < worst; ++i) {{
        Z72_ASSERT_EQ(right_buf[i], 0xA5u);
    }}
    unsigned char marker64[64];
    memset(marker64, 0x5A, sizeof(marker64));
    for (unsigned i = 0; i + sizeof(marker64) <= worst; ++i) {{
        Z72_ASSERT(memcmp(right_buf + i, marker64, sizeof(marker64)) != 0);
    }}

    free(strip.band);
    free(buf);
}}

int main(void) {{
    Z72_RUN(test_merge_write_cannot_overwrite_right_half_during_strip);
    return z72_test_summary();
}}
"""
            ok, out = _run_host_c(
                harness, tmp, "test_post_slave_overlap",
                include_dirs=(tmp, REPO_ROOT / "extensions/plugins/pixel_merge"),
                defines=("Z72_SUBJECT_AF_SLAVE",),
                flags=("-Wno-unused-variable", "-Wno-unused-parameter"),
            )
            self.assertTrue(ok, f"post_slave JPEG buffer overlap test failed:\n{out}")

    def test_6c_ps_merge_peer_slave_0hz_and_master_doorbell(self) -> None:
        """Item 6c: Slave mg_peer_worker must register & block in tk_slp_tsk(-1) when idle; Master must notify Z72_SLAVE_WAKE_MERGE."""
        hdr = (REPO_ROOT / "extensions/plugins/pixel_merge/core/ps_merge_peer.h").read_text(encoding="utf-8")

        with tempfile.TemporaryDirectory(prefix="z72-merge-peer-") as td:
            tmp = Path(td)
            # Extract Slave mg_peer_worker & z72_pixel_merge_peer_start for host simulation!
            m_worker = re.search(r"static void mg_peer_worker\(void\)\r?\n\{.*?\r?\n\}", hdr, re.DOTALL)
            m_start = re.search(r"const void \*z72_pixel_merge_peer_start\(void\)\r?\n\{.*?\r?\n\}", hdr, re.DOTALL)
            self.assertIsNotNone(m_worker)
            self.assertIsNotNone(m_start)

            worker_src = m_worker.group(0).replace("for (;;)", "for (unsigned _iter = 0; _iter < mock_max_iters; ++_iter)")
            worker_src = worker_src.replace("MG_PEER_CALL(", "MOCK_SLAVE_CALL(")
            start_src = m_start.group(0).replace("MG_PEER_CALL(", "MOCK_SLAVE_CALL(")

            slave_harness = f"""
#include "z72_test.h"
#include <stdint.h>

enum {{
    MG_PEER_OPEN = 1, MG_PEER_ACCUM, MG_PEER_CLOSE, MG_PEER_FAILED = -100,
    MG_PEER_LEGACY_OPEN = 4, MG_PEER_LEGACY_FIRST, MG_PEER_LEGACY_SECOND,
    MG_STREAM_OPEN, MG_STREAM_ALIGN, MG_STREAM_MERGE,
    MG_POST_OPEN, MG_POST_WORK, MG_PEER_OP_MASK = 15,
    MG_STREAM_MAX_ARENA = 1024, MERGE_POST_MAX_BYTES = 1024
}};
struct mg_peer_control {{
    _Alignas(64) volatile uint32_t command;
    volatile uint32_t argument;
    _Alignas(64) struct {{ volatile uint32_t command, buffer, ok, elapsed_us; }} reply;
}};
struct merge_legacy_buffer {{ uint32_t x; }};
struct mg_peer_buffer {{ uint32_t x; }};
struct mg_stream_buffer {{ uint32_t x; }};
struct merge_post_buffer {{ uint32_t x; }};

static struct mg_peer_control mg_peer_control;
static unsigned mock_max_iters = 5;
static unsigned mock_sleep_calls = 0;
static unsigned mock_slp_tsk_forever_calls = 0;
static int mock_registered_merge_id = 0;
static int mock_wake_armed = 1;
static unsigned char dummy_buf[64];

static void z72_slave_peer_clean(const volatile void *d, uint32_t b) {{ (void)d; (void)b; }}
static void z72_slave_peer_invalidate(const volatile void *d, uint32_t b) {{ (void)d; (void)b; }}
static void z72_slave_wake_register_merge(int id) {{ mock_registered_merge_id = id; }}
static int z72_slave_wake_armed(void) {{ return mock_wake_armed; }}

static void mg_peer_sleep(unsigned ticks) {{ (void)ticks; ++mock_sleep_calls; }}
static uint32_t mg_peer_counter(void) {{ return 4800u; }}
static uint32_t ps_udiv32(uint32_t a, uint32_t b) {{ return a / b; }}
static void *mg_peer_allocate(void **owner, uint32_t bytes) {{ (void)bytes; *owner = dummy_buf; return dummy_buf; }}
static unsigned mg_peer_work(void *b) {{ (void)b; return 1; }}
static unsigned merge_legacy_peer_work(void *b, unsigned x) {{ (void)b; (void)x; return 1; }}
static unsigned mg_stream_work(void *b, unsigned op) {{ (void)b; (void)op; return 1; }}
static unsigned merge_post_slave_work(void *b, unsigned n) {{ (void)b; (void)n; return 1; }}

static int mock_cre_tsk(const void *t) {{ (void)t; return 42; }}
static int mock_sta_tsk(int id, uint32_t a) {{ (void)id; (void)a; return 0; }}
static int mock_slp_tsk(int tmout) {{
    if (tmout == -1) ++mock_slp_tsk_forever_calls;
    return 0;
}}
static void mock_free(void *p) {{ (void)p; }}

static void *mock_slave_dispatch(uint32_t addr) {{
    if (addr == 0x1003bc3cu) return (void *)mock_cre_tsk;
    if (addr == 0x1003c2f0u) return (void *)mock_sta_tsk;
    if (addr == 0x1003edd0u) return (void *)mock_slp_tsk;
    if (addr == 0x10069e07u) return (void *)mock_free;
    return 0;
}}
#define MOCK_SLAVE_CALL(addr, ret, ...) ((ret (*)(__VA_ARGS__))mock_slave_dispatch(addr))

{worker_src}
{start_src}

Z72_TEST(test_slave_merge_worker_registers_and_sleeps_0hz_when_idle) {{
    mock_registered_merge_id = 0;
    const void *ctrl = z72_pixel_merge_peer_start();
    Z72_ASSERT(ctrl == &mg_peer_control);
    Z72_ASSERT_EQ(mock_registered_merge_id, 42);

    mock_sleep_calls = 0;
    mock_slp_tsk_forever_calls = 0;
    mock_max_iters = 5;
    mg_peer_control.command = 0;
    mg_peer_control.reply.command = 0;
    mg_peer_worker();

    /* Idle with !buffer and wake armed -> 0 polling sleeps, 5 blocking tk_slp_tsk(-1) calls! */
    Z72_ASSERT_EQ(mock_sleep_calls, 0u);
    Z72_ASSERT_EQ(mock_slp_tsk_forever_calls, 5u);
}}

int main(void) {{
    Z72_RUN(test_slave_merge_worker_registers_and_sleeps_0hz_when_idle);
    return z72_test_summary();
}}
"""
            ok, out = _run_host_c(slave_harness, tmp, "test_merge_peer_slave")
            self.assertTrue(ok, f"ps_merge_peer Slave 0Hz test failed:\n{out}")

            # Master side: verify mg_peer_send calls z72_slave_peer_notify_command(Z72_SLAVE_WAKE_MERGE)
            m_find = re.search(r"static struct mg_peer_control \*mg_peer_find\(void\)\r?\n\{.*?\r?\n\}", hdr, re.DOTALL)
            m_send = re.search(r"static void mg_peer_send\(struct mg_peer_control \*peer,\s*unsigned op\)\r?\n\{.*?\r?\n\}", hdr, re.DOTALL)
            self.assertIsNotNone(m_find)
            self.assertIsNotNone(m_send)

            # Check whether mg_peer_wake_supported / mg_peer_wake_pending are declared in hdr
            extra_decls = ""
            for sym in ("mg_peer_wake_supported", "mg_peer_wake_pending"):
                if re.search(rf"\b{sym}\b", hdr):
                    extra_decls += f"static int {sym};\n"

            master_harness = f"""
#include "z72_test.h"
#include <stdint.h>

enum {{
    Z72_SLAVE_RAM = 0xc0000000u, Z72_SLAVE_RAM_BYTES = 0x10000000u,
    Z72_SLAVE_ALIAS = 0x40000000u, Z72_SLAVE_MAX_IMAGE = 12u << 20,
    ISP_PEER_DIRECTORY_MAGIC = 0x49535044u,
    Z72_SLAVE_WAKE_COMMAND = 0x5a373257u,
    Z72_SLAVE_WAKE_LUT = 0x5a373258u,
    Z72_SLAVE_WAKE_MERGE = 0x5a373259u,
    Z72_PIXEL_MERGE_PEER_PROTOCOL = 0x4d473237u,
    Z72_HOST_R5 = 5,
    MG_PEER_OPEN = 1, MG_PEER_OP_MASK = 15
}};
struct z72_slave_peer_header {{ uint32_t protocol, version, bytes; const void *mailbox; }};
struct z72_isp_peer_directory {{
    struct z72_slave_peer_header subject_af;
    uint32_t marker;
    struct z72_slave_peer_header isp, jpeg;
    uint32_t exception_magic;
    const void *exception;
    uint32_t wake_command;
}};
struct z72_pixel_merge_peer_extension {{
    uint32_t protocol, check;
    const void *control;
}};
struct mg_peer_control {{
    _Alignas(64) volatile uint32_t command;
    volatile uint32_t argument;
    _Alignas(64) struct {{ volatile uint32_t command, buffer, ok, elapsed_us; }} reply;
}};

static struct {{
    struct z72_isp_peer_directory dir;
    struct z72_pixel_merge_peer_extension ext;
    struct mg_peer_control ctrl;
}} mock_slave_mem;

static uint32_t mg_peer_command = 0;
static uint32_t last_notify_cmd = 0;
static unsigned notify_calls = 0;
{extra_decls}

static int z72_host_detect(void) {{ return Z72_HOST_R5; }}
static const volatile struct z72_slave_peer_header *z72_slave_peer_image(void) {{
    return (const volatile struct z72_slave_peer_header *)&mock_slave_mem.dir;
}}
static void *z72_slave_peer_alias(uint32_t local, uint32_t bytes) {{
    (void)bytes;
    return (void *)(uintptr_t)local;
}}
static void z72_slave_peer_clean(const volatile void *d, uint32_t b) {{ (void)d; (void)b; }}
static void z72_slave_peer_invalidate(const volatile void *d, uint32_t b) {{ (void)d; (void)b; }}
static int z72_slave_peer_notify_command(uint32_t cmd) {{
    last_notify_cmd = cmd;
    ++notify_calls;
    return 1;
}}

{m_send.group(0)}
{m_find.group(0).replace("if (!directory || (uint32_t)directory - Z72_SLAVE_ALIAS >", "if (!directory || 0 >")}

Z72_TEST(test_master_merge_peer_sends_wake_merge_doorbell) {{
    memset(&mock_slave_mem, 0, sizeof(mock_slave_mem));
    mock_slave_mem.dir.marker = ISP_PEER_DIRECTORY_MAGIC;
    mock_slave_mem.dir.wake_command = Z72_SLAVE_WAKE_COMMAND;
    mock_slave_mem.ext.protocol = Z72_PIXEL_MERGE_PEER_PROTOCOL;
    mock_slave_mem.ext.check = ~Z72_PIXEL_MERGE_PEER_PROTOCOL;
    mock_slave_mem.ext.control = &mock_slave_mem.ctrl;

    struct mg_peer_control *peer = mg_peer_find();
    Z72_ASSERT(peer == &mock_slave_mem.ctrl);

    notify_calls = 0;
    last_notify_cmd = 0;
    mg_peer_send(peer, MG_PEER_OPEN);
    Z72_ASSERT_EQ(notify_calls, 1u);
    Z72_ASSERT_EQ(last_notify_cmd, Z72_SLAVE_WAKE_MERGE);
}}

int main(void) {{
    Z72_RUN(test_master_merge_peer_sends_wake_merge_doorbell);
    return z72_test_summary();
}}
"""
            ok, out = _run_host_c(master_harness, tmp, "test_merge_peer_master")
            self.assertTrue(ok, f"ps_merge_peer Master doorbell test failed:\n{out}")

    def test_6d_pixel_merge_job_0hz_idle_all_three_tasks(self) -> None:
        """Item 6d: pixel_merge/job.c merge_worker, menu_watcher, and merge_helper must wait at 0 Hz when idle."""
        job_src = (REPO_ROOT / "extensions/plugins/pixel_merge/job.c").read_text(encoding="utf-8")
        with tempfile.TemporaryDirectory(prefix="z72-merge-job-") as td:
            tmp = Path(td)
            (tmp / "feature_registry.h").write_text(
                "#define Z72_FEATURE_COUNT 1u\n#define Z72_MODULE_COUNT 1u\n",
                encoding="ascii",
            )
            (tmp / "photo_capture_state.h").write_text(
                """
#ifndef Z72_PHOTO_CAPTURE_STATE_H
#define Z72_PHOTO_CAPTURE_STATE_H
#include "z72.h"
static inline int z72_photo_powering_off(void) { return 0; }
static inline int z72_photo_capture_idle(void) { return 1; }
#endif
""",
                encoding="utf-8",
            )
            # Redirect task_wake.h calls & merge_sleep to RTOS mock, and bound the 3 worker loops.
            mod = job_src
            mod = mod.replace("for (;;) {", "for (unsigned _i = 0; _i < mock_iters; ++_i) {")
            # Redirect hardcoded RTOS calls in task_wake.h if included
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
    if (w && (int)w->event > 0) z72_mock_event_set(w->event, 1u);
}
static inline int z72_task_wake_wait(struct z72_task_wake *w, z72_u32 timeout_ms) {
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
            # Override pixel_merge.h merge_sleep to track legacy polling sleeps
            pm_hdr = (REPO_ROOT / "extensions/plugins/pixel_merge/pixel_merge.h").read_text(encoding="utf-8")
            pm_hdr = pm_hdr.replace(
                "static inline void merge_sleep(z72_u32 interval) { CALL(0x103dc539u,void,z72_u32)(interval); }",
                "static inline void merge_sleep(z72_u32 interval) { extern void mock_merge_sleep(z72_u32); mock_merge_sleep(interval); }",
            )
            pm_hdr = pm_hdr.replace(
                "static inline z72_u32 merge_tick(void) { return CALL(0x1062e59du,z72_u32,void)(); }",
                "static inline z72_u32 merge_tick(void) { return 1000u; }",
            )
            (tmp / "pixel_merge.h").write_text(pm_hdr, encoding="utf-8")
            (tmp / "job_under_test.c").write_text(mod, encoding="utf-8")

            # Check whether merge_menu_wake returns int or void in pixel_merge.h
            menu_wake_ret_int = bool(re.search(r"int\s+merge_menu_wake\s*\(", pm_hdr))

            harness = f"""
#include "z72_test.h"
#include "z72.h"

unsigned mock_forever_waits = 0;
unsigned mock_timed_waits = 0;
static unsigned mock_sleep_calls = 0;
static unsigned mock_iters = 4;
static int mock_menu_pending = 0;

void mock_merge_sleep(z72_u32 ms) {{ (void)ms; ++mock_sleep_calls; }}
void __aeabi_memcpy4(void *d, const void *s, z72_u32 n) {{ memcpy(d, s, n); }}

#define Z72_NATIVE_TASK_H
static unsigned char mock_tmpl[28];
static inline const unsigned char *z72_native_task_template(void) {{ return mock_tmpl; }}
static inline int z72_native_task_start(const unsigned char *o, unsigned char *d, z72_u32 *c,
                                        void (*w)(void *), unsigned char core) {{
    (void)o; (void)d; (void)w; (void)core;
    c[0] = 1;
    return 1;
}}

#include "job_under_test.c"
#include "menu_input.h"

/* Stubs for linked pixel_merge / SDK symbols */
int pixel_running(void) {{ return 0; }}
int z72_shutter_input_active(void) {{ return 1; }}
int dcf_jpeg_defer_image(z72_u32 e, z72_u32 a) {{ (void)e; (void)a; return 0; }}
void merge_gallery_scan(struct merge_gallery *g, int (*s)(void)) {{ (void)g; (void)s; }}
unsigned merge_write_image(const z72_u32 *ids, unsigned c, int (*s)(void), unsigned *ca,
                           unsigned *u, unsigned f, void (*p)(unsigned), ps_assist *a) {{
    (void)ids; (void)c; (void)s; (void)ca; (void)u; (void)f; (void)p; (void)a; return 0;
}}
void merge_proxy_save(int (*s)(void), void (*p)(unsigned), void (*par)(void (*)(void *, unsigned), void *)) {{
    (void)s; (void)p; (void)par;
}}
int merge_import_ready(void) {{ return 1; }}
int merge_link_import_blocked(void) {{ return 0; }}
int merge_link_busy(void) {{ return 0; }}
struct merge_import_total merge_import_all(int (*s)(void), void (*p)(unsigned, unsigned, unsigned),
                                           void (*par)(void (*)(void *, unsigned), void *)) {{
    (void)s; (void)p; (void)par;
    return (struct merge_import_total){{0, 1, 0, 0}};
}}
int merge_menu_prepare(void) {{ return 1; }}
int merge_menu_current(void) {{ return 0; }}
int merge_menu_holds_shutter(void) {{ return 0; }}
{"int" if menu_wake_ret_int else "void"} merge_menu_wake(void) {{ {"return mock_menu_pending;" if menu_wake_ret_int else ""} }}
const struct z72_menu_input_client pixel_merge_input = {{0}};
const struct z72_menu_resources pixel_merge_resources = {{0}};

Z72_TEST(test_all_three_tasks_0hz_when_idle) {{
    z72_mock_rtos_reset();
    Z72_ASSERT_EQ(start_tasks(), 1);
    STORE(job.state, MERGE_IDLE);
    STORE(assist.state, PS_ASLEEP);
    mock_menu_pending = 0;

    /* 1. merge_worker idle -> 0 sleep calls, Z72_WAKE_FOREVER waits */
    mock_sleep_calls = mock_forever_waits = mock_timed_waits = 0;
    merge_worker(0);
    Z72_ASSERT_EQ(mock_sleep_calls, 0u);
    Z72_ASSERT_EQ(mock_forever_waits, mock_iters);

    /* 2. menu_watcher idle -> 0 sleep calls, Z72_WAKE_FOREVER waits */
    mock_sleep_calls = mock_forever_waits = mock_timed_waits = 0;
    menu_watcher(0);
    Z72_ASSERT_EQ(mock_sleep_calls, 0u);
    Z72_ASSERT_EQ(mock_forever_waits, mock_iters);

    /* 3. merge_helper asleep -> 0 sleep calls, Z72_WAKE_FOREVER waits */
    mock_sleep_calls = mock_forever_waits = mock_timed_waits = 0;
    merge_helper(0);
    Z72_ASSERT_EQ(mock_sleep_calls, 0u);
    Z72_ASSERT_EQ(mock_forever_waits, mock_iters);
}}

int main(void) {{
    Z72_RUN(test_all_three_tasks_0hz_when_idle);
    return z72_test_summary();
}}
"""
            ok, out = _run_host_c(
                harness, tmp, "test_pixel_merge_job_0hz",
                include_dirs=(tmp, REPO_ROOT / "extensions/plugins/pixel_merge", REPO_ROOT / "extensions/plugins/pixel_shift"),
                flags=("-Wno-unused-variable", "-Wno-unused-parameter"),
            )
            self.assertTrue(ok, f"pixel_merge/job.c 0Hz idle test failed:\n{out}")


if __name__ == "__main__":
    unittest.main()
