/* SPDX-License-Identifier: MIT */
/* z72-test: arch=i686 */
/* z72-test: flags=-Wno-sign-compare -Wno-missing-field-initializers -Wno-unused-parameter -Wno-pointer-to-int-cast -Wno-int-to-pointer-cast */
/* z72-test: include=extensions/plugins/focus_distance */
/* z72-test: include=extensions/sdk/display */
/* z72-test: include=extensions/sdk/core */
/* z72-test: include=extensions/sdk/abi */
/* z72-test: wrap-src=extensions/plugins/focus_distance/display.c as=fd_display_wrapped.c guard-macros=CALL,HALF */
/* z72-test: wrap-src=extensions/sdk/display/display_state.h as=display_state.h guard-macros=Z72_DISPLAY_WORD,Z72_DISPLAY_BYTE */
/* Standalone host-C tests for focus_distance/display.c PR #95 diff lines [152-154,162,238-247,249]. */

#include "z72.h"
#include "z72_test.h"
#include "z72_mock_mmio.h"

#define Z72_DISPLAY_WORD(a) z72_mock_word((z72_u32)(a))
#define Z72_DISPLAY_BYTE(a) z72_mock_byte((z72_u32)(a))
#define HALF(a) z72_mock_half((z72_u32)(a))
static void *fd_mock_call(z72_u32 addr);
#define CALL(a, r, ...) ((r (*)(__VA_ARGS__))fd_mock_call((z72_u32)(a)))

#define Z72_FEATURES_H
struct z72_feature {
    int (*prepare_hooks)(void);
    void (*update_live)(void);
    void (*after_live)(void);
    void (*before_live_idle)(void);
    void (*after_live_idle)(void);
};
#define Z72_GRAPHICS_H
struct z72_lcd_overlay_layout { z72_u32 orientation; int dx, dy, x, y, w, h; };
static int g_swap_calls;
static int g_has_overlay;
static struct z72_lcd_overlay_layout g_cur_overlay;
static int z72_graphics_overlay_swap(const struct z72_lcd_overlay_layout *next,
                                     struct z72_lcd_overlay_layout *prev)
{
    ++g_swap_calls;
    int had = g_has_overlay;
    if (had && prev) *prev = g_cur_overlay;
    if (next) {
        g_cur_overlay = *next;
        g_has_overlay = 1;
    } else {
        g_has_overlay = 0;
    }
    return had;
}
static void z72_graphics_native(volatile z72_u32 *msg) { (void)msg; }
static void z72_graphics_draw_content(volatile z72_u32 *msg) { (void)msg; }

#define Z72_PHOTO_CAPTURE_STATE_H
static int z72_photo_powering_off(void) { return 0; }
static int z72_photo_capture_idle(void) { return 1; }

static z72_u32 g_live_orient;
#define Z72_LCD_ORIENTATION_H
enum { Z72_LCD_LANDSCAPE = 0, Z72_LCD_LEFT = 1, Z72_LCD_RIGHT = 2, Z72_LCD_INVERTED = 3 };
static inline z72_u32 z72_lcd_live_orientation(void) { return g_live_orient; }

static z72_u32 g_rect_draw_calls;
static void mock_rect_paint(z72_u32 object)
{
    (void)object;
    ++g_rect_draw_calls;
}
static z72_u32 mock_zero(void) { return 0; }
static void *fd_mock_call(z72_u32 addr)
{
    switch (addr) {
    case 0x106eefb3u: return (void *)mock_rect_paint;
    case 0x10620b9du: return (void *)mock_zero;
    default: return (void *)mock_zero;
    }
}

#include "fd_display_wrapped.c"

static z72_u32 g_active_out;
static unsigned char g_scene;
static z72_u32 g_obj_buf[40];

Z72_TEST(test_clear_lcd_scale_swaps_and_restores_overlay)
{
    z72_mock_mmio_reset_all();
    g_active_out = Z72_LCD_OUTPUT;
    g_scene = 0u; /* LCD scene */
    g_live_orient = Z72_LCD_LEFT;
    g_swap_calls = 0;
    g_has_overlay = 0;
    g_rect_draw_calls = 0;
    z72_mock_mem_map(Z72_ACTIVE_OUTPUT_BITS, &g_active_out, sizeof(g_active_out));
    z72_mock_mem_map(0xb181da91u, &g_scene, sizeof(g_scene));

    /* clear_lcd_scale() with no previous overlay swaps in layout and clears back to 0. */
    clear_lcd_scale(Z72_LCD_LEFT);
    Z72_ASSERT_EQ(g_swap_calls, 2);
    Z72_ASSERT_EQ(g_has_overlay, 0);

    /* With a pre-existing overlay, clear_lcd_scale() preserves and restores it. */
    struct z72_lcd_overlay_layout prev = { Z72_LCD_RIGHT, 1, 2, 10, 20, 30, 40 };
    z72_graphics_overlay_swap(&prev, 0);
    g_swap_calls = 0;
    clear_lcd_scale(Z72_LCD_INVERTED);
    Z72_ASSERT_EQ(g_swap_calls, 2);
    Z72_ASSERT_EQ(g_has_overlay, 1);
    Z72_ASSERT_EQ(g_cur_overlay.orientation, (z72_u32)Z72_LCD_RIGHT);
    Z72_ASSERT_EQ(g_cur_overlay.x, 10);
}

Z72_TEST(test_paint_distance_lcd_overlay_and_degenerate_bounds)
{
    z72_mock_mmio_reset_all();
    g_active_out = Z72_LCD_OUTPUT;
    g_scene = 0u;
    g_live_orient = Z72_LCD_LEFT;
    g_swap_calls = 0;
    g_has_overlay = 0;
    z72_mock_mem_map(Z72_ACTIVE_OUTPUT_BITS, &g_active_out, sizeof(g_active_out));
    z72_mock_mem_map(0xb181da91u, &g_scene, sizeof(g_scene));

    memset(g_obj_buf, 0, sizeof(g_obj_buf));
    z72_u32 obj_addr = 0xb1840000u;
    z72_mock_mem_map(obj_addr, g_obj_buf, sizeof(g_obj_buf));

    /* Non-LCD root skips overlay swap. */
    g_obj_buf[0x48 / 4] = EVF_ROOT;
    paint_distance(obj_addr);
    Z72_ASSERT_EQ(g_swap_calls, 0);

    /* LCD root with degenerate w<=0 skips overlay swap (lines 238-244). */
    g_obj_buf[0x48 / 4] = LCD_ROOT;
    g_obj_buf[0x10 / 4] = 100u | (200u << 16);
    g_obj_buf[0x14 / 4] = 100u | (240u << 16);
    paint_distance(obj_addr);
    Z72_ASSERT_EQ(g_swap_calls, 0);

    /* Valid LCD root box swaps overlay layout around paint_number and restores (lines 245-249). */
    g_obj_buf[0x14 / 4] = 292u | (240u << 16);
    g_obj_buf[0x44 / 4] = 1u; /* dirty */
    g_obj_buf[10] = 1u;       /* visible */
    g_obj_buf[2] = 350u;      /* 3.50m */
    paint_distance(obj_addr);
    Z72_ASSERT_EQ(g_swap_calls, 2);
    Z72_ASSERT_EQ(g_has_overlay, 0);

    /* Pre-existing overlay is restored cleanly after paint_distance. */
    struct z72_lcd_overlay_layout prev = { Z72_LCD_RIGHT, 3, 4, 5, 6, 70, 80 };
    z72_graphics_overlay_swap(&prev, 0);
    g_swap_calls = 0;
    paint_distance(obj_addr);
    Z72_ASSERT_EQ(g_swap_calls, 2);
    Z72_ASSERT_EQ(g_has_overlay, 1);
    Z72_ASSERT_EQ(g_cur_overlay.orientation, (z72_u32)Z72_LCD_RIGHT);
    Z72_ASSERT_NO_MMIO_FAULTS();
}

int main(void)
{
    Z72_RUN(test_clear_lcd_scale_swaps_and_restores_overlay);
    Z72_RUN(test_paint_distance_lcd_overlay_and_degenerate_bounds);
    return z72_test_summary();
}
