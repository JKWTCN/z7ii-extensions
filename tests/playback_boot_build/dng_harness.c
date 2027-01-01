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

int main(void)
{
    Z72_RUN(item5_boot_does_not_flush_dcim_or_stall_on_hooks);
    Z72_RUN(item5_live_installs_hooks_nonblocking_and_playback_refreshes_once);
    Z72_RUN(item5_direct_playback_entry_installs_hooks_and_refreshes);
    Z72_RUN(item5_hook_mismatch_latches_without_60hz_loop);
    return z72_test_summary();
}
