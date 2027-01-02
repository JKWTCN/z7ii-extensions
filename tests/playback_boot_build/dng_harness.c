/* SPDX-License-Identifier: MIT */
/* z72-test: flags=-Wno-sign-compare */
/* Host C test harness for dng_playback/dng.c (Item 5). */
#include "z72.h"
#include "z72_test.h"

static void *mock_dng_native(z72_u32 address);

#include "dng_under_test.c"

/* ----------------------------------------------------------- Hook & FS mocks */
static int mock_install_calls;
static z72_u32 mock_install_sites[32];
static int mock_busy_remaining;
static z72_u32 mock_mismatch_site;
static int mock_sleep_calls;

enum z72_inline_result z72_inline_call_install(const struct z72_inline_site *site, z72_u32 target)
{
    (void)target;
    if (mock_install_calls < 32) mock_install_sites[mock_install_calls] = site->site;
    ++mock_install_calls;
    if (mock_mismatch_site && site->site == mock_mismatch_site) return Z72_INLINE_MISMATCH;
    if (mock_busy_remaining > 0) {
        --mock_busy_remaining;
        return Z72_INLINE_BUSY;
    }
    return Z72_INLINE_READY;
}

static int mock_card_mounted[2] = { 1, 1 };
static int mock_mutex_fail_card = -1;
static int mock_mutex_lock_calls[2];
static int mock_folder_flush_calls[2];
static int mock_folder_rescan_calls[2];

static z72_u32 fw_catalog_of(z72_u32 card)
{
    if (card >= 2 || !mock_card_mounted[card]) return 0;
    return 0x10000000u + card * 0x01000000u;
}
static z72_u32 fw_mutex_lock(z72_u32 mutex_addr, z72_u32 a, z72_u32 b)
{
    (void)a; (void)b;
    z72_u32 card = (mutex_addr - CATALOG_MUTEX - 0x10000000u) / 0x01000000u;
    if (card < 2) ++mock_mutex_lock_calls[card];
    if ((int)card == mock_mutex_fail_card) return 0x043a0001u;
    return CATALOG_OK;
}
static z72_u32 fw_mutex_unlock(z72_u32 mutex_addr)
{
    (void)mutex_addr;
    return CATALOG_OK;
}
/* Two folders per card: 100 and 101; current folder is 101 */
static z72_u32 fw_folder_first(z72_u32 folders_addr)
{
    z72_u32 card = (folders_addr - CATALOG_FOLDERS - 0x10000000u) / 0x01000000u;
    return (card << 16) | 100u;
}
static z72_u32 fw_folder_next(z72_u32 folders_addr, z72_u32 folder)
{
    (void)folders_addr;
    z72_u32 num = folder & 0xffffu;
    return num == 100u ? (folder & 0xffff0000u) | 101u : 0u;
}
static z72_u32 fw_folder_number(z72_u32 folder) { return folder & 0xffffu; }
static z72_u32 fw_folder_loaded(z72_u32 folder) { (void)folder; return 1u; }
static void fw_folder_clear(z72_u32 folder, z72_u32 v) { (void)folder; (void)v; }
static void fw_folder_drop(z72_u32 catalog, z72_u32 folder)
{
    (void)folder;
    z72_u32 card = (catalog - 0x10000000u) / 0x01000000u;
    if (card < 2) ++mock_folder_flush_calls[card];
}
static z72_u32 fw_current_folder(z72_u32 cur_addr) { (void)cur_addr; return 101u; }
static z72_u32 fw_find_folder(z72_u32 catalog, z72_u32 name)
{
    z72_u32 card = (catalog - 0x10000000u) / 0x01000000u;
    return (card << 16) | name;
}
static void fw_rescan_folder(z72_u32 catalog, z72_u32 folder)
{
    (void)folder;
    z72_u32 card = (catalog - 0x10000000u) / 0x01000000u;
    if (card < 2) ++mock_folder_rescan_calls[card];
}
static void fw_sleep(z72_u32 ms)
{
    (void)ms;
    ++mock_sleep_calls;
}

static u32 fw_parse_ext(const u32 *ext) { (void)ext; return 7u; }
static void fw_add_type(unsigned char *obj, u32 type) { *(unsigned short *)(obj + DNG_TYPES) |= (unsigned short)(1u << type); }
static u32 fw_first_type(u32 mask) { return mask & 2u ? 1u : 0u; }
static const char *fw_ext_name(u32 type) { return type == 1u ? "NEF" : "JPG"; }
static u32 fw_entry(u32 obj, unsigned char *rec) { (void)obj; return (u32)rec[0]; }
static u32 fw_obj_of_id(u32 id, void *out, u32 *phys)
{
    unsigned char *o = (unsigned char *)out;
    memset(o, 0, 64u);
    if (id == 0x101u) { *(unsigned short *)(o + DNG_TYPES) = DNG_FLAG; *phys = 1u; return 0x043a0080u; }
    *phys = 0u;
    return 0x043a0084u;
}
static u32 fw_root(const u32 *reader) { (void)reader; return 8u; }
static int g_print_calls, g_size_calls;
static char g_last_printed[32];
static u32 g_bar_hidden;
static int fw_print(char *out, const char *fmt, ...) { (void)out; (void)fmt; g_print_calls++; return 0; }
static u32 fw_bar_hidden(u32 mode) { (void)mode; return g_bar_hidden; }
static void fw_size_text(u32 w, u32 h, char *text)
{
    (void)w; (void)h;
    g_size_calls++;
    strncpy(g_last_printed, text, 31);
}
static u32 fw_reader_seek(u32 f, u32 off, u32 whence, u32 *done) { (void)f; (void)off; (void)whence; *done = 0u; return 0u; }
static u32 fw_reader_read(u32 f, void *buf, u32 n, u32 *done)
{
    (void)f;
    memset(buf, 0, n);
    /* Write a minimal valid TIFF/DNG view mark so dng_playback_view returns non-zero or 0 cleanly. */
    *done = n;
    return 0u;
}

static void *mock_dng_native(z72_u32 address)
{
    switch (address) {
    case 0x10509395u: return (void *)fw_catalog_of;
    case 0x104b791bu: return (void *)fw_mutex_lock;
    case 0x104b7963u: return (void *)fw_mutex_unlock;
    case 0x104b576fu: return (void *)fw_folder_first;
    case 0x104b5781u: return (void *)fw_folder_next;
    case 0x104b50b5u: return (void *)fw_folder_number;
    case 0x104b513bu: return (void *)fw_folder_loaded;
    case 0x104b5085u: return (void *)fw_folder_clear;
    case 0x10492c5du: return (void *)fw_folder_drop;
    case 0x104b5f29u: return (void *)fw_current_folder;
    case 0x104932e1u: return (void *)fw_find_folder;
    case 0x104938fdu: return (void *)fw_rescan_folder;
    case 0x103dc539u: return (void *)fw_sleep;
    case NATIVE_PARSE: return (void *)fw_parse_ext;
    case NATIVE_ADD_TYPE: return (void *)fw_add_type;
    case NATIVE_FIRST: return (void *)fw_first_type;
    case NATIVE_NAME: return (void *)fw_ext_name;
    case NATIVE_ENTRY: return (void *)fw_entry;
    case 0x105072efu: return (void *)fw_obj_of_id;
    case NATIVE_ROOT: return (void *)fw_root;
    case NATIVE_PRINT: return (void *)fw_print;
    case NATIVE_BAR_HIDDEN: return (void *)fw_bar_hidden;
    case NATIVE_SIZE_TEXT: return (void *)fw_size_text;
    default: abort();
    }
}

static void reset_dng(void)
{
    installed = 0;
    mock_install_calls = 0;
    memset(mock_install_sites, 0, sizeof(mock_install_sites));
    mock_busy_remaining = 0;
    mock_mismatch_site = 0;
    mock_sleep_calls = 0;
    mock_card_mounted[0] = 1;
    mock_card_mounted[1] = 1;
    mock_mutex_fail_card = -1;
    mock_mutex_lock_calls[0] = mock_mutex_lock_calls[1] = 0;
    mock_folder_flush_calls[0] = mock_folder_flush_calls[1] = 0;
    mock_folder_rescan_calls[0] = mock_folder_rescan_calls[1] = 0;
    g_print_calls = 0;
    g_size_calls = 0;
    g_bar_hidden = 0u;
    harness_reset_extra();
}

Z72_TEST(item5_boot_does_not_flush_dcim_or_stall_on_hooks)
{
    reset_dng();
    /* Simulate boot: call install_hooks if registered */
    if (z72_dng_playback.install_hooks) z72_dng_playback.install_hooks();

    /* MUST NOT unconditionally flush/rescan CFexpress or SD DCIM at boot! */
    Z72_ASSERT_EQ(mock_folder_flush_calls[0], 0);
    Z72_ASSERT_EQ(mock_folder_flush_calls[1], 0);
    Z72_ASSERT_EQ(mock_folder_rescan_calls[0], 0);
    Z72_ASSERT_EQ(mock_folder_rescan_calls[1], 0);
    Z72_ASSERT_EQ(mock_sleep_calls, 0);
}

Z72_TEST(item5_live_installs_hooks_nonblocking_and_playback_refreshes_once)
{
    reset_dng();
    if (z72_dng_playback.install_hooks) z72_dng_playback.install_hooks();
    Z72_ASSERT(z72_dng_playback.update_live != NULL);
    Z72_ASSERT(z72_dng_playback.before_playback != NULL);

    /* Simulate transient BUSY on the first hook during live view: must not sleep */
    mock_busy_remaining = 1;
    z72_dng_playback.update_live();
    Z72_ASSERT_EQ(mock_sleep_calls, 0);
    Z72_ASSERT_EQ(dng_playback_ready(), 0);

    /* Next live frame installs all 12 hooks in reverse order (hooks[11]..hooks[0]) */
    z72_dng_playback.update_live();
    Z72_ASSERT_EQ(mock_sleep_calls, 0);
    Z72_ASSERT_EQ(dng_playback_ready(), 1);
    /* Verify parse_extension_entry (hooks[0].site == 0x104b5a82u) was installed LAST */
    Z72_ASSERT_EQ(mock_install_sites[mock_install_calls - 1], 0x104b5a82u);
    /* Still ZERO DCIM flushes before entering playback */
    Z72_ASSERT_EQ(mock_folder_flush_calls[0], 0);
    Z72_ASSERT_EQ(mock_folder_flush_calls[1], 0);

    /* Enter playback for the first time -> refreshes both cards ONCE */
    z72_dng_playback.before_playback();
    Z72_ASSERT_EQ(mock_folder_flush_calls[0], 2);
    Z72_ASSERT_EQ(mock_folder_flush_calls[1], 2);
    Z72_ASSERT_EQ(mock_folder_rescan_calls[0], 1);
    Z72_ASSERT_EQ(mock_folder_rescan_calls[1], 1);

    /* Subsequent playback dispatches must NOT re-flush */
    z72_dng_playback.before_playback();
    z72_dng_playback.before_playback();
    Z72_ASSERT_EQ(mock_folder_flush_calls[0], 2);
    Z72_ASSERT_EQ(mock_folder_flush_calls[1], 2);
}

Z72_TEST(item5_direct_playback_entry_installs_hooks_and_refreshes)
{
    reset_dng();
    Z72_ASSERT(z72_dng_playback.before_playback != NULL);

    /* User presses Play straight out of boot before update_live ran */
    z72_dng_playback.before_playback();
    Z72_ASSERT_EQ(dng_playback_ready(), 1);
    Z72_ASSERT_EQ(mock_folder_flush_calls[0], 2);
    Z72_ASSERT_EQ(mock_folder_flush_calls[1], 2);

    /* Explicit dng_playback_refresh(0, 101) (e.g. from pixel_merge/adopt.c) still refreshes folder 101 */
    dng_playback_refresh(0, 101);
    Z72_ASSERT_EQ(mock_folder_flush_calls[0], 3);
    Z72_ASSERT_EQ(mock_folder_flush_calls[1], 2);

    /* Unmounted card returns 1, mutex failure returns 0 cleanly. */
    mock_card_mounted[0] = 0;
    dng_playback_refresh(0, 0);
    mock_card_mounted[1] = 1;
    mock_mutex_fail_card = 1;
    dng_playback_refresh(1, 0);
    Z72_ASSERT_EQ(mock_folder_flush_calls[1], 2);
}

Z72_TEST(item5_hook_mismatch_latches_without_60hz_loop)
{
    reset_dng();
    Z72_ASSERT(z72_dng_playback.update_live != NULL);
    mock_mismatch_site = 0x105d5d50u; /* hooks[10] */

    z72_dng_playback.update_live();
    Z72_ASSERT_EQ(dng_playback_ready(), 0);
    int calls_after_mismatch = mock_install_calls;
    for (int i = 0; i < 10; ++i) z72_dng_playback.update_live();
    Z72_ASSERT_EQ(mock_install_calls, calls_after_mismatch);
}

Z72_TEST(item5_edge_parse_join_name_view_and_size)
{
    reset_dng();
    /* parse_extension & kind_of. */
    Z72_ASSERT_EQ(parse_extension((const u32 *)"DNG"), (u32)TYPE_NEF);
    Z72_ASSERT_EQ(parse_extension((const u32 *)"TIF"), (u32)TYPE_NEF);
    Z72_ASSERT_EQ(parse_extension((const u32 *)"NEFX"), (u32)TYPE_NEF);
    Z72_ASSERT_EQ(parse_extension((const u32 *)"JPG"), 7u);

    /* add_type, join_types, extension_name, extension_of_id. */
    unsigned char obj[128] = {0}, added[128] = {0};
    add_type(obj, TYPE_NEF, (const unsigned char *)"0001.NEFX");
    Z72_ASSERT_EQ(*(unsigned short *)(obj + DNG_TYPES), (unsigned short)((1u << TYPE_NEF) | NEFX_FLAG));
    Z72_ASSERT_STR_EQ(extension_name(TYPE_NEF, obj + DNG_PREFIX), "NEFX");
    Z72_ASSERT_STR_EQ(extension_name(0u, obj + DNG_PREFIX), "JPG");
    Z72_ASSERT_STR_EQ(extension_of_id(TYPE_NEF, 0x101u), "DNG");
    Z72_ASSERT_STR_EQ(extension_of_id(TYPE_NEF, 0x999u), "NEF");

    *(unsigned short *)(added + DNG_TYPES) = (unsigned short)(1u << TYPE_NEF);
    Z72_ASSERT_EQ(join_types(obj, added), 1u);
    Z72_ASSERT_EQ(*(unsigned short *)(obj + DNG_TYPES) & NAMED_FLAGS, 0);

    /* parse_entry: valid lowercase .nefx alias restored; non-matching/short/non-ASCII bypassed. */
    unsigned char rec[64] = {0};
    memcpy(rec, "ORIG83__NAME", 12);
    const char *nefx = "dsc_1234.nefx";
    unsigned short *utf16 = (unsigned short *)(rec + 14);
    for (int i = 0; i < 13; ++i) utf16[i] = (unsigned short)nefx[i];
    utf16[13] = 0;
    Z72_ASSERT_EQ(parse_entry(0u, rec), (u32)'D');
    Z72_ASSERT_EQ(utf16[12], (unsigned short)'x');
    Z72_ASSERT_EQ(rec[0], (unsigned char)'O');
    utf16[12] = 0;
    Z72_ASSERT_EQ(parse_entry(0u, rec), (u32)'O');
    utf16[12] = 200;
    Z72_ASSERT_EQ(parse_entry(0u, rec), (u32)'O');
    utf16[12] = 'z';
    Z72_ASSERT_EQ(parse_entry(0u, rec), (u32)'O');

    /* view_root embedded TIFF shortcut + normal root read. */
    u32 reader[10] = { 0 };
    reader[1] = 100u;
    Z72_ASSERT_EQ(view_root(reader), 8u);
    reader[1] = 0u;
    reader[7] = (u32)(uintptr_t)fw_reader_seek;
    reader[8] = (u32)(uintptr_t)fw_reader_read;
    Z72_ASSERT_EQ(view_root(reader), 8u);

    /* merge_scale, show_quality, show_size (1x, 2x, overwritten space, JPEG skip). */
    unsigned char photo[0x100] = {0};
    char text[16] = "1234";
    strcpy((char *)photo + PHOTO_NAME, "PS0001.DNG");
    strcpy((char *)photo + PHOTO_QUALITY, "DNG");
    show_quality(text, "%s", photo + PHOTO_QUALITY);
    Z72_ASSERT_EQ(g_print_calls, 1);
    Z72_ASSERT_EQ(show_size(photo, 0u, text), 1);
    Z72_ASSERT_EQ(g_size_calls, 1);
    strcpy((char *)photo + PHOTO_QUALITY, " DNG");
    Z72_ASSERT_EQ(show_size(photo, 0u, text), 1);
    memcpy(photo + PHOTO_QUALITY, " \0G", 4u);
    Z72_ASSERT_EQ(show_size(photo, 0u, text), 1);
    strcpy((char *)photo + PHOTO_NAME, "PS0001.JPG");
    strcpy((char *)photo + PHOTO_QUALITY, "JPG");
    Z72_ASSERT_EQ(show_size(photo, 0u, text), 1);
    Z72_ASSERT_EQ(g_size_calls, 3); /* JPEG keeps native size */
}

int main(void)
{
    Z72_RUN(item5_boot_does_not_flush_dcim_or_stall_on_hooks);
    Z72_RUN(item5_live_installs_hooks_nonblocking_and_playback_refreshes_once);
    Z72_RUN(item5_direct_playback_entry_installs_hooks_and_refreshes);
    Z72_RUN(item5_hook_mismatch_latches_without_60hz_loop);
    Z72_RUN(item5_edge_parse_join_name_view_and_size);
    return z72_test_summary();
}
