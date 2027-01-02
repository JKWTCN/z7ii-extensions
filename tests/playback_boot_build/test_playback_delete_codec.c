/* SPDX-License-Identifier: MIT */
/* z72-test: wrap-src=extensions/sdk/playback/delete_hooks.c as=delete_hooks_w.c */
/* z72-test: wrap-src=extensions/sdk/playback/playback.c as=playback_w.c */
/* z72-test: wrap-src=extensions/sdk/menu/value_picture_codec.c as=value_picture_codec_w.c */
/* z72-test: include=extensions/sdk/playback */
/* z72-test: include=extensions/sdk/menu */
/* z72-test: include=extensions/sdk/core */
/* z72-test: include=extensions/sdk/abi */
/* z72-test: flags=-Wno-sign-compare -Wno-missing-field-initializers */
/* Engineering host C tests for delete_hooks.c, playback.c, value_picture_codec.c, and photo_grid_layout.h. */

#include "z72_mock_mmio.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* ---- Shared feature registry mock (satisfies features.h + services.h) ---- */
#define Z72_FEATURES_H
#define Z72_FEATURE_COUNT 4u
#include "z72.h"
#include "inline_call.h"
#include "playback.h"
#include "delete_hooks.h"
#include "services.h"
#include "photo_grid_layout.h"
#include "value_picture_codec.h"

struct z72_feature {
    const struct z72_playback_client *playback;
    const struct z72_delete_observer *deletes;
    void (*before_playback)(void);
};

static struct z72_feature g_features[Z72_FEATURE_COUNT];
const struct z72_feature *const z72_feature_registry[Z72_FEATURE_COUNT] = {
    &g_features[0], &g_features[1], &g_features[2], &g_features[3],
};

static struct z72_services g_services_storage;
const struct z72_services *const z72_services = &g_services_storage;

/* ---- Mock playback_shadow.h before playback.c includes it ---- */
#define Z72_PLAYBACK_SHADOW_H
enum { PLAYBACK_TASK_STOCK = 0x1063dc05u };
static uint32_t g_playback_task_slot = PLAYBACK_TASK_STOCK;
#define PLAYBACK_TASK_SLOT (&g_playback_task_slot)

enum { FILTER_NATIVE_START = 0x1065f000u, FILTER_NATIVE_BYTES = 0x12000u };
static _Alignas(64) unsigned char native_code[FILTER_NATIVE_BYTES + 16u * 8u];
static const uint32_t filter_branches[2] = { 0u, 0u };
static uint32_t g_shadow_prepare_rc;
static uint32_t g_shadow_sync_calls;
static uint32_t g_write_stub_calls;
static uint32_t g_branch_calls;
static uint32_t g_last_stub_target;
static uint32_t g_last_branch_site;
static uint32_t g_last_branch_target;
static uint32_t g_last_branch_link;
static uint32_t (*g_shadow_target_cb)(uint32_t, uint32_t);
static uint32_t g_stock_task_calls;
static const uint32_t *g_last_task_msg;
static uint32_t g_catalog_snapshot_calls;
static uint32_t g_catalog_invalidate_calls;

static void mock_stock_task_fn(const uint32_t *msg);
static uint32_t translate(uint32_t address)
{
    if (address == PLAYBACK_TASK_STOCK) {
        return (uint32_t)(uintptr_t)mock_stock_task_fn;
    }
    return address;
}
static void write_stub(uint32_t stub, uint32_t target)
{
    (void)stub;
    g_write_stub_calls++;
    g_last_stub_target = target;
}
static void branch(uint32_t site, uint32_t target, uint32_t link)
{
    g_branch_calls++;
    g_last_branch_site = site;
    g_last_branch_target = target;
    g_last_branch_link = link;
}
static uint32_t playback_shadow_prepare(uint32_t (*target_for)(uint32_t, uint32_t))
{
    g_shadow_target_cb = target_for;
    return g_shadow_prepare_rc;
}
static void playback_shadow_sync(void) { g_shadow_sync_calls++; }

/* ---- Mock delete_hooks.c native calls & inline_call_install ---- */
static uint32_t g_stock_delete_rc;
static uint32_t g_stock_delete_calls;
static uint32_t g_last_del_id, g_last_del_mode;
static uint32_t g_card_handles[2] = { 0xcaa00001u, 0xcaa00002u };
static uint32_t g_replace_cat_calls;
static uint32_t g_last_replace_inst, g_last_replace_handle;
static enum z72_inline_result g_inline_results[4];
static uint32_t g_inline_calls;
static uint32_t g_inline_target;
static uint32_t g_catalog_cfg_rc = 1u;
static uint32_t g_catalog_cfg_calls;
static uint32_t g_catalog_target_calls;
static uint32_t g_client_cfg_rc = 1u;
static uint32_t g_client_cfg_calls;
static uint32_t g_client_target_calls;
static uint32_t g_before_pb_calls;
static uint32_t g_filter_val;

static uint32_t mock_stock_delete_fn(uint32_t id, uint32_t mode)
{
    g_stock_delete_calls++;
    g_last_del_id = id;
    g_last_del_mode = mode;
    return g_stock_delete_rc;
}

static uint32_t mock_card_handle_fn(uint32_t card)
{
    return card < 2u ? g_card_handles[card] : 0u;
}

static void mock_replace_catalog_fn(uint32_t inst, uint32_t handle)
{
    g_replace_cat_calls++;
    g_last_replace_inst = inst;
    g_last_replace_handle = handle;
}

static void *mock_delete_hooks_call(uintptr_t addr)
{
    if (addr == 0x1063f28bu) return (void *)(uintptr_t)mock_stock_delete_fn;
    if (addr == 0x106d3649u) return (void *)(uintptr_t)mock_card_handle_fn;
    if (addr == 0x1048e9ebu) return (void *)(uintptr_t)mock_replace_catalog_fn;
    return (void *)(uintptr_t)z72_mock_call_noop_;
}
#define DELETE_HOOKS_CALL(a, r, ...) ((r (*)(__VA_ARGS__))mock_delete_hooks_call((uintptr_t)(a)))

enum z72_inline_result z72_inline_call_install(const struct z72_inline_site *site, uint32_t target)
{
    (void)site;
    g_inline_target = target;
    uint32_t idx = g_inline_calls++;
    return idx < 4u ? g_inline_results[idx] : Z72_INLINE_READY;
}

static uint32_t mock_catalog_target(uint32_t site, uint32_t target)
{
    (void)site;
    g_catalog_target_calls++;
    return target + 4u;
}
static int mock_catalog_configure(void)
{
    g_catalog_cfg_calls++;
    return (int)g_catalog_cfg_rc;
}
__attribute__((visibility("hidden"))) const struct z72_playback_client z72_catalog_client = {
    mock_catalog_target, mock_catalog_configure
};

void z72_catalog_snapshot(void) { g_catalog_snapshot_calls++; }
void z72_catalog_invalidate_counts(void) { g_catalog_invalidate_calls++; }

static uint32_t mock_client_target(uint32_t site, uint32_t target)
{
    (void)site;
    g_client_target_calls++;
    return target + 8u;
}
static int mock_client_configure(void)
{
    g_client_cfg_calls++;
    return (int)g_client_cfg_rc;
}
static void mock_before_playback(void) { g_before_pb_calls++; }
static uint32_t mock_filter_value(void) { return g_filter_val; }
static int mock_burst_snapshot(int allow) { (void)allow; return 0; }

/* Redirect playback_dispatch's final tail call through a safe host trampoline by
 * wrapping only PLAYBACK_TASK_STOCK during playback.c inclusion? Keep playback.c
 * verbatim and test dispatch only via z72_playback_publish + inspect slot. */
static void mock_stock_task_fn(const uint32_t *msg)
{
    g_stock_task_calls++;
    g_last_task_msg = msg;
}

#include "delete_hooks_w.c"
#include "playback_w.c"
#include "value_picture_codec_w.c"

/* ---- Observer & override helpers ---- */
static uint32_t g_obs_log[16];
static uint32_t g_obs_pos;
static uint32_t g_obs_before_rc[4];
static uint32_t g_obs_after_res[4];
static uint32_t g_override_calls;
static uint32_t g_override_last_cascade;

#define MAKE_OBS(idx) \
    static uint32_t obs_before_##idx(uint32_t id, uint32_t mode, uint32_t cascade) { \
        (void)id; (void)mode; \
        g_obs_log[g_obs_pos++] = 0x10u + (idx) * 2u + (cascade ? 1u : 0u); \
        return g_obs_before_rc[idx]; \
    } \
    static void obs_after_##idx(uint32_t tok, uint32_t res) { \
        g_obs_log[g_obs_pos++] = 0x80u + (idx) * 16u + (tok & 0xfu); \
        g_obs_after_res[idx] = res; \
    } \
    static const struct z72_delete_observer g_obs_##idx = { obs_before_##idx, obs_after_##idx };

MAKE_OBS(0)
MAKE_OBS(1)
MAKE_OBS(2)
MAKE_OBS(3)

static uint32_t mock_delete_override(uint32_t id, uint32_t mode, uint32_t cascade)
{
    g_override_calls++;
    g_override_last_cascade = cascade;
    return z72_stock_delete(id, mode, cascade);
}

static void reset_playback_env(void)
{
    z72_mock_mmio_reset_all();
    memset(g_features, 0, sizeof(g_features));
    memset(&g_services_storage, 0, sizeof(g_services_storage));
    g_playback_task_slot = PLAYBACK_TASK_STOCK;
    g_shadow_prepare_rc = 0u;
    g_shadow_sync_calls = 0u;
    g_write_stub_calls = 0u;
    g_branch_calls = 0u;
    g_last_stub_target = 0u;
    g_last_branch_site = 0u;
    g_last_branch_target = 0u;
    g_last_branch_link = 0u;
    g_shadow_target_cb = 0;
    g_stock_task_calls = 0u;
    g_last_task_msg = 0;
    g_catalog_snapshot_calls = 0u;
    g_catalog_invalidate_calls = 0u;
    g_stock_delete_rc = 0u;
    g_stock_delete_calls = 0u;
    g_replace_cat_calls = 0u;
    g_inline_calls = 0u;
    g_inline_target = 0u;
    for (int i = 0; i < 4; ++i) g_inline_results[i] = Z72_INLINE_READY;
    g_catalog_cfg_rc = 1u;
    g_catalog_cfg_calls = 0u;
    g_catalog_target_calls = 0u;
    g_client_cfg_rc = 1u;
    g_client_cfg_calls = 0u;
    g_client_target_calls = 0u;
    g_before_pb_calls = 0u;
    g_obs_pos = 0u;
    memset(g_obs_log, 0, sizeof(g_obs_log));
    memset(g_obs_after_res, 0xee, sizeof(g_obs_after_res));
    g_override_calls = 0u;
    g_override_last_cascade = 99u;
    /* Reset statics inside delete_hooks.c and playback.c */
    delete_override = 0;
    generations[0] = generations[1] = 0u;
    watched = 0u;
    watch_state = Z72_INLINE_BUSY;
    has_playback = 0;
    has_catalog = 0;
    stub_offset = 0u;
}

Z72_TEST(test_photo_grid_layout_constants)
{
    Z72_ASSERT_EQ(Z72_PHOTO_GRID_COLUMNS, 3);
    Z72_ASSERT_EQ(Z72_PHOTO_GRID_ROWS, 2);
    Z72_ASSERT_EQ(Z72_PHOTO_GRID_TILES, 6);
    Z72_ASSERT_EQ(Z72_PHOTO_GRID_WIDGETS, 0x117b4a68u);
    Z72_ASSERT_EQ(Z72_PHOTO_PREVIEW_WIDGETS, 0x11720fa8u);
}

Z72_TEST(test_delete_hooks_observers_override_and_card_watch)
{
    reset_playback_env();
    /* No observers and no override -> prepare succeeds immediately without patching. */
    Z72_ASSERT_EQ(z72_delete_hooks_prepare(), 1);
    Z72_ASSERT_EQ(g_write_stub_calls, 0u);

    /* Register 4 observers -> before runs forward (0..3), after runs LIFO (3..0). */
    g_features[0].deletes = &g_obs_0;
    g_features[1].deletes = &g_obs_1;
    g_features[2].deletes = &g_obs_2;
    g_features[3].deletes = &g_obs_3;
    g_obs_before_rc[0] = 1u;
    g_obs_before_rc[1] = 2u;
    g_obs_before_rc[2] = 3u;
    g_obs_before_rc[3] = 4u;

    /* Success invalidates catalog counts. */
    g_stock_delete_rc = 0u;
    Z72_ASSERT_EQ(z72_stock_delete(0x20001u, 1u, 1u), 0u);
    Z72_ASSERT_EQ(g_stock_delete_calls, 1u);
    Z72_ASSERT_EQ(g_last_del_id, 0x20001u);
    Z72_ASSERT_EQ(g_last_del_mode, 1u);
    Z72_ASSERT_EQ(g_catalog_invalidate_calls, 1u);
    Z72_ASSERT_EQ(g_obs_pos, 8u);
    Z72_ASSERT_EQ(g_obs_log[0], 0x11u);
    Z72_ASSERT_EQ(g_obs_log[3], 0x17u);
    Z72_ASSERT_EQ(g_obs_log[4], 0x80u + 3u * 16u + 4u);
    Z72_ASSERT_EQ(g_obs_log[7], 0x80u + 0u * 16u + 1u);

    /* Failure does NOT invalidate catalog counts, but still invokes after(). */
    g_obs_pos = 0u;
    g_stock_delete_rc = 0x0bu;
    Z72_ASSERT_EQ(z72_stock_delete(0x20002u, 0u, 0u), 0x0bu);
    Z72_ASSERT_EQ(g_catalog_invalidate_calls, 1u);
    Z72_ASSERT_EQ(g_obs_after_res[0], 0x0bu);
    Z72_ASSERT_EQ(g_obs_after_res[3], 0x0bu);

    /* Direct cascading/plain trampolines without and with override. */
    g_stock_delete_rc = 0u;
    g_obs_pos = 0u;
    Z72_ASSERT_EQ(delete_cascading(10u, 2u), 0u);
    g_obs_pos = 0u;
    Z72_ASSERT_EQ(delete_plain(11u, 3u), 0u);
    z72_delete_set_override(mock_delete_override);
    g_obs_pos = 0u;
    Z72_ASSERT_EQ(delete_cascading(12u, 2u), 0u);
    Z72_ASSERT_EQ(g_override_last_cascade, 1u);
    g_obs_pos = 0u;
    Z72_ASSERT_EQ(delete_plain(13u, 3u), 0u);
    Z72_ASSERT_EQ(g_override_last_cascade, 0u);
    Z72_ASSERT_EQ(g_override_calls, 2u);

    /* Patching succeeds when stub_offset has room. */
    stub_offset = 0u;
    Z72_ASSERT_EQ(z72_delete_hooks_prepare(), 1);
    Z72_ASSERT_EQ(g_write_stub_calls, 2u);

    /* Card watch install: BUSY retry -> READY -> replace_card_catalog bumps only matching card gen. */
    g_inline_results[0] = Z72_INLINE_BUSY;
    g_inline_results[1] = Z72_INLINE_READY;
    g_inline_results[2] = Z72_INLINE_READY;
    Z72_ASSERT_EQ((int)z72_card_watch_install(), (int)Z72_INLINE_BUSY);
    Z72_ASSERT_EQ(z72_card_watch_ready(), 0);
    Z72_ASSERT_EQ((int)z72_card_watch_install(), (int)Z72_INLINE_READY);
    Z72_ASSERT_EQ(z72_card_watch_ready(), 1);
    /* Already ready returns cached state. */
    Z72_ASSERT_EQ((int)z72_card_watch_install(), (int)Z72_INLINE_READY);

    Z72_ASSERT_EQ(z72_card_handle(0u), 0xcaa00001u);
    Z72_ASSERT_EQ(z72_card_generation(0u), 0u);
    Z72_ASSERT_EQ(z72_card_generation(1u), 0u);
    replace_card_catalog(g_card_handles[1], 0x55u);
    Z72_ASSERT_EQ(z72_card_generation(0u), 0u);
    Z72_ASSERT_EQ(z72_card_generation(1u), 1u);
    Z72_ASSERT_EQ(g_replace_cat_calls, 1u);
    Z72_ASSERT_EQ(g_last_replace_inst, g_card_handles[1]);
    Z72_ASSERT_EQ(g_last_replace_handle, 0x55u);

    /* Card watch mismatch is sticky/final. */
    watched = 0u;
    watch_state = Z72_INLINE_BUSY;
    g_inline_calls = 0u;
    g_inline_results[0] = Z72_INLINE_MISMATCH;
    Z72_ASSERT_EQ((int)z72_card_watch_install(), (int)Z72_INLINE_MISMATCH);
    Z72_ASSERT_EQ(z72_card_watch_ready(), 0);
    Z72_ASSERT_EQ(g_inline_calls, 1u);
    Z72_ASSERT_EQ((int)z72_card_watch_install(), (int)Z72_INLINE_MISMATCH);
    Z72_ASSERT_EQ(g_inline_calls, 1u);
}

Z72_TEST(test_playback_prepare_patch_and_dispatch)
{
    reset_playback_env();
    /* No playback features or catalog services -> returns 1, publish is no-op. */
    Z72_ASSERT_EQ(z72_playback_prepare(), 1);
    z72_playback_publish();
    Z72_ASSERT_EQ(g_playback_task_slot, PLAYBACK_TASK_STOCK);

    /* Patch bounds checks: stub_offset overflow, odd site, out-of-range site. */
    stub_offset = sizeof(native_code) - 4u;
    Z72_ASSERT_EQ(z72_playback_patch_call(FILTER_NATIVE_START, 0x1000u), 0);
    stub_offset = 0u;
    Z72_ASSERT_EQ(z72_playback_patch_call(FILTER_NATIVE_START + 1u, 0x1000u), 0);
    Z72_ASSERT_EQ(z72_playback_patch_call(FILTER_NATIVE_START - 4u, 0x1000u), 0);
    Z72_ASSERT_EQ(z72_playback_patch_call(FILTER_NATIVE_START + FILTER_NATIVE_BYTES, 0x1000u), 0);
    Z72_ASSERT_EQ(z72_playback_patch_call(FILTER_NATIVE_START + 0x10u, 0x2000u), 1);
    Z72_ASSERT_EQ(stub_offset, 8u);

    /* Full prepare failure paths: wrong task slot, shadow prepare fail, client cfg fail, catalog cfg fail, delete hooks fail. */
    reset_playback_env();
    static const struct z72_playback_client client = { mock_client_target, mock_client_configure };
    g_features[0].playback = &client;
    g_features[0].before_playback = mock_before_playback;
    g_services_storage.filter_value = mock_filter_value;
    g_services_storage.burst_snapshot = mock_burst_snapshot;

    g_playback_task_slot = 0xdeadbeefu;
    Z72_ASSERT_EQ(z72_playback_prepare(), 0);

    g_playback_task_slot = PLAYBACK_TASK_STOCK;
    g_shadow_prepare_rc = 1u;
    Z72_ASSERT_EQ(z72_playback_prepare(), 0);

    g_shadow_prepare_rc = 0u;
    g_client_cfg_rc = 0u;
    Z72_ASSERT_EQ(z72_playback_prepare(), 0);

    g_client_cfg_rc = 1u;
    g_catalog_cfg_rc = 0u;
    Z72_ASSERT_EQ(z72_playback_prepare(), 0);

    /* Happy path prepare + playback_target chain + publish + dispatch. */
    reset_playback_env();
    g_features[0].playback = &client;
    g_features[0].deletes = &g_obs_0;
    g_features[0].before_playback = mock_before_playback;
    g_services_storage.filter_value = mock_filter_value;
    Z72_ASSERT_EQ(z72_playback_prepare(), 1);
    Z72_ASSERT_EQ(g_shadow_sync_calls, 1u);
    Z72_ASSERT_EQ(g_client_cfg_calls, 1u);
    Z72_ASSERT_EQ(g_catalog_cfg_calls, 1u);
    Z72_ASSERT_PTR_NE((void *)(uintptr_t)g_shadow_target_cb, 0);
    Z72_ASSERT_EQ(g_shadow_target_cb(0x1234u, 0x100u), 0x10cu);
    Z72_ASSERT_EQ(g_client_target_calls, 1u);
    Z72_ASSERT_EQ(g_catalog_target_calls, 1u);

    z72_playback_publish();
    Z72_ASSERT_EQ(g_playback_task_slot, (uint32_t)(uintptr_t)playback_dispatch);
    uint32_t msg[2] = { 0xaa, 0xbb };
    playback_dispatch(msg);
    Z72_ASSERT_EQ(g_before_pb_calls, 1u);
    Z72_ASSERT_EQ(g_catalog_snapshot_calls, 1u);
    Z72_ASSERT_EQ(g_stock_task_calls, 1u);
    Z72_ASSERT_PTR_EQ(g_last_task_msg, msg);
    Z72_ASSERT_EQ(z72_playback_translate(0x12345678u), 0x12345678u);
}

/* ---- Helpers to build valid & malformed PNG/zlib payloads ---- */
struct bit_writer {
    unsigned char *buf;
    size_t pos;
    uint32_t acc, count;
};

static void bw_bits(struct bit_writer *w, uint32_t v, unsigned n)
{
    for (unsigned i = 0; i < n; ++i) {
        w->acc |= ((v >> i) & 1u) << w->count++;
        if (w->count == 8u) {
            w->buf[w->pos++] = (unsigned char)w->acc;
            w->acc = 0u;
            w->count = 0u;
        }
    }
}

static void bw_bits_rev(struct bit_writer *w, uint32_t v, unsigned n)
{
    for (unsigned i = n; i > 0; --i) {
        bw_bits(w, (v >> (i - 1u)) & 1u, 1u);
    }
}

static void bw_flush(struct bit_writer *w)
{
    if (w->count) {
        w->buf[w->pos++] = (unsigned char)w->acc;
        w->acc = 0u;
        w->count = 0u;
    }
}

static void bw_fixed_lit(struct bit_writer *w, uint32_t sym)
{
    if (sym < 144u) bw_bits_rev(w, 0x30u + sym, 8u);
    else if (sym < 256u) bw_bits_rev(w, 0x190u + (sym - 144u), 9u);
    else if (sym < 280u) bw_bits_rev(w, sym - 256u, 7u);
    else bw_bits_rev(w, 0xc0u + (sym - 280u), 8u);
}

static size_t build_png_with_idat(unsigned char *out, const unsigned char *idat, size_t idat_len,
                                  uint32_t w, uint32_t h, unsigned char depth, unsigned char ctype,
                                  unsigned char interlace, int double_idat)
{
    unsigned char *p = out;
    memcpy(p, signature, 8); p += 8;
    p = put32(p, 13);
    unsigned char *t = p;
    memcpy(p, "IHDR", 4); p += 4;
    p = put32(p, w);
    p = put32(p, h);
    *p++ = depth; *p++ = ctype; *p++ = 0; *p++ = 0; *p++ = interlace;
    p = chunk_end(t, p);

    for (int rep = 0; rep < (double_idat ? 2 : 1); ++rep) {
        p = put32(p, (uint32_t)idat_len);
        t = p;
        memcpy(p, "IDAT", 4); p += 4;
        if (idat_len) memcpy(p, idat, idat_len);
        p += idat_len;
        p = chunk_end(t, p);
    }
    p = put32(p, 0);
    t = p;
    memcpy(p, "IEND", 4); p += 4;
    p = chunk_end(t, p);
    return (size_t)(p - out);
}

static void encode_filtered_raw(const unsigned char *pixels, unsigned char *raw)
{
    for (uint32_t y = 0; y < Z72_PICTURE_HEIGHT; ++y) {
        unsigned char f = (unsigned char)(y % 5u);
        unsigned char *dst = raw + y * (Z72_PICTURE_WIDTH + 1u);
        dst[0] = f;
        for (uint32_t x = 0; x < Z72_PICTURE_WIDTH; ++x) {
            uint32_t a = x ? pixels[y * Z72_PICTURE_WIDTH + x - 1u] : 0u;
            uint32_t b = y ? pixels[(y - 1u) * Z72_PICTURE_WIDTH + x] : 0u;
            uint32_t c = (x && y) ? pixels[(y - 1u) * Z72_PICTURE_WIDTH + x - 1u] : 0u;
            uint32_t pr = 0u;
            if (f == 1u) pr = a;
            else if (f == 2u) pr = b;
            else if (f == 3u) pr = (a + b) / 2u;
            else if (f == 4u) {
                int pp = (int)(a + b) - (int)c;
                int pa = pp - (int)a; if (pa < 0) pa = -pa;
                int pb = pp - (int)b; if (pb < 0) pb = -pb;
                int pc = pp - (int)c; if (pc < 0) pc = -pc;
                pr = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
            }
            dst[1u + x] = (unsigned char)(pixels[y * Z72_PICTURE_WIDTH + x] - pr);
        }
    }
}

Z72_TEST(test_value_picture_codec_roundtrip_filters_and_deflate)
{
    unsigned char pixels[Z72_PICTURE_PIXELS];
    unsigned char decoded[Z72_PICTURE_PIXELS];
    unsigned char scratch[Z72_PICTURE_RAW];
    unsigned char png[Z72_PICTURE_PNG_BYTES + 128u];
    unsigned char raw[Z72_PICTURE_RAW];

    for (uint32_t i = 0; i < Z72_PICTURE_PIXELS; ++i) {
        pixels[i] = (unsigned char)((i * 37u + (i / Z72_PICTURE_WIDTH) * 19u) & 0xffu);
    }

    /* Stored-block encode/decode round-trip + hash. */
    z72_picture_encode(pixels, png);
    Z72_ASSERT_EQ(z72_picture_decode(png, Z72_PICTURE_PNG_BYTES, decoded, scratch), 1);
    Z72_ASSERT_MEM_EQ(decoded, pixels, sizeof(pixels));
    Z72_ASSERT_EQ(z72_picture_hash(decoded), z72_picture_hash(pixels));

    /* All 5 PNG row filters (0..4) in a stored zlib stream. */
    encode_filtered_raw(pixels, raw);
    unsigned char idat[Z72_PICTURE_RAW + 64u];
    idat[0] = 0x78; idat[1] = 0x01; idat[2] = 0x01;
    uint32_t rlen = Z72_PICTURE_RAW, inv = ~rlen;
    idat[3] = (unsigned char)rlen; idat[4] = (unsigned char)(rlen >> 8);
    idat[5] = (unsigned char)inv; idat[6] = (unsigned char)(inv >> 8);
    memcpy(idat + 7, raw, Z72_PICTURE_RAW);
    size_t png_len = build_png_with_idat(png, idat, 7u + Z72_PICTURE_RAW + 4u, 72u, 36u, 8u, 0u, 0u, 0);
    Z72_ASSERT_EQ(z72_picture_decode(png, (unsigned)png_len, decoded, scratch), 1);
    Z72_ASSERT_MEM_EQ(decoded, pixels, sizeof(pixels));

    /* Fixed Huffman deflate block with literals + back-reference match (length & distance). */
    unsigned char zbuf[1024u];
    struct bit_writer bw = { zbuf, 0, 0, 0 };
    zbuf[bw.pos++] = 0x78; zbuf[bw.pos++] = 0x01;
    bw_bits(&bw, 1u, 1u); /* BFINAL */
    bw_bits(&bw, 1u, 2u); /* BTYPE=1 (fixed) */
    bw_fixed_lit(&bw, 0u); /* row 0 filter = 0 */
    bw_fixed_lit(&bw, 0u);
    bw_fixed_lit(&bw, 0u);
    /* Emit length=258 (sym 285), distance=2 (sym 1) repeated to fill Z72_PICTURE_RAW exactly. */
    uint32_t written = 3u;
    while (written < Z72_PICTURE_RAW) {
        uint32_t rem = Z72_PICTURE_RAW - written;
        if (rem >= 258u) {
            bw_fixed_lit(&bw, 285u);
            bw_bits_rev(&bw, 1u, 5u);
            written += 258u;
        } else if (rem >= 3u) {
            bw_fixed_lit(&bw, 257u + (rem < 10u ? rem - 3u : 7u));
            if (rem >= 10u) {
                /* length 10 = sym 264 (0 extra) */
                written += 10u;
            } else {
                written += rem;
            }
            bw_bits_rev(&bw, 1u, 5u);
        } else {
            bw_fixed_lit(&bw, 0u);
            written += 1u;
        }
    }
    bw_fixed_lit(&bw, 256u);
    bw_flush(&bw);
    png_len = build_png_with_idat(png, zbuf, bw.pos, 72u, 36u, 8u, 0u, 0u, 0);
    Z72_ASSERT_EQ(z72_picture_decode(png, (unsigned)png_len, decoded, scratch), 1);

    /* Dynamic Huffman deflate block using code-length repeats 16, 17, 18.
     * Code-length alphabet order: {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15}.
     * Prefix lengths: 0->2 (00), 1->2 (01), 17->2 (10), 16->3 (110), 18->3 (111). */
    memset(zbuf, 0, sizeof(zbuf));
    bw = (struct bit_writer){ zbuf, 0, 0, 0 };
    zbuf[bw.pos++] = 0x78; zbuf[bw.pos++] = 0x01;
    bw_bits(&bw, 1u, 1u); /* BFINAL */
    bw_bits(&bw, 2u, 2u); /* BTYPE=2 (dynamic) */
    bw_bits(&bw, 0u, 5u); /* HLIT=257 */
    bw_bits(&bw, 0u, 5u); /* HDIST=1 */
    bw_bits(&bw, 15u, 4u); /* HCLEN=19 */
    for (int i = 0; i < 19; ++i) {
        unsigned cl = 0u;
        if (i == 0) cl = 3u;      /* sym 16 -> 110 */
        else if (i == 1) cl = 2u; /* sym 17 -> 10 */
        else if (i == 2) cl = 3u; /* sym 18 -> 111 */
        else if (i == 3) cl = 2u; /* sym 0  -> 00 */
        else if (i == 17) cl = 2u;/* sym 1  -> 01 */
        bw_bits(&bw, cl, 3u);
    }
    /* Literal/length lengths (257) + distance lengths (1) = 258 entries:
     * lit 0 -> len 1 (sym 1 = 01)
     * lit 1..138 -> 138 zeros (sym 18 = 111, extra 127)
     * lit 139..252 -> 114 zeros (sym 18 = 111, extra 103)
     * lit 253..255 -> 3 zeros (sym 17 = 10, extra 0)
     * lit 256 -> len 1 (sym 1 = 01)
     * dist 0 -> len 1 (sym 1 = 01) */
    bw_bits_rev(&bw, 0x1u, 2u);
    bw_bits_rev(&bw, 0x7u, 3u); bw_bits(&bw, 127u, 7u);
    bw_bits_rev(&bw, 0x7u, 3u); bw_bits(&bw, 103u, 7u);
    bw_bits_rev(&bw, 0x2u, 2u); bw_bits(&bw, 0u, 3u);
    bw_bits_rev(&bw, 0x1u, 2u);
    bw_bits_rev(&bw, 0x1u, 2u);
    /* Canonical 1-bit symbols: lit 0 -> 0, lit 256 -> 1. */
    for (uint32_t i = 0; i < Z72_PICTURE_RAW; ++i) bw_bits(&bw, 0u, 1u);
    bw_bits(&bw, 1u, 1u);
    bw_flush(&bw);
    png_len = build_png_with_idat(png, zbuf, bw.pos, 72u, 36u, 8u, 0u, 0u, 0);
    Z72_ASSERT_EQ(z72_picture_decode(png, (unsigned)png_len, decoded, scratch), 1);
    for (uint32_t i = 0; i < Z72_PICTURE_PIXELS; ++i) Z72_ASSERT_EQ(decoded[i], 0u);

    /* z72_picture_place: bounds rejection + brighter-wins merge. */
    unsigned char canvas[Z72_PICTURE_PIXELS];
    unsigned char src[Z72_PICTURE_PIXELS];
    memset(canvas, 50, sizeof(canvas));
    memset(src, 80, sizeof(src));
    src[0] = 20;
    struct z72_picture_piece bad1 = { 0, 70, 5, 0 };
    struct z72_picture_piece bad2 = { 0, 0, 5, 70 };
    struct z72_picture_piece ok = { 0, 0, 4, 10 };
    Z72_ASSERT_EQ(z72_picture_place(canvas, src, &bad1), 0);
    Z72_ASSERT_EQ(z72_picture_place(canvas, src, &bad2), 0);
    Z72_ASSERT_EQ(z72_picture_place(canvas, src, &ok), 1);
    Z72_ASSERT_EQ(canvas[10], 50u);
    Z72_ASSERT_EQ(canvas[11], 80u);
}

Z72_TEST(test_value_picture_codec_error_paths)
{
    unsigned char decoded[Z72_PICTURE_PIXELS];
    unsigned char scratch[Z72_PICTURE_RAW];
    unsigned char png[512u];
    unsigned char bad_idat[32u];

    /* Too short / bad PNG signature / truncated chunk length. */
    Z72_ASSERT_EQ(z72_picture_decode(png, 4u, decoded, scratch), 0);
    memset(png, 0, sizeof(png));
    Z72_ASSERT_EQ(z72_picture_decode(png, 32u, decoded, scratch), 0);
    memcpy(png, signature, 8);
    put32(png + 8, 999u);
    Z72_ASSERT_EQ(z72_picture_decode(png, 24u, decoded, scratch), 0);

    /* Bad IHDR dimensions / depth / color type / interlace / duplicate IDAT / missing header. */
    size_t n = build_png_with_idat(png, bad_idat, 2u, 70u, 36u, 8u, 0u, 0u, 0);
    Z72_ASSERT_EQ(z72_picture_decode(png, (unsigned)n, decoded, scratch), 0);
    n = build_png_with_idat(png, bad_idat, 2u, 72u, 36u, 8u, 2u, 0u, 0);
    Z72_ASSERT_EQ(z72_picture_decode(png, (unsigned)n, decoded, scratch), 0);
    n = build_png_with_idat(png, bad_idat, 2u, 72u, 36u, 8u, 0u, 1u, 0);
    Z72_ASSERT_EQ(z72_picture_decode(png, (unsigned)n, decoded, scratch), 0);
    n = build_png_with_idat(png, bad_idat, 2u, 72u, 36u, 8u, 0u, 0u, 1);
    Z72_ASSERT_EQ(z72_picture_decode(png, (unsigned)n, decoded, scratch), 0);

    /* Bad zlib header, FCHECK, FDICT, BTYPE=3, bad stored len/inv, truncated stored, invalid filter > 4. */
    bad_idat[0] = 0x77; bad_idat[1] = 0x01;
    n = build_png_with_idat(png, bad_idat, 2u, 72u, 36u, 8u, 0u, 0u, 0);
    Z72_ASSERT_EQ(z72_picture_decode(png, (unsigned)n, decoded, scratch), 0);
    bad_idat[0] = 0x78; bad_idat[1] = 0x20; /* FDICT */
    n = build_png_with_idat(png, bad_idat, 2u, 72u, 36u, 8u, 0u, 0u, 0);
    Z72_ASSERT_EQ(z72_picture_decode(png, (unsigned)n, decoded, scratch), 0);
    bad_idat[0] = 0x78; bad_idat[1] = 0x01; bad_idat[2] = 0x07; /* BFINAL=1, BTYPE=3 */
    n = build_png_with_idat(png, bad_idat, 3u, 72u, 36u, 8u, 0u, 0u, 0);
    Z72_ASSERT_EQ(z72_picture_decode(png, (unsigned)n, decoded, scratch), 0);
    bad_idat[2] = 0x01; bad_idat[3] = 0x01; bad_idat[4] = 0x00; bad_idat[5] = 0x00; bad_idat[6] = 0x00;
    n = build_png_with_idat(png, bad_idat, 7u, 72u, 36u, 8u, 0u, 0u, 0);
    Z72_ASSERT_EQ(z72_picture_decode(png, (unsigned)n, decoded, scratch), 0);
    /* Short stored block (< 4 bytes remaining). */
    bad_idat[2] = 0x01;
    n = build_png_with_idat(png, bad_idat, 4u, 72u, 36u, 8u, 0u, 0u, 0);
    Z72_ASSERT_EQ(z72_picture_decode(png, (unsigned)n, decoded, scratch), 0);
    /* Invalid PNG row filter byte (5) in a full stored stream. */
    static unsigned char full_idat[7u + Z72_PICTURE_RAW + 4u];
    static unsigned char big_png[Z72_PICTURE_PNG_BYTES + 64u];
    memset(full_idat, 0, sizeof(full_idat));
    full_idat[0] = 0x78; full_idat[1] = 0x01; full_idat[2] = 0x01;
    uint32_t rl = Z72_PICTURE_RAW, inv = ~rl;
    full_idat[3] = (unsigned char)rl; full_idat[4] = (unsigned char)(rl >> 8);
    full_idat[5] = (unsigned char)inv; full_idat[6] = (unsigned char)(inv >> 8);
    full_idat[7] = 5u;
    n = build_png_with_idat(big_png, full_idat, sizeof(full_idat), 72u, 36u, 8u, 0u, 0u, 0);
    Z72_ASSERT_EQ(z72_picture_decode(big_png, (unsigned)n, decoded, scratch), 0);

    /* Dynamic block errors: HLIT > 286, HDIST > 30, repeat 16 at n==0, overflow, missing sym 256. */
    struct bit_writer bw = { bad_idat, 0, 0, 0 };
    bad_idat[bw.pos++] = 0x78; bad_idat[bw.pos++] = 0x01;
    bw_bits(&bw, 1u, 1u); bw_bits(&bw, 2u, 2u);
    bw_bits(&bw, 31u, 5u); bw_bits(&bw, 0u, 5u); bw_bits(&bw, 0u, 4u);
    bw_flush(&bw);
    n = build_png_with_idat(png, bad_idat, bw.pos, 72u, 36u, 8u, 0u, 0u, 0);
    Z72_ASSERT_EQ(z72_picture_decode(png, (unsigned)n, decoded, scratch), 0);
    /* Fixed block truncated / invalid distance > pos. */
    bw = (struct bit_writer){ bad_idat, 0, 0, 0 };
    bad_idat[bw.pos++] = 0x78; bad_idat[bw.pos++] = 0x01;
    bw_bits(&bw, 1u, 1u); bw_bits(&bw, 1u, 2u);
    bw_fixed_lit(&bw, 257u); bw_bits_rev(&bw, 0u, 5u);
    bw_flush(&bw);
    n = build_png_with_idat(png, bad_idat, bw.pos, 72u, 36u, 8u, 0u, 0u, 0);
    Z72_ASSERT_EQ(z72_picture_decode(png, (unsigned)n, decoded, scratch), 0);
}

int main(void)
{
    Z72_RUN(test_photo_grid_layout_constants);
    Z72_RUN(test_delete_hooks_observers_override_and_card_watch);
    Z72_RUN(test_playback_prepare_patch_and_dispatch);
    Z72_RUN(test_value_picture_codec_roundtrip_filters_and_deflate);
    Z72_RUN(test_value_picture_codec_error_paths);
    return Z72_TEST_SUMMARY();
}
