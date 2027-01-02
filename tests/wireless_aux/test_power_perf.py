# SPDX-License-Identifier: MIT
"""Executable host-C and ARM verification tests for wireless-aux power & perf items 6-9.

Covers:
  6. [P0 Power] browser_gallery: bounded holds_wifi() (GALLERY_SERVE or <=3min since
     last_activity_tick), 0 Hz task_wake.h in gallery_worker when GALLERY_OFF or Wi-Fi OFF,
     10ms polling only while serving HTTP, and idle cooldown release of 4 MiB gallery_send.
  7. [P0 Power + RAM] ftp_upload: lazy ftp_worker (no boot spawn just for default FTP_LARGE),
     0 Hz task_wake.h idle loop, lazy 4 MiB allocation on transfer start + idle cooldown release,
     bounded holds_wifi(), and exponential backoff + retry cap in ftp_try_auto().
  8. [P1 Power] ARM926 wireless_aux.c, browser_gallery/auxiliary.c, ftp_upload/auxiliary.c:
     no spurious start when mode==0, gate gallery_aux_start() on epoch&1 and ftp on active work,
     long backoff when Wi-Fi stops (!z72_aux_network_mode()).
  9. [P1 Power + P2 Perf] android_mta: send_slave.c burst window returning 0 when idle,
     send_peer.c calling z72_slave_peer_notify() on record submit, send_main.c:control() 0 Hz
     task_wake.h wait, and send_record.c Slave AES key schedule + GHASH H-table caching within
     a TLS session (cleared only on session change/close).
"""

from __future__ import annotations

from pathlib import Path
import re
import sys
import tarfile
import tempfile
import unittest

TESTS_DIR = Path(__file__).resolve().parents[1]
REPO_ROOT = TESTS_DIR.parent
if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))

import run_tests  # noqa: E402
import z72_host_harness  # noqa: E402
import z72_test_arm  # noqa: E402

MTA_DIR = REPO_ROOT / "extensions" / "plugins" / "android_mta"
GALLERY_DIR = REPO_ROOT / "extensions" / "plugins" / "browser_gallery"
FTP_DIR = REPO_ROOT / "extensions" / "plugins" / "ftp_upload"
NET_DIR = REPO_ROOT / "extensions" / "sdk" / "network"
CORE_DIR = REPO_ROOT / "extensions" / "sdk" / "core"


def _extract_bearssl(dest: Path) -> Path:
    with tarfile.open(MTA_DIR / "third_party" / "bearssl-0.6-source.tar.gz") as archive:
        archive.extractall(dest, filter="data")
    return dest / "bearssl-0.6"


def _run_c_harness(
    work: Path,
    name: str,
    c_code: str,
    *,
    includes: list[Path] | None = None,
    defines: list[str] | None = None,
    flags: list[str] | None = None,
) -> tuple[bool, str]:
    toolchain = run_tests.detect_host_toolchain(default_arch="i686")
    src = work / f"test_{name}.c"
    header_lines: list[str] = []
    if includes:
        for inc in includes:
            header_lines.append(f"/* z72-test: include={inc.as_posix()} */")
    if defines:
        for d in defines:
            header_lines.append(f"/* z72-test: define={d} */")
    if flags:
        header_lines.append(f"/* z72-test: flags={' '.join(flags)} */")
    src.write_text("\n".join(header_lines) + "\n" + c_code, encoding="utf-8")
    shim_cache = (
        run_tests.WindowsUcrtShimCache(toolchain, work)
        if toolchain.kind == "llvm-ucrt"
        else None
    )
    ok, _dt, out = run_tests.run_c_test(
        src, toolchain, shim_cache, work, timeout=30, arch_override="i686"
    )
    return ok, out


class TestPowerPerf(unittest.TestCase):
    # -----------------------------------------------------------------------
    # Item 6: browser_gallery (holds_wifi, 0Hz gallery_worker, 4MiB cooldown)
    # -----------------------------------------------------------------------
    def test_06a_gallery_holds_wifi_and_activity_tick(self) -> None:
        proto_text = (GALLERY_DIR / "protocol.h").read_text(encoding="utf-8")
        has_last_activity = "last_activity_tick" in proto_text
        self.assertTrue(
            has_last_activity,
            "Item 6 RED: struct gallery_state in browser_gallery/protocol.h lacks last_activity_tick",
        )

        with tempfile.TemporaryDirectory(prefix="z72-gal-hold-") as tmp:
            work = Path(tmp)
            z72_host_harness.write_wrapped_source(
                "extensions/plugins/browser_gallery/service.c",
                work / "gallery_service_ut.c",
                transforms=[
                    ("Z72_CARD_CALL(0x103dc539u,void,z72_u32)", "mock_sleep_ms"),
                    ("Z72_CARD_CALL(0x1062e59du,z72_u32,void)", "mock_main_now"),
                    ("((void (*)(z72_u32 *))0x10361083u)", "mock_ev_create"),
                    ("((void (*)(z72_u32 *,z72_u32))0x103610cdu)", "mock_ev_set"),
                    ("((void (*)(z72_u32 *,z72_u32))0x103610d3u)", "mock_ev_clr"),
                    ("((void (*)(z72_u32 *,z72_u32,z72_u32 *))0x103610dbu)", "mock_ev_wait"),
                    ("((int (*)(z72_u32 *,z72_u32,z72_u32 *,z72_u32))0x10361117u)", "mock_ev_twait"),
                ],
            )
            (work / "wireless_offsets.h").write_text(
                "#define Z72_AUX_GALLERY_CONTROL 0u\n"
                "#define Z72_AUX_GALLERY_REQUEST 1u\n"
                "#define Z72_AUX_GALLERY_RESPONSE 2u\n"
                "#define Z72_AUX_GALLERY_STATE 3u\n"
                "#define Z72_AUX_GALLERY_DATA 4u\n"
                "#define Z72_AUX_GALLERY_UPLOAD 5u\n",
                encoding="utf-8",
            )
            (work / "mock_card_read.h").write_text(
                "#ifndef Z72_CARD_READ_H\n#define Z72_CARD_READ_H\n#include \"z72.h\"\n"
                "static void *mock_card_call(z72_u32 a);\n"
                "#define Z72_CARD_CALL(a,r,...) ((r (*)(__VA_ARGS__))mock_card_call(a))\n"
                "static inline void publish(volatile void *p, z72_u32 n) { (void)p; (void)n; }\n"
                "static inline void invalidate(const volatile void *p, z72_u32 n) { (void)p; (void)n; }\n"
                "static inline int card_open(z72_u32 *f, const char *p) {\n"
                "    (void)p; f[6] = 5u * 1024u * 1024u; f[7] = 0u; return 1;\n"
                "}\n"
                "static inline int card_close(z72_u32 *f) { (void)f; return 1; }\n"
                "static inline int card_read(z72_u32 *f, void *b, z72_u32 c, z72_u32 n, z72_u32 e) {\n"
                "    (void)f;(void)b;(void)c;(void)n;(void)e; return 1;\n"
                "}\n"
                "static inline int valid_path(const char *p, int f) { (void)p;(void)f; return 1; }\n#endif\n",
                encoding="utf-8",
            )
            z72_host_harness.write_wrapped_source(
                "extensions/sdk/network/tcp_send_storage.h",
                work / "tcp_send_storage.h",
                transforms=[('#include "card_read.h"', '#include "mock_card_read.h"')],
            )
            # Wrap task_wake.h so hardcoded addresses dispatch to mocks
            z72_host_harness.write_wrapped_source(
                "extensions/sdk/core/task_wake.h",
                work / "task_wake.h",
                transforms=[
                    ("((void (*)(z72_u32 *))0x10361083u)", "mock_ev_create"),
                    ("((void (*)(z72_u32 *,z72_u32))0x103610cdu)", "mock_ev_set"),
                    ("((void (*)(z72_u32 *,z72_u32))0x103610d3u)", "mock_ev_clr"),
                    ("((void (*)(z72_u32 *,z72_u32,z72_u32 *))0x103610dbu)", "mock_ev_wait"),
                    ("((int (*)(z72_u32 *,z72_u32,z72_u32 *,z72_u32))0x10361117u)", "mock_ev_twait"),
                    ("((void (*)(z72_u32))0x103dc539u)", "mock_sleep_ms"),
                ],
            )
            # Wrap auxiliary.c (strip #embed while preserving line count)
            z72_host_harness.write_wrapped_source(
                "extensions/plugins/browser_gallery/auxiliary.c",
                work / "gallery_aux_ut.c",
                transforms=[
                    (
                        "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))",
                        "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))mock_aux_call(a))",
                    ),
                    (
                        "static u32 gallery_tick(void) { return *(const volatile u32 *)0xb1201de0u; }",
                        "static u32 gallery_tick(void) { return mock_aux_now; }",
                    ),
                    lambda t: re.sub(r'#embed\s+"[^"]+"', "0", t),
                ],
            )

            # Check menu.c wires holds_wifi to gallery_holds_wifi (not gallery_enabled)
            menu_text = (GALLERY_DIR / "menu.c").read_text(encoding="utf-8")
            self.assertNotIn(
                ".holds_wifi=gallery_enabled",
                menu_text,
                "Item 6 RED: browser_gallery/menu.c still binds .holds_wifi=gallery_enabled",
            )

            harness = r"""
#include "z72_test.h"
#include "mock_card_read.h"
#include "gallery.h"
#include "dcim_index.h"
#include "preview.h"
#include "work_buffer.h"

static struct gallery_control g_ctrl;
static struct gallery_request g_req;
static struct gallery_response g_resp;
static struct gallery_state g_state;
static unsigned char g_data[GALLERY_SLOTS][GALLERY_SLOT_BYTES];
static unsigned char g_upload[4096];

static z72_u32 mock_now_val = 1000u;
static z72_u32 mock_main_now(void) { return mock_now_val; }
static void mock_sleep_ms(z72_u32 ms) { mock_now_val += ms; }
static void mock_ev_create(z72_u32 *e) { *e = 1u; }
static void mock_ev_set(z72_u32 *e, z72_u32 b) { (void)e; (void)b; }
static void mock_ev_clr(z72_u32 *e, z72_u32 b) { (void)e; (void)b; }
static void mock_ev_wait(z72_u32 *e, z72_u32 b, z72_u32 *o) { (void)e; if (o) *o = b; }
static int mock_ev_twait(z72_u32 *e, z72_u32 b, z72_u32 *o, z72_u32 ms) {
    (void)e; (void)b; mock_now_val += ms; if (o) *o = 0; return 0;
}
#include "task_wake.h"

/* card_read.h overridden via work/card_read.h */
static void *mock_card_call(z72_u32 a) {
    if (a == 0x103dc539u) return (void *)mock_sleep_ms;
    if (a == 0x1062e59du) return (void *)mock_main_now;
    return NULL;
}

void *z72_wireless_shared(z72_u32 offset) {
    switch (offset) {
    case 0: return &g_ctrl;
    case 1: return &g_req;
    case 2: return &g_resp;
    case 3: return &g_state;
    case 4: return g_data;
    case 5: return g_upload;
    default: return NULL;
    }
}
int z72_wireless_acquire(struct z72_buffer *b, z72_u32 bytes, z72_u32 keep) {
    (void)b;(void)bytes;(void)keep; return 0;
}
void z72_buffer_release(struct z72_buffer *b) { b->data = NULL; }
void z72_wireless_register_wake(struct z72_task_wake *w) { (void)w; }
int z72_wireless_network_wakeup_armed(void) { return 1; }
z72_u32 z72_wireless_network_hint(void) { return 0; }
void gallery_menu_poll(void) {}
int z72_reference_save(z72_u32 s, const void *d, int (*a)(void *), void *c) {
    (void)s;(void)d;(void)a;(void)c; return 0;
}
struct gallery_image gallery_embedded(z72_u32 *f, int r, int l) {
    (void)f;(void)r;(void)l; return (struct gallery_image){0, 0};
}
int gallery_seek(z72_u32 *f, z72_u32 o) { (void)f;(void)o; return 0; }

#include "gallery_service_ut.c"

/* Include auxiliary.c in second part to verify gallery_serve/gallery_body update last_activity_tick */
static unsigned int mock_aux_now = 5000u;
static const char mock_http_req[] = "GET / HTTP/1.1\r\nHost: 192.168.1.1\r\n\r\n";
static size_t mock_http_pos = 0;
static int mock_sock_opt(int fd, unsigned int l, unsigned int o, const void *v, unsigned int n) {
    (void)fd;(void)l;(void)o;(void)v;(void)n; return 0;
}
static int mock_sock_recv(int fd, void *buf, unsigned int cap, unsigned int fl) {
    (void)fd;(void)fl;
    size_t left = sizeof(mock_http_req) - 1u - mock_http_pos;
    if (!left) return 0;
    size_t take = left < cap ? left : cap;
    memcpy(buf, mock_http_req + mock_http_pos, take);
    mock_http_pos += take;
    return (int)take;
}
static int mock_sock_send(int fd, const void *buf, unsigned int len, unsigned int fl) {
    (void)fd;(void)buf;(void)fl; return (int)len;
}
static int mock_aux_noop(void) { return 0; }
static void *mock_aux_call(unsigned int addr) {
    if (addr == 0xb1093d35u) return (void *)mock_sock_opt;
    if (addr == 0xb109366bu) return (void *)mock_sock_recv;
    if (addr == 0xb1093495u) return (void *)mock_sock_send;
    return (void *)mock_aux_noop;
}
unsigned int z72_aux_network_mode(void) { return 1u; }
#define gallery_delay aux_gallery_delay
#define gallery_reply aux_gallery_reply
#include "gallery_aux_ut.c"
#undef gallery_delay
#undef gallery_reply

Z72_TEST(test_gallery_holds_wifi_bounded_by_activity) {
    gallery_service_bind();
    g_ctrl.epoch = 1u; /* Gallery enabled */
    g_state.network = 1u;
    g_state.stage = GALLERY_LISTEN;
    g_state.last_activity_tick = 0u;
    g_state.aux_tick = 10000u;

    /* No HTTP request ever made -> MUST NOT hold Wi-Fi forever */
    Z72_ASSERT_EQ(gallery_holds_wifi(), 0);

    /* Actively serving HTTP -> holds Wi-Fi */
    g_state.stage = GALLERY_SERVE;
    Z72_ASSERT_EQ(gallery_holds_wifi(), 1);

    /* Finished serving 60s ago -> still within 3-minute hold window */
    g_state.stage = GALLERY_LISTEN;
    g_state.last_activity_tick = 10000u;
    g_state.aux_tick = 70000u;
    Z72_ASSERT_EQ(gallery_holds_wifi(), 1);

    /* Idle for 180s (>= 3 minutes) -> MUST release Wi-Fi so camera powers down */
    g_state.aux_tick = 190000u;
    Z72_ASSERT_EQ(gallery_holds_wifi(), 0);

    /* Verify auxiliary.c gallery_serve updates last_activity_tick on HTTP request */
    gallery_control.epoch = 1u;
    gallery_state.last_activity_tick = 0u;
    mock_aux_now = 42000u;
    mock_http_pos = 0u;
    gallery_serve(5, 1u);
    Z72_ASSERT_EQ(gallery_state.last_activity_tick, 42000u);

    /* Verify auxiliary.c gallery_body updates last_activity_tick during body streaming */
    mock_aux_now = 45000u;
    gallery_response.failed = 0u;
    gallery_response.produced = 1u;
    gallery_request.consumed = 0u;
    Z72_ASSERT_EQ(gallery_body(5, 16u, 1u, 0, NULL), 1);
    Z72_ASSERT_EQ(gallery_state.last_activity_tick, 45000u);
}

int main(void) {
    Z72_RUN(test_gallery_holds_wifi_bounded_by_activity);
    return z72_test_summary();
}
"""
            ok, out = _run_c_harness(
                work,
                "gal_hold",
                harness,
                includes=[work, GALLERY_DIR, NET_DIR],
                flags=["-Wno-sign-compare"],
            )
            self.assertTrue(ok, f"Item 6a (gallery holds_wifi) failed:\n{out}")

    def test_06b_gallery_worker_zero_hz_and_buffer_cooldown(self) -> None:
        with tempfile.TemporaryDirectory(prefix="z72-gal-worker-") as tmp:
            work = Path(tmp)
            z72_host_harness.write_wrapped_source(
                "extensions/plugins/browser_gallery/service.c",
                work / "gallery_service_ut.c",
                transforms=[
                    ("for (;;) {", "for (; harness_steps-- > 0; ) {"),
                    ("Z72_CARD_CALL(0x103dc539u,void,z72_u32)", "mock_sleep_ms"),
                    ("Z72_CARD_CALL(0x1062e59du,z72_u32,void)", "mock_main_now"),
                ],
            )
            (work / "wireless_offsets.h").write_text(
                "#define Z72_AUX_GALLERY_CONTROL 0u\n"
                "#define Z72_AUX_GALLERY_REQUEST 1u\n"
                "#define Z72_AUX_GALLERY_RESPONSE 2u\n"
                "#define Z72_AUX_GALLERY_STATE 3u\n"
                "#define Z72_AUX_GALLERY_DATA 4u\n"
                "#define Z72_AUX_GALLERY_UPLOAD 5u\n",
                encoding="utf-8",
            )
            (work / "mock_card_read.h").write_text(
                "#ifndef Z72_CARD_READ_H\n#define Z72_CARD_READ_H\n#include \"z72.h\"\n"
                "static void *mock_card_call(z72_u32 a);\n"
                "#define Z72_CARD_CALL(a,r,...) ((r (*)(__VA_ARGS__))mock_card_call(a))\n"
                "static inline void publish(volatile void *p, z72_u32 n) { (void)p; (void)n; }\n"
                "static inline void invalidate(const volatile void *p, z72_u32 n) { (void)p; (void)n; }\n"
                "static inline int card_open(z72_u32 *f, const char *p) {\n"
                "    (void)p; f[6] = 5u * 1024u * 1024u; f[7] = 0u; return 1;\n"
                "}\n"
                "static inline int card_close(z72_u32 *f) { (void)f; return 1; }\n"
                "static inline int card_read(z72_u32 *f, void *b, z72_u32 c, z72_u32 n, z72_u32 e) {\n"
                "    (void)f;(void)b;(void)c;(void)n;(void)e; return 1;\n"
                "}\n"
                "static inline int valid_path(const char *p, int f) { (void)p;(void)f; return 1; }\n#endif\n",
                encoding="utf-8",
            )
            z72_host_harness.write_wrapped_source(
                "extensions/sdk/network/tcp_send_storage.h",
                work / "tcp_send_storage.h",
                transforms=[('#include "card_read.h"', '#include "mock_card_read.h"')],
            )
            z72_host_harness.write_wrapped_source(
                "extensions/sdk/core/task_wake.h",
                work / "task_wake.h",
                transforms=[
                    ("((void (*)(z72_u32 *))0x10361083u)", "mock_ev_create"),
                    ("((void (*)(z72_u32 *,z72_u32))0x103610cdu)", "mock_ev_set"),
                    ("((void (*)(z72_u32 *,z72_u32))0x103610d3u)", "mock_ev_clr"),
                    ("((void (*)(z72_u32 *,z72_u32,z72_u32 *))0x103610dbu)", "mock_ev_wait"),
                    ("((int (*)(z72_u32 *,z72_u32,z72_u32 *,z72_u32))0x10361117u)", "mock_ev_twait"),
                    ("((void (*)(z72_u32))0x103dc539u)", "mock_sleep_ms"),
                ],
            )

            harness = r"""
#include "z72_test.h"
#include "mock_card_read.h"
#include "gallery.h"
#include "dcim_index.h"
#include "preview.h"
#include "work_buffer.h"

static struct gallery_control g_ctrl;
static struct gallery_request g_req;
static struct gallery_response g_resp;
static struct gallery_state g_state;
static unsigned char g_data[GALLERY_SLOTS][GALLERY_SLOT_BYTES];
static unsigned char g_upload[4096];
static unsigned char g_fake_4m[64];

static int harness_steps = 0;
static z72_u32 mock_now_val = 1000u;
static int sleep_calls = 0;
static z72_u32 last_sleep_ms = 0;
static int wait_forever_calls = 0;
static int wait_timed_calls = 0;
static z72_u32 last_wait_ms = 0;
static int alloc_calls = 0;
static int free_calls = 0;

static z72_u32 mock_main_now(void) { return mock_now_val; }
static void mock_sleep_ms(z72_u32 ms) { sleep_calls++; last_sleep_ms = ms; mock_now_val += ms; }
static void mock_ev_create(z72_u32 *e) { *e = 1u; }
static void mock_ev_set(z72_u32 *e, z72_u32 b) { (void)e; (void)b; }
static void mock_ev_clr(z72_u32 *e, z72_u32 b) { (void)e; (void)b; }
static void mock_ev_wait(z72_u32 *e, z72_u32 b, z72_u32 *o) {
    (void)e; wait_forever_calls++; if (o) *o = b;
}
static int mock_ev_twait(z72_u32 *e, z72_u32 b, z72_u32 *o, z72_u32 ms) {
    (void)e; (void)b; wait_timed_calls++; last_wait_ms = ms; mock_now_val += ms; if (o) *o = 0; return 0;
}
#include "task_wake.h"

static void *mock_card_call(z72_u32 a) {
    if (a == 0x103dc539u) return (void *)mock_sleep_ms;
    if (a == 0x1062e59du) return (void *)mock_main_now;
    return NULL;
}

void *z72_wireless_shared(z72_u32 offset) {
    switch (offset) {
    case 0: return &g_ctrl;
    case 1: return &g_req;
    case 2: return &g_resp;
    case 3: return &g_state;
    case 4: return g_data;
    case 5: return g_upload;
    default: return NULL;
    }
}
int z72_wireless_acquire(struct z72_buffer *b, z72_u32 bytes, z72_u32 keep) {
    (void)bytes; (void)keep;
    alloc_calls++;
    b->data = g_fake_4m;
    return 1;
}
void z72_buffer_release(struct z72_buffer *b) {
    if (b->data) free_calls++;
    b->data = NULL;
}
void z72_wireless_register_wake(struct z72_task_wake *w) { (void)w; }
int z72_wireless_network_wakeup_armed(void) { return 1; }
z72_u32 z72_wireless_network_hint(void) { return 0; }
void gallery_menu_poll(void) {}
int z72_reference_save(z72_u32 s, const void *d, int (*a)(void *), void *c) {
    (void)s;(void)d;(void)a;(void)c; return 0;
}
struct gallery_image gallery_embedded(z72_u32 *f, int r, int l) {
    (void)f;(void)r;(void)l; return (struct gallery_image){0, 0};
}
int gallery_seek(z72_u32 *f, z72_u32 o) { (void)f;(void)o; return 0; }

#include "gallery_service_ut.c"

Z72_TEST(test_gallery_worker_zero_hz_when_off_or_wifi_off) {
    gallery_service_bind();

    /* 1. GALLERY_OFF: must block in Z72_WAKE_FOREVER with ZERO sleep polling! */
    g_ctrl.epoch = 0u;
    g_state.network = 0u;
    sleep_calls = wait_forever_calls = wait_timed_calls = 0;
    harness_steps = 1;
    gallery_worker(NULL);
    Z72_ASSERT_EQ(sleep_calls, 0);
    Z72_ASSERT_EQ(wait_forever_calls, 1);

    /* 2. GALLERY_ON + Wi-Fi OFF: must block in Z72_WAKE_FOREVER with ZERO 10ms polling! */
    g_ctrl.epoch = 1u;
    g_state.network = 0u;
    sleep_calls = wait_forever_calls = wait_timed_calls = 0;
    harness_steps = 1;
    gallery_worker(NULL);
    Z72_ASSERT_EQ(sleep_calls, 0);
    Z72_ASSERT_EQ(wait_forever_calls, 1);

    /* 3. GALLERY_ON + Wi-Fi ON + GALLERY_LISTEN (idle): slow timed wait (>=100ms, NOT 10ms!) */
    g_state.network = 1u;
    g_state.stage = GALLERY_LISTEN;
    sleep_calls = wait_forever_calls = wait_timed_calls = 0;
    last_wait_ms = 0;
    harness_steps = 1;
    gallery_worker(NULL);
    Z72_ASSERT_EQ(sleep_calls, 0);
    Z72_ASSERT_EQ(wait_timed_calls, 1);
    Z72_ASSERT_GE(last_wait_ms, 100u);

    /* 4. GALLERY_ON + Wi-Fi ON + GALLERY_SERVE: fast 10ms wait for responsive HTTP! */
    g_state.stage = GALLERY_SERVE;
    wait_timed_calls = 0;
    last_wait_ms = 0;
    harness_steps = 1;
    gallery_worker(NULL);
    Z72_ASSERT_EQ(wait_timed_calls, 1);
    Z72_ASSERT_EQ(last_wait_ms, 10u);
}

Z72_TEST(test_gallery_4mib_buffer_released_after_idle_cooldown) {
    gallery_service_bind();
    g_ctrl.epoch = 1u;
    g_state.network = 1u;
    g_state.stage = GALLERY_LISTEN;
    g_state.large_in_use = 0u;

    /* Simulate completed 5 MiB download that allocated gallery_send */
    alloc_calls = free_calls = 0;
    g_req.serial = 1u;
    g_req.epoch = 1u;
    g_req.route = GALLERY_JPG;
    g_req.value = 0x10001u;
    g_req.flags = 0u;
    g_req.cancelled = 1u; /* Immediately cancels streaming after reply so worker returns */
    /* First run request with cancelled=0? Actually request_active checks cancelled != serial;
     * set META flag = 0 and use gallery_release_buffer directly after manual allocation via worker. */
    g_req.cancelled = 0u;
    /* Cancel inside card_read? Even cleaner: send a request where cancelled is toggled after reply,
     * OR test gallery_release_buffer after worker processes a GALLERY_JPG with cancelled on 2nd step. */
    g_req.flags = 0u;
    /* Allocate via tcp_allocate_send_buffer and set gallery_send_serial as worker does */
    tcp_allocate_send_buffer(&gallery_send);
    gallery_send_serial = 1u;
    g_req.serial = 1u;
    g_req.cancelled = 1u; /* Auxiliary done with request */
    Z72_ASSERT_EQ(alloc_calls, 1);
    Z72_ASSERT_PTR_NE(gallery_send.data, NULL);

    /* Advance clock past idle cooldown (35 seconds) while Wi-Fi is STILL ON! */
    mock_now_val += 35000u;
    gallery_release_buffer();
    Z72_ASSERT_EQ(free_calls, 1);
    Z72_ASSERT_PTR_EQ(gallery_send.data, NULL);
}

int main(void) {
    Z72_RUN(test_gallery_worker_zero_hz_when_off_or_wifi_off);
    Z72_RUN(test_gallery_4mib_buffer_released_after_idle_cooldown);
    return z72_test_summary();
}
"""
            ok, out = _run_c_harness(
                work,
                "gal_worker",
                harness,
                includes=[work, GALLERY_DIR, NET_DIR],
                flags=["-Wno-sign-compare"],
            )
            self.assertTrue(ok, f"Item 6b (gallery_worker + 4MiB cooldown) failed:\n{out}")

    # -----------------------------------------------------------------------
    # Item 7: ftp_upload (no boot spawn, 0Hz idle, lazy 4MiB + cooldown,
    #         bounded holds_wifi, exponential backoff + retry cap)
    # -----------------------------------------------------------------------
    def test_07_ftp_boot_ram_wifi_hold_and_backoff(self) -> None:
        with tempfile.TemporaryDirectory(prefix="z72-ftp-power-") as tmp:
            work = Path(tmp)
            z72_host_harness.write_wrapped_source(
                "extensions/plugins/ftp_upload/service.c",
                work / "ftp_service_ut.c",
                transforms=[
                    lambda t: re.sub(
                        r"(static void ftp_worker\(void \*ignored\)\s*\{[^}]*?)for \(;;\) \{",
                        r"\1for (; harness_worker_steps-- > 0; ) {",
                        t,
                        count=1,
                    ),
                    (
                        "#define FTP_CALL Z72_CARD_CALL",
                        "#define FTP_CALL(a,r,...) ((r (*)(__VA_ARGS__))mock_ftp_call(a))",
                    ),
                    ("dcim_file_path(", "mock_dcim_file_path("),
                ],
            )
            (work / "wireless_offsets.h").write_text(
                "#define Z72_AUX_FTP_REQUEST 0u\n"
                "#define Z72_AUX_FTP_RESULT 1u\n"
                "#define Z72_AUX_FTP_PAYLOAD 2u\n",
                encoding="utf-8",
            )
            (work / "feature_registry.h").write_text(
                "#define Z72_FEATURE_COUNT 1u\n"
                "#define Z72_MODULE_COUNT 1u\n",
                encoding="utf-8",
            )
            (work / "mock_card_read.h").write_text(
                "#ifndef Z72_CARD_READ_H\n#define Z72_CARD_READ_H\n#include \"z72.h\"\n"
                "static void *mock_ftp_call(z72_u32 a);\n"
                "#define Z72_CARD_CALL(a,r,...) ((r (*)(__VA_ARGS__))mock_ftp_call(a))\n"
                "static void mock_ftp_invalidate(const volatile void *p, z72_u32 n);\n"
                "static inline void publish(volatile void *p, z72_u32 n) { (void)p; (void)n; }\n"
                "static inline void invalidate(const volatile void *p, z72_u32 n) { mock_ftp_invalidate(p, n); }\n"
                "static inline int card_open(z72_u32 *f, const char *p) {\n"
                "    (void)p; f[6] = 5u * 1024u * 1024u; f[7] = 0u; return 1;\n"
                "}\n"
                "static inline int card_close(z72_u32 *f) { (void)f; return 1; }\n"
                "static inline int card_read(z72_u32 *f, void *b, z72_u32 c, z72_u32 n, z72_u32 e) {\n"
                "    (void)f;(void)b;(void)c;(void)n;(void)e; return 1;\n"
                "}\n"
                "static inline int valid_path(const char *p, int f) { (void)p;(void)f; return 1; }\n#endif\n",
                encoding="utf-8",
            )
            z72_host_harness.write_wrapped_source(
                "extensions/sdk/network/tcp_send_storage.h",
                work / "tcp_send_storage.h",
                transforms=[('#include "card_read.h"', '#include "mock_card_read.h"')],
            )
            z72_host_harness.write_wrapped_source(
                "extensions/sdk/core/task_wake.h",
                work / "task_wake.h",
                transforms=[
                    ("((void (*)(z72_u32 *))0x10361083u)", "mock_ev_create"),
                    ("((void (*)(z72_u32 *,z72_u32))0x103610cdu)", "mock_ev_set"),
                    ("((void (*)(z72_u32 *,z72_u32))0x103610d3u)", "mock_ev_clr"),
                    ("((void (*)(z72_u32 *,z72_u32,z72_u32 *))0x103610dbu)", "mock_ev_wait"),
                    ("((int (*)(z72_u32 *,z72_u32,z72_u32 *,z72_u32))0x10361117u)", "mock_ev_twait"),
                    ("((void (*)(z72_u32))0x103dc539u)", "mock_ftp_sleep"),
                ],
            )

            # Check menu.c after running the C service tests so we see runtime Red results too
            menu_text = (FTP_DIR / "menu.c").read_text(encoding="utf-8")

            harness = r"""
#include "z72_test.h"
#include "mock_card_read.h"
#include "ftp.h"
#include "dcim_index.h"
#include "work_buffer.h"

static struct ftp_request g_req;
static struct ftp_result g_res;
static unsigned char g_payload[FTP_SLOTS * FTP_SLOT_BYTES];
static unsigned char g_fake_4m[64];
static unsigned char g_fake_desc[28];

static int harness_worker_steps = 0;
static z72_u32 mock_now_val = 1000u;
static int task_spawn_calls = 0;
static int sleep_calls = 0;
static int wait_forever_calls = 0;
static int wait_timed_calls = 0;
static z72_u32 last_wait_ms = 0;
static int alloc_calls = 0;
static int free_calls = 0;
static u32 mock_ftp_opts = FTP_LARGE;
static int mock_upload_should_fail = 0;
static int mock_upload_attempts = 0;
static z72_u32 mock_upload_attempt_ticks[16];

static z72_u32 mock_main_tick(void) { return mock_now_val; }
static void mock_ftp_sleep(z72_u32 ms) { sleep_calls++; mock_now_val += ms; }
static void mock_ev_create(z72_u32 *e) { *e = 1u; }
static void mock_ev_set(z72_u32 *e, z72_u32 b) { (void)e; (void)b; }
static void mock_ev_clr(z72_u32 *e, z72_u32 b) { (void)e; (void)b; }
static void mock_ev_wait(z72_u32 *e, z72_u32 b, z72_u32 *o) {
    (void)e; wait_forever_calls++; if (o) *o = b;
}
static int mock_ev_twait(z72_u32 *e, z72_u32 b, z72_u32 *o, z72_u32 ms) {
    (void)e; (void)b; wait_timed_calls++; last_wait_ms = ms; mock_now_val += ms; if (o) *o = 0; return 0;
}
#include "task_wake.h"
static const unsigned char *mock_task_tpl(z72_u32 id) { (void)id; return g_fake_desc; }
static int mock_task_create(void *ctrl, void (*fn)(void *), void *desc) {
    (void)fn;(void)desc; ((z72_u32 *)ctrl)[0] = 7u; return 0;
}
static int mock_task_start(void *ctrl) { (void)ctrl; task_spawn_calls++; return 0; }
static void *mock_memcpy(void *d, const void *s, z72_u32 n) { return memcpy(d, s, n); }

static void *mock_ftp_call(z72_u32 addr) {
    if (addr == 0x1062e59du) return (void *)mock_main_tick;
    if (addr == 0x103dc539u) return (void *)mock_ftp_sleep;
    if (addr == 0x103d3dffu) return (void *)mock_task_tpl;
    if (addr == 0x103dc46bu) return (void *)mock_task_create;
    if (addr == 0x103606dfu) return (void *)mock_task_start;
    if (addr == 0x10360facu) return (void *)mock_memcpy;
    return NULL;
}

static void mock_ftp_invalidate(const volatile void *p, z72_u32 n) {
    (void)p; (void)n;
    /* When worker starts an FTP transfer (g_req.state == FTP_READY), simulate ARM926 finishing it */
    if (g_req.state == FTP_READY && g_req.generation && g_res.generation != g_req.generation) {
        if (mock_upload_attempts < 16) mock_upload_attempt_ticks[mock_upload_attempts] = mock_now_val;
        mock_upload_attempts++;
        g_res.generation = g_req.generation;
        g_res.stage = mock_upload_should_fail ? FTP_CONNECT : FTP_DONE;
        g_res.done = 1u;
    }
}

void *z72_wireless_shared(z72_u32 offset) {
    if (offset == 0u) return &g_req;
    if (offset == 1u) return &g_res;
    if (offset == 2u) return g_payload;
    return NULL;
}
int z72_wireless_acquire(struct z72_buffer *b, z72_u32 bytes, z72_u32 keep) {
    (void)bytes; (void)keep;
    alloc_calls++;
    b->data = g_fake_4m;
    return 1;
}
void z72_buffer_release(struct z72_buffer *b) {
    if (b->data) free_calls++;
    b->data = NULL;
}
void z72_wireless_register_wake(struct z72_task_wake *w) { (void)w; }
int z72_wireless_network_wakeup_armed(void) { return 1; }
z72_u32 z72_wireless_network_hint(void) { return 0; }
int z72_photo_capture_hooks_active(void) { return 1; }
u32 ftp_options(void) { return mock_ftp_opts; }
u32 ftp_types(void) { return FTP_TYPES_ALL; }
u32 ftp_catalog_formats(void) { return 3u; }
int ftp_save_options(u32 o) { mock_ftp_opts = o; return 1; }
int ftp_read_profile(struct ftp_config *c, u32 p) {
    (void)p;
    strcpy(c->address, "192.168.1.3:21");
    strcpy(c->user, "u");
    strcpy(c->password, "p");
    c->folder[0] = 0;
    return 1;
}
int ftp_write_profile(const struct ftp_config *c, u32 p) { (void)c;(void)p; return 1; }
int ftp_config_request(struct ftp_request *r, const struct ftp_config *c) {
    (void)r;(void)c; return 1;
}
static int mock_dcim_file_path(z72_u32 id, char path[32]) {
    (void)id; strcpy(path, "A:\\DCIM\\100NZ7_2\\DSC_0001.JPG"); return DCIM_MEDIA_JPEG;
}

#include "ftp_service_ut.c"

/* Bypass ROM range check in prepare_worker by setting ftp_worker_supported directly in test */

Z72_TEST(test_ftp_no_boot_worker_no_eager_4mib_and_zero_hz_idle) {
    memset(&g_req, 0, sizeof(g_req));
    memset(&g_res, 0, sizeof(g_res));
    ftp_worker_supported = 1;
    ftp_worker_alive = 0;
    task_spawn_calls = 0;
    alloc_calls = free_calls = 0;
    mock_ftp_opts = FTP_LARGE;

    /* 1. Boot install with default FTP_LARGE ON: MUST NOT spawn ftp_worker! */
    ftp_service_install();
    Z72_ASSERT_EQ(task_spawn_calls, 0);
    Z72_ASSERT_EQ(ftp_worker_alive, 0);

    /* 2. Even if worker is started and SnapBridge/Gallery turns Wi-Fi ON (network=1),
     * ftp_worker MUST NOT eagerly grab 4 MiB RAM and MUST sleep at 0 Hz (Z72_WAKE_FOREVER)! */
    g_res.network = 1u;
    g_res.worker_ready = 1u;
    Z72_ASSERT_EQ(ftp_start_job(FTP_JOB_NONE), 1);
    Z72_ASSERT_EQ(task_spawn_calls, 1);

    sleep_calls = wait_forever_calls = wait_timed_calls = 0;
    harness_worker_steps = 1;
    ftp_worker(NULL);
    Z72_ASSERT_EQ(alloc_calls, 0);
    Z72_ASSERT_EQ(sleep_calls, 0);
    Z72_ASSERT_EQ(wait_forever_calls, 1);

    /* 3. Actual FTP upload allocates 4 MiB on transfer start, then releases after idle cooldown! */
    mock_upload_should_fail = 0;
    mock_upload_attempts = 0;
    ftp_upload_file("A:\\DCIM\\100NZ7_2\\DSC_0001.JPG", 0u, 0u);
    Z72_ASSERT_EQ(alloc_calls, 1);
    Z72_ASSERT_PTR_NE(ftp_large.data, NULL);
    Z72_ASSERT_EQ(free_calls, 0);

    /* Advance clock 35s with Wi-Fi STILL ON and large_in_use == 0 -> cooldown frees 4 MiB! */
    mock_now_val += 35000u;
    g_res.large_in_use = 0u;
    harness_worker_steps = 1;
    ftp_worker(NULL);
    Z72_ASSERT_EQ(free_calls, 1);
    Z72_ASSERT_PTR_EQ(ftp_large.data, NULL);
}

Z72_TEST(test_ftp_auto_bounded_holds_wifi_and_exponential_backoff_cap) {
    memset(&g_req, 0, sizeof(g_req));
    memset(&g_res, 0, sizeof(g_res));
    g_res.network = 1u;
    g_res.worker_ready = 1u;
    ftp_worker_supported = 1;
    ftp_service_install();
    mock_now_val = 10000u;

    /* Enable Auto Send with empty queue: holds Wi-Fi briefly during recent window, then releases! */
    Z72_ASSERT_EQ(ftp_set_auto(1), 1);
    #if defined(Z72_FTP_HAS_HOLDS_WIFI)
    Z72_ASSERT_EQ(ftp_holds_wifi(), 1);
    mock_now_val += 200000u; /* > 3 minutes idle with no shots */
    Z72_ASSERT_EQ(ftp_holds_wifi(), 0);
    #endif

    /* Queue 1 auto-send photo and simulate mid-session Wi-Fi ALREADY UP while
     * ARM926 aux_watch_task has not yet spawned ftp_task (worker_ready == 0):
     * ftp_idle_wait_ms() MUST return a short timed wait (<= 500ms), NOT Z72_WAKE_FOREVER! */
    u32 w = ftp_load(&ftp_auto_write);
    ftp_auto[w % FTP_AUTO_CAPACITY].id = 0x00010000u;
    ftp_auto[w % FTP_AUTO_CAPACITY].profile = 0u;
    ftp_store(&ftp_auto_write, w + 1u);
    ftp_store(&ftp_auto_dropped, 0u);
    g_res.network = 1u;
    g_res.worker_ready = 0u;
    Z72_ASSERT_LE(ftp_idle_wait_ms(), 500u);
    /* When Wi-Fi is OFF (network == 0), ftp_idle_wait_ms() MUST return Z72_WAKE_FOREVER! */
    g_res.network = 0u;
    Z72_ASSERT_EQ(ftp_idle_wait_ms(), Z72_WAKE_FOREVER);
    g_res.network = 1u;
    g_res.worker_ready = 1u;
    #if defined(Z72_FTP_HAS_HOLDS_WIFI)
    Z72_ASSERT_EQ(ftp_holds_wifi(), 1);
    #endif

    mock_upload_should_fail = 1;
    mock_upload_attempts = 0;

    /* Run worker for up to 200 steps (advancing simulated clock on timed waits or 250ms polls) */
    harness_worker_steps = 200;
    ftp_worker(NULL);

    /* Must have retried with exponential backoff AND stopped at retry cap (<= 6 attempts, not 200!) */
    Z72_ASSERT_GE(mock_upload_attempts, 3);
    Z72_ASSERT_LE(mock_upload_attempts, 6);
    z72_u32 gap1 = mock_upload_attempt_ticks[1] - mock_upload_attempt_ticks[0];
    z72_u32 gap2 = mock_upload_attempt_ticks[2] - mock_upload_attempt_ticks[1];
    Z72_ASSERT_GE(gap1, 5000u);
    Z72_ASSERT_GT(gap2, gap1);
    /* After retry cap, failed item is dropped, queue empties, and Wi-Fi hold is released! */
    Z72_ASSERT_GE(ftp_load(&ftp_auto_dropped), 1u);
    Z72_ASSERT_EQ(ftp_load(&ftp_auto_read), ftp_load(&ftp_auto_write));
    #if defined(Z72_FTP_HAS_HOLDS_WIFI)
    mock_now_val += 200000u;
    Z72_ASSERT_EQ(ftp_holds_wifi(), 0);
    #endif
}

int main(void) {
    Z72_RUN(test_ftp_no_boot_worker_no_eager_4mib_and_zero_hz_idle);
    Z72_RUN(test_ftp_auto_bounded_holds_wifi_and_exponential_backoff_cap);
    return z72_test_summary();
}
"""
            defines = ["Z72_FTP_HAS_HOLDS_WIFI=1"] if "ftp_holds_wifi" in (FTP_DIR / "ftp.h").read_text(encoding="utf-8") else []
            ok, out = _run_c_harness(
                work,
                "ftp_power",
                harness,
                includes=[work, FTP_DIR, NET_DIR],
                defines=defines,
                flags=["-Wno-sign-compare"],
            )
            self.assertTrue(ok, f"Item 7 (ftp_upload power/RAM/backoff) failed:\n{out}")
            self.assertNotIn(
                "|| ftp_auto_enabled() ||",
                menu_text,
                "Item 7 RED: ftp_upload/menu.c holds_wifi() still unconditionally checks ftp_auto_enabled()",
            )

    # -----------------------------------------------------------------------
    # Item 8: ARM926 permanent 250ms/500ms polling tasks
    #         (wireless_aux.c, browser_gallery/auxiliary.c, ftp_upload/auxiliary.c)
    # -----------------------------------------------------------------------
    def test_08_arm926_gating_and_idle_backoff(self) -> None:
        with tempfile.TemporaryDirectory(prefix="z72-aux-power-") as tmp:
            work = Path(tmp)
            # 1. wireless_aux.c
            z72_host_harness.write_wrapped_source(
                "extensions/sdk/network/wireless_aux.c",
                work / "wireless_aux_ut.c",
                transforms=[
                    (
                        "#define WORD(a) (*(volatile u32 *)(a))",
                        "#define WORD(a) (*mock_waux_word(a))",
                    ),
                    (
                        "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))",
                        "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))mock_waux_call(a))",
                    ),
                    ("for (;;) {", "for (; waux_watch_steps-- > 0; ) {"),
                ],
            )

            # 2. Wrap both protocol.h files under distinct names to avoid header clash
            z72_host_harness.write_wrapped_source(
                "extensions/plugins/browser_gallery/protocol.h",
                work / "gal_protocol.h",
            )
            z72_host_harness.write_wrapped_source(
                "extensions/plugins/ftp_upload/protocol.h",
                work / "ftp_protocol.h",
            )

            z72_host_harness.write_wrapped_source(
                "extensions/plugins/browser_gallery/auxiliary.c",
                work / "gal_aux_ut.c",
                transforms=[
                    ('#include "protocol.h"', '#include "gal_protocol.h"'),
                    (
                        "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))",
                        "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))mock_gal_aux_call(a))",
                    ),
                    (
                        "static void gallery_task(u32 argument)\n{\n    (void)argument;\n    for (;;) {",
                        "static void gallery_task(u32 argument)\n{\n    (void)argument;\n    for (; gal_task_steps-- > 0; ) {",
                    ),
                    lambda t: re.sub(r'#embed\s+"[^"]+"', "0", t),
                ],
            )

            # 3. ftp_upload/auxiliary.c
            z72_host_harness.write_wrapped_source(
                "extensions/plugins/ftp_upload/auxiliary.c",
                work / "ftp_aux_ut.c",
                transforms=[
                    ('#include "protocol.h"', '#include "ftp_protocol.h"'),
                    (
                        "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))",
                        "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))mock_ftp_aux_call(a))",
                    ),
                    (
                        "static void ftp_task(u32 argument)\n{\n    (void)argument;\n    for (;;) {",
                        "static void ftp_task(u32 argument)\n{\n    (void)argument;\n    for (; ftp_task_steps-- > 0; ) {",
                    ),
                ],
            )

            harness = r"""
#include "z72_test.h"
#include "wireless_aux.h"

/* --- Part A: wireless_aux.c --- */
static u32 mock_ap_state = 0u;
static u32 mock_sta_ctx = 0u;
static u32 mock_dummy_word = 0u;
static int waux_watch_steps = 0;
static int waux_watch_spawn_calls = 0;
static void (*waux_watch_entry)(u32) = NULL;
static u32 waux_watch_max_delay = 0u;

struct mock_aux_task_desc {
    unsigned short attributes, pad0;
    u32 argument, entry;
    unsigned short priority, pad1;
    u32 stack_bytes, stack;
};

static volatile u32 *mock_waux_word(u32 a) {
    if (a == 0xb12007f0u) return &mock_ap_state;
    if (a == 0xb1200820u) return &mock_sta_ctx;
    return &mock_dummy_word;
}
static u32 mock_native_init(u32 ev, volatile u32 *req) {
    (void)ev;(void)req;
    mock_ap_state = 1u; /* AP_INITIALIZED: mode is still 0! */
    return 0u;
}
static u32 mock_native_stop(u32 ev, volatile u32 *req) {
    (void)ev;(void)req;
    mock_ap_state = 0u;
    mock_sta_ctx = 0u;
    return 0u;
}
static u32 mock_waux_delay(u32 ms) {
    if (ms > waux_watch_max_delay) waux_watch_max_delay = ms;
    return 0u;
}
static int mock_waux_spawn(const void *desc) {
    const struct mock_aux_task_desc *t = (const struct mock_aux_task_desc *)desc;
    waux_watch_spawn_calls++;
    waux_watch_entry = (void (*)(u32))(uintptr_t)t->entry;
    return 1;
}
static void *mock_waux_call(u32 a) {
    if (a == 0xb107149du) return (void *)mock_native_init;
    if (a == 0xb10a5f68u) return (void *)mock_waux_delay;
    if (a == 0xb10a6d40u) return (void *)mock_waux_spawn;
    return (void *)mock_native_stop;
}
u32 z72_wifi_aux_ap(u32 ev, volatile u32 *req) { (void)ev;(void)req; mock_ap_state = 2u; return 0u; }
u32 z72_wifi_aux_sta(u32 ev, volatile u32 *req) { (void)ev;(void)req; mock_sta_ctx = req[1]; return 0u; }

static int spy_changed_calls = 0;
static int spy_last_start = -1;
static u32 spy_last_mode = 99u;
static void spy_changed(u32 prev, u32 mode, int start) {
    (void)prev;
    spy_changed_calls++;
    spy_last_mode = mode;
    spy_last_start = start;
}
static const struct z72_aux_network_client spy_client = { .changed = spy_changed };
extern const struct z72_aux_network_client z72_aux_browser_gallery;
extern const struct z72_aux_network_client z72_aux_ftp;
const struct z72_aux_network_client *const z72_aux_clients[] = {
    &spy_client, &z72_aux_browser_gallery, &z72_aux_ftp, NULL
};

#include "wireless_aux_ut.c"

/* --- Part B: browser_gallery/auxiliary.c --- */
#undef CALL
static int gal_task_steps = 0;
static int gal_spawn_calls = 0;
static u32 gal_max_delay = 0;
static u32 mock_gal_delay(u32 ms) { if (ms > gal_max_delay) gal_max_delay = ms; return 0u; }
static int mock_gal_spawn(const void *t) { (void)t; gal_spawn_calls++; return 1; }
static int mock_gal_noop(void) { return 0; }
static void *mock_gal_aux_call(u32 a) {
    if (a == 0xb10a5f68u) return (void *)mock_gal_delay;
    if (a == 0xb10a6d40u) return (void *)mock_gal_spawn;
    return (void *)mock_gal_noop;
}
#include "gal_aux_ut.c"

/* --- Part C: ftp_upload/auxiliary.c --- */
#undef CALL
static int ftp_task_steps = 0;
static int ftp_spawn_calls = 0;
static u32 ftp_max_delay = 0;
static u32 mock_ftp_delay(u32 ms) { if (ms > ftp_max_delay) ftp_max_delay = ms; return 0u; }
static int mock_ftp_spawn(const void *t) { (void)t; ftp_spawn_calls++; return 1; }
static int mock_ftp_noop(void) { return 0; }
static void *mock_ftp_aux_call(u32 a) {
    if (a == 0xb10a5f68u) return (void *)mock_ftp_delay;
    if (a == 0xb10a6d40u) return (void *)mock_ftp_spawn;
    return (void *)mock_ftp_noop;
}
#include "ftp_aux_ut.c"

Z72_TEST(test_wifi_aux_init_does_not_start_clients_when_mode_zero) {
    wifi_aux_services_enabled = 1u;
    mock_ap_state = 0u;
    mock_sta_ctx = 0u;
    spy_changed_calls = 0;
    spy_last_start = -1;
    waux_watch_spawn_calls = 0;
    volatile u32 req[2] = { 0u, 1u };
    wifi_aux_init(1u, req);
    Z72_ASSERT_EQ(spy_changed_calls, 1);
    Z72_ASSERT_EQ(spy_last_mode, 0u);
    /* AP_STATE=1 means AP_INITIALIZED (mode==0); start MUST be 0 and NO watcher spawns! */
    Z72_ASSERT_EQ(spy_last_start, 0);
    Z72_ASSERT_EQ(waux_watch_spawn_calls, 0);
}

Z72_TEST(test_mid_session_gallery_and_ftp_activation_without_new_wifi_ipc) {
    /* Reset all ARM926 wireless-aux / gallery / ftp states */
    wifi_aux_services_enabled = 7u; /* spy + gallery + ftp */
    mock_ap_state = 0u;
    mock_sta_ctx = 0u;
    waux_watch_spawn_calls = 0;
    waux_watch_entry = NULL;
    waux_watch_max_delay = 0u;

    gallery_worker_started = 0;
    gal_spawn_calls = 0;
    memset(&gallery_control, 0, sizeof(gallery_control));
    memset(&gallery_state, 0, sizeof(gallery_state));

    started = 0;
    ftp_spawn_calls = 0;
    memset(&ftp_request, 0, sizeof(ftp_request));
    memset(&ftp_result, 0, sizeof(ftp_result));

    /* 1. Wi-Fi connects (mode=1, start=1) while Gallery is OFF and FTP is idle:
     *    neither 16 KiB worker may spawn! */
    volatile u32 req[2] = { 0u, 0u };
    wifi_aux_ap(3u, req);
    Z72_ASSERT_EQ(z72_aux_network_mode(), 1u);
    Z72_ASSERT_EQ(gal_spawn_calls, 0);
    Z72_ASSERT_EQ(ftp_spawn_calls, 0);
    Z72_ASSERT_EQ(ftp_result.worker_ready, 0u);
    /* Lightweight watcher MUST be spawned when mode!=0 so mid-session activation works */
    Z72_ASSERT_EQ(waux_watch_spawn_calls, 1);
    Z72_ASSERT_PTR_NE((const void *)(uintptr_t)waux_watch_entry, NULL);

    /* 2. Mid-session, Master enables Browser Gallery & starts manual FTP upload
     *    with NO new AP/STA IPC event! */
    gallery_control.epoch = 1u;
    ftp_request.enabled = 1u;
    waux_watch_steps = 1;
    waux_watch_entry(0u);
    Z72_ASSERT_EQ(gal_spawn_calls, 1);
    Z72_ASSERT_EQ(ftp_spawn_calls, 1);
    Z72_ASSERT_EQ(ftp_result.worker_ready, 1u);
    /* Polling changed(mode, mode, 1) must NOT falsely increment wifi_stop! */
    Z72_ASSERT_EQ(ftp_result.wifi_stop, 0u);

    /* 3. If Gallery is turned OFF while Wi-Fi stays ON, aux_watch_task polling
     *    changed(mode, mode, 1) must NOT keep resetting gallery_idle_delay to 250ms! */
    gallery_control.epoch = 0u;
    gallery_idle_delay = 2000u;
    waux_watch_steps = 1;
    waux_watch_entry(0u);
    Z72_ASSERT_EQ(gallery_idle_delay, 2000u);

    /* 4. Wi-Fi disconnects (mode=0): watcher must back off >= 2000ms (not permanent 500ms)! */
    mock_ap_state = 0u;
    mock_sta_ctx = 0u;
    waux_watch_max_delay = 0u;
    waux_watch_steps = 8;
    waux_watch_entry(0u);
    Z72_ASSERT_GE(waux_watch_max_delay, 2000u);
}

Z72_TEST(test_gallery_aux_gating_and_long_backoff) {
    gallery_worker_started = 0;
    gal_spawn_calls = 0;
    gallery_control.epoch = 0u; /* Gallery OFF */
    mock_ap_state = 2u;

    /* Wi-Fi starts while Gallery is OFF: MUST NOT spawn gallery_task! */
    z72_aux_browser_gallery.changed(0u, 1u, 1);
    Z72_ASSERT_EQ(gal_spawn_calls, 0);

    /* Gallery ON + Wi-Fi starts: spawns gallery_task once */
    gallery_control.epoch = 1u;
    z72_aux_browser_gallery.changed(0u, 1u, 1);
    Z72_ASSERT_EQ(gal_spawn_calls, 1);

    /* Wi-Fi stops (mode==0): gallery_task MUST back off far beyond 250ms (e.g. >= 2000ms)! */
    mock_ap_state = 0u;
    mock_sta_ctx = 0u;
    gal_max_delay = 0u;
    gal_task_steps = 8;
    gallery_task(0u);
    Z72_ASSERT_GE(gal_max_delay, 2000u);
}

Z72_TEST(test_ftp_aux_gating_and_long_backoff) {
    started = 0;
    ftp_spawn_calls = 0;
    memset(&ftp_request, 0, sizeof(ftp_request));
    memset(&ftp_result, 0, sizeof(ftp_result));
    mock_ap_state = 2u;

    /* Wi-Fi starts while FTP has NO enabled/active work: MUST NOT spawn ftp_task! */
    z72_aux_ftp.changed(0u, 1u, 1);
    Z72_ASSERT_EQ(ftp_spawn_calls, 0);

    /* Active FTP request + Wi-Fi starts: spawns ftp_task */
    ftp_request.state = FTP_READY;
    z72_aux_ftp.changed(0u, 1u, 1);
    Z72_ASSERT_EQ(ftp_spawn_calls, 1);

    /* Wi-Fi stops (mode==0) and FTP idle: ftp_task MUST back off far beyond 500ms (>= 2000ms)! */
    ftp_request.state = FTP_IDLE;
    mock_ap_state = 0u;
    mock_sta_ctx = 0u;
    ftp_max_delay = 0u;
    ftp_task_steps = 8;
    ftp_task(0u);
    Z72_ASSERT_GE(ftp_max_delay, 2000u);
}

int main(void) {
    Z72_RUN(test_wifi_aux_init_does_not_start_clients_when_mode_zero);
    Z72_RUN(test_mid_session_gallery_and_ftp_activation_without_new_wifi_ipc);
    Z72_RUN(test_gallery_aux_gating_and_long_backoff);
    Z72_RUN(test_ftp_aux_gating_and_long_backoff);
    return z72_test_summary();
}
"""
            ok, out = _run_c_harness(
                work,
                "aux_power",
                harness,
                includes=[work, GALLERY_DIR, FTP_DIR, NET_DIR],
                flags=["-Wno-sign-compare"],
            )
            self.assertTrue(ok, f"Item 8 (ARM926 gating & backoff) failed:\n{out}")

    # -----------------------------------------------------------------------
    # Item 9: android_mta Slave burst window, send_peer doorbell, Master 0Hz
    #         control(), and Slave AES/GHASH key-schedule caching
    # -----------------------------------------------------------------------
    def test_09a_mta_slave_burst_and_record_key_cache(self) -> None:
        with tempfile.TemporaryDirectory(prefix="z72-mta-slave-") as tmp:
            work = Path(tmp)
            bearssl = _extract_bearssl(work)

            # Wrap slave_peer.h with ARM inline asm stripped
            z72_host_harness.write_wrapped_source(
                "extensions/sdk/abi/slave_peer.h",
                work / "slave_peer.h",
                strip_asm=True,
            )

            # Wrap send_slave.c to hook 48 MHz counter asm on host
            z72_host_harness.write_wrapped_source(
                "extensions/plugins/android_mta/send_slave.c",
                work / "send_slave_ut.c",
                transforms=[
                    lambda t: re.sub(r'__asm__\s+volatile\("mrs[^;]+;', "mode = 0x13u;", t),
                    lambda t: re.sub(r'__asm__\s+volatile\("mrc[^;]+;', "midr = 0x4100c070u;", t),
                    lambda t: re.sub(
                        r'__asm__\s+volatile\("isb\\n\\tmrrc[^;]+;',
                        "low = mock_slave_counter_48mhz; high = 0u; (void)high;",
                        t,
                    ),
                ],
            )

            # Wrap send_record.c to count br_sslrec_out_gcm_vtable.init calls and allow host pull_plaintext
            z72_host_harness.write_wrapped_source(
                "extensions/plugins/android_mta/send_record.c",
                work / "send_record_ut.c",
                transforms=[
                    (
                        "br_sslrec_out_gcm_vtable.init(",
                        "(++mock_gcm_init_calls, br_sslrec_out_gcm_vtable.init)(",
                    ),
                    # On host, map source_alias directly from our test buffer (bypass hardcoded 0x41600000 check)
                    (
                        "source<MTA_TLS_MASTER_ALIAS+(MTA_TLS_MASTER_SHARED-MTA_TLS_MASTER_RAM) ||\n"
                        "        source>MTA_TLS_MASTER_ALIAS+(MTA_TLS_MASTER_LIMIT-MTA_TLS_MASTER_RAM)-span",
                        "0\n        /* host test buffer */",
                    ),
                    # Rename memcpy/memset in send_record.c to avoid colliding with CRT shims
                    ("void *memcpy(", "static void *sr_memcpy("),
                    ("void __aeabi_memcpy(", "static void sr_aeabi_memcpy("),
                    ("void *memset(", "static void *sr_memset("),
                    ("(void)memcpy(", "(void)sr_memcpy("),
                ],
            )

            harness = r"""
#include "z72_test.h"
#include "send_peer.h"

static unsigned int mock_slave_counter_48mhz = 1000000u;
static int mock_gcm_init_calls = 0;

#include "send_record_ut.c"
#include "send_slave_ut.c"

static _Alignas(64) unsigned char host_plaintext_slot[MTA_TLS_HEADROOM + MTA_TLS_RECORD_BYTES + MTA_TLS_TAG_BYTES + 64];

static void submit_slave_record(unsigned int gen, unsigned int seq_lo,
                                const unsigned char key[16], const unsigned char iv[4],
                                unsigned char fill) {
    memset(host_plaintext_slot + MTA_TLS_HEADROOM, fill, MTA_TLS_RECORD_BYTES);
    struct mta_tls_record_request *r = &mta_tls_slave_mailbox.record.request;
    r->type = 23u;
    r->version = 0x0303u;
    r->bytes = MTA_TLS_RECORD_BYTES;
    r->sequence_lo = seq_lo;
    r->sequence_hi = 0u;
    memcpy(r->key, key, 16);
    memcpy(r->iv, iv, 4);
    r->use_slave = 1u;
    r->check_crc = 1u;
    r->crc = mta_photo_crc(host_plaintext_slot + MTA_TLS_HEADROOM, MTA_TLS_RECORD_BYTES);
    r->source_alias = (unsigned int)(uintptr_t)host_plaintext_slot;
    r->generation = gen;
}

Z72_TEST(test_slave_burst_window_idles_to_zero_and_caches_aes_key_schedule) {
    mta_tls_slave_init();
    mock_gcm_init_calls = 0;
    const unsigned char key[16] = { 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16 };
    const unsigned char iv[4] = { 0xa1, 0xb2, 0xc3, 0xd4 };

    /* Session 0 (idle): MUST return 0 so subject_af_slave sleeps in tk_slp_tsk(-1) */
    mta_tls_slave_mailbox.session = 0u;
    Z72_ASSERT_EQ(mta_tls_slave_service(), 0);

    /* Session 1 opens: acknowledges session and returns 1 briefly during burst window */
    mta_tls_slave_mailbox.session = 1u;
    Z72_ASSERT_EQ(mta_tls_slave_service(), 1);
    Z72_ASSERT_EQ(mta_tls_slave_mailbox.acknowledged, 1u);

    /* Advance 48 MHz counter past 20 ms (25 ms = 1,200,000 ticks) with NO records:
     * MUST return 0 so Slave enters tk_slp_tsk(-1) instead of 1,000 Hz busy-poll! */
    mock_slave_counter_48mhz += 25u * 48000u;
    Z72_ASSERT_EQ(mta_tls_slave_service(), 0);

    /* Process 4 consecutive 16 KiB records in Session 1:
     * AES key schedule + GHASH H-table MUST be initialized ONLY ONCE! */
    for (unsigned int i = 1u; i <= 4u; ++i) {
        submit_slave_record(i, i, key, iv, (unsigned char)(0x30u + i));
        int busy = mta_tls_slave_service();
        Z72_ASSERT_EQ(busy, 1);
        Z72_ASSERT_EQ(mta_tls_slave_mailbox.record.reply.generation, i);
        Z72_ASSERT_EQ(mta_tls_slave_mailbox.record.reply.integrity, MTA_INTEGRITY_OK);
        Z72_ASSERT_EQ(mta_tls_slave_mailbox.record.reply.bytes,
                      MTA_TLS_RECORD_BYTES + MTA_TLS_HEADER_BYTES + MTA_TLS_TAG_BYTES);
    }
    Z72_ASSERT_EQ(mock_gcm_init_calls, 1);

    /* Verify ciphertext/tag of record 4 matches independent BearSSL reference encryption! */
    br_sslrec_gcm_context ref;
    br_sslrec_out_gcm_vtable.init(&ref.vtable.out, &br_aes_ct_ctr_vtable, key, 16, br_ghash_ctmul, iv);
    ref.seq = 4u;
    unsigned char ref_buf[MTA_TLS_HEADROOM + MTA_TLS_RECORD_BYTES + MTA_TLS_TAG_BYTES];
    memset(ref_buf + MTA_TLS_HEADROOM, 0x34u, MTA_TLS_RECORD_BYTES);
    size_t ref_len = MTA_TLS_RECORD_BYTES;
    unsigned char *ref_out = br_sslrec_out_gcm_vtable.inner.encrypt(
        (const br_sslrec_out_class **)&ref.vtable.out, 23, 0x0303u, ref_buf + MTA_TLS_HEADROOM, &ref_len);
    Z72_ASSERT_EQ(ref_len, MTA_TLS_RECORD_BYTES + MTA_TLS_HEADER_BYTES + MTA_TLS_TAG_BYTES);
    Z72_ASSERT_MEM_EQ(mta_tls_slave_mailbox.record.data + MTA_TLS_HEADROOM - MTA_TLS_HEADER_BYTES,
                      ref_out, ref_len);

    /* Close session (1 -> 0): MUST clear cached record_cipher and return 0! */
    mta_tls_slave_mailbox.session = 0u;
    Z72_ASSERT_EQ(mta_tls_slave_service(), 0);
    Z72_ASSERT_EQ(record_cipher.initialized, 0u);

    /* New session 2 with same key re-initializes cleanly (init_calls becomes 2) */
    mta_tls_slave_mailbox.session = 2u;
    submit_slave_record(5u, 1u, key, iv, 0x55u);
    Z72_ASSERT_EQ(mta_tls_slave_service(), 1);
    Z72_ASSERT_EQ(mock_gcm_init_calls, 2);
}

int main(void) {
    Z72_RUN(test_slave_burst_window_idles_to_zero_and_caches_aes_key_schedule);
    return z72_test_summary();
}
"""
            ok, out = _run_c_harness(
                work,
                "mta_slave",
                harness,
                includes=[work, MTA_DIR, bearssl / "inc", bearssl / "src"],
                defines=["Z72_MTA_TLS_SLAVE=1", "Z72_SUBJECT_AF_SLAVE=1"],
            )
            self.assertTrue(ok, f"Item 9a/9d (send_slave + send_record cache) failed:\n{out}")

    def test_09b_mta_peer_doorbell_and_main_control_zero_hz(self) -> None:
        with tempfile.TemporaryDirectory(prefix="z72-mta-peer-") as tmp:
            work = Path(tmp)
            # 1. Wrap slave_peer.h for host
            z72_host_harness.write_wrapped_source(
                "extensions/sdk/abi/slave_peer.h",
                work / "slave_peer.h",
                strip_asm=True,
                transforms=[
                    (
                        "((int (*)(uint32_t,uint32_t,uint32_t,const void *))0x10388667u)",
                        "mock_slave_doorbell",
                    ),
                ],
            )

            # 2. Wrap send_peer.c for host
            z72_host_harness.write_wrapped_source(
                "extensions/plugins/android_mta/send_peer.c",
                work / "send_peer_ut.c",
                transforms=[
                    (
                        "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))",
                        "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))mock_peer_call(a))",
                    ),
                    (
                        "source<MTA_TLS_MASTER_SHARED || source>MTA_TLS_MASTER_LIMIT-sizeof(slot->data)",
                        "0",
                    ),
                ],
            )

            # 3. Wrap send_main.c for control() 0 Hz test
            z72_host_harness.write_wrapped_source(
                "extensions/plugins/android_mta/send_main.c",
                work / "send_main_ctrl_ut.c",
                strip_asm=True,
                transforms=[
                    (
                        "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))",
                        "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))mock_main_ctrl_call(a))",
                    ),
                    (
                        "static void control(void *argument)\n{\n    (void)argument;\n    for (;;) {",
                        "static void control(void *argument)\n{\n    (void)argument;\n    for (; ctrl_steps-- > 0; ) {",
                    ),
                ],
            )
            (work / "wireless_offsets.h").write_text(
                "#define Z72_AUX_MTA_SENDER_SCAN_START 0u\n"
                "#define Z72_AUX_MTA_SENDER_REQUEST 1u\n"
                "#define Z72_AUX_MTA_SENDER_REPORT 2u\n"
                "#define Z72_AUX_MTA_SENDER_DATA 3u\n",
                encoding="utf-8",
            )
            z72_host_harness.write_wrapped_source(
                "extensions/sdk/core/task_wake.h",
                work / "task_wake.h",
                transforms=[
                    ("((void (*)(z72_u32 *))0x10361083u)", "mock_ev_create"),
                    ("((void (*)(z72_u32 *,z72_u32))0x103610cdu)", "mock_ev_set"),
                    ("((void (*)(z72_u32 *,z72_u32))0x103610d3u)", "mock_ev_clr"),
                    ("((void (*)(z72_u32 *,z72_u32,z72_u32 *))0x103610dbu)", "mock_ev_wait"),
                    ("((int (*)(z72_u32 *,z72_u32,z72_u32 *,z72_u32))0x10361117u)", "mock_ev_twait"),
                    ("((void (*)(z72_u32))0x103dc539u)", "mock_ctrl_pause"),
                ],
            )

            harness = r"""
#include "z72_test.h"
static int doorbell_calls = 0;
static uint32_t doorbell_last_cmd = 0;
static int mock_slave_doorbell(uint32_t res, uint32_t cmd, uint32_t a, const void *b) {
    (void)res;(void)a;(void)b;
    doorbell_calls++;
    doorbell_last_cmd = cmd;
    return 0;
}
#include "slave_peer.h"
#include "send_peer.h"
#include "send_main.h"
#include "diagnostics.h"

static void mock_noop_cache(const void *p, uint32_t n) { (void)p;(void)n; }
static void mock_peer_memcpy(void *d, const void *s, uint32_t n) { memcpy(d, s, n); }
static void *mock_peer_call(uint32_t a) {
    if (a == 0x10360facu) return (void *)mock_peer_memcpy;
    return (void *)mock_noop_cache;
}

int mta_tls_process_record(struct mta_tls_mailbox *m, unsigned int *l) { (void)m;(void)l; return 0; }
void mta_tls_reply(struct mta_tls_mailbox *m, unsigned int g, unsigned int b, unsigned int i) {
    (void)m;(void)g;(void)b;(void)i;
}

#include "send_peer_ut.c"

/* Now include send_main.c for control() 0 Hz test */
#undef CALL
static int ctrl_steps = 0;
static int ctrl_pause_calls = 0;
static int ctrl_ev_wait_forever_calls = 0;
static int ctrl_ev_set_calls = 0;

static void mock_ev_create(z72_u32 *e) { *e = 1u; }
static void mock_ev_set(z72_u32 *e, z72_u32 b) { (void)e;(void)b; ctrl_ev_set_calls++; }
static void mock_ev_clr(z72_u32 *e, z72_u32 b) { (void)e;(void)b; }
static void mock_ev_wait(z72_u32 *e, z72_u32 b, z72_u32 *o) {
    (void)e; ctrl_ev_wait_forever_calls++; if (o) *o = b;
}
static int mock_ev_twait(z72_u32 *e, z72_u32 b, z72_u32 *o, z72_u32 ms) {
    (void)e;(void)b;(void)o;(void)ms; return 0;
}
static void mock_ctrl_pause(z72_u32 ms) { (void)ms; ctrl_pause_calls++; }
static z72_u32 mock_zero(void) { return 0; }
static void *mock_main_ctrl_call(z72_u32 a) {
    if (a == 0x103dc539u) return (void *)mock_ctrl_pause;
    return (void *)mock_zero;
}
void *z72_wireless_shared(z72_u32 o) { (void)o; return NULL; }
int mta_photo_open(struct mta_photo_file *p, u32 i, char n[MTA_SEND_NAME_BYTES + 1]) { (void)p;(void)i;(void)n; return 0; }
int mta_photo_read_chunk(struct mta_photo_file *p, void *b, u32 c, u32 n) { (void)p;(void)b;(void)c;(void)n; return 0; }
int mta_photo_close(struct mta_photo_file *p) { (void)p; return 1; }
unsigned int mta_tls_crypto_ms(void) { return 0; }
void mta_tls_clear_records(void) {}
void z72_diagnostics_u32(struct z72_diagnostic_log *l, const char *k, z72_u32 v) { (void)l;(void)k;(void)v; }

#include "send_main_ctrl_ut.c"

static struct mta_tls_peer_mailbox mock_remote;
static struct mta_tls_mailbox mock_slots[MTA_TLS_SLOTS];

Z72_TEST(test_send_peer_notifies_slave_on_record_submit_and_close) {
    memset(&mock_remote, 0, sizeof(mock_remote));
    memset(mock_slots, 0, sizeof(mock_slots));
    doorbell_calls = 0;

    struct mta_tls_peer peer = {0};
    peer.remote = &mock_remote;
    peer.session = 1u;
    peer.state = MTA_PEER_READY;
    peer.wake_supported = 1;

    mock_slots[1].request.generation = 1u;
    mock_slots[1].request.use_slave = 1u;
    mock_slots[1].request.bytes = MTA_TLS_RECORD_BYTES;

    u32 last[MTA_TLS_SLOTS] = { 0, 0, 0 };
    mta_tls_dispatch(&peer, mock_slots, last, 500u);

    Z72_ASSERT_EQ(peer.pending_slot, 1u);
    /* MUST wake Slave via z72_slave_peer_notify() when submitting a record! */
    Z72_ASSERT_GE(doorbell_calls, 1);
    Z72_ASSERT_EQ(doorbell_last_cmd, Z72_SLAVE_WAKE_COMMAND);

    /* Closing peer also wakes Slave so it immediately clears cached AES key schedule */
    int before_close = doorbell_calls;
    mta_tls_peer_close(&peer);
    Z72_ASSERT_GT(doorbell_calls, before_close);
}

Z72_TEST(test_send_main_control_zero_hz_idle_and_signaled_on_start) {
    /* Idle control(): MUST wait in Z72_WAKE_FOREVER with ZERO pause(100) polls! */
    request_start = 0u;
    ctrl_pause_calls = 0;
    ctrl_ev_wait_forever_calls = 0;
    ctrl_ev_set_calls = 0;
    worker_started = 1u; /* Pretend task already spawned */
    /* Ensure event flag is initialized if present */
    phase = SEND_DONE;
    u32 id = 1u;
    Z72_ASSERT_EQ(mta_sender_start_batch(&id, 1u), 1);
    Z72_ASSERT_GE(ctrl_ev_set_calls, 1);

    request_start = 0u;
    ctrl_steps = 1;
    control(NULL);
    Z72_ASSERT_EQ(ctrl_pause_calls, 0);
    Z72_ASSERT_EQ(ctrl_ev_wait_forever_calls, 1);
}

int main(void) {
    Z72_RUN(test_send_peer_notifies_slave_on_record_submit_and_close);
    Z72_RUN(test_send_main_control_zero_hz_idle_and_signaled_on_start);
    return z72_test_summary();
}
"""
            ok, out = _run_c_harness(
                work,
                "mta_peer",
                harness,
                includes=[work, MTA_DIR, NET_DIR],
                flags=["-Wno-sign-compare"],
            )
            self.assertTrue(ok, f"Item 9b/9c (send_peer doorbell + send_main 0Hz) failed:\n{out}")

    def test_10_arm_codegen_and_stack_usage(self) -> None:
        """Verify ARM926 / Cortex-A7 Slave / Cortex-A9 Main compilation & bounded stack frames."""
        # 1. Cortex-A7 Slave: send_slave.c (uses 48 MHz mrrc p15,0,...,c14 & clears records)
        slave_res = z72_test_arm.compile_arm_object(
            "extensions/plugins/android_mta/send_slave.c",
            target="slave",
            defines=("Z72_MTA_TLS_SLAVE=1",),
            include_dirs=(MTA_DIR,),
        )
        self.assertIn("mta_tls_slave_service", slave_res.stack_usage)
        self.assertLessEqual(slave_res.stack_usage["mta_tls_slave_service"].bytes, 128)
        self.assertTrue(
            slave_res.has_instruction(r"\bmrrc\s+p15", "mta_tls_slave_service"),
            "Expected 48 MHz counter mrrc p15 in mta_tls_slave_service",
        )

        # 2. ARM926: wireless_aux.c, send_gatt_read.c, send_gatt.c, ftp_upload/auxiliary.c
        waux_res = z72_test_arm.compile_arm_object(
            "extensions/sdk/network/wireless_aux.c",
            target="aux",
        )
        self.assertLessEqual(waux_res.stack_usage["wifi_aux_init"].bytes, 64)
        self.assertIn("aux_watch_task", waux_res.stack_usage)
        self.assertLessEqual(waux_res.stack_usage["aux_watch_task"].bytes, 128)

        gr_res = z72_test_arm.compile_arm_object(
            "extensions/plugins/android_mta/send_gatt_read.c",
            target="aux",
            include_dirs=(MTA_DIR,),
        )
        self.assertIn("mta_send_read_restore", gr_res.defined_symbols())
        self.assertLessEqual(gr_res.stack_usage["mta_send_read_characteristic"].bytes, 128)

        ftp_aux_res = z72_test_arm.compile_arm_object(
            "extensions/plugins/ftp_upload/auxiliary.c",
            target="aux",
            include_dirs=(FTP_DIR,),
        )
        self.assertIn("ftp_task", ftp_aux_res.stack_usage)
        # transfer() with struct ftp_control (524 B) inlines into ftp_task on 16 KiB ftp_stack
        self.assertLessEqual(ftp_aux_res.stack_usage["ftp_task"].bytes, 1024)

        with tempfile.TemporaryDirectory(prefix="z72-arm-mta-") as tmp:
            bearssl = _extract_bearssl(Path(tmp))
            aux_res = z72_test_arm.compile_arm_object(
                "extensions/plugins/android_mta/send_aux.c",
                target="aux",
                include_dirs=(MTA_DIR, MTA_DIR / "freestanding", bearssl / "inc"),
            )
            self.assertIn("mta_sender_scan_start", aux_res.stack_usage)
            self.assertLessEqual(aux_res.stack_usage["mta_sender_scan_start"].bytes, 128)

            sr_res = z72_test_arm.compile_arm_object(
                "extensions/plugins/android_mta/send_record.c",
                target="slave",
                defines=("Z72_MTA_TLS_SLAVE=1",),
                include_dirs=(MTA_DIR, MTA_DIR / "freestanding", bearssl / "inc", bearssl / "src"),
            )
            self.assertIn("mta_tls_process_record", sr_res.stack_usage)
            self.assertLessEqual(sr_res.stack_usage["mta_tls_process_record"].bytes, 512)
            # Verify mta_tls_process_record no longer calls mta_tls_clear_records per record!
            self.assertFalse(
                sr_res.has_instruction(r"\bbl\b.*mta_tls_clear_records", "mta_tls_process_record"),
                "send_record.c:mta_tls_process_record must not clear record_cipher after every record",
            )


if __name__ == "__main__":
    unittest.main()
