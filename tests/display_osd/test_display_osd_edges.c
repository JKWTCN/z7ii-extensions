/* SPDX-License-Identifier: MIT */
/* z72-test: arch=i686 */
/* z72-test: flags=-Wno-sign-compare -Wno-missing-field-initializers -Wno-unused-parameter -Wno-pointer-to-int-cast -Wno-int-to-pointer-cast -Wno-ignored-attributes -Wno-uninitialized */
/* z72-test: include=extensions/plugins/date_stamp */
/* z72-test: include=extensions/sdk/display */
/* z72-test: include=extensions/sdk/core */
/* z72-test: include=extensions/sdk/abi */
/* z72-test: wrap-src=extensions/plugins/date_stamp/render.c as=date_stamp_render.c strip-asm=1 guard-macros=WORD */
/* z72-test: wrap-src=extensions/sdk/display/graphics.c as=sdk_graphics.c guard-macros=WORD */
/* Deep host-C edge tests for date_stamp/render.c (including PR #95 paths) and sdk/display/graphics.c. */

#include "z72.h"
#include "z72_test.h"
#include "z72_mock_mmio.h"
/* Stub feature_registry.h symbols before including graphics.c */
#define Z72_FEATURE_REGISTRY_H
#define Z72_FEATURE_COUNT 2u
#define Z72_MODULE_COUNT 1u
#define WORD(a) z72_mock_word((z72_u32)(a))

/* Mock slave_peer cache hooks for date_stamp/render.c */
#define Z72_SLAVE_PEER_H
static z72_u32 ds_clean_calls, ds_clean_inv_calls, ds_inv_calls;
static inline void z72_slave_peer_clean(const void *p, z72_u32 b) { (void)p; (void)b; ++ds_clean_calls; }
static inline void z72_slave_peer_clean_invalidate(const void *p, z72_u32 b) { (void)p; (void)b; ++ds_clean_inv_calls; }
static inline void z72_slave_peer_invalidate(const void *p, z72_u32 b) { (void)p; (void)b; ++ds_inv_calls; }

/* Mock jpeg_backup.h */
#define Z72_JPEG_BACKUP_H
static _Alignas(64) unsigned char ds_backup_buf[512 * 1024];
static int ds_backup_ok = 1;
typedef struct { int active; } z72_jpeg_backup;
static inline unsigned char *z72_jpeg_backup_acquire(z72_jpeg_backup *s, z72_u32 bytes)
{
    if (!ds_backup_ok || bytes > sizeof(ds_backup_buf)) return 0;
    s->active = 1;
    return ds_backup_buf;
}
static inline void z72_jpeg_backup_release(z72_jpeg_backup *s) { s->active = 0; }

/* Real date_stamp/render.c wrapped cleanly with strip-asm=1 and guarded WORD macro */
#include "date_stamp_render.c"

/* Minimal Z72_FEATURES_H declaration for sdk/display/graphics.c without needing generated feature_registry.h */
#define Z72_FEATURES_H
struct z72_feature {
    z72_u32 (*handle_draw)(volatile z72_u32 *);
    z72_u32 (*draw_content)(volatile z72_u32 *);
    z72_u32 (*layout_draw)(volatile z72_u32 *);
};
static int gfx_backdrop_calls;
static int mock_backdrop_clear(const short rect[4]) { (void)rect; ++gfx_backdrop_calls; return 1; }
static const struct z72_feature gfx_dummy_feat_a = { 0 };
static const struct z72_feature gfx_dummy_feat_b = { 0 };
static const struct z72_feature *const z72_feature_registry[Z72_FEATURE_COUNT] = {
    &gfx_dummy_feat_a,
    &gfx_dummy_feat_b,
};
#include "sdk_graphics.c"

Z72_TEST(test_date_stamp_publish_snapshot_local_remote_and_torn)
{
    ds_clean_calls = ds_inv_calls = 0;
    struct stamp_channel ch;
    memset(&ch, 0, sizeof(ch));
    struct stamp_style st = {
        .enabled = 1,
        .font = STAMP_MONO,
        .size = 3,
        .margin = 4,
        .horizontal = 90,
        .vertical = 90,
        .opacity = 200,
        .glow = 1,
        .y = 235,
        .cb = 128,
        .cr = 128,
        .format = { STAMP_YEAR, '-', STAMP_MONTH, '-', STAMP_DAY, ' ', STAMP_HOUR, ':', STAMP_MINUTE, 0 },
    };

    /* Odd generation simulates torn writer -> snapshot returns 0. */
    ch.generation = 1u;
    struct stamp_style out;
    Z72_ASSERT_EQ(z72_stamp_snapshot(&ch, &out, 0), 0);

    /* Local publish + snapshot round-trip. */
    ch.generation = 0u;
    z72_stamp_publish(&ch, &st, 0);
    Z72_ASSERT_EQ(ds_clean_calls, 0u);
    memset(&out, 0, sizeof(out));
    Z72_ASSERT_EQ(z72_stamp_snapshot(&ch, &out, 0), 1);
    Z72_ASSERT_EQ(out.font, (u32)STAMP_MONO);
    Z72_ASSERT_EQ(out.glow, 1u);

    /* Remote publish + snapshot invokes peer cache clean/invalidate. */
    z72_stamp_publish(&ch, &st, 1);
    Z72_ASSERT_EQ(ds_clean_calls, 3u);
    Z72_ASSERT_EQ(z72_stamp_snapshot(&ch, &out, 1), 1);
    Z72_ASSERT_EQ(ds_inv_calls, 2u);

    /* Disabled style rejected by snapshot. */
    st.enabled = 0;
    z72_stamp_publish(&ch, &st, 0);
    Z72_ASSERT_EQ(z72_stamp_snapshot(&ch, &out, 0), 0);
}

Z72_TEST(test_date_stamp_date_text_glyph_plan_and_transfer)
{
    struct stamp_style st = {
        .enabled = 1,
        .font = STAMP_SEGMENTS,
        .size = 3,
        .margin = 2,
        .horizontal = 80,
        .vertical = 80,
        .opacity = 255,
        .glow = 0,
        .y = 240,
        .cb = 128,
        .cr = 128,
        .format = { STAMP_YEAR_SHORT, '/', STAMP_MONTH, '.', STAMP_DAY, '\'', STAMP_SECOND, 0 },
    };
    char text[TEXT_MAX];
    /* Valid leap day 2024-02-29 12:34:56 */
    byte leap[8] = { 0xe8, 0x07, 2, 29, 12, 34, 56, 0 };
    Z72_ASSERT_GT(date_text(leap, &st, text), 0);
    /* Invalid non-leap 2023-02-29 rejected */
    byte non_leap[8] = { 0xe7, 0x07, 2, 29, 12, 34, 56, 0 };
    Z72_ASSERT_EQ(date_text(non_leap, &st, text), 0);
    /* Out-of-range year/hour rejected */
    byte bad_yr[8] = { 0x00, 0x00, 1, 1, 0, 0, 0, 0 };
    Z72_ASSERT_EQ(date_text(bad_yr, &st, text), 0);

    /* Exercise mono and seven-seg glyphs plus all punctuation. */
    byte rows[ROWS];
    glyph(rows, '8', STAMP_MONO);
    Z72_ASSERT_NE(rows[2], 0u);
    glyph(rows, '5', STAMP_SEGMENTS);
    Z72_ASSERT_NE(rows[1], 0u);
    glyph(rows, ':', STAMP_SEGMENTS);
    Z72_ASSERT_NE(rows[4], 0u);
    glyph(rows, '-', STAMP_SEGMENTS);
    Z72_ASSERT_NE(rows[5], 0u);
    glyph(rows, '\'', STAMP_SEGMENTS);
    Z72_ASSERT_NE(rows[1], 0u);
    glyph(rows, '/', STAMP_SEGMENTS);
    Z72_ASSERT_NE(rows[1], 0u);

    /* Test plan_stamp for orientations 0, 1, 2 and apply/restore round-trip on host buffers. */
    static _Alignas(64) byte y_plane[640 * 480];
    static _Alignas(64) byte uv_plane[640 * 480];
    static _Alignas(64) byte y_orig[640 * 480];
    static _Alignas(64) byte uv_orig[640 * 480];
    memset(y_plane, 40, sizeof(y_plane));
    memset(uv_plane, 128, sizeof(uv_plane));
    memcpy(y_orig, y_plane, sizeof(y_plane));
    memcpy(uv_orig, uv_plane, sizeof(uv_plane));

    struct z72_xpan_nv16 shape = {
        .y = (u32)(uintptr_t)y_plane,
        .uv = (u32)(uintptr_t)uv_plane,
        .width = 640,
        .height = 480,
        .pitch_y = 640,
        .pitch_uv = 640,
        .format = 1,
    };
    struct stamp_surface img = { .shape = shape, .ybytes = 640u * 480u, .uvbytes = 640u * 480u, .cy = 1, .cuv = 1 };

    for (u32 orient = 0; orient <= 2; ++orient) {
        for (int glow = 0; glow <= 1; ++glow) {
            st.glow = (u32)glow;
            st.opacity = glow ? 200u : 255u;
            st.font = glow ? STAMP_MONO : STAMP_SEGMENTS;
            struct stamp_plan p;
            Z72_ASSERT_EQ(plan_stamp(&p, &shape, &st, leap, orient, 0), 1);
            u32 bsz = backup_plane_bytes(&p);
            Z72_ASSERT_GT(bsz, 0u);
            Z72_ASSERT_LE(2u * bsz, (u32)sizeof(ds_backup_buf));
            ds_clean_calls = ds_clean_inv_calls = 0;
            transfer(&img, &p, &st, ds_backup_buf, ds_backup_buf + bsz, 0);
            Z72_ASSERT_GT(ds_clean_inv_calls, 0u);
            Z72_ASSERT_GT(ds_clean_calls, 0u);
            /* Undo must restore every single byte bit-exactly! */
            transfer(&img, &p, &st, ds_backup_buf, ds_backup_buf + bsz, 1);
            Z72_ASSERT_EQ(memcmp(y_plane, y_orig, sizeof(y_plane)), 0);
            Z72_ASSERT_EQ(memcmp(uv_plane, uv_orig, sizeof(uv_plane)), 0);
        }
    }

    /* Invalid orientation and backup-bounded preview mode. */
    struct stamp_plan bad_p;
    Z72_ASSERT_EQ(plan_stamp(&bad_p, &shape, &st, leap, 5u, 0), 0);
    st.size = 6;
    Z72_ASSERT_EQ(plan_stamp(&bad_p, &shape, &st, leap, 0u, 1), 1);
}

Z72_TEST(test_date_stamp_surface_and_plane_validation)
{
    z72_mock_mmio_reset_all();
    static u32 pt[16];
    /* Map sections 0xb60..0xb63 as uncached (0x14422) and 0xb64..0xb67 as cached (0x14426). */
    for (u32 i = 0; i < 4; ++i) pt[i] = ((0xb60u + i) << 20) | 0x14422u;
    for (u32 i = 4; i < 8; ++i) pt[i] = ((0xb60u + i) << 20) | 0x14426u;
    z72_mock_mem_map(PAGE_TABLE + 0xb60u * 4u, pt, sizeof(pt));

    struct z72_xpan_nv16 s = {
        .y = 0xb6000000u,
        .uv = 0xb6400000u,
        .width = 640,
        .height = 480,
        .pitch_y = 640,
        .pitch_uv = 640,
        .format = 1,
    };
    struct stamp_surface out;
    Z72_ASSERT_EQ(surface(&out, &s), 1);
    Z72_ASSERT_EQ(out.cy, 0);
    Z72_ASSERT_EQ(out.cuv, 1);

    /* Overlapping planes, odd width, bad format, and unaligned cached pitch rejected. */
    s.uv = s.y + 64u;
    Z72_ASSERT_EQ(surface(&out, &s), 0);
    s.uv = 0xb6400000u;
    s.width = 641;
    Z72_ASSERT_EQ(surface(&out, &s), 0);
    s.width = 640;
    s.format = 2;
    Z72_ASSERT_EQ(surface(&out, &s), 0);
    s.format = 1;
    s.pitch_uv = 642;
    Z72_ASSERT_EQ(surface(&out, &s), 0);
    Z72_ASSERT_EQ(plane(0xb6000004u, 64u), -1);
    Z72_ASSERT_EQ(plane(0x10000000u, 64u), -1);
    Z72_ASSERT_NO_MMIO_FAULTS();
}

Z72_TEST(test_graphics_overlay_seqlock_retry_and_backdrop)
{
    z72_mock_mmio_reset_all();
    overlay_active = 0;
    overlay_seq = 0;
    gfx_backdrop_calls = 0;

    short rect[4] = { 0, 0, 100, 50 };
    Z72_ASSERT_EQ(z72_graphics_clear_lcd_backdrop(rect), 0);
    z72_graphics_bind_lcd_backdrop(mock_backdrop_clear);
    Z72_ASSERT_EQ(z72_graphics_clear_lcd_backdrop(rect), 1);
    Z72_ASSERT_EQ(gfx_backdrop_calls, 1);

    struct z72_lcd_overlay_layout a = { 1, 2, 3, 10, 20, 30, 40 };
    struct z72_lcd_overlay_layout b = { 0 };
    struct z72_lcd_overlay_layout prev = { 0 };
    /* Initially inactive -> snapshot returns 0, swap returns 0. */
    Z72_ASSERT_EQ(z72_graphics_overlay_snapshot(&b), 0);
    Z72_ASSERT_EQ(z72_graphics_overlay_swap(&a, &prev), 0);
    Z72_ASSERT_EQ(z72_graphics_overlay_snapshot(&b), 1);
    Z72_ASSERT_EQ(b.x, 10);
    Z72_ASSERT_EQ(z72_graphics_overlay_swap(0, &prev), 1);
    Z72_ASSERT_EQ(prev.x, 10);
    Z72_ASSERT_EQ(z72_graphics_overlay_snapshot(&b), 0);

    /* Odd overlay_seq forces all 4 snapshot retry attempts to fail cleanly (line 43). */
    overlay_seq = 3u;
    Z72_ASSERT_EQ(z72_graphics_overlay_snapshot(&b), 0);
    overlay_seq = 4u;

    /* Prepare with no callbacks succeeds. */
    Z72_ASSERT_EQ(z72_graphics_prepare(), 1);
}

int main(void)
{
    Z72_RUN(test_date_stamp_publish_snapshot_local_remote_and_torn);
    Z72_RUN(test_date_stamp_date_text_glyph_plan_and_transfer);
    Z72_RUN(test_date_stamp_surface_and_plane_validation);
    Z72_RUN(test_graphics_overlay_seqlock_retry_and_backdrop);
    return z72_test_summary();
}
