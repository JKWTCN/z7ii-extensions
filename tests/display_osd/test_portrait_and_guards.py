# SPDX-License-Identifier: MIT
"""Red -> Green tests for Items 5, 6b, 6c, and 6d:
- Item 5 [P1 Bug]: portrait_display/draw.c missing D-Cache clean (0x1034f9edu) before OSD_IMAGE
- Item 6b [P1 Bug]: sdk/display/frame_producers.c non-atomic wrapper + missing NULL guard in refresh
- Item 6c [P1 Bug]: portrait_display/layout.c mis-relocates landscape fallback status clears (x=480..560)
- Item 6d [P1 Bug]: battery_percent/display.c & focus_distance/display.c (+ portrait_display/draw.c)
                    hijacking unrelated Z72_GRAPHICS_TARGET==2 packets without bounds verification
"""

from __future__ import annotations

from pathlib import Path
import re
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import harness_common as hc  # noqa: E402


class TestPortraitSymbolCacheClean(unittest.TestCase):
    def test_arm_compile(self) -> None:
        for rel in (
            "extensions/plugins/portrait_display/draw.c",
            "extensions/plugins/portrait_display/layout.c",
            "extensions/sdk/display/graphics.c",
        ):
            res = hc.compile_arm(
                rel,
                extra_includes=(hc.REPO_ROOT / "extensions/plugins/portrait_display",),
            )
            self.assertGreater(len(res.stack_usage), 0)

    def test_host_decode_symbol_cleans_dcache_before_osd_image(self) -> None:
        draw_src = (hc.REPO_ROOT / "extensions/plugins/portrait_display/draw.c").read_text(encoding="utf-8")
        draw_src = hc.redirect_raw_calls(hc.redirect_macros(hc.strip_arm_isms(draw_src)))

        portrait_h = (hc.REPO_ROOT / "extensions/plugins/portrait_display/portrait.h").read_text(encoding="utf-8")
        portrait_h = hc.redirect_raw_calls(hc.redirect_macros(hc.strip_arm_isms(portrait_h)))

        harness = r"""
#include "vmem_harness.h"

static _Alignas(128) unsigned char g_symbol_buf[4096];
static int g_osd_image_calls = 0;
static int g_cache_covered_at_osd_image = 0;
static uint32_t g_last_symbol_bytes = 0;

/* Stubs for work_buffer and portrait_display siblings */
enum z72_buffer_source { Z72_BUFFER_NONE = 0, Z72_BUFFER_LOCAL = 1 };
struct z72_buffer { unsigned char *data; void *owner; enum z72_buffer_source source; };
int z72_buffer_acquire_local(struct z72_buffer *b, z72_u32 bytes, z72_u32 align, z72_u32 keep)
{
    (void)align; (void)keep;
    if (bytes > sizeof(g_symbol_buf)) return 0;
    b->data = g_symbol_buf;
    b->owner = g_symbol_buf;
    b->source = Z72_BUFFER_LOCAL;
    return 1;
}
void z72_buffer_release(struct z72_buffer *b) { memset(b, 0, sizeof(*b)); }

/* Stubs for portrait_display layout/input/graphics symbols referenced by draw.c */
#define Z72_WORK_BUFFER_H
#include "portrait.h"

u32 rotation_enabled(void) { return 1; }
enum page current_page(void) { return LIVE; }
u32 menu_app_active(void) { return 0; }
u32 menu_orientation(void) { return 0; }
u32 last_menu_orientation(void) { return 0; }
void set_menu_orientation(u32 o, u32 r) { (void)o; (void)r; }
u32 adjustment_orientation(void) { return 0; }
void set_adjustment_orientation(u32 r) { (void)r; }
void set_external_app(u32 a) { (void)a; }
void reset_menu_layout(void) {}
u32 onscreen(struct z72_lcd_box b, int w, int h) { return b.x>=0 && b.y>=0 && b.w>0 && b.h>0 && b.x+b.w<=w && b.y+b.h<=h; }
struct z72_lcd_box tile_box(int i, int x, int y, int w, int h) { (void)i; return (struct z72_lcd_box){x,y,w,h}; }
void scale_box(struct z72_lcd_box *b, int sx, int sy, int dx, int dy) { (void)b; (void)sx; (void)sy; (void)dx; (void)dy; }
u32 stock_adjust_panel(struct z72_lcd_box b) { (void)b; return 0; }
u32 stock_hint(int t, int b) { (void)t; (void)b; return 0; }
u32 stock_dial(int t, int b) { (void)t; (void)b; return 0; }
u32 live_corner_icon(struct z72_lcd_box b) { (void)b; return 0; }
enum placement relocate_live(struct z72_lcd_box *b) { (void)b; return 0; }
enum placement relocate_box(struct z72_lcd_box *b, enum page p, u32 img) { (void)b; (void)p; (void)img; return 0; }
u32 movie_meter_segment(struct z72_lcd_box b) { (void)b; return 0; }
u32 movie_meter_label(struct z72_lcd_box p, struct z72_lcd_box *l, u32 o) { (void)p; (void)l; (void)o; return 0; }
u32 take_menu_rotation(u32 o, enum page p) { (void)o; (void)p; return 0; }
static u32 g_live_orient = Z72_LCD_LEFT;
u32 z72_lcd_live_orientation(void) { return g_live_orient; }
void z72_lcd_font_transform(z72_u32 m[7], z72_u32 o, int ax, int ay, int tx, int ty) { (void)m; (void)o; (void)ax; (void)ay; (void)tx; (void)ty; }
int z72_graphics_overlay_snapshot(struct z72_lcd_overlay_layout *out) { (void)out; return 0; }
int z72_graphics_overlay_swap(const struct z72_lcd_overlay_layout *n, struct z72_lcd_overlay_layout *p) { (void)n; (void)p; return 0; }
void z72_graphics_defer_completion(z72_u32 c, z72_u32 r) { (void)c; (void)r; }
void z72_graphics_draw_content(volatile z72_u32 *m) { (void)m; }
z72_u32 z72_graphics_text_descriptor(const volatile z72_u32 *m) { (void)m; return 0; }
z72_u32 z72_graphics_render_text(volatile z72_u32 *m, z72_u32 d, z72_font_painter p, int nb) { (void)m; (void)d; (void)p; (void)nb; return 0; }

/* Firmware mocks */
static void mock_dcache_clean(const void *p, z72_u32 bytes)
{
    uintptr_t a = (uintptr_t)p;
    for (z72_u32 off = 0; off < bytes; off += 32u) {
        z72_mock_cache_record(Z72_CACHE_OP_CLEAN, a + off);
    }
}
static void mock_memzero(void *p, z72_u32 n) { memset(p, 0, n); }
static void mock_lock(z72_u32 a) { (void)a; }
static void mock_unlock(z72_u32 a) { (void)a; }
static void mock_lookup_symbol(u32 code, u32 *len, u32 *asset) { (void)code; *len = 128u; *asset = 0xb1905000u; }
static u32 mock_metrics(u32 ctx, int *m) { (void)ctx; m[0] = 0; m[1] = 24; m[2] = 0; m[3] = 0; return 0; }
static void mock_reader_open(u32 *r) { r[0] = 1u; r[1] = 0; r[2] = 0; }
static void mock_reader_info(u32 a, u32 l, u32 *r, void *info_ptr, u32 f)
{
    (void)a; (void)l; (void)r; (void)f;
    u32 *info = (u32 *)info_ptr;
    info[0] = 24u; /* width */
    info[1] = 24u; /* height */
    info[2] = 32u; /* depth */
    info[3] = 1u;  /* format */
    info[7] = 0u;  /* palette */
    info[8] = 24u * 24u * 4u + 12u; /* non-64B-aligned bytes = 2316 */
    info[9] = 24u * 4u; /* stride */
    g_last_symbol_bytes = info[8];
}
static u32 mock_reader_decode(u32 *r, void *info_ptr, const u32 *out)
{
    (void)r; (void)info_ptr;
    memset((void *)(uintptr_t)out[0], 0x55, out[1]);
    return 1u;
}
static void mock_kind_map(u32 *k) { k[3] = 1u; k[4] = 0u; }
static void mock_osd_image(const u32 *image)
{
    g_osd_image_calls++;
    /* At the exact moment GPU OSD_IMAGE is invoked, EVERY byte of bitmap.data must be D-Cache cleaned! */
    g_cache_covered_at_osd_image = z72_mock_cache_span_covered(
        Z72_CACHE_MASK_CLEAN, (uintptr_t)image[2], g_last_symbol_bytes, 64u);
}
static void mock_osd_finish(void) {}
static u32 mock_post_draw(u32 ctx, u32 col) { (void)ctx; (void)col; return 0; }

static void *harness_call(uint32_t addr)
{
    switch (addr) {
    case 0x1034f9edu: return (void *)mock_dcache_clean;
    case 0x10361035u: return (void *)mock_memzero;
    case 0x103d5919u: return (void *)mock_lock;
    case 0x103d58fbu: return (void *)mock_unlock;
    case 0x106b7345u: return (void *)mock_lookup_symbol;
    case 0x106b734bu: return (void *)mock_lookup_symbol;
    case 0x10673cb5u: return (void *)mock_metrics;
    case 0x106b76fdu: return (void *)mock_reader_open;
    case 0x106b75a5u: return (void *)mock_reader_info;
    case 0x106b7521u: return (void *)mock_reader_decode;
    case 0x106b74c3u: return (void *)mock_kind_map;
    case 0x105a9911u: return (void *)mock_osd_image;
    case 0x105a8b43u: return (void *)mock_osd_finish;
    case 0x10673ecfu: return (void *)mock_post_draw;
    default:
        fprintf(stderr, "Unexpected firmware call 0x%08x\n", addr);
        abort();
    }
}

#include "draw_under_test.c"

Z72_TEST(test_draw_menu_symbol_cleans_dcache_before_gpu_blit)
{
    vmem_reset();
    z72_mock_cache_reset();
    g_osd_image_calls = 0;
    g_cache_covered_at_osd_image = 0;

    text_orientation = Z72_LCD_LEFT;
    text_symbol_sx = UNIT_SCALE;
    text_symbol_sy = UNIT_SCALE;
    text_symbol_top = 0;
    text_symbol_bottom = LCD_W;
    evf_menu = 0;

    u32 desc_addr = 0xb1910000u;
    VMEM_WORD(desc_addr + 0x94u) = 0xb1911000u;
    VMEM_WORD(desc_addr + 0x28u) = 0xffffffffu;
    VMEM_HALF(desc_addr + 0x0au) = 24u;

    int matrix[6] = { UNIT_SCALE, 0, 100 * UNIT_SCALE, 0, UNIT_SCALE, 100 * UNIT_SCALE };
    u32 glyph[3] = { 1u, 0xe001u, (u32)(uintptr_t)matrix };
    u32 attrs[4] = {0};

    draw_menu_symbol(glyph, 4u, attrs, desc_addr);

    Z72_ASSERT_EQ(g_osd_image_calls, 1);
    Z72_ASSERT_EQ(g_cache_covered_at_osd_image, 1);
}

int main(void)
{
    Z72_RUN(test_draw_menu_symbol_cleans_dcache_before_gpu_blit);
    return z72_test_summary();
}
"""
        ok, out = hc.run_host_harness(
            harness,
            files={"draw_under_test.c": draw_src, "portrait.h": portrait_h},
            extra_includes=(hc.REPO_ROOT / "extensions/plugins/portrait_display",),
        )
        self.assertTrue(ok, f"portrait_display symbol D-Cache clean test failed:\n{out}")


class TestPortraitFallbackRelocation(unittest.TestCase):
    def test_host_landscape_fallback_clears_not_misrelocated_in_portrait(self) -> None:
        layout_src = (hc.REPO_ROOT / "extensions/plugins/portrait_display/layout.c").read_text(encoding="utf-8")
        layout_src = hc.redirect_raw_calls(hc.redirect_macros(hc.strip_arm_isms(layout_src)))
        portrait_h = (hc.REPO_ROOT / "extensions/plugins/portrait_display/portrait.h").read_text(encoding="utf-8")
        portrait_h = hc.redirect_raw_calls(hc.redirect_macros(hc.strip_arm_isms(portrait_h)))

        harness = r"""
#include "vmem_harness.h"
#include "portrait.h"

u32 rotation_enabled(void) { return 1; }
u32 z72_lcd_live_orientation(void) { return Z72_LCD_LEFT; }
void z72_lcd_publish_orientation(z72_u32 o) { (void)o; }
void portrait_live_touch(u32 o) { (void)o; }

static void *harness_call(uint32_t addr)
{
    fprintf(stderr, "Unexpected firmware call 0x%08x\n", addr);
    abort();
}

#include "layout_under_test.c"

Z72_TEST(test_fallback_status_clears_not_misrelocated_to_238_128)
{
    vmem_reset();
    /* Landscape fallback status slots: x = 480, 520, 560, y = 90, w = 36, h = 36.
     * In portrait, these clears MUST NOT be relocated to (238/278/318, 128)! */
    const int fallback_xs[3] = { 480, 520, 560 };
    for (int i = 0; i < 3; ++i) {
        struct z72_lcd_box box = { fallback_xs[i], 90, 36, 36 };
        enum placement p = relocate_live(&box);
        Z72_ASSERT_EQ(p, UNMAPPED);
        Z72_ASSERT_EQ(box.x, fallback_xs[i]);
        Z72_ASSERT_EQ(box.y, 90);
    }

    /* Primary LCD status slots: x = 600, 640, 680, y = 90, w = 36, h = 36
     * MUST still relocate to portrait right edge (358, 398, 438, y = 128). */
    const int primary_xs[3] = { 600, 640, 680 };
    const int expected_xs[3] = { 358, 398, 438 };
    for (int i = 0; i < 3; ++i) {
        struct z72_lcd_box box = { primary_xs[i], 90, 36, 36 };
        enum placement p = relocate_live(&box);
        Z72_ASSERT_EQ(p, NORMAL);
        Z72_ASSERT_EQ(box.x, expected_xs[i]);
        Z72_ASSERT_EQ(box.y, 128);
    }
}

int main(void)
{
    Z72_RUN(test_fallback_status_clears_not_misrelocated_to_238_128);
    return z72_test_summary();
}
"""
        ok, out = hc.run_host_harness(
            harness,
            files={"layout_under_test.c": layout_src, "portrait.h": portrait_h},
            extra_includes=(hc.REPO_ROOT / "extensions/plugins/portrait_display",),
        )
        self.assertTrue(ok, f"portrait_display fallback relocation test failed:\n{out}")


class TestFrameProducersGuard(unittest.TestCase):
    def test_arm_compile(self) -> None:
        res = hc.compile_arm("extensions/sdk/display/frame_producers.c")
        self.assertIn("z72_frame_producers_refresh", res.stack_usage)
        self.assertIn("z72_frame_producers_bind", res.stack_usage)

    def test_host_refresh_before_bind_does_not_install_null_wrapper(self) -> None:
        fp_src = (hc.REPO_ROOT / "extensions/sdk/display/frame_producers.c").read_text(encoding="utf-8")
        fp_src = hc.strip_arm_isms(fp_src)
        # Redirect slot pointers through vmem_u32 so the 18 firmware addresses map safely in host test.
        fp_src = fp_src.replace("(volatile u32 *)producers[i].slot", "vmem_u32(producers[i].slot)")
        fp_src = fp_src.replace("(volatile u32 *)slot", "vmem_u32(slot)")

        harness = r"""
#include "vmem_harness.h"

static void *harness_call(uint32_t addr) { (void)addr; abort(); }

#include "frame_producers_under_test.c"

static int g_wrap_calls = 0;
static z72_u32 test_wrapper(z72_frame_fn next, z72_u32 ctx, z72_u32 a, z72_u32 b, z72_u32 c)
{
    (void)next; (void)ctx; (void)a; (void)b; (void)c;
    g_wrap_calls++;
    return 0x1234u;
}

Z72_TEST(test_refresh_with_null_wrapper_leaves_slots_untouched)
{
    vmem_reset();
    wrapper = 0;
    for (u32 i = 0; i < sizeof(producers) / sizeof(*producers); ++i) {
        VMEM_WORD(producers[i].slot) = producers[i].native;
    }

    /* Calling refresh() BEFORE bind() must NOT install dispatchers that dereference NULL wrapper! */
    z72_frame_producers_refresh();
    for (u32 i = 0; i < sizeof(producers) / sizeof(*producers); ++i) {
        Z72_ASSERT_EQ(VMEM_WORD(producers[i].slot), producers[i].native);
    }

    /* Now bind wrapper -> all 18 slots get patched atomically, and invoking first() calls wrapper. */
    z72_frame_producers_bind(test_wrapper);
    for (u32 i = 0; i < sizeof(producers) / sizeof(*producers); ++i) {
        Z72_ASSERT_EQ(VMEM_WORD(producers[i].slot), (u32)producers[i].dispatch);
    }
    g_wrap_calls = 0;
    Z72_ASSERT_EQ(first(1, 2, 3, 4), 0x1234u);
    Z72_ASSERT_EQ(g_wrap_calls, 1);
}

int main(void)
{
    Z72_RUN(test_refresh_with_null_wrapper_leaves_slots_untouched);
    return z72_test_summary();
}
"""
        ok, out = hc.run_host_harness(
            harness,
            files={"frame_producers_under_test.c": fp_src},
        )
        self.assertTrue(ok, f"frame_producers guard test failed:\n{out}")


class TestTarget2PacketGuards(unittest.TestCase):
    def test_arm_compile(self) -> None:
        for rel, inc in (
            ("extensions/plugins/battery_percent/display.c", "extensions/plugins/battery_percent"),
            ("extensions/plugins/focus_distance/display.c", "extensions/plugins/focus_distance"),
        ):
            res = hc.compile_arm(rel, extra_includes=(hc.REPO_ROOT / inc,))
            self.assertGreater(len(res.stack_usage), 0)

    def test_host_battery_draw_rejects_unrelated_text_packet(self) -> None:
        bat_src = (hc.REPO_ROOT / "extensions/plugins/battery_percent/display.c").read_text(encoding="utf-8")
        bat_src = hc.redirect_raw_calls(hc.redirect_macros(hc.strip_arm_isms(bat_src)))
        # Ensure desc pointer reads map through vmem_ptr in battery_draw / render_text.
        bat_src = bat_src.replace("(const volatile unsigned short *)desc", "(const volatile unsigned short *)vmem_ptr(desc)")

        harness = r"""
#include "vmem_harness.h"
#include "lcd_orientation.h"
#include "graphics.h"

static int g_render_text_calls = 0;

int battery_enabled(void) { return 1; }
int z72_live_photo_ready(void) { return 1; }
int z72_live_defer_lcd_paint(void (*r)(void)) { (void)r; return 0; }
int z72_live_draw_ran(void) { return 0; }
void z72_overlay_present(void) {}
z72_u32 z72_lcd_live_orientation(void) { return Z72_LCD_LANDSCAPE; }
void z72_lcd_font_transform(z72_u32 m[7], z72_u32 o, int ax, int ay, int tx, int ty) { (void)m; (void)o; (void)ax; (void)ay; (void)tx; (void)ty; }

z72_u32 z72_graphics_text_descriptor(const volatile z72_u32 *message)
{
    return message[5];
}
z72_u32 z72_graphics_render_text(volatile z72_u32 *message, z72_u32 descriptor,
                                 z72_font_painter painter, int no_background)
{
    (void)message; (void)descriptor; (void)painter; (void)no_background;
    g_render_text_calls++;
    return 1u;
}

static void *harness_call(uint32_t addr)
{
    fprintf(stderr, "Unexpected firmware call 0x%08x\n", addr);
    abort();
}

#include "battery_under_test.c"

static void set_desc_bounds(u32 desc_addr, int left, int top, int right, int bottom)
{
    /* Bottom-left 720x480 font coordinates: desc[0x5e/2]=left, [0x60/2]=480-bottom, [0x62/2]=right, [0x64/2]=480-top. */
    VMEM_HALF(desc_addr + 0x5eu) = (uint16_t)left;
    VMEM_HALF(desc_addr + 0x60u) = (uint16_t)(Z72_LCD_HEIGHT - bottom);
    VMEM_HALF(desc_addr + 0x62u) = (uint16_t)right;
    VMEM_HALF(desc_addr + 0x64u) = (uint16_t)(Z72_LCD_HEIGHT - top);
}

Z72_TEST(test_battery_draw_rejects_unrelated_bounds_and_accepts_battery_box)
{
    vmem_reset();
    VMEM_WORD(Z72_ACTIVE_OUTPUT_BITS) = Z72_LCD_OUTPUT;
    VMEM_BYTE(Z72_GRAPHICS_TARGET) = 2u;
    __atomic_store_n(&battery_painting, 1u, __ATOMIC_RELEASE);

    /* Unrelated text packet (e.g. shutter speed at x=300..380, y=440..468) on target 2. */
    u32 other_desc = 0xb1920000u;
    set_desc_bounds(other_desc, 300, 440, 380, 468);
    z72_u32 msg[7] = {0, 0, 0, 0, Z72_GRAPHICS_FAMILY + 0x34u, other_desc, 0};

    g_render_text_calls = 0;
    Z72_ASSERT_EQ(battery_draw(msg), 0u);
    Z72_ASSERT_EQ(g_render_text_calls, 0);

    /* Legitimate battery text packet inside {2..62, 396..428} (battery object {10..60, 400..424}). */
    u32 bat_desc = 0xb1920200u;
    set_desc_bounds(bat_desc, 10, 400, 60, 424);
    msg[5] = bat_desc;

    g_render_text_calls = 0;
    Z72_ASSERT_EQ(battery_draw(msg), 1u);
    Z72_ASSERT_EQ(g_render_text_calls, 1);
}

int main(void)
{
    Z72_RUN(test_battery_draw_rejects_unrelated_bounds_and_accepts_battery_box);
    return z72_test_summary();
}
"""
        ok, out = hc.run_host_harness(
            harness,
            files={"battery_under_test.c": bat_src},
            extra_includes=(hc.REPO_ROOT / "extensions/plugins/battery_percent",),
        )
        self.assertTrue(ok, f"battery_percent packet guard test failed:\n{out}")

    def test_host_focus_distance_overlay_rejects_unrelated_target2_packet(self) -> None:
        fd_src = (hc.REPO_ROOT / "extensions/plugins/focus_distance/display.c").read_text(encoding="utf-8")
        fd_src = hc.redirect_raw_calls(hc.redirect_macros(hc.strip_arm_isms(fd_src)))
        gfx_src = (hc.REPO_ROOT / "extensions/sdk/display/graphics.c").read_text(encoding="utf-8")
        gfx_src = hc.redirect_raw_calls(hc.redirect_macros(hc.strip_arm_isms(gfx_src)))
        gfx_src = gfx_src.replace("((void (*)(volatile u32 *))GRAPHICS_NATIVE)", "((void (*)(volatile u32 *))harness_call(GRAPHICS_NATIVE))")
        gfx_src = gfx_src.replace("((void (*)(u32,u32))TEXT_COMPLETE)", "((void (*)(u32,u32))harness_call(TEXT_COMPLETE))")
        draw_src = (hc.REPO_ROOT / "extensions/plugins/portrait_display/draw.c").read_text(encoding="utf-8")
        draw_src = hc.redirect_raw_calls(hc.redirect_macros(hc.strip_arm_isms(draw_src)))
        draw_src = draw_src.replace("(const volatile u32 *)message[5]", "(const volatile u32 *)vmem_ptr(message[5])")
        draw_src = draw_src.replace("(const volatile u32 *)address", "(const volatile u32 *)vmem_ptr(address)")
        portrait_h = (hc.REPO_ROOT / "extensions/plugins/portrait_display/portrait.h").read_text(encoding="utf-8")
        portrait_h = hc.redirect_raw_calls(hc.redirect_macros(hc.strip_arm_isms(portrait_h)))

        harness = r"""
#include "vmem_harness.h"
#include "portrait.h"

/* Track packets passed to z72_graphics_native / z72_graphics_draw_content. */
static z72_u32 g_drawn_payloads[8][8];
static int g_drawn_count = 0;
static int g_complete_calls = 0;
static u32 g_unrel_msg[7];
static u32 g_scale_msg[7];
static int g_unrel_handled = -1;
static int g_scale_handled = -1;

/* Stubs for features & portrait siblings */
struct z72_feature {
    void *a;
    u32 (*handle_draw)(volatile u32 *);
    u32 (*draw_content)(volatile u32 *);
    u32 (*layout_draw)(volatile u32 *);
    int (*prepare_hooks)(void);
    void (*update_live)(void);
    void (*after_live)(void);
    void (*before_live_idle)(void);
    void (*after_live_idle)(void);
};
const struct z72_feature *const z72_feature_registry[4] = {0};
#define Z72_FEATURES_H
#define Z72_WORK_BUFFER_H
struct z72_buffer { unsigned char *data; void *owner; int source; };
int z72_buffer_acquire_local(struct z72_buffer *b, z72_u32 s, z72_u32 a, z72_u32 k) { (void)b; (void)s; (void)a; (void)k; return 0; }
void z72_buffer_release(struct z72_buffer *b) { (void)b; }
int z72_photo_powering_off(void) { return 0; }
#define Z72_PHOTO_CAPTURE_STATE_H

u32 rotation_enabled(void) { return 1; }
enum page current_page(void) { return LIVE; }
u32 menu_app_active(void) { return 0; }
u32 menu_orientation(void) { return 0; }
u32 last_menu_orientation(void) { return 0; }
void set_menu_orientation(u32 o, u32 r) { (void)o; (void)r; }
u32 adjustment_orientation(void) { return 0; }
void set_adjustment_orientation(u32 r) { (void)r; }
void set_external_app(u32 a) { (void)a; }
void reset_menu_layout(void) {}
u32 onscreen(struct z72_lcd_box b, int w, int h) { return b.x>=0 && b.y>=0 && b.w>0 && b.h>0 && b.x+b.w<=w && b.y+b.h<=h; }
struct z72_lcd_box tile_box(int i, int x, int y, int w, int h) { (void)i; return (struct z72_lcd_box){x,y,w,h}; }
void scale_box(struct z72_lcd_box *b, int sx, int sy, int dx, int dy) { (void)b; (void)sx; (void)sy; (void)dx; (void)dy; }
u32 stock_adjust_panel(struct z72_lcd_box b) { (void)b; return 0; }
u32 stock_hint(int t, int b) { (void)t; (void)b; return 0; }
u32 stock_dial(int t, int b) { (void)t; (void)b; return 0; }
u32 live_corner_icon(struct z72_lcd_box b) { (void)b; return 0; }
enum placement relocate_live(struct z72_lcd_box *b) { (void)b; return 0; }
enum placement relocate_box(struct z72_lcd_box *b, enum page p, u32 img) { (void)b; (void)p; (void)img; return 0; }
u32 movie_meter_segment(struct z72_lcd_box b) { (void)b; return 0; }
u32 movie_meter_label(struct z72_lcd_box p, struct z72_lcd_box *l, u32 o) { (void)p; (void)l; (void)o; return 0; }
u32 take_menu_rotation(u32 o, enum page p) { (void)o; (void)p; return 0; }
static u32 g_live_orient = Z72_LCD_LEFT;
u32 z72_lcd_live_orientation(void) { return g_live_orient; }
void z72_lcd_font_transform(z72_u32 m[7], z72_u32 o, int ax, int ay, int tx, int ty) { (void)m; (void)o; (void)ax; (void)ay; (void)tx; (void)ty; }

/* Forward declare portrait_draw */
u32 portrait_draw(volatile u32 *message);

static void mock_graphics_native(volatile u32 *msg)
{
    if (g_drawn_count < 8) {
        const u32 *p = (const u32 *)vmem_ptr(msg[5]);
        for (int i = 0; i < 8; ++i) g_drawn_payloads[g_drawn_count][i] = p[i];
        g_drawn_count++;
    }
}
static void mock_graphics_complete(u32 a, u32 b) { (void)a; (void)b; g_complete_calls++; }
static u32 mock_sprite_paint(u32 obj, u32 b, u32 c, u32 d)
{
    (void)obj; (void)b; (void)c; (void)d;
    /* While paint_stock has focus_distance's overlay active, Graphics task receives BOTH:
     * 1) an unrelated packet at top-left (10, 10, 40, 24) -> MUST NOT be hijacked by overlay_draw!
     * 2) focus_distance's own scale packet inside (260, 390, 128, 27) -> MUST be handled by overlay_draw! */
    g_unrel_handled = (int)portrait_draw(g_unrel_msg);
    g_scale_handled = (int)portrait_draw(g_scale_msg);
    return 1u;
}
static void mock_rect_paint(u32 *r) { (void)r; }
static void mock_osd_clear(const u32 *args) { (void)args; }

static void *harness_call(uint32_t addr)
{
    switch (addr) {
    case 0x1054ba99u: return (void *)mock_graphics_native;
    case 0x105a8b17u: return (void *)mock_graphics_complete;
    case 0x105a95f3u: return (void *)mock_osd_clear;
    case 0x10650bd1u: return (void *)mock_sprite_paint;
    case 0x106eefb3u: return (void *)mock_rect_paint;
    default:
        fprintf(stderr, "Unexpected firmware call 0x%08x\n", addr);
        abort();
    }
}

#undef WORD
#include "graphics_under_test.c"
#undef WORD
#define WORD Z72_DISPLAY_WORD
#include "draw_under_test.c"
#undef WORD
#undef HALF
#define scale_box fd_scale_box
#define overlay_layout fd_overlay_layout
#include "focus_distance_under_test.c"
#undef scale_box
#undef overlay_layout

Z72_TEST(test_focus_distance_overlay_only_transforms_own_bounds)
{
    vmem_reset();
    g_drawn_count = 0;
    g_complete_calls = 0;
    g_unrel_handled = -1;
    g_scale_handled = -1;

    VMEM_WORD(Z72_ACTIVE_OUTPUT_BITS) = Z72_LCD_OUTPUT;
    VMEM_BYTE(0xb181da91u) = 0u; /* LCD scene */
    VMEM_BYTE(Z72_GRAPHICS_TARGET) = 2u;

    /* Create a focus_distance widget object at 0xb1930000 with box (260, 390) .. (388, 417). */
    u32 obj = 0xb1930000u;
    VMEM_WORD(obj + 0x10u) = 260u | (390u << 16);
    VMEM_WORD(obj + 0x14u) = 388u | (417u << 16);
    VMEM_WORD(obj + 0x48u) = LCD_ROOT;

    /* Unrelated 0x17 clear rect packet at (10, 10, 40, 24) -> bottom-left y = 480 - 10 - 24 = 446. */
    u32 unrel_payload = 0xb1940000u;
    VMEM_WORD(unrel_payload + 0) = 10u;
    VMEM_WORD(unrel_payload + 4) = 446u;
    VMEM_WORD(unrel_payload + 8) = 40u;
    VMEM_WORD(unrel_payload + 12) = 24u;
    g_unrel_msg[3] = Z72_GRAPHICS_COMPLETE;
    g_unrel_msg[4] = Z72_GRAPHICS_FAMILY + 0x17u;
    g_unrel_msg[5] = unrel_payload;

    /* Focus-distance 0x17 rect packet at (260, 390, 128, 27) -> bottom-left y = 480 - 390 - 27 = 63. */
    u32 scale_payload = 0xb1940100u;
    VMEM_WORD(scale_payload + 0) = 260u;
    VMEM_WORD(scale_payload + 4) = 63u;
    VMEM_WORD(scale_payload + 8) = 128u;
    VMEM_WORD(scale_payload + 12) = 27u;
    g_scale_msg[3] = Z72_GRAPHICS_COMPLETE;
    g_scale_msg[4] = Z72_GRAPHICS_FAMILY + 0x17u;
    g_scale_msg[5] = scale_payload;

    paint_scale_bitmap(obj, 0, 0, 0);

    /* Unrelated packet MUST NOT be hijacked by focus_distance's overlay_draw! */
    Z72_ASSERT_EQ(g_unrel_handled, 0);
    /* Focus-distance's own packet MUST be handled by overlay_draw! */
    Z72_ASSERT_EQ(g_scale_handled, 1);
    Z72_ASSERT_EQ(g_drawn_count, 1);
}

Z72_TEST(test_inverted_lcd_passthrough_overlay_and_fallback_status)
{
    vmem_reset();
    g_drawn_count = 0;
    g_complete_calls = 0;
    g_live_orient = Z72_LCD_INVERTED;
    VMEM_WORD(Z72_ACTIVE_OUTPUT_BITS) = Z72_LCD_OUTPUT;
    VMEM_BYTE(0xb181da91u) = 0u;
    VMEM_BYTE(Z72_GRAPHICS_TARGET) = 2u;

    /* 1) Passthrough overlay (e.g. draw_waveform in Z72_LCD_INVERTED at {45,110,200,101}) must NOT double-rotate. */
    struct z72_lcd_overlay_layout pass = { .orientation = 0, .x = 45, .y = 110, .w = 200, .h = 101 };
    struct z72_lcd_overlay_layout prev = {0};
    int had_prev = z72_graphics_overlay_swap(&pass, &prev);
    u32 wf_payload = 0xb1940200u;
    VMEM_WORD(wf_payload + 0) = 45u;
    VMEM_WORD(wf_payload + 4) = 480u - 110u - 101u;
    VMEM_WORD(wf_payload + 8) = 200u;
    VMEM_WORD(wf_payload + 12) = 101u;
    u32 wf_msg[7] = {0};
    wf_msg[3] = Z72_GRAPHICS_COMPLETE;
    wf_msg[4] = Z72_GRAPHICS_FAMILY + 0x17u;
    wf_msg[5] = wf_payload;
    Z72_ASSERT_EQ(portrait_draw(wf_msg), 0u);
    Z72_ASSERT_EQ(g_drawn_count, 0);
    z72_graphics_overlay_swap(had_prev ? &prev : 0, 0);

    /* 2) Fallback status clear at {480,90,36,36} in Z72_LCD_INVERTED MUST still rotate (not dropped by layout.c fix). */
    u32 fb_payload = 0xb1940300u;
    VMEM_WORD(fb_payload + 0) = 480u;
    VMEM_WORD(fb_payload + 4) = 480u - 90u - 36u;
    VMEM_WORD(fb_payload + 8) = 36u;
    VMEM_WORD(fb_payload + 12) = 36u;
    u32 fb_msg[7] = {0};
    fb_msg[3] = Z72_GRAPHICS_COMPLETE;
    fb_msg[4] = Z72_GRAPHICS_FAMILY + 0x17u;
    fb_msg[5] = fb_payload;
    Z72_ASSERT_EQ(portrait_draw(fb_msg), 1u);
    Z72_ASSERT_EQ(g_drawn_count, 1);
    /* Rotated 180 deg in 720x480: x = 720 - (480 + 36) = 204, y_top = 480 - (90 + 36) = 354 -> y_bl = 90. */
    Z72_ASSERT_EQ(g_drawn_payloads[0][0], 204u);
    Z72_ASSERT_EQ(g_drawn_payloads[0][1], 90u);
    g_live_orient = Z72_LCD_LEFT;
}

int main(void)
{
    Z72_RUN(test_focus_distance_overlay_only_transforms_own_bounds);
    Z72_RUN(test_inverted_lcd_passthrough_overlay_and_fallback_status);
    return z72_test_summary();
}
"""
        ok, out = hc.run_host_harness(
            harness,
            files={
                "focus_distance_under_test.c": fd_src,
                "graphics_under_test.c": gfx_src,
                "draw_under_test.c": draw_src,
                "portrait.h": portrait_h,
            },
            extra_includes=(
                hc.REPO_ROOT / "extensions/plugins/portrait_display",
                hc.REPO_ROOT / "extensions/plugins/focus_distance",
            ),
        )
        self.assertTrue(ok, f"focus_distance overlay guard test failed:\n{out}")


if __name__ == "__main__":
    unittest.main()
