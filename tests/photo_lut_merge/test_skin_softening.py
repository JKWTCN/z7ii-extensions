# SPDX-License-Identifier: MIT
"""Red->Green tests for Item 7a (skin_softening/filter.c cached row buffering & bit-identical output)."""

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


class TestSkinSoftening(unittest.TestCase):
    def test_7a_arm_uses_burst_copy_and_cached_uv_out_buffers(self) -> None:
        """Item 7a: skin_softening/filter.c must buffer Y/UV rows in cached row buffers with burst copy."""
        for target in ("main", "slave"):
            res = z72_test_arm.compile_arm_object(
                "extensions/plugins/skin_softening/filter.c",
                target=target,
                include_dirs=(REPO_ROOT / "extensions/plugins/skin_softening",),
            )
            # Verify burst transfer instructions (ldmia/stmia) appear in filter.c for bulk Y/UV copies.
            self.assertTrue(
                res.has_instruction(z72_test_arm.ARM_LDMIA_RE)
                and res.has_instruction(z72_test_arm.ARM_STMIA_RE),
                f"skin_softening/filter.c ({target}) missing bulk ldmia/stmia row copy!",
            )
            # Verify cached row buffers (uv_row / out_row) are allocated in static BSS (not stack!).
            syms = res.defined_symbols()
            self.assertTrue(
                any("uv" in s and "row" in s for s in syms)
                and any("out" in s and "row" in s for s in syms),
                f"skin_softening/filter.c ({target}) missing cached uv_row/out_row buffers; symbols: {sorted(syms)}",
            )
            self.assertLessEqual(res.stack_usage["smooth"].bytes, 1024)

    def test_7a_bit_identical_output_on_real_filter(self) -> None:
        """Item 7a: buffered skin_softening/filter.c must produce 100% bit-identical output to reference."""
        src = (REPO_ROOT / "extensions/plugins/skin_softening/filter.c").read_text(encoding="utf-8")
        # Redirect ARM-only inline asm (udiv, mrrc, dsb) for host execution on x86.
        src = re.sub(
            r'__asm__\([^\n]*udiv[^\n]*\);',
            "result = numerator / denominator;",
            src,
        )
        src = re.sub(
            r'__asm__ volatile\([^\n]*mrrc[^\n]*\);',
            "low = ++mock_ticks; high = 0; (void)high;",
            src,
        )
        src = src.replace('__asm__ volatile("dsb sy" ::: "memory");', "(void)0;")
        src = src.replace('#include "slave_peer.h"', "/* mocked slave_peer.h */")

        harness = f"""
#include "z72_test.h"
#include "skin.h"
#include <stdint.h>

static uint32_t mock_ticks = 1000;
static void z72_slave_peer_invalidate(const volatile void *p, uint32_t n) {{ (void)p; (void)n; }}
static void z72_slave_peer_clean(const volatile void *p, uint32_t n) {{ (void)p; (void)n; }}
static void z72_slave_peer_clean_invalidate(const volatile void *p, uint32_t n) {{ (void)p; (void)n; }}

{src}

/* Exact original byte-by-byte reference algorithm for bit-identical verification. */
static int ref_smooth(unsigned char *img_y, const unsigned char *img_uv,
                      unsigned pitch_y, unsigned pitch_uv,
                      const struct z72_skin_faces *shot, u32 strength) {{
    struct region regions[Z72_SKIN_FACE_LIMIT];
    unsigned count = 0, top = FX_HEIGHT - HALO, bottom = HALO;
    for (u32 i = 0; i < shot->count; ++i) {{
        const struct z72_skin_face *s = &shot->face[i];
        struct region r;
        struct z72_skin_face *f = &r.face;
        f->x = (s->x * FX_WIDTH) / shot->width;
        f->y = (s->y * FX_HEIGHT) / shot->height;
        f->w = (s->w * FX_WIDTH * 2u) / (shot->width * 5u);
        f->h = (s->h * FX_HEIGHT * 2u) / (shot->height * 5u);
        r.scale_x = (1u << 20) / f->w;
        r.x.left = f->x > f->w + HALO ? f->x - f->w : HALO;
        r.top = f->y > f->h + HALO ? f->y - f->h : HALO;
        r.x.right = f->x + f->w < FX_WIDTH - HALO ? f->x + f->w : FX_WIDTH - HALO;
        r.bottom = f->y + f->h < FX_HEIGHT - HALO ? f->y + f->h : FX_HEIGHT - HALO;
        if (r.x.left >= r.x.right || r.top >= r.bottom) continue;
        if (r.top < top) top = r.top;
        if (r.bottom > bottom) bottom = r.bottom;
        unsigned pos = count++;
        while (pos && regions[pos - 1].x.left > r.x.left) {{ regions[pos] = regions[pos - 1]; --pos; }}
        regions[pos] = r;
    }}
    if (!count) return 0;
    static unsigned char ref_rows[2 * HALO + 1][FX_WIDTH];
    static const unsigned gain[] = {{0, 11, 21, 32}};
    unsigned changed = 0;
    for (unsigned y = top - HALO; y < bottom + HALO; ++y) {{
        unsigned char *line = img_y + y * pitch_y;
        unsigned char *cp = ref_rows[y % (2 * HALO + 1)];
        struct span spans[Z72_SKIN_FACE_LIMIT];
        unsigned copies = 0;
        for (unsigned i = 0; i < count; ++i) {{
            if (y < regions[i].top - HALO || y >= regions[i].bottom + HALO) continue;
            struct span halo = {{regions[i].x.left - HALO, regions[i].x.right + HALO}};
            copies = merge_span(spans, copies, halo);
        }}
        for (unsigned i = 0; i < copies; ++i)
            for (unsigned x = spans[i].left; x < spans[i].right; ++x) cp[x] = line[x];
        if (y < top + HALO) continue;
        unsigned cy = y - HALO;
        struct row_face active[Z72_SKIN_FACE_LIMIT];
        unsigned spans_count = 0, active_count = 0;
        for (unsigned i = 0; i < count; ++i) {{
            const struct z72_skin_face *f = &regions[i].face;
            unsigned dy = difference(cy, f->y);
            if (dy >= f->h || (cy <= f->y && dy < f->h / 2u)) continue;
            unsigned normal = (dy * 64u) / f->h;
            unsigned lip = cy > f->y + f->h / 3u ? f->w / 2u : 0;
            active[active_count++] = (struct row_face){{f->x, f->w, regions[i].scale_x, normal * normal, lip}};
            spans_count = merge_span(spans, spans_count, regions[i].x);
        }}
        if (!spans_count) continue;
        unsigned char *dst = img_y + cy * pitch_y;
        const unsigned char *uv = img_uv + cy * pitch_uv;
        const unsigned char *center = ref_rows[cy % (2 * HALO + 1)];
        const unsigned char *above = ref_rows[(cy - HALO) % (2 * HALO + 1)];
        unsigned row_changed = 0;
        for (unsigned sp = 0; sp < spans_count; ++sp) {{
            for (unsigned x = spans[sp].left; x < spans[sp].right; ++x) {{
                unsigned cb = uv[x & ~1u], cr = uv[x | 1u], p = center[x];
                if (cb < 78 || cb > 134 || cr < 132 || cr > 180 || p < 32 || p > 238) continue;
                unsigned weight = 0;
                for (unsigned i = 0; i < active_count; ++i) {{
                    const struct row_face *f = &active[i];
                    unsigned dx = difference(x, f->x);
                    if (dx >= f->w || dx < f->lip) continue;
                    unsigned normal = (dx * f->scale_x) >> 14;
                    unsigned radius = f->y2 + normal * normal;
                    unsigned feather = radius < 4096u ? (4096u - radius) / 64u : 0;
                    if (feather > weight) weight = feather;
                }}
                if (!weight) continue;
                unsigned a = above[x], b = cp[x], c = center[x - HALO], d = center[x + HALO];
                if (difference(a, p) > 18 || difference(b, p) > 18 || difference(c, p) > 18 || difference(d, p) > 18) continue;
                unsigned avg = (a + b + c + d + 2u) / 4u;
                unsigned blend = (difference(avg, p) * weight * gain[strength] + 1024u) / 2048u;
                if (!blend) continue;
                dst[x] = (unsigned char)(avg >= p ? p + blend : p - blend);
                row_changed = 1;
            }}
        }}
        changed |= row_changed;
    }}
    return changed != 0;
}}

/* Allocate a compact window inside a full-height logical frame using pitch=FX_WIDTH only for rows [0..255]
 * by placing two overlapping faces near the top (rows 10..200) so test stays <4 MiB RAM! */
static unsigned char y_dut[260 * FX_WIDTH];
static unsigned char y_ref[260 * FX_WIDTH];
static unsigned char uv_plane[260 * FX_WIDTH];

Z72_TEST(test_bit_identical_multi_face_all_strengths) {{
    /* Deterministic pseudo-random portrait texture with skin-tone & non-skin regions + edges */
    uint32_t rng = 0x12345678u;
    for (unsigned y = 0; y < 260; ++y) {{
        for (unsigned x = 0; x < FX_WIDTH; ++x) {{
            rng = rng * 1664525u + 1013904223u;
            /* Mix smooth skin gradients, fine texture (+/-12), and sharp edges (+/-40) */
            unsigned base = 135 + ((x / 17 + y / 13) % 24);
            int delta = ((rng >> 24) & 31) == 0 ? 35 : (int)((rng >> 24) % 17) - 8;
            int val = (int)base + delta;
            if (val < 10) val = 10;
            if (val > 245) val = 245;
            y_ref[y * FX_WIDTH + x] = (unsigned char)val;
        }}
        for (unsigned x = 0; x < FX_WIDTH; x += 2) {{
            rng = rng * 1664525u + 1013904223u;
            /* 80% skin-tone Cb [78..134], Cr [132..180], 20% non-skin */
            int is_skin = ((x / 64 + y / 16) % 5) != 0;
            uv_plane[y * FX_WIDTH + x]     = (unsigned char)(is_skin ? 95 + ((rng >> 24) % 30) : 50);
            uv_plane[y * FX_WIDTH + x + 1] = (unsigned char)(is_skin ? 145 + ((rng >> 16) % 25) : 200);
        }}
    }}

    /* Two overlapping faces + one near-border odd-x face within rows 0..240 of 5504 */
    struct z72_skin_faces faces = {{
        .width = 1920, .height = 1280, .count = 3,
        .face = {{
            {{ .x = 401, .y = 28, .w = 180, .h = 60 }},
            {{ .x = 463, .y = 31, .w = 175, .h = 58 }},
            {{ .x = 27,  .y = 24, .w = 91,  .h = 49 }},
        }}
    }};

    for (u32 strength = 1; strength <= 3; ++strength) {{
        memcpy(y_dut, y_ref, sizeof(y_dut));
        static unsigned char y_expected[260 * FX_WIDTH];
        memcpy(y_expected, y_ref, sizeof(y_expected));

        int expected_changed = ref_smooth(y_expected, uv_plane, FX_WIDTH, FX_WIDTH, &faces, strength);
        struct z72_skin_surface surf = {{
            .y = y_dut, .uv = uv_plane,
            .width = FX_WIDTH, .height = FX_HEIGHT,
            .pitch_y = FX_WIDTH, .pitch_uv = FX_WIDTH,
            .cached_y = 0, .cached_uv = 0,
        }};
        u32 elapsed = 0;
        enum z72_skin_result res = z72_skin_filter(&surf, &faces, strength, 0, 0, &elapsed);
        Z72_ASSERT_EQ(expected_changed, 1);
        Z72_ASSERT_EQ(res, SKIN_APPLIED);
        Z72_ASSERT_MEM_EQ(y_dut, y_expected, sizeof(y_dut));
    }}
}}

int main(void) {{
    Z72_RUN(test_bit_identical_multi_face_all_strengths);
    return z72_test_summary();
}}
"""
        toolchain = run_tests.detect_host_toolchain(default_arch="i686")
        with tempfile.TemporaryDirectory(prefix="z72-skin-test-") as td:
            tmp = Path(td)
            cfile = tmp / "test_skin_gen.c"
            cfile.write_text(
                f"/* z72-test: include={REPO_ROOT / 'extensions/plugins/skin_softening'} */\n" + harness,
                encoding="utf-8",
            )
            shim_cache = run_tests.WindowsUcrtShimCache(toolchain, tmp) if toolchain.kind == "llvm-ucrt" else None
            ok, _dt, out = run_tests.run_c_test(cfile, toolchain, shim_cache, tmp, timeout=30, arch_override="i686")
            self.assertTrue(ok, f"skin_softening bit-identical test failed:\n{out}")


if __name__ == "__main__":
    unittest.main()
