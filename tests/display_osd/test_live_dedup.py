# SPDX-License-Identifier: MIT
"""Red -> Green tests for Item 10 [P2 Perf/Power]:
60 Hz dispatch_live / dispatch_live_idle deduplication:
- 10a: photo_highlights/display.c gates z72_frame_producers_refresh() on (zebra_settings() & 3u) != 0
- 10b: sdk/display/live_draw.c exposes z72_live_draw_ran() so battery_percent, focal_length, photo_af_hud skip
       their redundant second full scan in after_live()
- 10c: focus_distance/display.c skips bind_scale() when !stock_scale()
- 10d: custom_disp/cycle.c caches layout_target() / 0x1055213bu() once per disp_update()
- 10e: sdk/display/photo_status.c eliminates unconditional SPRITE_PAINTER repaints on clean frames
"""

from __future__ import annotations

from pathlib import Path
import re
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import harness_common as hc  # noqa: E402


class TestLiveDedup(unittest.TestCase):
    def test_arm_compile_all_dedup_units(self) -> None:
        units = (
            ("extensions/sdk/display/live_draw.c", ()),
            ("extensions/sdk/display/photo_af_hud.c", ()),
            ("extensions/sdk/display/photo_status.c", ()),
            ("extensions/plugins/photo_highlights/display.c", (hc.REPO_ROOT / "extensions/plugins/photo_highlights",)),
            ("extensions/plugins/battery_percent/display.c", (hc.REPO_ROOT / "extensions/plugins/battery_percent",)),
            ("extensions/plugins/focal_length/display.c", (hc.REPO_ROOT / "extensions/plugins/focal_length",)),
            ("extensions/plugins/focus_distance/display.c", (hc.REPO_ROOT / "extensions/plugins/focus_distance",)),
            ("extensions/plugins/custom_disp/cycle.c", (hc.REPO_ROOT / "extensions/plugins/custom_disp",)),
        )
        for rel, incs in units:
            res = hc.compile_arm(rel, extra_includes=incs)
            self.assertGreater(len(res.stack_usage), 0, f"no stack usage for {rel}")

    def test_10a_photo_highlights_gates_frame_producers_refresh(self) -> None:
        src = (hc.REPO_ROOT / "extensions/plugins/photo_highlights/display.c").read_text(encoding="utf-8")
        src = hc.redirect_raw_calls(hc.redirect_macros(hc.strip_arm_isms(src)))

        harness = r"""
#include "vmem_harness.h"

static z72_u32 g_zebra_settings = 0;
static z72_u32 g_refresh_calls = 0;

#define Z72_FEATURES_H
enum z72_display_channel { Z72_DISPLAY_PRIMARY, Z72_DISPLAY_SECONDARY };
struct z72_feature_setup { int dummy; };
#define Z72_FRAME_PRODUCERS_H
typedef z72_u32 (*z72_frame_fn)(z72_u32, z72_u32, z72_u32, z72_u32);
typedef z72_u32 (*z72_frame_wrapper)(z72_frame_fn, z72_u32, z72_u32, z72_u32, z72_u32);
void z72_frame_producers_bind(z72_frame_wrapper w) { (void)w; }
void z72_frame_producers_refresh(void) { g_refresh_calls++; }
#define Z72_LCD_PRESETS_H
enum { Z72_LCD_NATIVE = -1, Z72_LCD_HIGHLIGHTS = 1 << 9 };
int z72_lcd_preset_overlays(void) { return Z72_LCD_NATIVE; }
#define Z72_LIVE_FRAME_H
int z72_lcd_first_frame_pending(void) { return 0; }

z72_u32 zebra_settings(void) { return g_zebra_settings; }

static void *harness_call(uint32_t addr) { (void)addr; abort(); }

#include "highlights_under_test.c"

Z72_TEST(test_zebra_live_gates_refresh_when_disabled)
{
    vmem_reset();
    g_zebra_settings = 0u; /* OFF */
    g_refresh_calls = 0u;
    zebra_live();
    Z72_ASSERT_EQ(g_refresh_calls, 0u);

    g_zebra_settings = 1u; /* Pattern 1 ON */
    zebra_live();
    Z72_ASSERT_EQ(g_refresh_calls, 1u);
}

int main(void)
{
    Z72_RUN(test_zebra_live_gates_refresh_when_disabled);
    return z72_test_summary();
}
"""
        ok, out = hc.run_host_harness(
            harness,
            files={"highlights_under_test.c": src},
            extra_includes=(hc.REPO_ROOT / "extensions/plugins/photo_highlights",),
        )
        self.assertTrue(ok, f"10a photo_highlights gating test failed:\n{out}")

    def test_10b_live_draw_ran_deduplicates_after_live_scans(self) -> None:
        ld_src = (hc.REPO_ROOT / "extensions/sdk/display/live_draw.c").read_text(encoding="utf-8")
        ld_src = hc.redirect_raw_calls(hc.redirect_macros(hc.strip_arm_isms(ld_src)))
        for fn in ("pause_entry", "layout_entry", "draw_entry"):
            ld_src = re.sub(
                rf"(?s)__attribute__\(\(naked\)\)\s+static\s+[^{{]+\b{fn}\([^)]*\)\r?\n\{{.*?\r?\n\}}",
                f"static z72_u32 {fn}(void) {{ return 0; }}",
                ld_src,
            )
        ld_h = (hc.REPO_ROOT / "extensions/sdk/display/live_draw.h").read_text(encoding="utf-8")

        bat_src = (hc.REPO_ROOT / "extensions/plugins/battery_percent/display.c").read_text(encoding="utf-8")
        bat_src = hc.redirect_raw_calls(hc.redirect_macros(hc.strip_arm_isms(bat_src)))
        foc_src = (hc.REPO_ROOT / "extensions/plugins/focal_length/display.c").read_text(encoding="utf-8")
        foc_src = hc.redirect_raw_calls(hc.redirect_macros(hc.strip_arm_isms(foc_src)))
        af_src = (hc.REPO_ROOT / "extensions/sdk/display/photo_af_hud.c").read_text(encoding="utf-8")
        af_src = hc.redirect_raw_calls(hc.redirect_macros(hc.strip_arm_isms(af_src)))

        # Quick check: does live_draw.h declare z72_live_draw_ran?
        has_ran_api = "z72_live_draw_ran" in ld_h

        harness = r"""
#include "vmem_harness.h"

static u32 g_battery_calls = 0;
static u32 g_focal_calls = 0;
static u32 g_af_hud_calls = 0;
static u32 g_draw_ok = 1u;

/* Stubs for SDK dependencies */
enum z72_inline_result { Z72_INLINE_BUSY = 0, Z72_INLINE_READY = 1, Z72_INLINE_MISMATCH = 2 };
struct z72_inline_site { z72_u32 site, original, continuation, island; };
enum z72_inline_result z72_inline_call_install(const struct z72_inline_site *s, z72_u32 d) { (void)s; (void)d; return Z72_INLINE_READY; }
enum z72_inline_result z72_inline_entry_install(const struct z72_inline_site *s, z72_u32 d) { (void)s; (void)d; return Z72_INLINE_READY; }
#define Z72_INLINE_CALL_H
#define Z72_DIAGNOSTICS_H
struct z72_diagnostic_log;
void z72_diagnostics_u32(struct z72_diagnostic_log *l, const char *k, z72_u32 v) { (void)l; (void)k; (void)v; }

struct z72_feature {
    int (*queue_live_draw)(void);
    int (*finish_live_draw)(int);
};
static int stub_bat_queue(void);
static int stub_foc_queue(void);
static const struct z72_feature g_feat_bat = { .queue_live_draw = stub_bat_queue };
static const struct z72_feature g_feat_foc = { .queue_live_draw = stub_foc_queue };
const struct z72_feature *const z72_feature_registry[4] = { &g_feat_bat, &g_feat_foc, &g_feat_bat, &g_feat_foc };
#define Z72_FEATURES_H

#define Z72_PHOTO_AF_H
enum { Z72_AF_PHOTO = 0, Z72_AF_NATIVE = 7 };
z72_u32 z72_af_selector(void) { return Z72_AF_PHOTO; }
int z72_photo_af_live_ready(void) { return 1; }
z72_u32 z72_af_bank(void) { return 0; }
z72_u32 z72_photo_af_count(void) { g_af_hud_calls++; return Z72_AF_NATIVE; }
z72_u32 z72_photo_af_sync_hud(z72_u32 b, z72_u32 *t) { (void)b; *t = 0; return 0; }
z72_u32 z72_photo_af_outline(z72_u32 i) { (void)i; return 0; }
int z72_af_available(z72_u32 b) { (void)b; return 0; }
z72_u32 z72_af_area(z72_u32 b) { (void)b; return 0; }
z72_u32 z72_af_subject(z72_u32 b, z72_u32 a) { (void)b; (void)a; return 0; }
int z72_photo_af_available_targets(z72_u32 a) { (void)a; return 0; }
int z72_photo_af_hud_queue(void);

#define Z72_PHOTO_AF_BADGE_H
enum { BADGE_W = 48, BADGE_H = 32 };
z72_u32 af_badge_selection(z72_u32 b, z72_u32 t) { (void)b; (void)t; return 0; }
void af_badge_pixels(z72_u32 *p, z72_u32 b) { (void)p; (void)b; }
#define Z72_WORK_BUFFER_H
struct z72_buffer { unsigned char *data; void *owner; int source; };
int z72_buffer_acquire_local(struct z72_buffer *b, z72_u32 s, z72_u32 a, z72_u32 k) { (void)b;(void)s;(void)a;(void)k; return 0; }
void z72_buffer_release(struct z72_buffer *b) { (void)b; }
#define Z72_GRAPHICS_H
enum { Z72_FONT_RENDER = 0x10781afdu, Z72_GRAPHICS_TARGET = 0xb1808becu };
typedef z72_u32 (*z72_font_painter)(z72_u32 *, void *, const int *, void *, void *);
z72_u32 z72_graphics_text_descriptor(const volatile z72_u32 *m) { (void)m; return 0; }
z72_u32 z72_graphics_render_text(volatile z72_u32 *m, z72_u32 d, z72_font_painter p, int nb) { (void)m;(void)d;(void)p;(void)nb; return 0; }
z72_u32 z72_lcd_live_orientation(void) { return 0; }
void z72_lcd_font_transform(z72_u32 m[7], z72_u32 o, int a, int b, int c, int d) { (void)m;(void)o;(void)a;(void)b;(void)c;(void)d; }

int battery_enabled(void) { g_battery_calls++; return 0; }
int focal_enabled(void) { g_focal_calls++; return 0; }

static u32 mock_zero(void) { return 0u; }
static u32 mock_one(void) { return 1u; }
static u32 mock_draw(void) { return g_draw_ok; }
static u32 mock_now(void) { return 100u; }
static u32 mock_lens_prop(u32 id) { (void)id; return 0u; }

static void *harness_call(uint32_t addr)
{
    switch (addr) {
    case 0x1062e59du: return (void *)mock_now;
    case 0x106355a1u: return (void *)mock_zero;
    case 0x1062e289u: return (void *)mock_zero;
    case 0x1052336bu: return (void *)mock_one;
    case 0x10554e67u: return (void *)mock_zero;
    case 0x1052273fu: return (void *)mock_draw;
    case 0x105218bbu: return (void *)mock_zero;
    case 0x10634177u: return (void *)mock_lens_prop;
    default:
        fprintf(stderr, "Unexpected firmware call 0x%08x\n", addr);
        abort();
    }
}

#include "live_draw_under_test.c"
/* Prefix static symbols in battery/focal/af_hud so all 3 live cleanly in one TU. */
#define gui_depth bat_gui_depth
#define previous_output bat_prev_out
#include "battery_under_test.c"
#undef gui_depth
#undef previous_output

#define gui_depth foc_gui_depth
#define output_before foc_out_before
#define mode_before foc_mode_before
#include "focal_under_test.c"
#undef gui_depth
#undef output_before
#undef mode_before

#define output_before af_out_before
#include "photo_af_hud_under_test.c"
#undef output_before

static int stub_bat_queue(void) { return battery_queue_live_draw(); }
static int stub_foc_queue(void) { return focal_queue_live_draw(); }

Z72_TEST(test_live_draw_ran_skips_duplicate_after_live_scans)
{
    Z72_ASSERT_EQ(HAS_RAN_API, 1);
    vmem_reset();
    VMEM_WORD(Z72_ACTIVE_OUTPUT_BITS) = Z72_LCD_OUTPUT;
    VMEM_WORD(0xb181b484u) = Z72_LCD_OUTPUT;
    VMEM_BYTE(0xb180854cu) = 0u;
    VMEM_BYTE(0xb181da91u) = 0u;
    photo_ready = 1u;
    painter_count = 2u;
    painters[0] = &g_feat_bat;
    painters[1] = &g_feat_foc;

    /* Pass 1: paint_widgets() runs and succeeds -> after_live() MUST NOT re-scan battery/focal/af_hud! */
    g_draw_ok = 1u;
    g_battery_calls = 0;
    g_focal_calls = 0;
    g_af_hud_calls = 0;

    battery_before_live();
    focal_before_live();
    z72_photo_af_hud_before();
    z72_live_draw_begin();
    paint_widgets(1u, 1u);
    z72_live_draw_end();

    u32 bat_after_draw = g_battery_calls;
    u32 foc_after_draw = g_focal_calls;
    u32 af_after_draw = g_af_hud_calls;
    Z72_ASSERT_EQ(bat_after_draw, 1u);
    Z72_ASSERT_EQ(foc_after_draw, 1u);
    Z72_ASSERT_EQ(af_after_draw, 1u);

    z72_photo_af_hud_after();
    battery_after_live();
    focal_after_live();

    /* Zero duplicate calls in after_live() when paint_widgets() already ran! */
    Z72_ASSERT_EQ(g_battery_calls, bat_after_draw);
    Z72_ASSERT_EQ(g_focal_calls, foc_after_draw);
    Z72_ASSERT_EQ(g_af_hud_calls, af_after_draw);

    /* Pass 2: paint_widgets() does NOT run (e.g. skipped / movie mode) -> after_live() MUST run fallback! */
    g_battery_calls = 0;
    g_focal_calls = 0;
    g_af_hud_calls = 0;

    battery_before_live();
    focal_before_live();
    z72_photo_af_hud_before();
    z72_live_draw_begin();
    /* native skipped paint_widgets() */
    z72_live_draw_end();

    z72_photo_af_hud_after();
    battery_after_live();
    focal_after_live();

    Z72_ASSERT_EQ(g_battery_calls, 1u);
    Z72_ASSERT_EQ(g_focal_calls, 1u);
    Z72_ASSERT_EQ(g_af_hud_calls, 1u);
}

int main(void)
{
    Z72_RUN(test_live_draw_ran_skips_duplicate_after_live_scans);
    return z72_test_summary();
}
"""
        harness = harness.replace("HAS_RAN_API", "1" if has_ran_api else "0")
        ok, out = hc.run_host_harness(
            harness,
            files={
                "live_draw_under_test.c": ld_src,
                "live_draw.h": ld_h,
                "battery_under_test.c": bat_src,
                "focal_under_test.c": foc_src,
                "photo_af_hud_under_test.c": af_src,
            },
            extra_includes=(
                hc.REPO_ROOT / "extensions/plugins/battery_percent",
                hc.REPO_ROOT / "extensions/plugins/focal_length",
            ),
        )
        self.assertTrue(ok, f"10b live_draw_ran dedup test failed:\n{out}")

    def test_10c_focus_distance_skips_bind_scale_when_hidden(self) -> None:
        fd_src = (hc.REPO_ROOT / "extensions/plugins/focus_distance/display.c").read_text(encoding="utf-8")
        fd_src = hc.redirect_raw_calls(hc.redirect_macros(hc.strip_arm_isms(fd_src)))
        # Instrument bind_scale() entry to count invocations cleanly!
        fd_src = fd_src.replace(
            "static int bind_scale(void)\n{",
            "static int bind_scale(void)\n{\n    g_bind_scale_calls++;",
            1,
        )

        harness = r"""
#include "vmem_harness.h"

static u32 g_bind_scale_calls = 0;

#define Z72_FEATURES_H
struct z72_feature {
    int (*prepare_hooks)(void);
    void (*update_live)(void);
    void (*after_live)(void);
    void (*before_live_idle)(void);
    void (*after_live_idle)(void);
};
#define Z72_GRAPHICS_H
struct z72_lcd_overlay_layout { z72_u32 orientation; int dx, dy; int x, y, w, h; };
int z72_graphics_overlay_swap(const struct z72_lcd_overlay_layout *n, struct z72_lcd_overlay_layout *p) { (void)n; (void)p; return 0; }
#define Z72_PHOTO_CAPTURE_STATE_H
int z72_photo_powering_off(void) { return 0; }
z72_u32 z72_lcd_live_orientation(void) { return 0; }

static u32 mock_zero(void) { return 0u; }
static void *harness_call(uint32_t addr)
{
    switch (addr) {
    case 0x106355a1u: return (void *)mock_zero;
    case 0x1062e289u: return (void *)mock_zero;
    default:
        fprintf(stderr, "Unexpected firmware call 0x%08x\n", addr);
        abort();
    }
}

#include "focus_distance_under_test.c"

Z72_TEST(test_bind_scale_skipped_when_stock_scale_hidden)
{
    vmem_reset();
    VMEM_WORD(Z72_ACTIVE_OUTPUT_BITS) = Z72_LCD_OUTPUT;
    VMEM_BYTE(0xb181da91u) = 0u;
    VMEM_WORD(0xb25519b8u) = 0u;
    VMEM_WORD(0xb202f728u) = 0xb1821b1cu;
    VMEM_BYTE(SNAPSHOT) = 0u;
    VMEM_BYTE(SNAPSHOT + 0x320u) = 0u; /* Distance scale HIDDEN (!stock_scale()) */

    g_bind_scale_calls = 0;
    before_live();
    after_live();
    Z72_ASSERT_EQ(g_bind_scale_calls, 0u);

    /* Now show distance scale (SNAPSHOT+0x320 == 1) -> bind_scale() MUST run! */
    VMEM_BYTE(SNAPSHOT + 0x320u) = 1u;
    before_live();
    after_live();
    Z72_ASSERT_GE(g_bind_scale_calls, 1u);
}

int main(void)
{
    Z72_RUN(test_bind_scale_skipped_when_stock_scale_hidden);
    return z72_test_summary();
}
"""
        ok, out = hc.run_host_harness(
            harness,
            files={"focus_distance_under_test.c": fd_src},
            extra_includes=(hc.REPO_ROOT / "extensions/plugins/focus_distance",),
        )
        self.assertTrue(ok, f"10c focus_distance bind_scale test failed:\n{out}")

    def test_10d_custom_disp_caches_layout_target_and_property_once(self) -> None:
        cyc_src = (hc.REPO_ROOT / "extensions/plugins/custom_disp/cycle.c").read_text(encoding="utf-8")
        cyc_src = hc.redirect_raw_calls(hc.redirect_macros(hc.strip_arm_isms(cyc_src)))
        cyc_src = cyc_src.replace(
            "static enum disp_target layout_target(void)\n{",
            "static enum disp_target layout_target(void)\n{\n    g_layout_target_calls++;",
            1,
        )

        harness = r"""
#include "vmem_harness.h"
#include "diagnostics.h"
#include "display_state.h"
#include "lcd_presets.h"

static u32 g_layout_target_calls = 0;
static u32 g_page_prop_calls = 0;

/* Stubs for custom_disp siblings and SDK */
#define Z72_LIVE_DRAW_H
int z72_live_photo_ready(void) { return 1; }
void z72_live_draw_collect(struct z72_diagnostic_log *l) { (void)l; }
#define Z72_LIVE_FRAME_H
enum z72_inline_result { Z72_INLINE_BUSY = 0, Z72_INLINE_READY = 1 };
struct z72_inline_site { z72_u32 site, original, continuation, island; };
enum z72_inline_result z72_live_frame_install(void) { return Z72_INLINE_READY; }
void z72_lcd_first_frame_collect(struct z72_diagnostic_log *l) { (void)l; }
#define Z72_INLINE_CALL_H
enum z72_inline_result z72_inline_call_install(const struct z72_inline_site *s, z72_u32 d) { (void)s;(void)d; return Z72_INLINE_READY; }
enum z72_inline_result z72_inline_entry_install(const struct z72_inline_site *s, z72_u32 d) { (void)s;(void)d; return Z72_INLINE_READY; }
void z72_diagnostics_u32(struct z72_diagnostic_log *l, const char *k, z72_u32 v) { (void)l;(void)k;(void)v; }
void z72_lcd_presets_bind(int (*o)(void), z72_u32 (*d)(void)) { (void)o;(void)d; }
void z72_lcd_bind_photo_grid(int (*g)(void)) { (void)g; }
#define Z72_PHOTO_STATUS_H
void z72_photo_status_invalidate(void) {}
#define Z72_FEATURES_H
struct z72_feature_setup { int dummy; };
struct z72_menu_input_client { int dummy; };
struct z72_feature {
    const struct z72_feature_setup *setup;
    const struct z72_menu_input_client *menu_input;
    int (*prepare_hooks)(void);
    void (*install_hooks)(void);
    void (*load_settings)(void);
    int (*consume_live_key)(z72_u32, z72_u32 *);
    void (*update_live)(void);
    void (*after_live)(void);
    void (*before_live_idle)(void);
    void (*after_live_idle)(void);
    const struct z72_diagnostics_source *diagnostics;
};
#include "disp.h"

const struct z72_feature_setup disp_menu = {0};
const struct z72_menu_input_client disp_input = {0};
void disp_load_defaults(void) {}
int disp_load(enum disp_target t) { (void)t; return 0; }
int disp_save_page(enum disp_target t, z72_u32 p) { (void)t;(void)p; return 1; }
z72_u32 disp_settings(enum disp_target t) { (void)t; return DISP_MASTER | disp_page_bit(0); }
z72_u32 disp_components(enum disp_target t, z72_u32 p) { (void)t;(void)p; return DISP_SHUTTER | DISP_APERTURE; }
z72_u32 disp_native_options(enum disp_target t) { (void)t; return 0; }

static z72_u32 mock_page_prop(void) { g_page_prop_calls++; return Z72_PHOTO_LCD_PAGE; }
static z72_u32 mock_read_prop(z72_u32 id) { (void)id; return 0u; }
static z72_u32 mock_zero(void) { return 0u; }
static void mock_void(void) {}
static z72_u32 mock_now(void) { return 1000u; }

static void *harness_call(uint32_t addr)
{
    switch (addr) {
    case 0x1055213bu: return (void *)mock_page_prop;
    case 0x1063c7d5u: return (void *)mock_read_prop;
    case 0x106355a1u: return (void *)mock_zero;
    case 0x1062e289u: return (void *)mock_zero;
    case 0x10632495u: return (void *)mock_zero;
    case 0x10554cf9u: return (void *)mock_void;
    case 0x1062e59du: return (void *)mock_now;
    default:
        fprintf(stderr, "Unexpected firmware call 0x%08x\n", addr);
        abort();
    }
}

#include "cycle_under_test.c"

Z72_TEST(test_steady_state_disp_update_queries_target_and_prop_once)
{
    vmem_reset();
    VMEM_WORD(Z72_ACTIVE_OUTPUT_BITS) = Z72_LCD_OUTPUT;
    VMEM_WORD(0xb181b484u) = Z72_LCD_OUTPUT;
    VMEM_BYTE(0xb180854cu) = 0u;
    VMEM_BYTE(0xb181da91u) = 0u;
    VMEM_WORD(0xb25519b8u) = 0u;
    VMEM_WORD(0xb202f728u) = 0xb1821b1cu;
    for (z72_u32 i = 0; i < DISP_WIDGETS; ++i) {
        z72_u32 desc = 0xb1810000u + i * 0x40u;
        VMEM_WORD(0x1094aa24u + 4u * i) = desc;
        VMEM_WORD(desc + 4u) = 0x09u;
        VMEM_WORD(desc + 16u) = 0x09u;
    }

    /* Warm up once to enter steady state (LAYOUT_OWNED, active_target == DISP_LCD, key matches). */
    disp_update();
    Z72_ASSERT_EQ(active_target, DISP_LCD);

    /* Steady-state 60 Hz call: MUST call layout_target() at most 1 time and 0x1055213bu() at most 1 time! */
    g_layout_target_calls = 0;
    g_page_prop_calls = 0;
    disp_update();
    Z72_ASSERT_LE(g_layout_target_calls, 1u);
    Z72_ASSERT_LE(g_page_prop_calls, 1u);
}

int main(void)
{
    Z72_RUN(test_steady_state_disp_update_queries_target_and_prop_once);
    return z72_test_summary();
}
"""
        ok, out = hc.run_host_harness(
            harness,
            files={"cycle_under_test.c": cyc_src},
            extra_includes=(hc.REPO_ROOT / "extensions/plugins/custom_disp",),
        )
        self.assertTrue(ok, f"10d custom_disp cache test failed:\n{out}")

    def test_10e_photo_status_no_unconditional_sprite_repaints(self) -> None:
        ps_src = (hc.REPO_ROOT / "extensions/sdk/display/photo_status.c").read_text(encoding="utf-8")
        ps_src = hc.redirect_raw_calls(hc.redirect_macros(hc.strip_arm_isms(ps_src)))

        harness = r"""
#include "vmem_harness.h"

static u32 g_sprite_painter_calls = 0;
static int g_osd_cleared = 0;

enum z72_inline_result { Z72_INLINE_BUSY = 0, Z72_INLINE_READY = 1 };
struct z72_inline_site { z72_u32 site, original, continuation, island; };
enum z72_inline_result z72_inline_call_install(const struct z72_inline_site *s, z72_u32 d) { (void)s;(void)d; return Z72_INLINE_READY; }
#define Z72_INLINE_CALL_H
#define Z72_FEATURES_H
struct z72_feature {
    z72_u32 (*photo_status_left_icon)(z72_u32);
    z72_u32 (*photo_status_icon)(void);
    z72_u32 (*movie_status_icon)(void);
};
const struct z72_feature *const z72_feature_registry[4] = {0};
#define Z72_PHOTO_CAPTURE_STATE_H
int z72_photo_powering_off(void) { return 0; }
#define Z72_LIVE_DRAW_H
int z72_live_draw_cleared(z72_u32 output) { (void)output; return g_osd_cleared; }
z72_u32 z72_lcd_live_orientation(void) { return 0; }

static u32 mock_native_list_draw(u32 root, u32 abort_draw) { (void)root;(void)abort_draw; return 1u; }
static void mock_sprite_painter(u32 obj, u32 abort_draw) { (void)obj;(void)abort_draw; g_sprite_painter_calls++; }

static void *harness_call(uint32_t addr)
{
    switch (addr) {
    case 0x104847c3u: return (void *)mock_native_list_draw;
    case 0x10650bd1u: return (void *)mock_sprite_painter;
    default:
        fprintf(stderr, "Unexpected firmware call 0x%08x\n", addr);
        abort();
    }
}

#include "photo_status_under_test.c"

Z72_TEST(test_clean_visible_sprites_not_unconditionally_repainted)
{
    vmem_reset();
    VMEM_WORD(Z72_ACTIVE_OUTPUT_BITS) = Z72_LCD_OUTPUT;
    VMEM_BYTE(0xb181da91u) = 0u;
    VMEM_WORD(0xb25519b8u) = 0u;
    VMEM_WORD(0xb202f728u) = 0xb1821b1cu;
    VMEM_BYTE(0xb202be70u) = 0u;
    VMEM_HALF(0xb202c016u) = 0u;

    last_output = Z72_LCD_OUTPUT;
    last_movie_layout = 0u;
    invalidated = 0u;
    g_osd_cleared = 0;

    /* Put 3 visible, CLEAN (dirty == 0) sprites in STATUS_LCD. */
    for (u32 i = 0; i < Z72_PHOTO_STATUS_COUNT; ++i) {
        u32 obj = (u32)(uintptr_t)sprites[STATUS_LCD][i];
        WORD(obj) = STATUS_WIDGET_ID + i;
        WORD(obj + 0x28u) = 1u; /* visible */
        WORD(obj + 0x44u) = 0u; /* clean */
    }

    /* Native draw pass with NO OSD clear and clean sprites: MUST emit 0 SPRITE_PAINTER calls! */
    g_sprite_painter_calls = 0;
    Z72_ASSERT_EQ(draw_live_status(LCD_ROOT, 0u), 1u);
    Z72_ASSERT_EQ(g_sprite_painter_calls, 0u);

    /* When 1 sprite is dirty, ONLY that 1 sprite paints! */
    WORD((u32)(uintptr_t)sprites[STATUS_LCD][1] + 0x44u) = 1u;
    Z72_ASSERT_EQ(draw_live_status(LCD_ROOT, 0u), 1u);
    Z72_ASSERT_EQ(g_sprite_painter_calls, 1u);

    /* When a full OSD clear occurred (z72_live_draw_cleared == 1), ALL 3 visible sprites repaint! */
    g_sprite_painter_calls = 0;
    g_osd_cleared = 1;
    Z72_ASSERT_EQ(draw_live_status(LCD_ROOT, 0u), 1u);
    Z72_ASSERT_EQ(g_sprite_painter_calls, 3u);
}

int main(void)
{
    Z72_RUN(test_clean_visible_sprites_not_unconditionally_repainted);
    return z72_test_summary();
}
"""
        ok, out = hc.run_host_harness(
            harness,
            files={"photo_status_under_test.c": ps_src},
        )
        self.assertTrue(ok, f"10e photo_status repaint test failed:\n{out}")


if __name__ == "__main__":
    unittest.main()
