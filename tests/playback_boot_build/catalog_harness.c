/* SPDX-License-Identifier: MIT */
/* z72-test: flags=-Wno-sign-compare */
/* Host C test harness for extensions/sdk/playback/playback_catalog.c (Item 6). */
#include "z72.h"
#include "z72_test.h"
#include "services.h"

static void *mock_catalog_native(z72_u32 address);
static z72_u32 mock_word(z72_u32 address);
static unsigned char mock_byte(z72_u32 address);

/* Mock services table */
static struct z72_services mock_services_storage;
const struct z72_services *const z72_services = &mock_services_storage;

/* Mock card generations (from delete_hooks.h) */
static z72_u32 mock_card_gen[2] = { 1, 1 };
z72_u32 z72_card_generation(z72_u32 card) { return mock_card_gen[card & 1u]; }
z72_u32 z72_playback_translate(z72_u32 address) { return address; }
int z72_playback_patch_call(z72_u32 site, z72_u32 target) { (void)site; (void)target; return 1; }
int z72_playback_patch_calls(const z72_u32 *sites, z72_u32 count, z72_u32 target)
{
    (void)sites; (void)count; (void)target;
    return 1;
}

#include "catalog_under_test.c"

/* ----------------------------------------------------- Synthetic Catalogue */
struct mock_photo {
    z72_u32 id;
    z72_u32 card;
    unsigned short folder;
    unsigned short rating_bit; /* bit 0..6 */
    unsigned short date;
    int prot;
    int alive;
};
enum { MAX_MOCK_PHOTOS = 256 };
static struct mock_photo catalog_photos[MAX_MOCK_PHOTOS];
static int catalog_photo_count;

/* Counters for proving O(1) cache hit vs O(N) scan */
static int stat_date_seek_calls;
static int stat_cat_seek_calls;
static int stat_meta_open_calls;
static int stat_native_count_calls;
static int stat_date_count_calls;
static z72_u32 mock_filter_settings;

static z72_u32 mock_filter_value_fn(void) { return mock_filter_settings; }

static void reset_catalog(void)
{
    memset(catalog_photos, 0, sizeof(catalog_photos));
    catalog_photo_count = 0;
    stat_date_seek_calls = 0;
    stat_cat_seek_calls = 0;
    stat_meta_open_calls = 0;
    stat_native_count_calls = 0;
    stat_date_count_calls = 0;
    mock_card_gen[0] = 1;
    mock_card_gen[1] = 1;
    mock_filter_settings = 0;
    mock_services_storage.filter_value = mock_filter_value_fn;
    mock_services_storage.burst_snapshot = NULL;
    playback_settings = 0;
    grouping = 0;
    harness_reset_extra();
}

static void add_photo(z72_u32 card, unsigned short folder, z72_u32 num,
                      unsigned short rating_bit, unsigned short date, int prot)
{
    if (catalog_photo_count >= MAX_MOCK_PHOTOS) abort();
    struct mock_photo *p = &catalog_photos[catalog_photo_count++];
    p->id = (card << 29) | ((z72_u32)folder << 19) | (num << 5);
    p->card = card;
    p->folder = folder;
    p->rating_bit = rating_bit;
    p->date = date;
    p->prot = prot;
    p->alive = 1;
}

static int photo_matches_desc_and_rating(const struct mock_photo *p, const unsigned char *desc,
                                         const unsigned short *rating)
{
    if (!p->alive) return 0;
    unsigned short folder = *(const unsigned short *)(desc + 2);
    if (p->card != desc[0] || p->folder != folder) return 0;
    if (desc[0x10] == 2 && !p->prot) return 0;
    if ((desc[0x10] == 1 || desc[0x10] == 5) && p->prot) return 0;
    if (rating && !(rating[0] & (1u << p->rating_bit))) return 0;
    return 1;
}

static z72_u32 fw_catalogue_seek(const void *desc_ptr, const unsigned short *filter,
                                 z72_u32 direction, z72_u32 *id)
{
    ++stat_cat_seek_calls;
    const unsigned char *desc = desc_ptr;
    if (direction == 2) {
        for (int i = 0; i < catalog_photo_count; ++i) {
            if (catalog_photos[i].id == *id &&
                photo_matches_desc_and_rating(&catalog_photos[i], desc, filter))
                return NATIVE_FOUND;
        }
        return NATIVE_NO_MATCH;
    }
    z72_u32 best = 0;
    for (int i = 0; i < catalog_photo_count; ++i) {
        const struct mock_photo *p = &catalog_photos[i];
        if (!photo_matches_desc_and_rating(p, desc, filter)) continue;
        if (direction == 0 && p->id > *id && (!best || p->id < best)) best = p->id;
        if (direction == 1 && (!*id || p->id < *id) && p->id > best) best = p->id;
    }
    if (!best) return NATIVE_NO_MATCH;
    *id = best;
    return NATIVE_FOUND;
}

static z72_u32 fw_native_count(const void *desc_ptr, const unsigned short *filter)
{
    ++stat_native_count_calls;
    const unsigned char *desc = desc_ptr;
    z72_u32 count = 0;
    for (int i = 0; i < catalog_photo_count; ++i)
        if (photo_matches_desc_and_rating(&catalog_photos[i], desc, filter)) ++count;
    return count;
}

static z72_u32 fw_date_seek(const void *qdesc_ptr, z72_u32 direction,
                            const void *captured_ptr, z72_u32 *id)
{
    ++stat_date_seek_calls;
    unsigned char desc[0x14];
    memcpy(desc, qdesc_ptr, sizeof(desc));
    --desc[0]; /* date queries number cards from 1 */
    unsigned short target_date = *(const unsigned short *)captured_ptr;
    z72_u32 best = 0;
    for (int i = 0; i < catalog_photo_count; ++i) {
        const struct mock_photo *p = &catalog_photos[i];
        if (!photo_matches_desc_and_rating(p, desc, NULL) || p->date != target_date) continue;
        if (direction == 0 && p->id > *id && (!best || p->id < best)) best = p->id;
    }
    if (!best) return DATE_NO_MATCH;
    *id = best;
    return DATE_FOUND;
}

static z72_u32 fw_date_count(const void *qdesc_ptr, const void *captured_ptr, z72_u32 *out)
{
    ++stat_date_count_calls;
    unsigned char desc[0x14];
    memcpy(desc, qdesc_ptr, sizeof(desc));
    --desc[0];
    unsigned short target_date = *(const unsigned short *)captured_ptr;
    z72_u32 count = 0;
    for (int i = 0; i < catalog_photo_count; ++i) {
        const struct mock_photo *p = &catalog_photos[i];
        if (photo_matches_desc_and_rating(p, desc, NULL) && p->date == target_date) ++count;
    }
    *out = count;
    return DATE_FOUND;
}

static void *fw_meta_open(z72_u32 id)
{
    ++stat_meta_open_calls;
    for (int i = 0; i < catalog_photo_count; ++i)
        if (catalog_photos[i].alive && catalog_photos[i].id == id) return &catalog_photos[i];
    return NULL;
}
static z72_u32 fw_meta_prot(void *obj) { return (z72_u32)((struct mock_photo *)obj)->prot; }
static const unsigned short *fw_meta_date(void *obj) { return &((struct mock_photo *)obj)->date; }
static void fw_meta_close(void *obj) { (void)obj; }

static void *mock_catalog_native(z72_u32 address)
{
    switch (address) {
    case 0x106d3285u: return (void *)fw_catalogue_seek;
    case 0x106d32cdu: return (void *)fw_native_count;
    case 0x105681bbu: return (void *)fw_date_seek;
    case 0x1050878fu: return (void *)fw_date_count;
    case 0x1063ea8bu: return (void *)fw_meta_open;
    case 0x10567e19u: return (void *)fw_meta_prot;
    case 0x10567f05u: return (void *)fw_meta_date;
    case 0x1056788bu: return (void *)fw_meta_close;
    default: abort();
    }
}

static z72_u32 mock_word(z72_u32 address) { (void)address; return 0; }
static unsigned char mock_byte(z72_u32 address) { (void)address; return 1; }

static void make_desc(unsigned char desc[0x14], unsigned char card, unsigned short folder, unsigned char prot_mode)
{
    memset(desc, 0, 0x14);
    desc[0] = card;
    *(unsigned short *)(desc + 2) = folder;
    desc[0x10] = prot_mode;
}

Z72_TEST(item6_combined_date_and_rating_count_is_cached)
{
    reset_catalog();
    const unsigned short date_a = ((2026u - 1980u) << 9) | (6u << 5) | 15u;
    const unsigned short date_b = ((2026u - 1980u) << 9) | (6u << 5) | 16u;

    /* Folder 100: 60 photos (30 on date_a, 15 of them 5-star (bit 5)) */
    for (z72_u32 i = 1; i <= 60; ++i) {
        add_photo(0, 100, i, (i % 4 == 0) ? 5 : 2, (i <= 30) ? date_a : date_b, 0);
    }
    /* Folder 101: 40 photos (20 on date_a, 10 of them 5-star) */
    for (z72_u32 i = 1; i <= 40; ++i) {
        add_photo(0, 101, i, (i % 2 == 0) ? 5 : 1, (i <= 20) ? date_a : date_b, 0);
    }

    /* Filter: Enabled + 5-star rating (bit 5) + date_a */
    mock_filter_settings = Z72_FILTER_ENABLED | ((1u << 5) << Z72_RATING_SHIFT) | ((z72_u32)date_a << Z72_DATE_SHIFT);
    z72_catalog_snapshot();

    unsigned char desc100[0x14], desc101[0x14];
    make_desc(desc100, 0, 100, 3);
    make_desc(desc101, 0, 101, 3);
    unsigned short flt[2] = { 1u << 5, METADATA_FILTER | NATIVE_ATTRIBUTES };

    /* First query on folder 100: computes 7 (multiples of 4 in 1..30: 4,8,12,16,20,24,28) */
    z72_u32 c100 = count_filtered(desc100, flt);
    Z72_ASSERT_EQ(c100, 7u);
    /* First query on folder 101: computes 10 */
    z72_u32 c101 = count_filtered(desc101, flt);
    Z72_ASSERT_EQ(c101, 10u);

    int date_seeks_after_first = stat_date_seek_calls;
    int cat_seeks_after_first = stat_cat_seek_calls;
    int meta_opens_after_first = stat_meta_open_calls;

    /* Repeat 10 times across BOTH folders (simulating scrolling / ordinal queries) */
    for (int i = 0; i < 10; ++i) {
        z72_catalog_snapshot();
        Z72_ASSERT_EQ(count_filtered(desc100, flt), 7u);
        Z72_ASSERT_EQ(count_filtered(desc101, flt), 10u);
    }

    /* MUST be 0 additional O(N) scans! */
    Z72_ASSERT_EQ(stat_date_seek_calls, date_seeks_after_first);
    Z72_ASSERT_EQ(stat_cat_seek_calls, cat_seeks_after_first);
    Z72_ASSERT_EQ(stat_meta_open_calls, meta_opens_after_first);
}

Z72_TEST(item6_cache_invalidates_on_settings_gen_and_native_total)
{
    reset_catalog();
    const unsigned short date_a = ((2026u - 1980u) << 9) | (6u << 5) | 15u;
    const unsigned short date_b = ((2026u - 1980u) << 9) | (6u << 5) | 16u;
    for (z72_u32 i = 1; i <= 20; ++i) {
        add_photo(0, 100, i, (i <= 10) ? 5 : 3, (i % 2 == 0) ? date_a : date_b, 0);
    }
    mock_filter_settings = Z72_FILTER_ENABLED | ((1u << 5) << Z72_RATING_SHIFT) | ((z72_u32)date_a << Z72_DATE_SHIFT);
    z72_catalog_snapshot();

    unsigned char desc100[0x14];
    make_desc(desc100, 0, 100, 3);
    unsigned short flt[2] = { 1u << 5, METADATA_FILTER | NATIVE_ATTRIBUTES };
    Z72_ASSERT_EQ(count_filtered(desc100, flt), 5u);

    /* 1. Delete one matching photo -> native_total drops -> cache MUST invalidate */
    catalog_photos[1].alive = 0; /* num=2, rating=5, date_a */
    z72_catalog_snapshot();
    Z72_ASSERT_EQ(count_filtered(desc100, flt), 4u);

    /* 2. Swap card (same native_total=9, different date distribution) -> card_gen changes -> MUST invalidate */
    catalog_photos[3].date = date_b; /* num=4 was date_a, now date_b */
    ++mock_card_gen[0];
    z72_catalog_snapshot();
    Z72_ASSERT_EQ(count_filtered(desc100, flt), 3u);

    /* 3. Change filter date to date_b -> playback_settings changes -> MUST invalidate */
    mock_filter_settings = Z72_FILTER_ENABLED | ((1u << 5) << Z72_RATING_SHIFT) | ((z72_u32)date_b << Z72_DATE_SHIFT);
    z72_catalog_snapshot();
    Z72_ASSERT_EQ(count_filtered(desc100, flt), 6u);
}

Z72_TEST(item6_check_protection_caches_within_request_and_refreshes_next_request)
{
    reset_catalog();
    const unsigned short date_a = ((2026u - 1980u) << 9) | (6u << 5) | 15u;
    for (z72_u32 i = 1; i <= 10; ++i) {
        add_photo(0, 100, i, 5, date_a, (i <= 4) ? 1 : 0);
    }
    /* Protection=1 (protected only) with non-native protection mode (desc[0x10]=4 -> CHECK_PROTECTION) */
    mock_filter_settings = Z72_FILTER_ENABLED | (1u << Z72_PROTECTION_SHIFT) | ((z72_u32)date_a << Z72_DATE_SHIFT);
    z72_catalog_snapshot();

    unsigned char desc100[0x14];
    make_desc(desc100, 0, 100, 4);
    unsigned short flt[2] = { RATING_ALL, METADATA_FILTER | CHECK_PROTECTION | NATIVE_ATTRIBUTES };
    Z72_ASSERT_EQ(count_filtered(desc100, flt), 4u);

    /* Within the SAME playback request (no new z72_catalog_snapshot), 2nd call hits cache */
    int opens_before = stat_meta_open_calls;
    Z72_ASSERT_EQ(count_filtered(desc100, flt), 4u);
    Z72_ASSERT_EQ(stat_meta_open_calls, opens_before);

    /* User toggles protection on photo 5 before NEXT playback request -> MUST see updated count 5! */
    catalog_photos[4].prot = 1;
    z72_catalog_snapshot();
    Z72_ASSERT_EQ(count_filtered(desc100, flt), 5u);
}

static z72_u32 g_hidden_keys[4];
static int g_hidden_count;
static z72_u32 mock_burst_next_hidden(z72_u32 dir, z72_u32 *cursor)
{
    (void)dir;
    if (*cursor < (z72_u32)g_hidden_count) return g_hidden_keys[(*cursor)++];
    return 0u;
}
static int mock_burst_browsing_fn(z72_u32 mode) { return mode == 2u; }
static int mock_burst_visible_fn(z72_u32 id) { return (id & ~31u) != g_hidden_keys[0]; }
static int mock_burst_snap_on(int allow) { (void)allow; return 1; }

Z72_TEST(item6_filter_protection_burst_count_and_ordinal_edges)
{
    reset_catalog();
    const unsigned short date_a = ((2026u - 1980u) << 9) | (6u << 5) | 15u;
    for (z72_u32 i = 1; i <= 6; ++i) add_photo(0, 100, i, 5, date_a, (i <= 2) ? 1 : 0);

    /* use_native_protection modes 3 and 7 for protected (1) and unprotected (2); mode 4 returns 0. */
    unsigned char d3[0x14] = {0}, d7[0x14] = {0}, d4[0x14] = {0};
    d3[0x10] = 3; d7[0x10] = 7; d7[0x11] = 4; d4[0x10] = 4;
    Z72_ASSERT_EQ(use_native_protection(d3, 1u), 1);
    Z72_ASSERT_EQ(d3[0x10], 2u);
    Z72_ASSERT_EQ(use_native_protection(d7, 1u), 1);
    Z72_ASSERT_EQ(d7[0x10], 2u);
    Z72_ASSERT_EQ(d7[0x11], 0u);
    d3[0x10] = 3;
    Z72_ASSERT_EQ(use_native_protection(d3, 2u), 1);
    Z72_ASSERT_EQ(d3[0x10], 1u);
    Z72_ASSERT_EQ(use_native_protection(d4, 1u), 0);

    /* Grouping mode: count_bursts skips deleted hidden key & subtracts live hidden key. */
    g_hidden_keys[0] = (100u << 19) | (2u << 5); /* live hidden */
    g_hidden_keys[1] = (100u << 19) | (99u << 5); /* obsolete/missing */
    g_hidden_count = 2;
    mock_services_storage.burst_snapshot = mock_burst_snap_on;
    mock_services_storage.burst_browsing = mock_burst_browsing_fn;
    mock_services_storage.burst_visible = mock_burst_visible_fn;
    mock_services_storage.burst_next_hidden = mock_burst_next_hidden;
    mock_filter_settings = 0u;
    z72_catalog_snapshot();
    Z72_ASSERT_EQ(grouping, 1);

    unsigned char desc100[0x14];
    make_desc(desc100, 0, 100, 0);
    unsigned short flt[2] = { RATING_ALL, METADATA_FILTER | NATIVE_ATTRIBUTES };
    Z72_ASSERT_EQ(count_filtered(desc100, flt), 5u);

    /* filter_target mapping & configure & z72_catalog_invalidate_counts. */
    Z72_ASSERT_EQ(filter_target(0x1066719au, 0x1111u), (z72_u32)(uintptr_t)ordinal_workspace);
    Z72_ASSERT_EQ(filter_target(0u, 0x106d3285u), (z72_u32)(uintptr_t)seek_filtered);
    Z72_ASSERT_EQ(filter_target(0u, 0x106d32cdu), (z72_u32)(uintptr_t)count_filtered);
    Z72_ASSERT_EQ(filter_target(0u, 0x2222u), 0x2222u);
    Z72_ASSERT_EQ(configure(), 1);
    z72_catalog_invalidate_counts();

    /* seek_filtered with metadata filter on burst grouping skips hidden photo 2. */
    z72_u32 id = 0u;
    Z72_ASSERT_EQ(seek_filtered(desc100, flt, 0u, &id), (z72_u32)NATIVE_FOUND);
    Z72_ASSERT_EQ((id >> 5) & 0x3fffu, 1u);
    Z72_ASSERT_EQ(seek_filtered(desc100, flt, 0u, &id), (z72_u32)NATIVE_FOUND);
    Z72_ASSERT_EQ((id >> 5) & 0x3fffu, 3u);

    /* Invalid RAM address in query_filter safely returns early. */
    query_filter(0);
    Z72_ASSERT_EQ(ordinal_in_progress, 0u);
    ordinal_in_progress = 1u;
    Z72_ASSERT_PTR_EQ(ordinal_workspace(), ordinal_view);
    Z72_ASSERT_PTR_EQ(ordinal_view_state(), ordinal_view);
    ordinal_in_progress = 0u;
}

int main(void)
{
    Z72_RUN(item6_combined_date_and_rating_count_is_cached);
    Z72_RUN(item6_cache_invalidates_on_settings_gen_and_native_total);
    Z72_RUN(item6_check_protection_caches_within_request_and_refreshes_next_request);
    Z72_RUN(item6_filter_protection_burst_count_and_ordinal_edges);
    return z72_test_summary();
}
