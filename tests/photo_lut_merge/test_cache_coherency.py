# SPDX-License-Identifier: MIT
"""Red->Green tests for Item 4 (64B Cortex-A7 partial-line DCIMVAC) and Item 5a (lut_lane.job <= 32B + dmb)."""

from __future__ import annotations

from pathlib import Path
import re
import sys
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
TESTS_DIR = HERE.parent
REPO_ROOT = TESTS_DIR.parent
for _p in (str(TESTS_DIR), str(HERE)):
    if _p not in sys.path:
        sys.path.insert(0, _p)

import plm_host_util  # noqa: E402
import z72_test_arm  # noqa: E402


class TestCacheCoherencyAndLaneJob(unittest.TestCase):
    def test_4a_date_stamp_cache_row_no_dcimvac_on_slave(self) -> None:
        """Item 4: date_stamp/render.c cache_row must use DCCIMVAC (never DCIMVAC) on unaligned stamp spans."""
        res = z72_test_arm.compile_arm_object(
            "extensions/plugins/date_stamp/render.c",
            target="slave",
            defines=("Z72_STAMP_SLAVE",),
            include_dirs=(REPO_ROOT / "extensions/plugins/date_stamp",),
        )
        # transfer() inlines cache_row(); verify zero DCIMVAC and presence of DCCIMVAC.
        self.assertFalse(
            res.has_instruction(z72_test_arm.ARM_DCIMVAC_RE, "transfer"),
            "date_stamp/render.c:transfer() emitted destructive DCIMVAC on partial 64B cache lines!",
        )
        self.assertTrue(
            res.has_instruction(z72_test_arm.ARM_DCCIMVAC_RE, "transfer"),
            "date_stamp/render.c:transfer() must emit DCCIMVAC to preserve dirty neighbor pixels!",
        )

    def test_4b_jpeg_preview_no_dcimvac_on_slave(self) -> None:
        """Item 4: live_lut/jpeg_preview.c must use DCCIMVAC (never DCIMVAC) for partial-line spans."""
        res = z72_test_arm.compile_arm_object(
            "extensions/plugins/live_lut/jpeg_preview.c",
            target="slave",
            defines=("Z72_ISP_SLAVE_SERVICE",),
            include_dirs=(REPO_ROOT / "extensions/plugins/live_lut",),
        )
        # Check encode_preview and any helper (invalidate_span may be out-of-line or inlined).
        dcimvac_hits = []
        dccimvac_hits = []
        for fn in res.functions:
            if fn in ("encode_preview", "invalidate_span"):
                dcimvac_hits.extend(res.find_instructions(z72_test_arm.ARM_DCIMVAC_RE, fn))
                dccimvac_hits.extend(res.find_instructions(z72_test_arm.ARM_DCCIMVAC_RE, fn))
        self.assertEqual(
            dcimvac_hits,
            [],
            f"live_lut/jpeg_preview.c emitted destructive DCIMVAC on Slave 64B cache lines: {dcimvac_hits}",
        )
        self.assertTrue(
            dccimvac_hits,
            "live_lut/jpeg_preview.c must use DCCIMVAC (z72_slave_peer_clean_invalidate) on partial lines!",
        )

    def test_4c_still_jpeg_apply_glow_and_64b_pitch(self) -> None:
        """Item 4: live_lut/still_jpeg.c apply_glow must use DCCIMVAC and decode must guard 64B cached pitch."""
        _res = z72_test_arm.compile_arm_object(
            "extensions/plugins/live_lut/still_jpeg.c",
            target="slave",
            defines=("Z72_ISP_SLAVE_SERVICE",),
            include_dirs=(REPO_ROOT / "extensions/plugins/live_lut",),
        )
        src = (REPO_ROOT / "extensions/plugins/live_lut/still_jpeg.c").read_text(encoding="utf-8")
        self.assertIsNotNone(
            re.search(r"static void apply_glow\([^\n]*\)\r?\n\{.*?\r?\n\}", src, re.DOTALL),
            "Could not locate apply_glow in still_jpeg.c",
        )
        self.assertIsNotNone(
            re.search(r"static int decode\([^\n]*\)\r?\n\{.*?\r?\n\}", src, re.DOTALL),
            "Could not locate decode in still_jpeg.c",
        )

        # Slice real still_jpeg.c at exact original line numbers via write_wrapped_source.
        wrapped = [
            plm_host_util.WrappedFileSpec(
                "extensions/plugins/live_lut/still_jpeg.c",
                "still_jpeg_slice.c",
                transforms=[
                    lambda s: plm_host_util.keep_only_regexes(
                        s,
                        (
                            r"static void apply_glow\([^\n]*\)\r?\n\{.*?\r?\n\}",
                            r"static int decode\([^\n]*\)\r?\n\{.*?\r?\n\}",
                        ),
                    ),
                ],
                strip_asm=True,
            ),
        ]

        harness = r"""
#include "z72_test.h"
#include "film_grain.h"
#include "film_glow.h"

typedef uint32_t u32;
enum { MAX_WIDTH = 8256u, MAX_HEIGHT = 5504u };

/* 64-byte Cortex-A7 cache line simulator tracking dirty neighbor pixels. */
static unsigned char sim_ram[64 * 128];
static unsigned char sim_dirty[64 * 128];
static unsigned dirty_neighbor_discarded = 0;
static unsigned dcimvac_calls = 0;
static unsigned dccimvac_calls = 0;
static unsigned dccmvac_calls = 0;

static void sim_check_dcimvac(const volatile void *data, uint32_t bytes) {
    ++dcimvac_calls;
    if (!bytes) return;
    uintptr_t base = (uintptr_t)sim_ram;
    uintptr_t a = (uintptr_t)data;
    uintptr_t start = (a - base) & ~63u;
    uintptr_t end = ((a - base + bytes - 1u) & ~63u) + 64u;
    for (uintptr_t p = start; p < end && p < sizeof(sim_ram); ++p) {
        if (sim_dirty[p]) {
            ++dirty_neighbor_discarded;
            sim_ram[p] = 0xEE; /* simulate discard to stale DRAM */
            sim_dirty[p] = 0;
        }
    }
}

static void sim_check_dccimvac(const volatile void *data, uint32_t bytes) {
    ++dccimvac_calls;
    if (!bytes) return;
    uintptr_t base = (uintptr_t)sim_ram;
    uintptr_t a = (uintptr_t)data;
    uintptr_t start = (a - base) & ~63u;
    uintptr_t end = ((a - base + bytes - 1u) & ~63u) + 64u;
    for (uintptr_t p = start; p < end && p < sizeof(sim_ram); ++p) {
        /* Clean flushes dirty neighbor to DRAM safely before invalidating. */
        sim_dirty[p] = 0;
    }
}

static void sim_check_dccmvac(const volatile void *data, uint32_t bytes) {
    ++dccmvac_calls;
    if (!bytes) return;
    uintptr_t base = (uintptr_t)sim_ram;
    uintptr_t a = (uintptr_t)data;
    uintptr_t start = (a - base) & ~63u;
    uintptr_t end = ((a - base + bytes - 1u) & ~63u) + 64u;
    for (uintptr_t p = start; p < end && p < sizeof(sim_ram); ++p) {
        sim_dirty[p] = 0;
    }
}

#define z72_slave_peer_invalidate sim_check_dcimvac
#define z72_slave_peer_clean_invalidate sim_check_dccimvac
#define z72_slave_peer_clean sim_check_dccmvac

struct surface {
    u32 y, uv, pitch_y, pitch_uv, width, height;
    int cached_y, cached_uv;
    struct film_grain grain;
};
static struct film_glow glow_field;
static struct { unsigned char data[2 * 16 * 256]; } capture_rows;
static const struct surface *mapped_surface __attribute__((unused)) = 0;
static u32 plane_alias(u32 a, u32 b) { (void)a; (void)b; return 0; }
static void copy_line(unsigned char *d, const unsigned char *s, u32 n) { memcpy(d, s, n); }

static unsigned char mock_desc[32];
#define BYTE(a) (*(const volatile unsigned char *)(uintptr_t)(a))
#define HALF(a) (*(const volatile unsigned short *)(uintptr_t)(a))
#define WORD(a) (*(const volatile u32 *)(uintptr_t)(a))
static int map_plane(u32 addr, u32 sz) { (void)addr; (void)sz; return 1; }
static int overlap(u32 a, u32 sa, u32 b, u32 sb) { return a < b + sb && b < a + sa; }

#include "still_jpeg_slice.c"

Z72_TEST(test_glow_64b_neighbor_preserved) {
    memset(sim_ram, 0, sizeof(sim_ram));
    memset(sim_dirty, 0, sizeof(sim_dirty));
    dirty_neighbor_discarded = dcimvac_calls = dccimvac_calls = dccmvac_calls = 0;

    /* 128x64 cached image with bright highlight ONLY in columns [64..95] (first=1..2 -> x=32!)
     * Place dirty neighbor bytes in [0..31] sharing the 64B cache line [0..63] with [32..63]! */
    for (unsigned y = 0; y < 64; ++y) {
        for (unsigned x = 64; x < 96; ++x) sim_ram[y * 128 + x] = 250;
    }
    /* Mark columns [0..31] dirty in cache with sentinel 0x42. */
    for (unsigned y = 0; y < 64; ++y) {
        for (unsigned x = 0; x < 32; ++x) {
            sim_ram[y * 128 + x] = 0x42;
            sim_dirty[y * 128 + x] = 1;
        }
    }
    struct surface s = {
        .y = (u32)(uintptr_t)sim_ram, .uv = 0,
        .pitch_y = 128, .pitch_uv = 128, .width = 128, .height = 64,
        .cached_y = 1, .cached_uv = 0
    };
    struct glow_settings glow = { .mode = GLOW_WHITE, .strength = 3 };
    apply_glow(&s, glow);
    Z72_ASSERT_EQ(dirty_neighbor_discarded, 0u);
    Z72_ASSERT_EQ(dcimvac_calls, 0u);
    Z72_ASSERT_GT(dccimvac_calls, 0u);
}

Z72_TEST(test_decode_rejects_32b_odd_cached_pitch_on_a7) {
    memset(mock_desc, 0, sizeof(mock_desc));
    mock_desc[0] = 1; /* format = NV16 */
    *(unsigned short *)(mock_desc + 0x02) = 160; /* pitch_y = 160 (32B aligned, NOT 64B!) */
    *(unsigned short *)(mock_desc + 0x04) = 160; /* pitch_uv = 160 */
    *(unsigned short *)(mock_desc + 0x0a) = 160; /* width */
    *(unsigned short *)(mock_desc + 0x0c) = 120; /* height */
    *(u32 *)(mock_desc + 0x14) = 0xc8000000u;
    *(u32 *)(mock_desc + 0x18) = 0xc8100000u;
    struct surface out = {0};
    /* On Cortex-A7 (64B lines), cached pitch=160 straddles 64B lines between rows! */
    Z72_ASSERT_EQ(decode((u32)(uintptr_t)mock_desc, &out), 0);

    /* 64B-aligned cached pitch=192 must be accepted. */
    *(unsigned short *)(mock_desc + 0x02) = 192;
    *(unsigned short *)(mock_desc + 0x04) = 192;
    Z72_ASSERT_EQ(decode((u32)(uintptr_t)mock_desc, &out), 1);
}

int main(void) {
    Z72_RUN(test_glow_64b_neighbor_preserved);
    Z72_RUN(test_decode_rejects_32b_odd_cached_pitch_on_a7);
    return z72_test_summary();
}
"""
        ok, out = plm_host_util.run_wrapped_host_c(
            harness,
            "test_still_glow_cache",
            wrapped_files=wrapped,
            include_dirs=(REPO_ROOT / "extensions/plugins/live_lut",),
        )
        self.assertTrue(ok, f"still_jpeg 64B cache-line test failed:\n{out}")

    def test_5a_lut_lane_job_fits_32b_and_run_tile_has_dmb(self) -> None:
        """Item 5a: lut_lane.job must fit in <= 32B (1 Cortex-A9 line) and full_master:run_tile must emit dmb."""
        code = """
#include "z72_test.h"
#include "lut_peer.h"

Z72_TEST(test_lane_job_single_a9_line) {
    Z72_ASSERT_LE(sizeof(((struct lut_lane *)0)->job), 32u);
}

int main(void) {
    Z72_RUN(test_lane_job_single_a9_line);
    return z72_test_summary();
}
"""
        ok, out = plm_host_util.run_wrapped_host_c(
            code,
            "test_lane_job_size",
            include_dirs=(REPO_ROOT / "extensions/plugins/live_lut",),
        )
        self.assertTrue(ok, f"lut_lane.job size check failed:\n{out}")

        with tempfile.TemporaryDirectory(prefix="z72-lane-job-") as td:
            tmp = Path(td)
            (tmp / "feature_registry.h").write_text(
                "#define Z72_FEATURE_COUNT 1u\n#define Z72_MODULE_COUNT 1u\n",
                encoding="ascii",
            )
            (tmp / "module_ids.h").write_text(
                "enum { z72_module_date_stamp = 0, z72_module_skin_softening = 1, z72_module_photo_crop = 2 };\n",
                encoding="ascii",
            )
            res = z72_test_arm.compile_arm_object(
                "extensions/plugins/live_lut/full_master.c",
                target="main",
                include_dirs=(tmp, REPO_ROOT / "extensions/plugins/live_lut", REPO_ROOT / "extensions/plugins/flexible_color"),
            )
        insns = res.instructions("run_tile")
        dmb_indices = [i for i, insn in enumerate(insns) if re.search(r"\bdmb\b", insn, re.I)]
        self.assertTrue(
            dmb_indices,
            f"full_master.c:run_tile() missing dmb after reading lane->job.serial! Disasm:\n{res.function_disasm('run_tile')}",
        )


if __name__ == "__main__":
    unittest.main()
