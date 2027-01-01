# SPDX-License-Identifier: MIT
"""Red -> Green tests for Items 3 (waveform), 6a, 8, and 9:
- Item 6a [P1 Bug]: new_horizon/display.c clear_footprint surface selection & surfaces[other].used invalidation
- Item 8 [P1 Perf]: new_horizon/display.c stationary paint short-circuit + precomputed colors + orientation==0 fast path
- Item 3 [P1 Bug]: histogram_horizon/waveform.c D-Cache invalidation on 0x14426 cached DMA buffers
- Item 9 [P1 Perf]: histogram_horizon waveform overhaul:
  - histogram.c bypasses blocking 0x106b8dcf / 0x1063d397 in Waveform mode
  - waveform.c 256-byte LUT (no /219 software division) + row-major memory iteration in portrait
  - rotation.c single cached RGBA buffer + 0x1034f9edu cache clean + 1x 0x105aa2dbu texture blit
"""

from __future__ import annotations

from pathlib import Path
import re
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import harness_common as hc  # noqa: E402


class TestNewHorizon(unittest.TestCase):
    def test_arm_compile(self) -> None:
        res = hc.compile_arm(
            "extensions/plugins/new_horizon/display.c",
            extra_includes=(hc.REPO_ROOT / "extensions/plugins/new_horizon",),
        )
        self.assertIn("paint", res.stack_usage)
        self.assertLessEqual(res.stack_usage["paint"].bytes, 256)

    def test_host_clear_surface_mismatch_and_stationary_vram_cache(self) -> None:
        src = (hc.REPO_ROOT / "extensions/plugins/new_horizon/display.c").read_text(encoding="utf-8")
        src = hc.redirect_raw_calls(hc.redirect_macros(hc.strip_arm_isms(src)))
        # Replace naked ARM trampoline for native_paint.
        src = src.replace(
            '__attribute__((naked,noinline,aligned(4))) static u32 native_paint(void)\n{\n    __asm__ volatile("push.w {r3-r9,lr}\\n ldr.w pc,[pc,#0]\\n .word 0x106f0175");\n}',
            "static u32 native_paint(void) { g_native_paint_calls++; return 0; }",
        )
        src = src.replace(
            '__attribute__((naked,noinline,aligned(4))) static u32 native_paint(void)\r\n{\r\n    __asm__ volatile("push.w {r3-r9,lr}\\n ldr.w pc,[pc,#0]\\n .word 0x106f0175");\r\n}',
            "static u32 native_paint(void) { g_native_paint_calls++; return 0; }",
        )
        # Redirect ROM palette & trig table loads through vmem_ptr.
        src = src.replace("((const u32 *)0x1092f3f0u)", "((const u32 *)vmem_ptr(0x1092f3f0u))")
        src = src.replace("((const short *)0x1094b1e0u)", "((const short *)vmem_ptr(0x1094b1e0u))")
        src = src.replace("((const short *)0x1094b4b0u)", "((const short *)vmem_ptr(0x1094b4b0u))")
        src = src.replace("(const volatile unsigned short *)(NATIVE_HORIZON+0x20)",
                          "(const volatile unsigned short *)vmem_ptr(NATIVE_HORIZON+0x20)")

        harness = r"""
#include "vmem_harness.h"

static u32 g_lcd_osd[720 * 480];
static u32 g_evf_osd[1024 * 768];
static unsigned short g_size[2] = {720, 480};
static u32 g_style = 1; /* HORIZON_TYPE_B */
static u32 g_orientation = 0;
static u32 g_clear_hook_calls = 0;
static u32 g_flush_calls = 0;
static u32 g_sync_calls = 0;
static u32 g_clean_widget_calls = 0;
static u32 g_native_paint_calls = 0;
static u32 g_native_clear_calls = 0;

/* Stubs for SDK helpers */
enum z72_inline_result { Z72_INLINE_BUSY = 0, Z72_INLINE_READY = 1 };
struct z72_inline_site { z72_u32 site, original, continuation, island; };
enum z72_inline_result z72_inline_call_install(const struct z72_inline_site *s, z72_u32 d) { (void)s; (void)d; return Z72_INLINE_READY; }
enum z72_inline_result z72_inline_entry_install(const struct z72_inline_site *s, z72_u32 d) { (void)s; (void)d; return Z72_INLINE_READY; }
#define Z72_INLINE_CALL_H
#define Z72_GRAPHICS_H
int z72_graphics_clear_lcd_backdrop(const short rect[4]) { (void)rect; return 0; }
z72_u32 z72_lcd_live_orientation(void) { return g_orientation; }
z72_u32 horizon_style(void) { return g_style; }

/* Forward declare clear_footprint for mock_hide_horizon */
static void clear_footprint(const short *rect, z72_u32 width);

static const unsigned short *mock_surface_size(z72_u32 a) { (void)a; return g_size; }
static volatile z72_u32 *mock_osd_alias(z72_u32 addr)
{
    if (addr == 0xbd300000u) return g_lcd_osd;
    if (addr == 0xbd800000u) return g_evf_osd;
    return 0;
}
static void mock_hide_horizon(void)
{
    g_clear_hook_calls++;
    static const short r[4] = {0, 0, 720, 480};
    clear_footprint(r, 720);
}
static void mock_sync(void) { g_sync_calls++; }
static void mock_flush(z72_u32 a) { (void)a; g_flush_calls++; }
static void mock_clean_widget(z72_u32 obj, z72_u32 dirty) { (void)obj; (void)dirty; g_clean_widget_calls++; }
static void mock_native_clear(const short *rect, z72_u32 w) { (void)rect; (void)w; g_native_clear_calls++; }

static void *harness_call(uint32_t addr)
{
    switch (addr) {
    case 0x10635147u: return (void *)mock_surface_size;
    case 0x103c5a7bu: return (void *)mock_osd_alias;
    case 0x106ef4dfu: return (void *)mock_hide_horizon;
    case 0x10635577u: return (void *)mock_sync;
    case 0x10637aa9u: return (void *)mock_flush;
    case 0x1063618bu: return (void *)mock_clean_widget;
    case 0x106ef499u: return (void *)mock_native_clear;
    default:
        fprintf(stderr, "Unexpected firmware call 0x%08x\n", addr);
        abort();
    }
}

#include "new_horizon_under_test.c"

static void setup_horizon_env(void)
{
    vmem_reset();
    memset(g_lcd_osd, 0, sizeof(g_lcd_osd));
    memset(g_evf_osd, 0, sizeof(g_evf_osd));
    memset(surfaces, 0, sizeof(surfaces));
    g_clear_hook_calls = 0;
    g_flush_calls = 0;
    g_sync_calls = 0;
    g_clean_widget_calls = 0;
    g_native_paint_calls = 0;
    g_native_clear_calls = 0;
    g_orientation = 0;
    g_style = HORIZON_TYPE_B;

    /* Palette entries at 0x1092f3f0 (4 distinct non-zero RGBA colors). */
    static u32 pal[0x300];
    memset(pal, 0, sizeof(pal));
    pal[0x2e1] = 0x202020c0u; /* RAIL */
    pal[0x2da] = 0x808080ffu; /* GUIDE */
    pal[0x2d7] = 0xffffff00u | 0xffu; /* MARK */
    pal[0x7d]  = 0x00ff00ffu; /* LEVEL */
    vmem_map_region(0x1092f3f0u, sizeof(pal), pal);

    /* Q8 cos/sin tables at 0x1094b1e0 and 0x1094b4b0. */
    static short cos_tbl[360], sin_tbl[360];
    for (int i = 0; i < 360; ++i) {
        double rad = (double)i * 3.14159265358979323846 / 180.0;
        cos_tbl[i] = (short)(cos(rad) * 256.0);
        sin_tbl[i] = (short)(sin(rad) * 256.0);
    }
    vmem_map_region(0x1094b1e0u, sizeof(cos_tbl), cos_tbl);
    vmem_map_region(0x1094b4b0u, sizeof(sin_tbl), sin_tbl);

    VMEM_BYTE(LIVE_SNAPSHOT + 0x19eu) = 3u;
    VMEM_BYTE(LIVE_SNAPSHOT + 0x1a6u) = 0u;
    VMEM_BYTE(NATIVE_HORIZON) = LCD_SCENE;
    VMEM_BYTE(0xb181da91u) = 0u;
    VMEM_WORD(NATIVE_OSD) = 0xbd300000u;
    VMEM_WORD(NATIVE_HORIZON + 4u) = 0xb1950000u;
    VMEM_BYTE(NATIVE_HORIZON + 0x26u) = 0u;
    VMEM_HALF(NATIVE_HORIZON + 0x20u) = 0u; /* roll */
    VMEM_HALF(NATIVE_HORIZON + 0x22u) = 0u; /* pitch_a */
    VMEM_HALF(NATIVE_HORIZON + 0x24u) = 0u; /* pitch_b */
    g_size[0] = 720; g_size[1] = 480;
}

Z72_TEST(test_clear_footprint_restores_even_when_scene_byte_already_switched)
{
    setup_horizon_env();
    /* Paint LCD horizon first. */
    Z72_ASSERT_EQ(paint(), 1u);
    Z72_ASSERT_GT(surfaces[0].used, 100u);

    /* Output switch: 0xb181da91u flips to 2 (EVF) while NATIVE_HORIZON is still LCD_SCENE (1)
     * and firmware calls clear_footprint() to clean up the outgoing LCD horizon. */
    VMEM_BYTE(0xb181da91u) = 2u;
    const short r[4] = {0, 0, 720, 480};
    clear_footprint(r, 720);

    /* Item 6a: MUST have restored pixels and cleared surfaces[0].used! */
    Z72_ASSERT_EQ(surfaces[0].used, 0u);
    u32 nonzero = 0;
    for (u32 i = 0; i < 720u * 480u; ++i) if (g_lcd_osd[i]) nonzero++;
    Z72_ASSERT_EQ(nonzero, 0u);
}

Z72_TEST(test_output_switch_invalidates_other_surface_used)
{
    setup_horizon_env();
    Z72_ASSERT_EQ(paint(), 1u);
    Z72_ASSERT_GT(surfaces[0].used, 100u);

    /* Switch directly to EVF and paint without clearing LCD first. */
    VMEM_BYTE(NATIVE_HORIZON) = EVF_SCENE;
    VMEM_BYTE(0xb181da91u) = 2u;
    VMEM_WORD(NATIVE_OSD) = 0xbd800000u;
    g_size[0] = 1024; g_size[1] = 768;
    Z72_ASSERT_EQ(paint(), 1u);

    /* Item 6a: surfaces[0].used MUST be invalidated when switching to EVF! */
    Z72_ASSERT_EQ(surfaces[0].used, 0u);
    Z72_ASSERT_GT(surfaces[1].used, 100u);
}

Z72_TEST(test_stationary_paint_short_circuits_vram_redraw)
{
    setup_horizon_env();
    g_style = HORIZON_TYPE_B;

    /* 10 consecutive paints at identical (roll=0, pitch=0, Type B, landscape). */
    for (int i = 0; i < 10; ++i) {
        Z72_ASSERT_EQ(paint(), 1u);
    }
    /* Item 8: Only the FIRST paint should run clear+draw+flush; the next 9 must short-circuit! */
    Z72_ASSERT_EQ(g_clear_hook_calls, 1u);
    Z72_ASSERT_EQ(g_flush_calls, 1u);
    Z72_ASSERT_EQ(g_clean_widget_calls, 10u);

    /* Changing roll angle by 2 degrees MUST trigger a repaint. */
    VMEM_HALF(NATIVE_HORIZON + 0x20u) = 2u;
    Z72_ASSERT_EQ(paint(), 1u);
    Z72_ASSERT_EQ(g_clear_hook_calls, 2u);
    Z72_ASSERT_EQ(g_flush_calls, 2u);

    /* External OSD clear (wiping VRAM without calling clear_footprint) MUST trigger a repaint! */
    memset(g_lcd_osd, 0, sizeof(g_lcd_osd));
    Z72_ASSERT_EQ(paint(), 1u);
    Z72_ASSERT_EQ(g_clear_hook_calls, 3u);
    Z72_ASSERT_EQ(g_flush_calls, 3u);
}

int main(void)
{
    Z72_RUN(test_clear_footprint_restores_even_when_scene_byte_already_switched);
    Z72_RUN(test_output_switch_invalidates_other_surface_used);
    Z72_RUN(test_stationary_paint_short_circuits_vram_redraw);
    return z72_test_summary();
}
"""
        ok, out = hc.run_host_harness(
            harness,
            files={"new_horizon_under_test.c": src},
            extra_includes=(hc.REPO_ROOT / "extensions/plugins/new_horizon",),
        )
        self.assertTrue(ok, f"new_horizon host test failed:\n{out}")


class TestHistogramWaveformOverhaul(unittest.TestCase):
    def test_arm_waveform_no_div_and_compile(self) -> None:
        for rel in (
            "extensions/plugins/histogram_horizon/histogram.c",
            "extensions/plugins/histogram_horizon/waveform.c",
            "extensions/plugins/histogram_horizon/rotation.c",
        ):
            res = hc.compile_arm(
                rel,
                extra_includes=(hc.REPO_ROOT / "extensions/plugins/histogram_horizon",),
            )
            self.assertGreater(len(res.stack_usage), 0)
            if rel.endswith("waveform.c"):
                # Must not call __aeabi_uidiv or use udiv for /219 in sample_frame/waveform_observe_frame!
                self.assertNotIn("__aeabi_uidiv", res.undefined_symbols(),
                                 "waveform.c must use 256-byte LUT instead of software division")
                self.assertFalse(res.has_instruction(r"\b[us]div\b"),
                                 "waveform.c must use 256-byte LUT instead of hardware/software division")

    def test_host_waveform_cache_inv_lut_and_row_major(self) -> None:
        wf_src = (hc.REPO_ROOT / "extensions/plugins/histogram_horizon/waveform.c").read_text(encoding="utf-8")
        wf_src = hc.redirect_raw_calls(hc.redirect_macros(hc.strip_arm_isms(wf_src)))
        # Instrument luma byte reads to prove strictly ascending row-major DRAM access order!
        wf_src = wf_src.replace(
            "(const volatile unsigned char *)(y+top*pitch+left)",
            "(const volatile unsigned char *)vmem_ptr(y+top*pitch+left)",
        )
        # Wrap luma pointer indexing through record_luma_read when present:
        # Handle both `line[offset]` (old) and `line[xs[c]]` / `line[xs[r]]` (new).
        wf_src = re.sub(r"\bline\[((?:[^\[\]]+|\[[^\]]*\])+)\]", r"record_luma_read(line, (\1))", wf_src)

        harness = r"""
#include "vmem_harness.h"

static unsigned char g_luma_buf[256 * 128];
static u32 g_now_ms = 500u;
static u32 g_orientation = 0;
static int g_view = 1; /* WAVEFORM_PHOTO */
static uintptr_t g_read_addrs[8192];
static u32 g_read_count = 0;

static unsigned char record_luma_read(const volatile unsigned char *line, int idx)
{
    const volatile unsigned char *p = line + idx;
    if (g_read_count < 8192u) g_read_addrs[g_read_count++] = (uintptr_t)p;
    return *p;
}

/* Stubs */
enum z72_inline_result { Z72_INLINE_BUSY = 0, Z72_INLINE_READY = 1 };
enum z72_inline_result z72_live_frame_install(void) { return Z72_INLINE_READY; }
#define Z72_LIVE_FRAME_H
#define Z72_FEATURES_H
#include "histogram.h"

z72_u32 histogram_mode(void) { return EXPOSURE_WAVEFORM; }
enum waveform_view histogram_waveform_view(void) { return (enum waveform_view)g_view; }
z72_u32 histogram_lcd_orientation(void) { return g_orientation; }
int waveform_painter_install(void) { return 1; }

static z72_u32 mock_now_ms(void) { return g_now_ms; }
static void mock_memcpy(void *dst, const void *src, z72_u32 n) { memcpy(dst, src, n); }
static void mock_dcache_invalidate(const void *p, z72_u32 bytes)
{
    uintptr_t a = (uintptr_t)p;
    for (z72_u32 off = 0; off < bytes; off += 32u) {
        z72_mock_cache_record(Z72_CACHE_OP_INVALIDATE, a + off);
    }
}

static void *harness_call(uint32_t addr)
{
    switch (addr) {
    case 0x1062e59du: return (void *)mock_now_ms;
    case 0x10360f44u: return (void *)mock_memcpy;
    case 0x1034fa29u: return (void *)mock_dcache_invalidate;
    default:
        fprintf(stderr, "Unexpected firmware call 0x%08x\n", addr);
        abort();
    }
}

#include "waveform_under_test.c"

static unsigned ref_level(unsigned y)
{
    if (y <= 16u) return 0u;
    if (y >= 235u) return WAVEFORM_LEVELS - 1u;
    return (y - 16u) * (WAVEFORM_LEVELS - 1u) / 219u;
}

static void ref_sample(waveform_plot out, u32 width, u32 height, u32 pitch, u32 left, u32 top, u32 orient)
{
    memset(out, 0, sizeof(waveform_plot));
    const unsigned char *luma = g_luma_buf + top * pitch + left;
    int across = 1, down = (int)pitch;
    u32 columns = width, lines = height;
    if (orient == Z72_LCD_LEFT || orient == Z72_LCD_RIGHT) {
        columns = height; lines = width;
        across = orient == Z72_LCD_LEFT ? (int)pitch : -(int)pitch;
        down = orient == Z72_LCD_LEFT ? -1 : 1;
        luma += orient == Z72_LCD_LEFT ? width - 1u : (height - 1u) * pitch;
    } else if (orient == Z72_LCD_INVERTED) {
        across = -1; down = -(int)pitch;
        luma += (height - 1u) * pitch + width - 1u;
    }
    for (u32 row = 0; row < SAMPLE_ROWS; ++row) {
        const unsigned char *line = luma + down * (int)((2u * row + 1u) * lines / (2u * SAMPLE_ROWS));
        for (u32 col = 0; col < WAVEFORM_COLUMNS; ++col) {
            int off = across * (int)((2u * col + 1u) * columns / (2u * WAVEFORM_COLUMNS));
            ++out[ref_level(line[off])][col];
        }
    }
}

static u32 setup_frame(u32 attr)
{
    vmem_reset();
    z72_mock_cache_reset();
    vmem_map_region(0x4a000000u, sizeof(g_luma_buf), g_luma_buf);
    for (u32 i = 0; i < sizeof(g_luma_buf); ++i) g_luma_buf[i] = (unsigned char)((i * 37u + 13u) & 255u);

    VMEM_BYTE(0xb181da91u) = 0u; /* LCD scene */
    VMEM_WORD(Z72_ACTIVE_OUTPUT_BITS) = Z72_LCD_OUTPUT;
    VMEM_WORD(PAGE_TABLE + 4u * 0x4a0u) = (0x4a0u << 20) | attr;

    u32 frame = 0xb1d697dcu + 0xf8u;
    VMEM_WORD(frame + 0x00u) = 1u;
    VMEM_HALF(frame + 0x04u) = 2u;
    VMEM_HALF(frame + 0x06u) = 256u; /* pitch */
    VMEM_HALF(frame + 0x0au) = 256u;
    VMEM_HALF(frame + 0x0cu) = 128u; /* rows */
    VMEM_HALF(frame + 0x0eu) = 200u; /* width */
    VMEM_HALF(frame + 0x10u) = 100u; /* height */
    VMEM_HALF(frame + 0x12u) = 16u;  /* left */
    VMEM_HALF(frame + 0x14u) = 12u;  /* top */
    VMEM_WORD(frame + 0x18u) = 0x4a000000u; /* y */
    VMEM_WORD(frame + 0x1cu) = 0x4a008000u; /* uv */
    VMEM_WORD(frame + 0x84u) = 0x102637c3u;
    sample_lock = 0;
    sample_tick = 0;
    return frame;
}

Z72_TEST(test_waveform_cached_0x14426_invalidates_and_uncached_skips)
{
    u32 frame = setup_frame(0x14426u);
    g_orientation = Z72_LCD_LANDSCAPE;
    g_now_ms += 200u;
    waveform_observe_frame(0u, frame);
    /* Active rows [top*pitch .. (top+height)*pitch) = [12*256 .. 112*256) MUST be invalidated! */
    Z72_ASSERT_CACHE_COVERED(Z72_CACHE_MASK_INVALIDATE, 0x4a000000u + 12u * 256u, 100u * 256u, 32u);

    frame = setup_frame(0x14422u);
    g_now_ms += 200u;
    waveform_observe_frame(0u, frame);
    Z72_ASSERT_EQ(z72_mock_cache_count(Z72_CACHE_MASK_INVALIDATE), 0u);
}

Z72_TEST(test_waveform_bit_exact_and_row_major_in_all_orientations)
{
    for (u32 orient = 0; orient <= Z72_LCD_INVERTED; ++orient) {
        u32 frame = setup_frame(0x14422u);
        g_orientation = orient;
        g_read_count = 0;
        g_now_ms += 200u;
        waveform_observe_frame(0u, frame);

        waveform_plot got, want;
        Z72_ASSERT_EQ(waveform_copy(got, Z72_LCD_OUTPUT, orient, WAVEFORM_PHOTO), 1);
        ref_sample(want, 200u, 100u, 256u, 16u, 12u, orient);
        Z72_ASSERT_MEM_EQ(got, want, sizeof(waveform_plot));

        /* Item 9: Memory read addresses MUST be strictly non-decreasing (row-major!) in ALL orientations! */
        Z72_ASSERT_EQ(g_read_count, SAMPLE_ROWS * WAVEFORM_COLUMNS);
        for (u32 i = 1; i < g_read_count; ++i) {
            Z72_ASSERT_GE(g_read_addrs[i], g_read_addrs[i - 1u]);
        }
    }
}

int main(void)
{
    Z72_RUN(test_waveform_cached_0x14426_invalidates_and_uncached_skips);
    Z72_RUN(test_waveform_bit_exact_and_row_major_in_all_orientations);
    return z72_test_summary();
}
"""
        ok, out = hc.run_host_harness(
            harness,
            files={"waveform_under_test.c": wf_src},
            extra_includes=(hc.REPO_ROOT / "extensions/plugins/histogram_horizon",),
        )
        self.assertTrue(ok, f"waveform host test failed:\n{out}")

    def test_host_histogram_bypasses_hw_query_in_waveform_mode(self) -> None:
        hist_src = (hc.REPO_ROOT / "extensions/plugins/histogram_horizon/histogram.c").read_text(encoding="utf-8")
        hist_src = hc.redirect_raw_calls(hc.redirect_macros(hc.strip_arm_isms(hist_src)))

        harness = r"""
#include "vmem_harness.h"

static u32 g_mode = 1; /* EXPOSURE_WAVEFORM */
static u32 g_readiness_calls = 0;
static u32 g_hw_hist_calls = 0;
static u32 g_now_ms = 1000u;

#define Z72_FEATURES_H
struct z72_feature {
    int (*prepare_hooks)(void);
    void (*update_live)(void);
    void (*after_live)(void);
    int (*queue_live_draw)(void);
    int (*finish_live_draw)(int);
    void (*observe_display_frame)(z72_u32, z72_u32);
};
#define Z72_LCD_PRESETS_H
enum { Z72_LCD_NATIVE = -1, Z72_LCD_HISTOGRAM = 1 << 8 };
int z72_lcd_preset_overlays(void) { return Z72_LCD_NATIVE; }
void z72_lcd_bind_waveform(int (*fn)(void)) { (void)fn; }
#define Z72_LIVE_FRAME_H
int z72_lcd_first_frame_pending(void) { return 0; }
#define Z72_LIVE_DRAW_H
void z72_overlay_present(void) {}
#include "histogram.h"

z72_u32 histogram_mode(void) { return g_mode; }
int waveform_install(void) { return 1; }
void waveform_observe_frame(z72_u32 r, z72_u32 f) { (void)r; (void)f; }
z72_u32 histogram_lcd_orientation(void) { return 0; }
void histogram_clear_rotated(z72_u32 o, int l) { (void)o; (void)l; }
z72_u32 histogram_draw_rotated(z72_u32 o) { (void)o; return 1; }

static u32 mock_prop(u32 id) { return (id == 0x112cu) ? 1u : 0u; }
static u32 mock_zero(void) { return 0u; }
static u32 mock_one(void) { return 1u; }
static u32 mock_zero_u32(u32 a) { (void)a; return 0u; }
static u32 mock_now_ms(void) { return g_now_ms; }
static void mock_readiness(void *buf) { g_readiness_calls++; memset(buf, 0, 0x468u); }
static u32 mock_hw_hist(u32 *bins)
{
    g_hw_hist_calls++;
    for (u32 i = 0; i < 256u; ++i) bins[i] = 100u;
    return 1u;
}
static void mock_void_u32(u32 a) { (void)a; }
static void mock_void(void) {}
static u32 mock_set_painter(u32 obj, u32 fn) { VMEM_WORD(obj + 0x4cu) = fn; return 1u; }

static void *harness_call(uint32_t addr)
{
    switch (addr) {
    case 0x1063c7d5u: return (void *)mock_prop;
    case 0x105b0505u: return (void *)mock_zero;
    case 0x1062031du: return (void *)mock_zero;
    case 0x104a9825u: return (void *)mock_zero;
    case 0x1052336bu: return (void *)mock_one;
    case 0x10630d23u: return (void *)mock_zero;
    case 0x1061dd6du: return (void *)mock_zero_u32;
    case 0x106355a1u: return (void *)mock_zero;
    case 0x1062e289u: return (void *)mock_zero;
    case 0x1061e41du: return (void *)mock_zero;
    case 0x1062e59du: return (void *)mock_now_ms;
    case 0x106b8dcfu: return (void *)mock_readiness;
    case 0x1063d397u: return (void *)mock_hw_hist;
    case 0x1055503bu: return (void *)mock_void_u32;
    case 0x10555007u: return (void *)mock_void_u32;
    case 0x10522ec9u: return (void *)mock_void_u32;
    case 0x10526171u: return (void *)mock_void;
    case 0x10739a7du: return (void *)mock_set_painter;
    case 0x1063618bu: return (void *)mock_set_painter;
    default:
        fprintf(stderr, "Unexpected firmware call 0x%08x\n", addr);
        abort();
    }
}

#include "histogram_under_test.c"

static void setup_hist_page3(u32 mode_sel)
{
    vmem_reset();
    g_mode = mode_sel;
    g_readiness_calls = 0;
    g_hw_hist_calls = 0;
    g_now_ms = 2000u;
    gui_depth = 1u;
    output_before = Z72_LCD_OUTPUT;
    last_extra_update_end = 0u;
    stock_lcd_hidden = 0u;
    paint_object = 0u;
    memset(&sample, 0, sizeof(sample));

    VMEM_WORD(SHOOTING_MODE) = 0u;
    VMEM_BYTE(DISPLAY_SNAPSHOT) = 0u;
    VMEM_BYTE(DISPLAY_SNAPSHOT + 0x40u) = 0u;
    VMEM_BYTE(DISPLAY_SNAPSHOT + 0x19eu) = 3u;
    VMEM_BYTE(LAST_DISPLAY_SNAPSHOT + 0x19eu) = 3u;
    VMEM_WORD(0xb202f728u) = 0xb1821b1cu;
    VMEM_BYTE(0xb181da91u) = 0u;
    VMEM_WORD(Z72_ACTIVE_OUTPUT_BITS) = Z72_LCD_OUTPUT;
    VMEM_WORD(0xb181b484u) = Z72_LCD_OUTPUT;
    VMEM_WORD(HISTOGRAM_CONTROL + 0x24u) = 0xb1960000u;
    VMEM_WORD(0xb1960000u + 0x4cu) = HISTOGRAM_DRAW;
    for (u32 i = 0; i < 9u; ++i) VMEM_WORD(HISTOGRAM_MASKS + 4u * i) = 0x444u;
}

Z72_TEST(test_waveform_mode_bypasses_blocking_hw_histogram)
{
    setup_hist_page3(EXPOSURE_WAVEFORM);
    update_if_due();
    /* Item 9: In Waveform mode, MUST bypass blocking 0x106b8dcf and 0x1063d397! */
    Z72_ASSERT_EQ(g_readiness_calls, 0u);
    Z72_ASSERT_EQ(g_hw_hist_calls, 0u);
    /* Must still schedule sample for queue_histogram() so widget 32 paints the waveform! */
    Z72_ASSERT_EQ(sample.output, Z72_LCD_OUTPUT);
    Z72_ASSERT_EQ(queue_histogram(), 1);
}

Z72_TEST(test_histogram_mode_still_samples_hw_histogram)
{
    setup_hist_page3(EXPOSURE_HISTOGRAM);
    update_if_due();
    Z72_ASSERT_EQ(g_readiness_calls, 1u);
    Z72_ASSERT_EQ(g_hw_hist_calls, 1u);
    Z72_ASSERT_EQ(sample.output, Z72_LCD_OUTPUT);
}

int main(void)
{
    Z72_RUN(test_waveform_mode_bypasses_blocking_hw_histogram);
    Z72_RUN(test_histogram_mode_still_samples_hw_histogram);
    return z72_test_summary();
}
"""
        ok, out = hc.run_host_harness(
            harness,
            files={"histogram_under_test.c": hist_src},
            extra_includes=(hc.REPO_ROOT / "extensions/plugins/histogram_horizon",),
        )
        self.assertTrue(ok, f"histogram waveform bypass test failed:\n{out}")

    def test_host_rotation_draw_waveform_single_texture_blit(self) -> None:
        rot_src = (hc.REPO_ROOT / "extensions/plugins/histogram_horizon/rotation.c").read_text(encoding="utf-8")
        rot_src = hc.redirect_raw_calls(hc.redirect_macros(hc.strip_arm_isms(rot_src)))
        rot_src = re.sub(
            r"__attribute__\(\(naked[^)]*\)\)\s+static u32 native_histogram\([^\n]*\)\s*\{[^}]*\}",
            "static u32 native_histogram(u32 a, u32 b, u32 c, u32 d) { (void)a;(void)b;(void)c;(void)d; return 0; }",
            rot_src,
        )
        rot_src = rot_src.replace("(const short *)(HISTOGRAM_CONTROL+4u+8u*context)",
                                  "(const short *)vmem_ptr(HISTOGRAM_CONTROL+4u+8u*context)")
        rot_src = rot_src.replace("((const u32 *)0x1092f3f0u)", "((const u32 *)vmem_ptr(0x1092f3f0u))")

        harness = r"""
#include "vmem_harness.h"

static u32 g_rect_fill_calls = 0;
static u32 g_tex_blit_calls = 0;
static u32 g_tex_finish_calls = 0;
static u32 g_lock_balance = 0;
static u32 g_last_image[23];
static int g_cache_clean_before_blit = 0;
static u32 g_orientation = 0;
static unsigned short g_screen_size[2] = {720, 480};

enum z72_inline_result { Z72_INLINE_BUSY = 0, Z72_INLINE_READY = 1 };
struct z72_inline_site { z72_u32 site, original, continuation, island; };
enum z72_inline_result z72_inline_entry_install(const struct z72_inline_site *s, z72_u32 d) { (void)s; (void)d; return Z72_INLINE_READY; }
#define Z72_INLINE_CALL_H
#define Z72_FEATURES_H
#include "histogram.h"

/* Optional graphics overlay swap stub used by rotation.c passthrough guard. */
struct z72_lcd_overlay_layout { z72_u32 orientation; int dx, dy; int x, y, w, h; };
int z72_graphics_overlay_swap(const struct z72_lcd_overlay_layout *n, struct z72_lcd_overlay_layout *p) { (void)n; (void)p; return 0; }
#define Z72_GRAPHICS_H

z72_u32 histogram_mode(void) { return EXPOSURE_WAVEFORM; }
enum waveform_view histogram_waveform_view(void) { return WAVEFORM_PHOTO; }
z72_u32 z72_lcd_live_orientation(void) { return g_orientation; }

int waveform_copy(waveform_plot plot, z72_u32 output, z72_u32 orient, enum waveform_view view)
{
    (void)output; (void)orient; (void)view;
    /* Dense checkerboard waveform: worst-case ~1,024 separate fill commands in old code! */
    for (int r = 0; r < WAVEFORM_LEVELS; ++r)
        for (int c = 0; c < WAVEFORM_COLUMNS; ++c)
            plot[r][c] = ((r + c) & 1) ? 4u : 0u;
    return 1;
}

static const unsigned short *mock_size(u32 a) { (void)a; return g_screen_size; }
static u32 mock_context(void) { return 0u; }
static void mock_rect_fill(const short *r, u32 color, u32 f) { (void)r; (void)color; (void)f; g_rect_fill_calls++; }
static void mock_flush(u32 f) { (void)f; }
static void mock_invalidate(void) {}
static void mock_lock(void) { g_lock_balance++; }
static void mock_unlock(void) { g_lock_balance--; }
static void mock_dcache_clean(const void *p, z72_u32 bytes)
{
    uintptr_t a = (uintptr_t)p;
    for (z72_u32 off = 0; off < bytes; off += 32u) {
        z72_mock_cache_record(Z72_CACHE_OP_CLEAN, a + off);
    }
}
static void mock_tex_blit(const u32 *image)
{
    g_tex_blit_calls++;
    memcpy(g_last_image, image, sizeof(g_last_image));
    u32 stride = image[19];
    u32 h = image[20];
    g_cache_clean_before_blit = z72_mock_cache_span_covered(
        Z72_CACHE_MASK_CLEAN, (uintptr_t)image[2], stride * h * 4u, 64u);
}
static void mock_tex_finish(void) { g_tex_finish_calls++; }

static void *harness_call(uint32_t addr)
{
    switch (addr) {
    case 0x10635147u: return (void *)mock_size;
    case 0x10620b9du: return (void *)mock_context;
    case 0x10528f2du: return (void *)mock_rect_fill;
    case 0x10637aa9u: return (void *)mock_flush;
    case 0x10554cf9u: return (void *)mock_invalidate;
    case 0x10739985u: return (void *)mock_lock;
    case 0x10739989u: return (void *)mock_unlock;
    case 0x1034f9edu: return (void *)mock_dcache_clean;
    case 0x105aa2dbu: return (void *)mock_tex_blit;
    case 0x105a8b47u: return (void *)mock_tex_finish;
    default:
        fprintf(stderr, "Unexpected firmware call 0x%08x\n", addr);
        abort();
    }
}

#include "rotation_under_test.c"

Z72_TEST(test_draw_waveform_uses_single_texture_blit_in_all_orientations)
{
    vmem_reset();
    static u32 pal[0x300];
    memset(pal, 0, sizeof(pal));
    pal[1]     = 0xffffffffu;
    pal[0x2d7] = 0xb0b0b0ffu;
    pal[0x2d9] = 0x707070ffu;
    pal[0x2da] = 0x404040ffu;
    pal[0x2f4] = 0x10101080u;
    vmem_map_region(0x1092f3f0u, sizeof(pal), pal);

    VMEM_WORD(Z72_ACTIVE_OUTPUT_BITS) = Z72_LCD_OUTPUT;
    VMEM_BYTE(0xb181da91u) = 0u;
    VMEM_WORD(0xb25519b8u) = 0u;
    VMEM_WORD(0xb181d384u) = 0xbd300000u;
    VMEM_WORD(0x1094aaa4u) = 0xb181f8acu;
    VMEM_WORD(0xb181f8acu + 0x2cu) = HISTOGRAM_CONTROL;
    /* Landscape box (475, 269) .. (675, 370) = 200x101 */
    VMEM_HALF(HISTOGRAM_CONTROL + 4u) = 475u;
    VMEM_HALF(HISTOGRAM_CONTROL + 6u) = 269u;
    VMEM_HALF(HISTOGRAM_CONTROL + 8u) = 675u;
    VMEM_HALF(HISTOGRAM_CONTROL + 10u) = 370u;

    for (u32 orient = 0; orient <= Z72_LCD_INVERTED; ++orient) {
        g_orientation = orient;
        g_rect_fill_calls = 0;
        g_tex_blit_calls = 0;
        g_tex_finish_calls = 0;
        g_lock_balance = 0;
        g_cache_clean_before_blit = 0;
        z72_mock_cache_reset();

        Z72_ASSERT_EQ(draw_waveform(orient), 1);

        /* Item 9: Must emit <= 1 clear fill + 1 cached RGBA texture blit instead of 200-1,000+ fills! */
        Z72_ASSERT_LE(g_rect_fill_calls, 1u);
        Z72_ASSERT_EQ(g_tex_blit_calls, 1u);
        Z72_ASSERT_EQ(g_tex_finish_calls, 1u);
        Z72_ASSERT_EQ(g_lock_balance, 0u);
        Z72_ASSERT_EQ(g_cache_clean_before_blit, 1);
        Z72_ASSERT_EQ(g_last_image[1], 1u);
        Z72_ASSERT_EQ(g_last_image[16], 360u);
    }
}

int main(void)
{
    Z72_RUN(test_draw_waveform_uses_single_texture_blit_in_all_orientations);
    return z72_test_summary();
}
"""
        ok, out = hc.run_host_harness(
            harness,
            files={"rotation_under_test.c": rot_src},
            extra_includes=(hc.REPO_ROOT / "extensions/plugins/histogram_horizon",),
        )
        self.assertTrue(ok, f"rotation draw_waveform single-blit test failed:\n{out}")


if __name__ == "__main__":
    unittest.main()
