/* SPDX-License-Identifier: MIT */
/* z72-test: include=extensions/plugins/pet_af */
/* z72-test: include=extensions/sdk/core */
/* z72-test: include=extensions/sdk/abi */
/* z72-test: include=extensions/sdk/menu */
/* Engineering host C harness for extensions/plugins/pet_af/menu.c. */
#include "z72_mock_mmio.h"

#include <stdint.h>
#include <string.h>

/* ---- Host mock headers before pet_menu_wrapped.c ---- */
#define Z72_PET_AF_H
#define Z72_SUBJECT_AF_H
#define Z72_AF_MODE_H
#define Z72_SUBJECT_AF_FACE_H
#define Z72_PHOTO_MENU_H
#define Z72_EXTENSION_SETTINGS_H
#define Z72_SETUP_SWITCH_H
#define Z72_FEATURES_H

#include "z72.h"

enum { PET_AF_OFF = 0u, PET_AF_ON = 1u };
enum { Z72_AF_PHOTO = 0u, Z72_AF_MOVIE = 1u, Z72_AF_SWITCHING = 2u };
enum { Z72_FACE_ANIMALS = 2u };
enum { Z72_PHOTO_GROUP = 1u, ROTATION_EVENTS = 16u };

typedef z72_u32 (*z72_menu_callback)(z72_u32, z72_u32, z72_u32, z72_u32);
typedef z72_u32 (*z72_open_setup_choice)(const z72_u32 *, const z72_u32 *);
struct z72_menu_page { const z72_u32 *header, *callbacks; };
struct z72_feature_setup {
    z72_u32 group;
    const struct z72_feature_setup *movie;
    z72_u32 label_count;
    const unsigned short *(*label)(z72_u32, z72_u32);
    z72_menu_callback open;
    z72_u32 (*value)(void);
    struct z72_menu_page (*bind_page)(z72_u32, z72_open_setup_choice);
    z72_u32 (*value_text_slot)(void);
    const unsigned short *help_text[3];
};
struct extension_settings_file {
    const char *name;
    z72_u32 magic;
    int (*valid)(z72_u32);
};
#define Z72_EXTENSION_SETTINGS(name, magic, valid) { (name), (magic), (valid) }
struct extension_settings_profile {
    struct extension_settings_file *file;
    const z72_u32 *defaults;
    z72_u32 count;
    void (*apply)(const z72_u32 *, z72_u32);
};
struct z72_diagnostics_source { const char *name; };
struct z72_feature {
    const struct z72_feature_setup *setup;
    const struct extension_settings_profile *settings_profiles;
    int (*prepare_hooks)(void);
    void (*install_hooks)(void);
    const struct z72_diagnostics_source *diagnostics;
};

static z72_u32 g_af_bank, g_af_selector, g_face_epoch;
static int g_can_open = 1, g_save_ok = 1;
static z72_u32 g_refresh_calls, g_open_calls, g_init_calls, g_text_calls;
static char g_last_text[16];
static z72_u32 g_status_slot_word = 1u;
static z72_u32 g_saved_val;
static const z72_u32 *g_last_open_hdr;

static z72_u32 z72_af_bank(void) { return g_af_bank; }
static z72_u32 z72_af_selector(void) { return g_af_selector; }
static z72_u32 z72_subject_af_face_epoch(unsigned s) { (void)s; return g_face_epoch; }
static int z72_setup_menu_can_open(void) { return g_can_open; }
static void z72_photo_menu_refresh_status(const struct z72_feature_setup *m) { (void)m; g_refresh_calls++; }
static int extension_settings_save(const struct extension_settings_file *f, z72_u32 v)
{
    (void)f;
    g_saved_val = v;
    return g_save_ok;
}
static void setup_switch_page_init(const z72_u32 *page, z72_u32 title, z72_u32 selected)
{
    (void)page; (void)title; (void)selected;
    g_init_calls++;
}
static int pet_af_ready(void) { return 1; }
static void pet_af_install(void) {}
static const struct z72_diagnostics_source pet_af_diagnostics = { "pet_af" };

static z72_u32 mock_open_choice(const z72_u32 *hdr, const z72_u32 *cbs)
{
    (void)cbs;
    g_open_calls++;
    g_last_open_hdr = hdr;
    return 0u;
}

static void mock_memcpy(void *dst, const void *src, z72_u32 n) { memcpy(dst, src, n); }
static void mock_set_text(const char *s, z72_u32 slot, z72_u32 kind)
{
    (void)slot; (void)kind;
    g_text_calls++;
    strncpy(g_last_text, s, 15);
}
static void *mock_switch_call(uintptr_t addr)
{
    if (addr == 0x10360facu) return (void *)(uintptr_t)mock_memcpy;
    if (addr == 0x10636a07u) return (void *)(uintptr_t)mock_set_text;
    return (void *)(uintptr_t)z72_mock_call_noop_;
}
#define Z72_SWITCH_CALL(a, r, ...) ((r (*)(__VA_ARGS__))mock_switch_call((uintptr_t)(a)))
#define Z72_SWITCH_WORD(a) ((a) == (0xb20287b8u + 12u * 268u) ? g_status_slot_word : *(const z72_u32 *)(uintptr_t)(a))

/* Mock stock choice page tables referenced in bind_page(). */
static z72_u32 g_stock_events[ROTATION_EVENTS][4] = {
    { 0x257, 0, 0, 0 }, { 0x25c, 0, 0, 0 }, { 0x27d, 0, 0, 0 },
    { 0x252, 1, 2, 0 }, { 0x27f, 1, 2, 0 }, { 0x31a, 0, 0, 0 },
};
static z72_u32 g_stock_rows[7] = { 1, 2, 3, 4, 5, 6, 7 };
static z72_u32 g_stock_title[24] = { 10, 20, 30 };
static z72_u32 g_stock_callbacks[5] = { 100, 101, 102, 103, 104 };
static z72_u32 g_stock_maps[2];
static z72_u32 g_stock_header[6];

#include "pet_menu_wrapped.c"

Z72_TEST(test_pet_menu_full_lifecycle)
{
    g_stock_maps[0] = (z72_u32)(uintptr_t)g_stock_events;
    g_stock_header[2] = (z72_u32)(uintptr_t)g_stock_title;
    g_stock_header[3] = (z72_u32)(uintptr_t)g_stock_rows;
    g_stock_header[4] = (z72_u32)(uintptr_t)g_stock_maps;

    /* valid() accepts 0, 1 (Cat), 2 (Dog); rejects 3+. */
    Z72_ASSERT_EQ(valid(0u), 1);
    Z72_ASSERT_EQ(valid(1u), 1);
    Z72_ASSERT_EQ(valid(2u), 1);
    Z72_ASSERT_EQ(valid(3u), 0);

    /* Initial state off. */
    g_af_bank = Z72_AF_PHOTO;
    g_af_selector = Z72_AF_PHOTO;
    g_face_epoch = 0u;
    Z72_ASSERT_EQ(pet_af_enabled_epoch(), 0u);
    Z72_ASSERT_EQ(pet_af_mode(), PET_AF_OFF);
    Z72_ASSERT_EQ(status(), 0xd1u);
    Z72_ASSERT_EQ(movie_status(), 0xd1u);

    /* Apply legacy Cat (1) -> ON with incremented epoch; Dog (2) is idempotent ON. */
    z72_u32 v = 1u;
    apply_photo(&v, 1u);
    z72_u32 ep1 = pet_af_enabled_epoch();
    Z72_ASSERT_NE(ep1, 0u);
    Z72_ASSERT_EQ(pet_af_mode(), PET_AF_ON);
    Z72_ASSERT_EQ(status(), 0xd2u);
    v = 2u;
    apply_photo(&v, 1u);
    Z72_ASSERT_EQ(pet_af_enabled_epoch(), ep1);
    Z72_ASSERT_EQ(pet_af_poll_current((Z72_AF_PHOTO << 8) | 2u, ep1), 1);
    Z72_ASSERT_EQ(pet_af_poll_current((Z72_AF_MOVIE << 8) | 2u, ep1), 0);

    /* Movie bank + face_epoch override + switching bank returns 0. */
    v = 2u;
    apply_movie(&v, 1u);
    Z72_ASSERT_EQ(movie_status(), 0xd2u);
    g_af_bank = Z72_AF_SWITCHING;
    Z72_ASSERT_EQ(pet_af_enabled_epoch(), 0u);
    g_af_bank = Z72_AF_PHOTO;
    g_face_epoch = 0x555u;
    Z72_ASSERT_EQ(pet_af_enabled_epoch(), 0x555u);
    g_face_epoch = 0u;

    /* Status text slot populated vs empty. */
    g_status_slot_word = 0u;
    Z72_ASSERT_EQ(status_text_slot(), 0u);
    g_status_slot_word = 1u;
    Z72_ASSERT_EQ(status_text_slot(), STATUS_SLOT);
    Z72_ASSERT_STR_EQ(g_last_text, "ON");

    /* bind_page patches row events and preserves OK close flag 0x430. */
    struct z72_menu_page pg = bind_page(40u, mock_open_choice);
    Z72_ASSERT_PTR_EQ(pg.header, mode_page.header);
    Z72_ASSERT_EQ(mode_page.events[0][0][1], (z72_u32)(uintptr_t)choose_off);
    Z72_ASSERT_EQ(mode_page.events[1][0][1], (z72_u32)(uintptr_t)choose_on);
    Z72_ASSERT_EQ(mode_page.events[0][3][3], 0x430u);

    /* Open photo & movie (can_open=0 and 1), init, choose_off/on (save fail and ok). */
    g_can_open = 0;
    Z72_ASSERT_EQ(open(0, 0, 0, 0), 1u);
    Z72_ASSERT_EQ(open_movie(0, 0, 0, 0), 1u);
    g_can_open = 1;
    Z72_ASSERT_EQ(open(0, 0, 0, 0), 0u);
    Z72_ASSERT_EQ(edit_bank, Z72_AF_PHOTO);
    Z72_ASSERT_EQ(open_movie(0, 0, 0, 0), 0u);
    Z72_ASSERT_EQ(edit_bank, Z72_AF_MOVIE);
    init(mode_page.header);
    Z72_ASSERT_EQ(g_init_calls, 1u);

    g_save_ok = 0;
    Z72_ASSERT_EQ(choose_on(0, 0, 0, 0), 1u);
    g_save_ok = 1;
    Z72_ASSERT_EQ(choose_off(0, 0, 0, 0), 0u);
    Z72_ASSERT_EQ(g_saved_val, PET_AF_OFF);
    Z72_ASSERT_EQ(choose_on(0, 0, 0, 0), 0u);
    Z72_ASSERT_EQ(g_saved_val, PET_AF_ON);
    Z72_ASSERT_EQ(g_refresh_calls, 2u);

    /* All 3 languages x 3 offsets return non-null labels. */
    for (z72_u32 lang = 0u; lang < 3u; ++lang) {
        for (z72_u32 off = 0u; off < LBL_COUNT; ++off) {
            Z72_ASSERT_PTR_NE(label(lang, off), 0);
        }
    }
    Z72_ASSERT_PTR_EQ(z72_pet_af.setup, &pet_menu);
}

int main(void)
{
    Z72_RUN(test_pet_menu_full_lifecycle);
    return Z72_TEST_SUMMARY();
}
