/* SPDX-License-Identifier: MIT */
/* z72-test: include=extensions/plugins/pixel_merge */
/* z72-test: include=extensions/sdk/core */
/* z72-test: include=extensions/sdk/abi */
/* z72-test: include=extensions/sdk/menu */
/* Engineering host C harness for extensions/plugins/pixel_merge/menu.c. */
#include "z72_mock_mmio.h"

#include <stdint.h>
#include <string.h>

#define Z72_PIXEL_MERGE_ENTRY_H
#define Z72_FEATURE_LABELS_H
#define Z72_FEATURES_H
#define Z72_PIXEL_MERGE_GALLERY_H
#define Z72_MERGE_LINK_H
#define Z72_MENU_FONT_H
#define Z72_MENU_INPUT_H
#define Z72_PIXEL_MERGE_H
#define Z72_SETUP_SWITCH_H
#define Z72_PHOTO_GRID_LAYOUT_H

#include "z72.h"

enum { Z72_PHOTO_GRID_COLUMNS = 3, Z72_PHOTO_GRID_ROWS = 2, Z72_PHOTO_GRID_TILES = 6 };
enum { MERGE_GALLERY_TILES = 6, MERGE_THUMB_W = 160, MERGE_THUMB_H = 120 };
enum { MERGE_TIFF = 1, MERGE_NEFX, MERGE_JPEG, MERGE_DNG, MERGE_DNG_FAST, MERGE_DNG_ADAPTIVE, MERGE_FORMAT_END };
enum {
    MERGE_FILE_ERROR = 0x10c, MERGE_LAYOUT_ERROR, MERGE_MEMORY_ERROR,
    MERGE_OUTPUT_ERROR, MERGE_CANCELLED, MERGE_DECODE_ERROR,
    MERGE_ALIGN_ERROR, MERGE_SERIES_ERROR, MERGE_EXISTS, MERGE_SHOW_ERROR
};
enum { MERGE_IDLE, MERGE_STARTING, MERGE_SCANNING, MERGE_WRITING, MERGE_SETTLING, MERGE_SHOWING };
enum { MERGE_CA_NO_PROFILE, MERGE_CA_APPLIED, MERGE_CA_NO_MEMORY, MERGE_CA_RANGE, MERGE_CA_NOT_USED };

struct merge_status { unsigned state, cancel, percent, result, ca, used, frames; };
struct merge_group { unsigned count, packed, thumbnail; char label[20]; };
struct merge_gallery {
    unsigned page, count;
    struct merge_group groups[MERGE_GALLERY_TILES];
    unsigned char pixels[MERGE_GALLERY_TILES][16];
};
struct z72_menu_page { const z72_u32 *header, *callbacks; };
typedef z72_u32 (*z72_menu_callback)(z72_u32, z72_u32, z72_u32, z72_u32);
struct z72_menu_dynamic_text { z72_u32 rows, units, latin_style; };
struct z72_menu_text_edit { z72_u32 next_id; };
struct z72_menu_resources {
    z72_u32 labels;
    const unsigned short *(*label)(z72_u32, z72_u32);
    void (*bind)(z72_u32, z72_u32);
    struct z72_menu_dynamic_text *dynamic;
    z72_u32 help;
};
struct z72_menu_input_client {
    int (*active)(void);
    int (*consume)(z72_u32, z72_u32);
    void (*after)(void);
};

/* Mock hardware/menu buffers mapped to pointers via thin wrapper substitutions. */
static z72_u32 g_rot_page[16];
static unsigned char g_menu_byte;
static z72_u32 g_stock_modal[6];
static z72_u32 g_stock_choice[6];
static z72_u32 g_stock_rows[7] = { 1, 2, 3, 4, 5, 6, 7 };
static z72_u32 g_stock_title[24];
static z72_u32 g_stock_events[16][4] = {
    { 0x257, 0, 0, 0 }, { 0x25c, 0, 0, 0 }, { 0x27d, 0, 0, 0 }, { 0x270, 0, 0, 0 },
    { 0x24f, 0, 0, 0 }, { 0x256, 0, 0, 0 }, { 0x271, 0, 0, 0 }, { 0x2cf, 0, 0, 0 },
    { 0x31a, 0, 0, 0 },
};
static z72_u32 g_grid_widgets[8] = { 0, 1, 0, 0, 0, 0, 0, 0 };
static z72_u32 g_preview_widgets[7 * 8];
static z72_u32 g_canvas[64];
static z72_u32 g_widget_obj[8];
static unsigned char g_touch_pkt[32];
static z72_u32 g_msg_buf[4];

#define ROTATION_PAGE ((z72_u32)(uintptr_t)g_rot_page)
static inline volatile z72_u32 *pm_word_ptr(uintptr_t a)
{
    if (a == 0xb1824f0cu) return (volatile z72_u32 *)(void *)&g_menu_byte;
    return (volatile z72_u32 *)(void *)a;
}
#define WORD(a) (*pm_word_ptr((uintptr_t)(a)))
#define BYTE(a) (((uintptr_t)(a) == 0xb1824f0cu) ? g_menu_byte : *(volatile unsigned char *)(uintptr_t)(a))

static struct merge_status g_status;
static int g_reserve_ok = 1, g_try_child_rc = 0, g_step_ok = 1;
static z72_u32 g_active_page_rc, g_abort_rc, g_input_code = 0x99u;
static z72_u32 g_cancel_val, g_link_calls, g_scan_calls, g_output_calls, g_last_fmt;
static z72_u32 g_show_earlier_calls, g_wake_calls, g_fill_calls, g_thumb_calls;
static z72_u32 g_touch_widget;
static z72_u32 g_touch_ptr;
static z72_u32 g_canvas_draw_check = 0x106eefb3u;
static z72_u32 g_last_status_text;

static z72_u32 mock_active_page(void) { return g_active_page_rc; }
static z72_u32 mock_widget(z72_u32 id, z72_u32 scene) { (void)scene; return id == 0x2ef0 ? (z72_u32)(uintptr_t)g_canvas : (z72_u32)(uintptr_t)g_widget_obj; }
static z72_u32 mock_zero(void) { return g_abort_rc; }
static void mock_fill(const z72_u32 *r, const z72_u32 *o, const z72_u32 *p, z72_u32 f) { (void)r;(void)o;(void)p;(void)f; g_fill_calls++; }
static void mock_memset(void *p, z72_u32 n) { memset(p, 0, n); }
static void mock_thumb(const z72_u32 *im) { (void)im; g_thumb_calls++; }
static z72_u32 mock_origin(z72_u32 w) { (void)w; return 0u; }
static void mock_set_text(z72_u32 obj, z72_u32 txt, z72_u32 kind) { (void)obj;(void)kind; g_last_status_text = txt; }
static void mock_wake(z72_u32 ev, z72_u32 bit) { (void)ev;(void)bit; g_wake_calls++; }
static z72_u32 mock_input(z72_u32 a, z72_u32 b, z72_u32 *p) { (void)a;(void)b;(void)p; return g_input_code; }
static void mock_touch(z72_u32 *t, z72_u32 *w) { *t = g_touch_ptr; *w = g_touch_widget; }
static z72_u32 mock_one(void) { return 1u; }
static z72_u32 mock_ev_obj(void) { return 0x42u; }
static void mock_void_noop(void) {}
static void mock_void_1(z72_u32 a) { (void)a; }
static void mock_void_2(z72_u32 a, z72_u32 b) { (void)a; (void)b; }
static void mock_void_3(z72_u32 a, z72_u32 b, z72_u32 c) { (void)a; (void)b; (void)c; }
static void mock_void_4(z72_u32 a, z72_u32 b, z72_u32 c, z72_u32 d) { (void)a; (void)b; (void)c; (void)d; }
static void mock_cb_fn(z72_u32 a, void (*fn)(z72_u32, z72_u32)) { (void)a; (void)fn; }
static z72_u32 mock_3_ret(z72_u32 a, z72_u32 b, z72_u32 *c) { (void)a; (void)b; (void)c; return 0u; }

static void *mock_pm_call(uintptr_t addr)
{
    switch (addr) {
    case 0x1063c2b3u: return (void *)(uintptr_t)mock_active_page;
    case 0x1074c3cdu: return (void *)(uintptr_t)mock_fill;
    case 0x10361035u: return (void *)(uintptr_t)mock_memset;
    case 0x105aa2dbu: return (void *)(uintptr_t)mock_thumb;
    case 0x10739c47u: return (void *)(uintptr_t)mock_origin;
    case 0x10635cefu: return (void *)(uintptr_t)mock_widget;
    case 0x1063bf77u: return (void *)(uintptr_t)mock_one;
    case 0x106361c9u: return (void *)(uintptr_t)mock_set_text;
    case 0x106355a1u: return (void *)(uintptr_t)mock_zero;
    case 0x10634031u: return (void *)(uintptr_t)mock_ev_obj;
    case 0x10634089u: return (void *)(uintptr_t)mock_wake;
    case 0x1053c3f3u: return (void *)(uintptr_t)mock_input;
    case 0x1053c285u: return (void *)(uintptr_t)mock_3_ret;
    case 0x10623521u: return (void *)(uintptr_t)mock_touch;
    case 0x10739985u: case 0x105a8b47u: case 0x10739989u: return (void *)(uintptr_t)mock_void_noop;
    case 0x10739c3bu: case 0x1061db49u: case 0x10633e3fu: return (void *)(uintptr_t)mock_void_1;
    case 0x1063618bu: case 0x10638983u: return (void *)(uintptr_t)mock_void_2;
    case 0x1074c549u: case 0x1063ac0du: case 0x10635a8bu: return (void *)(uintptr_t)mock_void_3;
    case 0x106232efu: return (void *)(uintptr_t)mock_void_4;
    case 0x1062262fu: return (void *)(uintptr_t)mock_cb_fn;
    default: return (void *)(uintptr_t)z72_mock_call_noop_;
    }
}
#define CALL(a, r, ...) ((r (*)(__VA_ARGS__))mock_pm_call((uintptr_t)(a)))

static void __aeabi_memcpy4(void *dst, const void *src, z72_u32 size) { memcpy(dst, src, size); }
static void z72_menu_help_bind(z72_u32 *r, z72_u32 (*ev)[4], unsigned n, unsigned cap, z72_u32 h, z72_u32 t)
{ (void)r;(void)ev;(void)n;(void)cap;(void)h;(void)t; }
static int z72_setup_menu_try_child(const z72_u32 *prev, const z72_u32 *next, const z72_u32 *cb)
{ (void)prev;(void)cb; g_rot_page[0x28 / 4] = (z72_u32)(uintptr_t)next; return g_try_child_rc; }
static z72_u32 z72_menu_small_style(void) { return 1u; }
static void z72_menu_text_begin(struct z72_menu_text_edit *e, struct z72_menu_dynamic_text *d) { (void)d; e->next_id = 100u; }
static z72_u32 z72_menu_text_put(struct z72_menu_text_edit *e, const unsigned short *w) { (void)w; return e->next_id++; }
static void z72_menu_text_end(struct z72_menu_text_edit *e) { (void)e; }
static void merge_gallery_reset(struct merge_gallery *g) { memset(g, 0, sizeof(*g)); }
static int merge_gallery_step(struct merge_gallery *g, int step)
{
    if (!g_step_ok) return 0;
    if (step < 0 && g->page > 0) g->page--;
    if (step > 0) g->page++;
    return 1;
}
static int merge_reserve(void) { return g_reserve_ok; }
static void merge_unreserve(void) {}
static void merge_scan(struct merge_gallery *g) { (void)g; g_scan_calls++; }
static void merge_output(const struct merge_group *gr, unsigned fmt) { (void)gr; g_output_calls++; g_last_fmt = fmt; }
static void merge_show_earlier(void) { g_show_earlier_calls++; }
static void merge_set_cancel(int c) { g_cancel_val = (z72_u32)c; }
static struct merge_status merge_get_status(void) { return g_status; }
static void merge_refresh_timers(void) {}
static void merge_link_start(void) { g_link_calls++; }
static const char *merge_existing_name(void) { return "PS000001.DNG"; }

#include "pixel_merge_menu_w.c"

Z72_TEST(test_pixel_merge_menu_all_views_and_states)
{
    /* Wire stock mock tables. */
    g_stock_modal[1] = 1u; g_stock_modal[3] = (z72_u32)(uintptr_t)g_stock_rows; g_stock_modal[5] = 0x10001u;
    g_stock_choice[1] = 1u; g_stock_choice[2] = (z72_u32)(uintptr_t)g_stock_title;
    g_stock_choice[3] = (z72_u32)(uintptr_t)g_stock_rows;
    g_stock_choice[4] = (z72_u32)(uintptr_t)&g_stock_choice[5];
    g_stock_choice[5] = (z72_u32)(uintptr_t)g_stock_events;

    /* Prepare fails if modal[5] invalid, then succeeds. */
    g_stock_modal[5] = 0u;
    Z72_ASSERT_EQ(merge_menu_prepare(), 0);
    g_stock_modal[5] = 0x10001u;
    Z72_ASSERT_EQ(merge_menu_prepare(), 1);
    bind_labels(500u, 10u);
    Z72_ASSERT_EQ(z72_pixel_merge_label(), 500u);
    Z72_ASSERT_EQ(z72_pixel_merge_earlier_label(), 500u + MERGE_EARLIER_TITLE);

    /* All 3 languages x all labels including help pages. */
    for (z72_u32 lang = 0u; lang < 3u; ++lang) {
        for (z72_u32 idx = 0u; idx < MERGE_HELP + MERGE_MENU_FORMAT_ROWS; ++idx) {
            Z72_ASSERT_PTR_NE(label(lang, idx), 0);
        }
    }

    /* Open groups page + init canvas + draw + move + touch. */
    static const z72_u32 parent_hdr[6] = {0};
    static const z72_u32 parent_cb[5] = {0};
    g_menu_byte = 1u;
    g_rot_page[0x0c / 4] = 0x1234u;
    g_rot_page[0x28 / 4] = (z72_u32)(uintptr_t)parent_hdr;
    g_active_page_rc = ROTATION_PAGE;
    g_canvas[1] = 6u; /* halfword at +4 == 6 */
    g_canvas[0x4c / 4] = g_canvas_draw_check;
    g_canvas[0x44 / 4] = 1u;
    g_reserve_ok = 0;
    Z72_ASSERT_EQ(z72_pixel_merge_open(parent_hdr, parent_cb), 1u);
    g_reserve_ok = 1;
    g_status = (struct merge_status){ .state = MERGE_IDLE };
    Z72_ASSERT_EQ(z72_pixel_merge_open(parent_hdr, parent_cb), 0u);
    Z72_ASSERT_EQ(g_scan_calls, 1u);
    z72_u32 init_page[4] = { 0, 0, 0, 0x1234u };
    merge_menu_init(init_page);
    Z72_ASSERT_EQ(g_canvas[0x4c / 4], (z72_u32)(uintptr_t)merge_menu_draw);

    gallery.count = 2u;
    gallery.groups[0] = (struct merge_group){ .count = 4, .packed = 1, .thumbnail = 1, .label = "DSC_0001" };
    gallery.groups[1] = (struct merge_group){ .count = 4, .packed = 0, .thumbnail = 0, .label = "DSC_0002" };
    merge_menu_seen = ~0u;
    merge_menu_update();
    merge_menu_draw((z72_u32)(uintptr_t)g_canvas);
    Z72_ASSERT_EQ(g_thumb_calls, 1u);

    /* Move right/left/up/down and pick group 0. */
    merge_menu_right(0, 0, 0, 0);
    Z72_ASSERT_EQ(merge_menu_focus, 1u);
    merge_menu_left(0, 0, 0, 0);
    Z72_ASSERT_EQ(merge_menu_focus, 0u);
    merge_menu_left(0, 0, 0, 0); /* scan page -1 */
    merge_menu_down(0, 0, 0, 0); /* scan page +1 */
    g_touch_ptr = (z72_u32)(uintptr_t)g_touch_pkt;
    g_touch_widget = (z72_u32)(uintptr_t)g_canvas;
    g_touch_pkt[8] = 1u;
    *(unsigned short *)(g_touch_pkt + 0x12) = 120u;
    *(unsigned short *)(g_touch_pkt + 0x14) = 120u;
    merge_menu_tap(0, 0, 0, 0); /* selects group 0 -> format page */
    Z72_ASSERT_EQ(merge_menu_view, (unsigned)MERGE_MENU_FORMAT);
    merge_menu_init(init_page);

    /* Start TIFF from format menu -> progress view; exercise all status/result branches. */
    g_status = (struct merge_status){ .state = MERGE_WRITING, .percent = 50u, .frames = 4u };
    Z72_ASSERT_EQ(merge_menu_tif(0, 0, 0, 0), 0u);
    Z72_ASSERT_EQ(g_output_calls, 1u);
    Z72_ASSERT_EQ(g_last_fmt, (z72_u32)MERGE_TIFF);
    Z72_ASSERT_EQ(merge_menu_holds_shutter(), 1);
    Z72_ASSERT_EQ(merge_menu_wake(), 1);
    Z72_ASSERT_EQ(g_wake_calls, 1u);

    /* Progress draw & consume input. */
    g_status = (struct merge_status){ .state = MERGE_WRITING, .percent = 50u, .frames = 4u };
    merge_menu_draw((z72_u32)(uintptr_t)g_canvas);
    g_msg_buf[0] = 0u; g_input_code = 0x50u;
    Z72_ASSERT_EQ(pixel_merge_input.consume(3u, (z72_u32)(uintptr_t)g_msg_buf), 0);
    g_input_code = 0x99u;
    Z72_ASSERT_EQ(pixel_merge_input.consume(3u, (z72_u32)(uintptr_t)g_msg_buf), 1);

    /* Sweep progress states/results/CA modes. */
    const struct merge_status states[] = {
        { MERGE_WRITING, 0, 2, 0, 0, 0, 4 },
        { MERGE_WRITING, 0, 15, 0, 0, 0, 4 },
        { MERGE_WRITING, 0, 99, 0, 0, 0, 4 },
        { MERGE_WRITING, 1, 50, 0, 0, 0, 4 },
        { MERGE_IDLE, 0, 100, MERGE_ALIGN_ERROR, 0, 0, 4 },
        { MERGE_IDLE, 0, 100, MERGE_MEMORY_ERROR, 0, 0, 4 },
        { MERGE_IDLE, 0, 100, MERGE_FILE_ERROR, 0, 0, 4 },
        { MERGE_IDLE, 0, 100, MERGE_SERIES_ERROR, 0, 0, 4 },
        { MERGE_IDLE, 0, 100, MERGE_EXISTS, 0, 0, 4 },
        { MERGE_IDLE, 0, 100, MERGE_OUTPUT_ERROR, 0, 0, 4 },
        { MERGE_IDLE, 0, 100, 0, MERGE_CA_NOT_USED, 3, 4 },
        { MERGE_IDLE, 0, 100, 0, MERGE_CA_APPLIED, 3, 4 },
        { MERGE_IDLE, 0, 100, 0, MERGE_CA_NO_PROFILE, 4, 4 },
        { MERGE_IDLE, 0, 100, 0, MERGE_CA_APPLIED, 4, 4 },
    };
    for (unsigned i = 0; i < sizeof(states) / sizeof(states[0]); ++i) {
        g_status = states[i];
        merge_menu_seen = ~0u;
        merge_menu_update();
    }

    /* Touch cancel & back from progress & earlier merges. */
    g_status = (struct merge_status){ .state = MERGE_WRITING, .percent = 20u };
    *(unsigned short *)(g_touch_pkt + 0x12) = 200u;
    *(unsigned short *)(g_touch_pkt + 0x14) = 330u;
    merge_menu_stop_tap(0, 0, 0, 0);
    Z72_ASSERT_EQ(g_cancel_val, 1u);
    Z72_ASSERT_EQ(merge_menu_back(0, 0, 0, 0), 0u);
    g_status = (struct merge_status){ .state = MERGE_IDLE, .result = MERGE_CANCELLED };
    Z72_ASSERT_EQ(merge_menu_back(0, 0, 0, 0), 0u);
    Z72_ASSERT_EQ(merge_menu_view, (unsigned)MERGE_MENU_GROUPS);

    g_rot_page[0x28 / 4] = (z72_u32)(uintptr_t)parent_hdr;
    Z72_ASSERT_EQ(z72_pixel_merge_earlier_open(parent_hdr, parent_cb), 0u);
    g_status = (struct merge_status){ .state = MERGE_SETTLING, .frames = 0u };
    merge_menu_seen = ~0u;
    merge_menu_update();
    Z72_ASSERT_EQ(g_link_calls, 1u);
    g_status = (struct merge_status){ .state = MERGE_IDLE, .frames = 2u, .used = 2u, .result = 0u };
    merge_menu_seen = ~0u;
    merge_menu_update();
    Z72_ASSERT_EQ(merge_menu_back(0, 0, 0, 0), 0u);

    /* Inactive menu cancels cleanly in after_input. */
    g_menu_byte = 0u;
    pixel_merge_input.after();
    Z72_ASSERT_EQ(g_cancel_val, 1u);
}

int main(void)
{
    Z72_RUN(test_pixel_merge_menu_all_views_and_states);
    return Z72_TEST_SUMMARY();
}
