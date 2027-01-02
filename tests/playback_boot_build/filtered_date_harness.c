/* SPDX-License-Identifier: MIT */
/* z72-test: flags=-Wno-sign-compare */
/* Host C test harness for filtered_playback/date_editor.h & menu.c (Item 3). */
#include "z72.h"
#include "z72_test.h"

/* Mock native memory lookup for menu.c / date_editor.h */
static z72_u32 mock_word_read(z72_u32 address);
static void mock_word_write(z72_u32 address, z72_u32 value);
static const void *mock_ptr(z72_u32 address);
static void *mock_native_call(z72_u32 address);

/* Mock firmware tables matching Z7II C 1.70 addresses */
static z72_u32 mock_date_widgets[24][8];
static z72_u32 mock_date_stock_events[18][4];
static z72_u32 mock_date_map_table[1];
static z72_u32 mock_date_header[6];

static z72_u32 mock_choice_title[24];
static z72_u32 mock_choice_header[6];
static z72_u32 mock_root_layout[4] = { 4, 1, 2, 3 };
static z72_u32 mock_root_header[6];
static z72_u32 mock_choice_events[16][4];
static z72_u32 mock_i_choice_events[26][4];
static z72_u32 mock_i_titles[5][8];
static z72_u32 mock_i_extra_widget[8];
static z72_u32 mock_i_layout_rects[8][2];
static z72_u32 mock_i_layout_desc[4];
static z72_u32 mock_stock_callbacks[5] = { 0x1001, 0x1002, 0x1003, 0x1004, 0x1005 };

#include "filtered_menu_under_test.c"

/* Mock SDK functions required by menu.c */
static z72_u32 mock_filter_val;
z72_u32 filter_value(void) { return mock_filter_val; }
int filter_save(z72_u32 value) { mock_filter_val = value; return 1; }
z72_u32 z72_playback_i_choice_address(void) { return 0x20000000u; }
int z72_playback_i_active(void) { return 0; }
z72_u32 z72_playback_i_open(struct z72_menu_page page) { (void)page; return 0; }
void z72_playback_i_back(int empty) { (void)empty; }
z72_u32 z72_playback_i_close(z72_u32 a, z72_u32 b, z72_u32 c, z72_u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    return 0;
}
z72_u32 z72_setup_menu_show_child(const z72_u32 *prev, const z72_u32 *hdr, const z72_u32 *cbs)
{
    (void)prev; (void)hdr; (void)cbs;
    return 0;
}

static z72_u32 g_date_widgets_fake[3][64];
static z72_u32 g_fake_page[6];
static z72_u32 g_touch_hit_widget;
static z72_u32 fw_date_widget_lookup(z72_u32 id, z72_u32 scene);
static void fw_date_draw(z72_u32 w, const struct playback_date *d, z72_u32 f, z72_u32 cur, z72_u32 idx);
static void fw_date_touch_info(z72_u32 *det, z72_u32 *w);
static void fw_date_v2(z72_u32 a, z72_u32 b);
static void fw_date_v3(z72_u32 a, z72_u32 b, z72_u32 c);
static void fw_date_show_page(const z72_u32 *a, z72_u32 b, z72_u32 c) { (void)a; (void)b; (void)c; }

static void fw_copy_bytes(void *to, const void *from, z72_u32 bytes)
{
    z72_u32 addr = (z72_u32)(uintptr_t)from;
    const void *src = mock_ptr(addr);
    memcpy(to, src ? src : from, bytes);
}

static void *mock_native_call(z72_u32 address)
{
    switch (address) {
    case 0x10360facu: return (void *)fw_copy_bytes;
    case 0x10635cefu: return (void *)fw_date_widget_lookup;
    case 0x106fd321u: return (void *)fw_date_draw;
    case 0x10623521u: return (void *)fw_date_touch_info;
    case 0x10636a07u: case 0x1063ac0du: return (void *)fw_date_v3;
    case 0x106361cdu: case 0x106361b7u: case 0x10635cf3u: case 0x10635cebu:
    case 0x1063618bu: return (void *)fw_date_v2;
    case 0x1061db49u: return (void *)fw_date_v2;
    case 0x10635a8bu: return (void *)fw_date_v3;
    default: return (void *)fw_date_show_page;
    }
}

static const void *mock_ptr(z72_u32 address)
{
    if (address == DATE_HEADER) return mock_date_header;
    if (address >= 0x117c4768u && address < 0x117c4768u + sizeof(mock_date_widgets))
        return (const unsigned char *)mock_date_widgets + (address - 0x117c4768u);
    if (address == 0x11810e9cu) return mock_date_map_table;
    if (address >= 0x1189fce4u && address < 0x1189fce4u + sizeof(mock_i_choice_events))
        return (const unsigned char *)mock_i_choice_events + (address - 0x1189fce4u);
    if (address == 0x117ef0a8u) return mock_choice_events;
    if (address == 0xb18545fcu) return mock_choice_header;
    if (address == ROOT_HEADER) return mock_root_header;
    if (address == 0x118940b0u) return mock_i_titles;
    if (address == 0x117cd008u) return mock_i_extra_widget;
    if (address == 0x10969c14u) return mock_stock_callbacks;
    if (address == 0x1187cab0u || address == 0x1187cac0u ||
        address == 0x1187cad0u || address == 0x1187cb00u)
        return mock_i_layout_desc;
    return NULL;
}

static z72_u32 mock_word_read(z72_u32 address)
{
    if (address == DATE_HEADER) return mock_date_header[0];
    if (address == DATE_HEADER + 8) return mock_date_header[2];
    if (address == DATE_HEADER + 16) return mock_date_header[4];
    if (address == 0x11810e9cu) return mock_date_map_table[0];
    if (address == ROOT_HEADER) return mock_root_header[0];
    if (address == ROOT_HEADER + 4) return mock_root_header[1];
    if (address == 0x1189fce4u + 25 * 16) return mock_i_choice_events[25][0];
    if (address == 0x117ef0a8u + (CHOICE_EVENTS - 1) * 16) return mock_choice_events[CHOICE_EVENTS - 1][0];
    if (address == 0x1187cab0u + 4 || address == 0x1187cac0u + 4 ||
        address == 0x1187cad0u + 4 || address == 0x1187cb00u + 4)
        return mock_i_layout_desc[1];
    return *(const z72_u32 *)(uintptr_t)address;
}

static void mock_word_write(z72_u32 address, z72_u32 value)
{
    *(z72_u32 *)(uintptr_t)address = value;
}

static void init_stock_tables(void)
{
    memset(mock_date_widgets, 0, sizeof(mock_date_widgets));
    memset(mock_date_stock_events, 0, sizeof(mock_date_stock_events));
    memset(mock_choice_events, 0, sizeof(mock_choice_events));
    memset(mock_i_choice_events, 0, sizeof(mock_i_choice_events));

    /* Setup Menu stock DATE_HEADER event table (18 entries, state 0x430) */
    const z72_u32 date_codes[18] = {
        0x24f, 0x250, 0x252, 0x254, 0x255, 0x256, 0x257, 0x25c,
        0x26e, 0x26f, 0x270, 0x271, 0x27d, 0x2cb, 0x2cf, 0x2d1, 0x24a, 0x31a
    };
    for (int i = 0; i < 18; ++i) {
        mock_date_stock_events[i][0] = date_codes[i];
        mock_date_stock_events[i][1] = 0x10600000u + (z72_u32)i * 4u;
        mock_date_stock_events[i][2] = 0x1063af55u;
        mock_date_stock_events[i][3] = 0x430u;
    }
    mock_date_map_table[0] = (z72_u32)(uintptr_t)mock_date_stock_events;
    mock_date_header[0] = 0x2000u;
    mock_date_header[1] = 0x1187c500u;
    mock_date_header[2] = 0x117c4768u;
    mock_date_header[3] = 0x117c4800u;
    mock_date_header[4] = 0x11810e9cu;
    mock_date_header[5] = 0x00010001u;

    /* Stock Setup Menu choice table (16 entries) */
    const z72_u32 ch_codes[16] = {
        0x24f, 0x250, 0x252, 0x254, 0x255, 0x256, 0x257, 0x25c,
        0x26e, 0x26f, 0x270, 0x271, 0x27d, 0x27f, 0x2cf, 0x31a
    };
    for (int i = 0; i < 16; ++i) {
        mock_choice_events[i][0] = ch_codes[i];
        mock_choice_events[i][1] = 0x10610000u + (z72_u32)i * 4u;
        mock_choice_events[i][2] = 0;
        mock_choice_events[i][3] = 0x430u;
    }
    mock_choice_header[0] = 0x0800u;
    mock_choice_header[2] = (z72_u32)(uintptr_t)mock_choice_title;
    mock_root_header[0] = 0x0800u;
    mock_root_header[1] = (z72_u32)(uintptr_t)mock_root_layout;

    /* Stock Playback i-menu choice event table at 0x1189fce4 (26 entries, state 0x4a,
     * with native close handlers 0x10723aeb for shutter/play/i/menu exits). */
    const z72_u32 i_codes[26] = {
        0x24f, 0x250, 0x251, 0x252, 0x254, 0x255, 0x256, 0x257,
        0x258, 0x259, 0x25a, 0x25b, 0x25c, 0x26e, 0x26f, 0x270,
        0x271, 0x27d, 0x27e, 0x280, 0x281, 0x282, 0x283, 0x284,
        0x285, 0x31a
    };
    for (int i = 0; i < 26; ++i) {
        mock_i_choice_events[i][0] = i_codes[i];
        /* Mark play/shutter/i close events with 0x10723aeb */
        mock_i_choice_events[i][1] = (i == 0 || i == 1 || i == 2) ? 0x10723aebu : (0x10720000u + (z72_u32)i * 4u);
        mock_i_choice_events[i][2] = 0;
        mock_i_choice_events[i][3] = 0x4au;
    }

    for (int i = 0; i < 8; ++i) {
        mock_i_layout_rects[i][0] = ((z72_u32)(100 + i * 40) << 16) | 0x50u;
        mock_i_layout_rects[i][1] = ((z72_u32)(130 + i * 40) << 16) | 0x270u;
    }
    mock_i_layout_desc[1] = (z72_u32)(uintptr_t)mock_i_layout_rects;
}

static z72_u32 dummy_open_setup(const z72_u32 *h, const z72_u32 *c) { (void)h; (void)c; return 0; }

Z72_TEST(item3_i_menu_date_editor_uses_dedicated_0x4a_events_and_i_close)
{
    init_stock_tables();
    Z72_ASSERT_EQ(filter_menu_ready(), 1);

    bind_page(0x9000u, dummy_open_setup);

    /* Menu date editor header vs Playback i-menu date editor header must NOT share event map table */
    z72_u32 menu_maps_addr = PAGE(DATE_EDITOR).header[4];
    z72_u32 i_maps_addr = filter_menu.i_headers[DATE_EDITOR][4];
    Z72_ASSERT_NE(i_maps_addr, menu_maps_addr);

    const z72_u32 *menu_maps = (const z72_u32 *)(uintptr_t)menu_maps_addr;
    const z72_u32 *i_maps = (const z72_u32 *)(uintptr_t)i_maps_addr;
    Z72_ASSERT_NE(i_maps[0], menu_maps[0]);

    const z72_u32 (*i_events)[4] = (const z72_u32 (*)[4])(uintptr_t)i_maps[0];
    const z72_u32 (*menu_events)[4] = (const z72_u32 (*)[4])(uintptr_t)menu_maps[0];

    /* Walk i_date_events until 0x31a terminator */
    int found_term = 0;
    int close_rewritten = 0;
    int found_up = 0, found_down = 0, found_left = 0, found_right = 0;
    int found_apply = 0, found_touch = 0, found_back_252 = 0, found_back_2cf = 0, found_back_27f = 0;
    for (int i = 0; i < 48; ++i) {
        z72_u32 code = i_events[i][0];
        z72_u32 fn = i_events[i][1];
        z72_u32 guard = i_events[i][2];
        z72_u32 state = i_events[i][3];

        /* NO event in i_date_events may target Setup Menu state 0x430! */
        Z72_ASSERT_NE(state, 0x430u);
        /* NO close event may remain raw 0x10723aeb (must be z72_playback_i_close)! */
        Z72_ASSERT_NE(fn, 0x10723aebu);

        if (code == 0x31au) {
            found_term = 1;
            break;
        }
        if (fn == (z72_u32)(uintptr_t)z72_playback_i_close) ++close_rewritten;
        if (code == 0x254u || code == 0x26fu) {
            Z72_ASSERT_EQ(fn, (z72_u32)(uintptr_t)date_up);
            Z72_ASSERT_EQ(guard, 0u);
            Z72_ASSERT_EQ(state, 0x4au);
            ++found_up;
        } else if (code == 0x255u || code == 0x26eu) {
            Z72_ASSERT_EQ(fn, (z72_u32)(uintptr_t)date_down);
            Z72_ASSERT_EQ(guard, 0u);
            Z72_ASSERT_EQ(state, 0x4au);
            ++found_down;
        } else if (code == 0x256u || code == 0x271u) {
            Z72_ASSERT_EQ(fn, (z72_u32)(uintptr_t)date_left);
            Z72_ASSERT_EQ(guard, 0u);
            Z72_ASSERT_EQ(state, 0x4au);
            ++found_left;
        } else if (code == 0x257u || code == 0x270u) {
            Z72_ASSERT_EQ(fn, (z72_u32)(uintptr_t)date_right);
            Z72_ASSERT_EQ(guard, 0u);
            Z72_ASSERT_EQ(state, 0x4au);
            ++found_right;
        } else if (code == 0x25cu || code == 0x27du) {
            Z72_ASSERT_EQ(fn, (z72_u32)(uintptr_t)apply_date);
            Z72_ASSERT_EQ(guard, 0u);
            Z72_ASSERT_EQ(state, 0x4au);
            ++found_apply;
        } else if (code == 0x2cbu) {
            Z72_ASSERT_EQ(fn, (z72_u32)(uintptr_t)date_touch);
            Z72_ASSERT_EQ(guard, 0u);
            Z72_ASSERT_EQ(state, 0x4au);
            ++found_touch;
        } else if (code == 0x252u) {
            Z72_ASSERT_EQ(fn, (z72_u32)(uintptr_t)back_to_conditions);
            Z72_ASSERT_EQ(guard, 0u);
            Z72_ASSERT_EQ(state, 0x4au);
            ++found_back_252;
        } else if (code == 0x2cfu) {
            Z72_ASSERT_EQ(fn, (z72_u32)(uintptr_t)back_to_conditions);
            Z72_ASSERT_EQ(guard, 0u);
            Z72_ASSERT_EQ(state, 0x4au);
            ++found_back_2cf;
        } else if (code == 0x27fu) {
            Z72_ASSERT_EQ(fn, (z72_u32)(uintptr_t)back_to_conditions);
            Z72_ASSERT_EQ(guard, 0u);
            Z72_ASSERT_EQ(state, 0x4au);
            ++found_back_27f;
        }
    }

    Z72_ASSERT_EQ(found_term, 1);
    Z72_ASSERT_EQ(close_rewritten, 3);
    Z72_ASSERT_EQ(found_up, 2);
    Z72_ASSERT_EQ(found_down, 2);
    Z72_ASSERT_EQ(found_left, 2);
    Z72_ASSERT_EQ(found_right, 2);
    Z72_ASSERT_EQ(found_apply, 2);
    Z72_ASSERT_EQ(found_touch, 1);
    Z72_ASSERT_EQ(found_back_252, 1);
    Z72_ASSERT_EQ(found_back_2cf, 1);
    Z72_ASSERT_EQ(found_back_27f, 1);

    /* Confirm regular Menu date_events still targets 0x430 intact */
    int menu_ok_430 = 0;
    for (int i = 0; i < DATE_EVENTS; ++i) {
        if (menu_events[i][0] == 0x25cu && menu_events[i][3] == 0x430u) menu_ok_430 = 1;
    }
    Z72_ASSERT_EQ(menu_ok_430, 1);
}

static z72_u32 fw_date_widget_lookup(z72_u32 id, z72_u32 scene)
{
    (void)scene;
    if (id == 0xa82) return (z72_u32)(uintptr_t)g_date_widgets_fake[0];
    if (id == 0xa84) return (z72_u32)(uintptr_t)g_date_widgets_fake[1];
    if (id == 0xa86) return (z72_u32)(uintptr_t)g_date_widgets_fake[2];
    if (id == 0xa81 || id == 0xa83 || id == 0xa85) return (z72_u32)(uintptr_t)g_date_widgets_fake[0];
    return 0u;
}
static void fw_date_draw(z72_u32 w, const struct playback_date *d, z72_u32 f, z72_u32 cur, z72_u32 idx)
{ (void)w; (void)d; (void)f; (void)cur; (void)idx; }
static void fw_date_touch_info(z72_u32 *det, z72_u32 *w) { (void)det; *w = g_touch_hit_widget; }
static void fw_date_v2(z72_u32 a, z72_u32 b) { (void)a; (void)b; }
static void fw_date_v3(z72_u32 a, z72_u32 b, z72_u32 c) { (void)a; (void)b; (void)c; }

Z72_TEST(item3_date_editor_widget_and_navigation_edges)
{
    /* Exercise date_page_init, focus_date, step_date wraps, leap-year clamp, touch, apply_date. */
    date_field = 0u;
    draft_date = (struct playback_date){ 2000u, 1u, 31u };
    date_page_init(g_fake_page);
    Z72_ASSERT_EQ(g_date_widgets_fake[0][0x88 / 4], 0x009202cbu);

    /* Year wraps 2000 -> 2099 -> 2000; month wraps 1 -> 12 -> 1; Feb clamps 31 -> 29 (2000) -> 28 (2001). */
    date_down();
    Z72_ASSERT_EQ(draft_date.year, 2099u);
    date_up();
    Z72_ASSERT_EQ(draft_date.year, 2000u);
    date_right();
    Z72_ASSERT_EQ(date_field, 1u);
    date_up();
    Z72_ASSERT_EQ(draft_date.month, 2u);
    Z72_ASSERT_EQ(draft_date.day, 29u);
    date_left();
    date_up();
    Z72_ASSERT_EQ(draft_date.year, 2001u);
    Z72_ASSERT_EQ(draft_date.day, 28u);
    date_right();
    date_down();
    date_down();
    Z72_ASSERT_EQ(draft_date.month, 12u);
    date_up();
    Z72_ASSERT_EQ(draft_date.month, 1u);
    date_right();
    Z72_ASSERT_EQ(date_field, 2u);
    draft_date.day = 1u;
    date_down();
    Z72_ASSERT_EQ(draft_date.day, 31u);
    date_up();
    Z72_ASSERT_EQ(draft_date.day, 1u);

    /* date_touch focuses matching widget; null widget is no-op. */
    g_touch_hit_widget = 0u;
    date_touch();
    g_touch_hit_widget = (z72_u32)(uintptr_t)g_date_widgets_fake[1];
    date_touch();
    Z72_ASSERT_EQ(date_field, 1u);

    /* apply_date packs date into settings word cleanly. */
    draft_date = (struct playback_date){ 2026u, 6u, 15u };
    apply_date();
    Z72_ASSERT_EQ(mock_filter_val >> Z72_DATE_SHIFT, ((2026u - 1980u) << 9) | (6u << 5) | 15u);
}

int main(void)
{
    Z72_RUN(item3_i_menu_date_editor_uses_dedicated_0x4a_events_and_i_close);
    Z72_RUN(item3_date_editor_widget_and_navigation_edges);
    return z72_test_summary();
}
