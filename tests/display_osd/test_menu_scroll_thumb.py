# SPDX-License-Identifier: MIT
"""Red -> Green tests for Item 2 [P1 Bug]:
Cross-task race & OOB read/write on menu_scroll scrollbar thumb
(`menu_scroll/live_thumb.h`, `menu_scroll/scroll.c:present`).
"""

from __future__ import annotations

from pathlib import Path
import re
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import harness_common as hc  # noqa: E402


class TestMenuScrollThumb(unittest.TestCase):
    def test_arm_compile_and_stack_usage(self) -> None:
        res = hc.compile_arm(
            "extensions/plugins/menu_scroll/scroll.c",
            extra_includes=(hc.REPO_ROOT / "extensions/plugins/menu_scroll",),
        )
        self.assertIn("refresh_view", res.stack_usage)
        self.assertLessEqual(res.stack_usage["refresh_view"].bytes, 640)
        res_trace = hc.compile_arm(
            "extensions/plugins/menu_scroll/scroll.c",
            extra_includes=(hc.REPO_ROOT / "extensions/plugins/menu_scroll",),
            defines=("Z72_MENU_SCROLL_TRACE=1",),
        )
        self.assertIn("refresh_view", res_trace.stack_usage)

    def test_host_thumb_race_oob_and_origin_sync(self) -> None:
        def _transform_scroll(for_scroll: str) -> str:
            # Replace naked ARM trampolines in scroll.c for i686 host build, preserving newlines.
            for name in ("bar_layout", "bar_measure"):
                for_scroll = re.sub(
                    rf"__attribute__\(\(naked\)\)\s+static void {name}\(void\)\s*\{{[^}}]*\}}",
                    lambda m, n=name: f"static void {n}(void) {{}}" + ("\n" * m.group(0).count("\n")),
                    for_scroll,
                )
            for_scroll = for_scroll.replace(
                "static volatile struct touch_view *const view=(volatile struct touch_view *)VIEW;",
                "static volatile struct touch_view *view;",
            )
            return for_scroll

        def _transform_thumb(for_thumb: str) -> str:
            # Map bitmap addresses cleanly via vmem_ptr in host test.
            for_thumb = for_thumb.replace("(const volatile u32 *)bitmap", "(const volatile u32 *)vmem_ptr(bitmap)")
            for_thumb = for_thumb.replace("(volatile u32 *)bitmap", "(volatile u32 *)vmem_ptr(bitmap)")
            for_thumb = for_thumb.replace("*(volatile struct scroll_rect *)(bar+0x10)", "(*(volatile struct scroll_rect *)vmem_ptr(bar+0x10))")
            return for_thumb

        # Provide hook inside paint_track to simulate a concurrent open_track() preemption
        # right after paint_track enters (and also verify whether track has a seqlock/try-lock).
        thumb_text = (hc.REPO_ROOT / "extensions/plugins/menu_scroll/live_thumb.h").read_text(encoding="utf-8")
        has_seqlock = bool(re.search(r"\bseq\b", thumb_text))

        harness = r"""
#include "vmem_harness.h"

/* Simulated 3-slot touch bitmap (1024 x 3*64 x 4 = 786432 bytes) with canary guards before & after. */
enum { TEST_H = 64, TEST_BMP_PIXELS = 1024 * 3 * TEST_H, TEST_GUARD = 1024 };
static struct {
    z72_u32 guard_before[TEST_GUARD];
    z72_u32 pixels[TEST_BMP_PIXELS];
    z72_u32 guard_after[TEST_GUARD];
} g_bmp;

enum { TEST_BMP_VADDR = 0xbd300000u };
static z72_u32 g_now_ms = 100u;
static int g_present_ok = 1;
static int g_present_fire_before_switch = 0;
static int g_present_fire_after_switch = 0;
static int g_visible_before_switch = -999;
static int g_visible_after_switch = -999;
static int g_old_y_before_switch = 0;

/* Stubs for SDK helpers */
enum z72_inline_result { Z72_INLINE_BUSY = 0, Z72_INLINE_READY = 1, Z72_INLINE_MISMATCH = 2 };
struct z72_inline_site { z72_u32 site, original, continuation, island; };
enum z72_inline_result z72_inline_call_install(const struct z72_inline_site *s, z72_u32 d) { (void)s; (void)d; return Z72_INLINE_READY; }
struct z72_diagnostic_log;
void z72_diagnostics_u32(struct z72_diagnostic_log *l, const char *k, z72_u32 v) { (void)l; (void)k; (void)v; }
struct extension_settings_file { const char *name; z72_u32 magic; int (*valid)(z72_u32); };
#define Z72_EXTENSION_SETTINGS(n, m, v) { (n), (m), (v) }
int extension_settings_select(const struct extension_settings_file *f) { (void)f; return 1; }
int extension_settings_save(const struct extension_settings_file *f, z72_u32 v) { (void)f; (void)v; return 1; }

typedef z72_u32 (*z72_menu_input_fn)(z72_u32, z72_u32, z72_u32, z72_u32);
struct z72_menu_input_client {
    int (*active)(void);
    z72_u32 (*route)(z72_u32, z72_u32, z72_u32, z72_u32, z72_menu_input_fn);
};
#include "diagnostics.h"
struct z72_feature {
    void (*load_settings)(void);
    void (*install_hooks)(void);
    void (*update_live)(void);
    const struct z72_diagnostics_source *diagnostics;
    const struct z72_menu_input_client *menu_input;
};

#define Z72_EXTENSION_SETTINGS_H
#define Z72_FEATURES_H
#define Z72_INLINE_CALL_H
#define Z72_MENU_INPUT_H
#define Z72_MENU_SCROLL_TRACE_H
#define Z72_MENU_SCROLL_TRACE 0
#define SCROLL_TRACE(...) ((void)0)

/* Forward decl for refresh_view invoked from mock_present_lcd */
static void refresh_view(z72_u32 channel);

static z72_u32 mock_now(void) { return g_now_ms; }
static z72_u32 mock_find_bar(z72_u32 id, z72_u32 root) { (void)id; (void)root; return 0xb1900200u; }
static void mock_present_channel(z72_u32 ch) { (void)ch; }
static z72_u32 mock_present_lcd(z72_u32 ch, volatile void *lcd_ptr, z72_u32 anim, z72_u32 cb);

static void *harness_call(uint32_t addr)
{
    switch (addr) {
    case 0x1062e59du: return (void *)mock_now;
    case 0x10635cefu: return (void *)mock_find_bar;
    case 0x1057758du: return (void *)mock_present_channel;
    case 0x1063762du: return (void *)mock_present_lcd;
    default:
        fprintf(stderr, "Unexpected firmware call 0x%08x\n", addr);
        abort();
    }
}

#include "scroll_under_test.c"

static z72_u32 mock_present_lcd(z72_u32 ch, volatile void *lcd_ptr, z72_u32 anim, z72_u32 cb)
{
    (void)ch; (void)anim; (void)cb;
    const volatile struct scroll_rect *r = (const volatile struct scroll_rect *)lcd_ptr;
    if (g_present_fire_before_switch) {
        /* Display task refreshes at OLD y BEFORE hardware switches crop to r->y! */
        VMEM_HALF(0xb1d6693eu) = (uint16_t)g_old_y_before_switch;
        refresh_view(0u);
        g_visible_before_switch = __atomic_load_n(&track.visible, __ATOMIC_ACQUIRE);
    }
    if (!g_present_ok) return 0u;
    /* Hardware switches LCD crop to new r->y and refreshes synchronously in mode 0. */
    VMEM_HALF(0xb1d6693eu) = (uint16_t)r->y;
    if (g_present_fire_after_switch) {
        refresh_view(0u);
        g_visible_after_switch = __atomic_load_n(&track.visible, __ATOMIC_ACQUIRE);
    }
    return 1u;
}

static void setup_valid_track_env(int bar_x, int bar_right, int bar_y, int bar_bottom)
{
    vmem_reset();
    memset(&g_bmp, 0, sizeof(g_bmp));
    for (uint32_t i = 0; i < TEST_GUARD; ++i) {
        g_bmp.guard_before[i] = 0xdeadbeefu;
        g_bmp.guard_after[i] = 0xcafebabeu;
    }
    vmem_map_region(TEST_BMP_VADDR, sizeof(g_bmp.pixels), g_bmp.pixels);
    view = (volatile struct touch_view *)vmem_ptr(VIEW);
    memset((void *)view, 0, sizeof(*view));
    memset(&list, 0, sizeof(list));
    memset(&track, 0, sizeof(track));

    /* Map non-cacheable OSD section 0xbd3 in page table. */
    VMEM_WORD(0xb2b74000u + 4u * ((u32)TEST_BMP_VADDR >> 20)) = (((u32)TEST_BMP_VADDR >> 20) << 20) | 0x14422u;

    refresh_hook = Z72_INLINE_READY;
    list.page = 0xb1900000u;
    list.pitch = 40;
    list.height = TEST_H;
    list.rows.slots = 4;
    list.rows.last = 16;
    list.origin = 4;

    VMEM_WORD(list.page + 0x0cu) = 0xb1900100u; /* root */
    VMEM_WORD(list.page + 0x28u) = 0xb1900180u; /* header */
    VMEM_WORD(0xb1900180u) = 0u;

    /* Bar widget at 0xb1900200 */
    VMEM_WORD(0xb1900200u + 0x98u) = 0u;
    VMEM_WORD(0xb1900200u + 0xa0u) = (u32)(list.rows.last * list.pitch + 1);
    VMEM_HALF(0xb1900200u + 0xa6u) = 0u;
    VMEM_HALF(0xb1900200u + 0xaau) = 8u;
    volatile struct scroll_rect *box = (volatile struct scroll_rect *)vmem_ptr(0xb1900200u + 0x10u);
    box->x = (short)bar_x;
    box->y = (short)bar_y;
    box->right = (short)bar_right;
    box->bottom = (short)bar_bottom;

    view->output.right = 992;
    view->lcd.right = 992;
    view->screen_size = LCD_WIDTH | (LCD_HEIGHT << 16);
    view->source_size = 720u | (480u << 16);
    view->bounds.x = 0;
    view->bounds.y = 40;
    view->bounds.right = 696;
    view->bounds.bottom = 40 + list.pitch * list.rows.slots;
    view->bitmap = TEST_BMP_VADDR;
    view->bitmap_size = LCD_WIDTH | ((u32)(3 * TEST_H) << 16);
    view->horizontal = 0;

    VMEM_WORD(TOUCH_BITMAP) = TEST_BMP_VADDR;
    VMEM_WORD(TOUCH + 0x18u) = LIST_BOUNDS;
    VMEM_WORD(0xb1d66934u) = TEST_BMP_VADDR;
    VMEM_WORD(0xb1d66938u) = LCD_WIDTH | ((u32)(3 * TEST_H) << 16);
    VMEM_HALF(0xb1d66940u) = LCD_WIDTH;
    VMEM_HALF(0xb1d6693eu) = TEST_H;

    /* Paint distinct white thumb and dark track pixels in center slot so open_track samples them. */
    for (int x = 992; x < 1024; ++x) {
        g_bmp.pixels[(TEST_H + 10) * LCD_WIDTH + x] = 0xffffffffu;
        g_bmp.pixels[(TEST_H + 26) * LCD_WIDTH + x] = 0xff404040u;
    }
}

Z72_TEST(test_failed_open_track_does_not_clobber_active_geometry)
{
    setup_valid_track_env(702, 718, 44, 196);
    Z72_ASSERT_EQ(open_track(TEST_BMP_VADDR, LCD_WIDTH, 3u * TEST_H), 1);

    /* Now attempt a failing open_track where computed left < edge (bar_x = 696 -> left = 989 < 992 -> returns -2). */
    volatile struct scroll_rect *box = (volatile struct scroll_rect *)vmem_ptr(0xb1900200u + 0x10u);
    box->x = 696;
    box->right = 718;
    Z72_ASSERT_EQ(open_track(TEST_BMP_VADDR, LCD_WIDTH, 3u * TEST_H), -2);

    /* Active track must NOT have been mutated to invalid left=989 (which causes right-left > TRACK_MAX_WIDTH
     * or negative/OOB indexing in paint_track!). Refreshing must paint strictly within valid bounds. */
    refresh_view(0u);
    for (int y = TEST_H; y < 2 * TEST_H; ++y) {
        /* x=989..991 is OUTSIDE the scrollbar track (edge=992) and MUST NOT be overwritten! */
        Z72_ASSERT_EQ(g_bmp.pixels[y * LCD_WIDTH + 990], 0u);
    }
}

Z72_TEST(test_seqlock_protects_concurrent_geometry_mutation_and_no_oob)
{
    setup_valid_track_env(702, 718, 44, 196);
    Z72_ASSERT_EQ(open_track(TEST_BMP_VADDR, LCD_WIDTH, 3u * TEST_H), 1);

    /* Must have seqlock/generation synchronization so paint_track skips when writer is active. */
    Z72_ASSERT_EQ(HAS_SEQLOCK, 1);

#if HAS_SEQLOCK
    /* Simulate GUI task mid-open_track() (odd seq, torn geometry with out-of-range right/height). */
    u32 saved_seq = track.seq;
    track.seq = saved_seq | 1u;
    track.cfg.height = TEST_H * 4; /* Would overrun g_bmp.pixels into guard_after if read! */
    track.cfg.left = 1015;
    track.cfg.right = 1060; /* > LCD_WIDTH and > TRACK_MAX_WIDTH */
    u32 before_refreshes = track.refreshes;
    refresh_view(0u);
    /* Must bail out cleanly without writing VRAM or crashing! */
    Z72_ASSERT_EQ(track.refreshes, before_refreshes);
    for (uint32_t i = 0; i < TEST_GUARD; ++i) {
        Z72_ASSERT_EQ(g_bmp.guard_before[i], 0xdeadbeefu);
        Z72_ASSERT_EQ(g_bmp.guard_after[i], 0xcafebabeu);
    }
    track.seq = saved_seq;
#endif
}

Z72_TEST(test_present_origin_sync_before_during_and_on_reject)
{
    setup_valid_track_env(702, 718, 44, 196);
    list.origin = 4;
    Z72_ASSERT_EQ(open_track(TEST_BMP_VADDR, LCD_WIDTH, 3u * TEST_H), 1);

    /* Initial paint at old_origin=4, y=2*TEST_H (representing row 4 + 4 = 8). */
    VMEM_HALF(0xb1d6693eu) = 2 * TEST_H;
    refresh_view(0u);
    int expected_row8_top = track.cfg_top_expr + scroll_thumb_top(4, 2 * TEST_H, TEST_H, 4, 16, track.cfg_travel_expr);
    Z72_ASSERT_EQ(__atomic_load_n(&track.visible, __ATOMIC_ACQUIRE), expected_row8_top);

    /* Now simulate roll(direction=+1): list.origin advances from 4 -> 12, present(-4*pitch, 0) sets view->lcd.y = 0.
     * Note row at (origin=12, y=0) is ALSO row 8!
     * BUG on unfixed code: present() updates track.origin=12 BEFORE 0x1063762du switches y from 2*TEST_H to 0!
     * So if Display task refreshes at old y=2*TEST_H before the switch, it computes (origin=12, y=2*TEST_H) = row 16! */
    list.origin = 12;
    g_old_y_before_switch = 2 * TEST_H;
    g_present_ok = 1;
    g_present_fire_before_switch = 1;
    g_present_fire_after_switch = 1;
    g_visible_before_switch = -999;
    g_visible_after_switch = -999;
    Z72_ASSERT_EQ(present(-list.rows.slots * list.pitch, 0), 1);

    /* Refresh BEFORE switch (y still 2*TEST_H) MUST still show row 8, NOT jumped to row 16! */
    Z72_ASSERT_EQ(g_visible_before_switch, expected_row8_top);
    /* Refresh DURING/AFTER switch (y now 0) MUST ALSO show row 8 (using new origin=12)! */
    Z72_ASSERT_EQ(g_visible_after_switch, expected_row8_top);

    /* Now test REJECT (0x1063762du returns 0): track.origin MUST stay at 12, NOT change to 20! */
    list.origin = 20;
    g_present_ok = 0;
    g_present_fire_before_switch = 0;
    g_present_fire_after_switch = 0;
    Z72_ASSERT_EQ(present(-list.rows.slots * list.pitch, 0), 0);
    Z72_ASSERT_EQ(__atomic_load_n(&track.origin, __ATOMIC_ACQUIRE), 12);
}

int main(void)
{
    Z72_RUN(test_failed_open_track_does_not_clobber_active_geometry);
    Z72_RUN(test_seqlock_protects_concurrent_geometry_mutation_and_no_oob);
    Z72_RUN(test_present_origin_sync_before_during_and_on_reject);
    return z72_test_summary();
}
"""
        harness = harness.replace("HAS_SEQLOCK", "1" if has_seqlock else "0")
        if has_seqlock:
            harness = harness.replace("track.cfg_top_expr", "track.cfg.top")
            harness = harness.replace("track.cfg_travel_expr", "track.cfg.travel")
        else:
            harness = harness.replace("track.cfg_top_expr", "track.top")
            harness = harness.replace("track.cfg_travel_expr", "track.travel")

        ok, out = hc.run_host_harness(
            harness,
            wrapped_files={
                "scroll_under_test.c": ("extensions/plugins/menu_scroll/scroll.c", (_transform_scroll,)),
                "live_thumb.h": ("extensions/plugins/menu_scroll/live_thumb.h", (_transform_thumb,)),
            },
            extra_includes=(hc.REPO_ROOT / "extensions/plugins/menu_scroll",),
        )
        self.assertTrue(ok, f"menu_scroll live_thumb host test failed:\n{out}")


if __name__ == "__main__":
    unittest.main()
