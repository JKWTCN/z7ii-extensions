/* SPDX-License-Identifier: MIT */
/* z72-test: arch=i686 */
/* z72-test: flags=-Wno-sign-compare -Wno-missing-field-initializers -Wno-unused-parameter -Wno-pointer-to-int-cast -Wno-int-to-pointer-cast */
/* z72-test: include=extensions/plugins/menu_scroll */
/* z72-test: include=extensions/sdk/core */
/* z72-test: wrap-src=extensions/plugins/menu_scroll/live_thumb.h as=live_thumb_wrapped.h strip-asm=1 guard-macros=WORD,HALF,CALL */
/* Standalone host-C test covering menu_scroll/live_thumb.h close_track() PR #95 diff lines [26-28,30-31,33-34]. */

#include "z72.h"
#include "z72_test.h"
#include "z72_mock_mmio.h"

typedef z72_u32 u32;
#define WORD(a) z72_mock_word((u32)(a))
#define HALF(a) z72_mock_half((u32)(a))
static void mock_nop(u32 a) { (void)a; }
static void *lt_mock_call(u32 addr) { (void)addr; return (void *)mock_nop; }
#define CALL(a, r, ...) ((r (*)(__VA_ARGS__))lt_mock_call((u32)(a)))

enum { Z72_INLINE_READY = 1, TOUCH = 0xb1810000u, LIST_BOUNDS = 1 };
struct scroll_rect { int x, y, right, bottom; };
struct touch_view {
    struct scroll_rect output, lcd, bounds;
    u32 screen_size, source_size, bitmap, bitmap_size, horizontal;
};
static struct touch_view g_view;
static struct touch_view *view = &g_view;
static struct {
    u32 page, pitch;
    int height, origin;
    struct { int last, slots; } rows;
} list;
static int refresh_hook = Z72_INLINE_READY;
static int scroll_thumb(int r, int l, int m, int s) { (void)r; (void)l; (void)m; (void)s; return 16; }
static int scroll_div(int a, int b) { return b ? a / b : 0; }
static int scroll_thumb_top(int o, int y, int h, int s, int l, int t)
{
    (void)o; (void)y; (void)h; (void)s; (void)l; (void)t;
    return 0;
}

#include "live_thumb_wrapped.h"

Z72_TEST(test_close_track_clears_state_and_advances_seqlock)
{
    memset(&track, 0, sizeof(track));
    track.seq = 4u;
    track.bitmap = 0xbd300000u;
    track.cfg.bitmap = 0xbd300000u;
    track.pending_valid = 1;
    track.visible = 12;

    close_track();

    Z72_ASSERT_EQ(track.seq, 6u);
    Z72_ASSERT_EQ(track.bitmap, 0u);
    Z72_ASSERT_EQ(track.cfg.bitmap, 0u);
    Z72_ASSERT_EQ(track.pending_valid, 0);
    Z72_ASSERT_EQ(track.visible, -1);

    /* Calling track_begin_origin/track_finish_origin after close_track is a safe no-op. */
    track.origin_seq = 2u;
    track_begin_origin(5, 10);
    track_finish_origin(5, 1);
    Z72_ASSERT_EQ(track.origin_seq, 2u);
    Z72_ASSERT_EQ(track.pending_valid, 0);
}

int main(void)
{
    Z72_RUN(test_close_track_clears_state_and_advances_seqlock);
    return z72_test_summary();
}
