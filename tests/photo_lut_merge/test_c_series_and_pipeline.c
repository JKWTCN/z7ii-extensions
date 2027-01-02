/* SPDX-License-Identifier: MIT */
/* z72-test: include=tests/photo_lut_merge/plm_stub_inc */
/* z72-test: wrap-src=extensions/sdk/core/jpeg_pipeline.c guard-macros=FN,WORD,CLOUD_BYTE */
/* z72-test: wrap-src=extensions/sdk/core/photo_capture_hooks.c guard-macros=WORD,CALL */
/* z72-test: wrap-src=extensions/sdk/core/shutter_input.c guard-macros=WORD */
/* z72-test: extra-src=tests/photo_lut_merge/plm_tu_jpeg_pipeline.c */
/* z72-test: extra-src=tests/photo_lut_merge/plm_tu_photo_hooks.c */
/* z72-test: extra-src=tests/photo_lut_merge/plm_tu_shutter_input.c */

/* Real-TU tests for jpeg_pipeline.c, photo_capture_hooks.c, and shutter_input.c. */
#define Z72_TEST_EXPORT
#include "z72_mock_mmio.h"
#include "z72.h"
#include "features.h"
#include "services.h"
#include "modules.h"
#include "photo_capture_state.h"
#include "photo_capture_hooks.h"
#include "color_publisher.h"
#include "jpeg_pipeline.h"
#include "shutter_input.h"

/* -------------------------------------------------------------------------
 * Shared mock state for feature registry, services, and firmware callbacks
 * ------------------------------------------------------------------------- */
static struct z72_feature mock_feat0;
static struct z72_feature mock_feat1;
const struct z72_feature *z72_feature_registry[Z72_FEATURE_COUNT] = {
    &mock_feat0,
    &mock_feat1,
};

extern const struct z72_feature z72_jpeg_pipeline;

static struct z72_services mock_services;
const struct z72_services *const z72_services = &mock_services;

static int mock_mod_active[8];
int z72_feature_registered(z72_u32 index)
{
    return index < 8u ? mock_mod_active[index] : 0;
}

static int mock_powering_off;
int z72_photo_powering_off(void) { return mock_powering_off; }

static int mock_color_photo_mode_val = 1;
int z72_color_photo_mode(void) { return mock_color_photo_mode_val; }

static z72_u32 mock_raw_status;
z72_u32 full_raw_status(void) { return mock_raw_status; }

static enum full_jpeg_activity mock_jpeg_activity;
enum full_jpeg_activity full_jpeg_activity(void) { return mock_jpeg_activity; }

static int mock_grain_busy;
int full_master_grain_busy(void) { return mock_grain_busy; }

static unsigned mock_notice_visible_calls;
void full_master_grain_notice_visible(void) { ++mock_notice_visible_calls; }

static unsigned mock_update_grain_calls;
void full_update_grain(void) { ++mock_update_grain_calls; }

int full_guard_shutter(z72_u32 event)
{
    (void)event;
    return 0;
}

static z72_u32 mock_lut_label_val = 0x200u;
static z72_u32 mock_picker_active_val;
static z72_u32 mock_film_label_val = 0x300u;
static z72_u32 mock_glow_label_val = 0x400u;
static int mock_film_last_combined = -1;
static int mock_glow_last_combined = -1;

static z72_u32 svc_lut_label(void) { return mock_lut_label_val; }
static z72_u32 svc_picker_active(void) { return mock_picker_active_val; }
static z72_u32 svc_film_label(int c) { mock_film_last_combined = c; return mock_film_label_val + (z72_u32)(c != 0); }
static z72_u32 svc_glow_label(int c) { mock_glow_last_combined = c; return mock_glow_label_val; }

static z72_u32 mock_tick_ms = 1000u;
static z72_u32 mock_panel_visible;
static z72_u32 mock_panel_id;
static z72_u32 mock_native_warning;
static unsigned mock_panel_post_calls;
static unsigned mock_panel_dismiss_calls;
static z72_u32 mock_last_posted_label;
static z72_u32 mock_last_posted_panel[8];

static z72_u32 stub_tick(void) { return mock_tick_ms; }
static z72_u32 stub_panel_visible(void) { return mock_panel_visible; }
static z72_u32 stub_panel_id(void) { return mock_panel_id; }
static void stub_panel_dismiss(void) { ++mock_panel_dismiss_calls; mock_panel_visible = 0; mock_panel_id = 0; }
static z72_u32 stub_native_warning(void) { return mock_native_warning; }
static void stub_panel_post(z72_u32 a, z72_u32 label, const void *panel, z72_u32 d, z72_u32 e)
{
    (void)a; (void)d; (void)e;
    ++mock_panel_post_calls;
    mock_last_posted_label = label;
    mock_panel_id = label;
    mock_panel_visible = 1u;
    memcpy(mock_last_posted_panel, panel, sizeof(mock_last_posted_panel));
}

Z72_MOCK_MEM_DEFINE_REGION(g_menu_byte, 4u);
Z72_MOCK_MEM_DEFINE_REGION(g_play_byte, 4u);
Z72_MOCK_MEM_DEFINE_REGION(g_panel_tmpl, 32u);

/* photo_capture_hooks.c mocks */
Z72_MOCK_MEM_DEFINE_REGION(g_file_slot, 4u);
Z72_MOCK_MEM_DEFINE_REGION(g_image_slot, 4u);
Z72_MOCK_MEM_DEFINE_REGION(g_review_slot, 4u);
Z72_MOCK_MEM_DEFINE_REGION(g_review_disp, 4u);

static unsigned mock_native_file_calls;
static unsigned mock_native_image_calls;
static unsigned mock_native_review_calls;
static z72_u32 mock_last_review_ev;
static z72_u32 mock_last_review_val;
static z72_u32 mock_review_pending_val;
static z72_u32 mock_prop_1b15;
static z72_u32 mock_review_blocked;
static z72_u32 mock_review_read_ok;
static z72_u32 mock_review_read_val;
static unsigned mock_review_ack_calls;
static z72_u32 mock_review_shown_val;

static void stub_native_file(z72_u32 e, z72_u32 a) { (void)e; (void)a; ++mock_native_file_calls; }
static void stub_native_image(z72_u32 e, z72_u32 a) { (void)e; (void)a; ++mock_native_image_calls; }
static void stub_native_review(z72_u32 e, z72_u32 v) { ++mock_native_review_calls; mock_last_review_ev = e; mock_last_review_val = v; }
static z72_u32 stub_review_pending(void) { return mock_review_pending_val; }
static z72_u32 stub_get_prop(z72_u32 id) { return id == 0x1b15u ? mock_prop_1b15 : 0u; }
static z72_u32 stub_review_blocked(void) { return mock_review_blocked; }
static z72_u32 stub_review_read(z72_u32 *out) { *out = mock_review_read_val; return mock_review_read_ok; }
static void stub_review_ack(z72_u32 v) { (void)v; ++mock_review_ack_calls; }
static z72_u32 stub_review_show(z72_u32 v) { mock_review_shown_val = v; return 1u; }

/* Client notice callbacks */
static unsigned mock_before_file_calls;
static unsigned mock_after_file_calls;
static z72_u32 mock_after_file_arg;
static int mock_defer_image_rc;
static unsigned mock_defer_image_calls;
static int mock_defer_review_rc;
static unsigned mock_defer_review_calls;

static z72_u32 cli_before_file(z72_u32 e, z72_u32 a) { ++mock_before_file_calls; return e ^ a; }
static void cli_after_file(z72_u32 r) { ++mock_after_file_calls; mock_after_file_arg = r; }
static int cli_defer_image(z72_u32 e, z72_u32 a) { (void)e; (void)a; ++mock_defer_image_calls; return mock_defer_image_rc; }
static int cli_defer_review(z72_u32 e, z72_u32 v) { (void)e; (void)v; ++mock_defer_review_calls; return mock_defer_review_rc; }

/* shutter_input.c mocks */
Z72_MOCK_MEM_DEFINE_REGION(g_input_slot, 4u);
Z72_MOCK_MEM_DEFINE_REGION(g_input_cbs, 64u);
Z72_MOCK_MEM_DEFINE_REGION(g_input_sig, 4u);

static z72_u32 mock_shutter_events[8];
static unsigned mock_shutter_obs_count;
static z72_u32 mock_shutter_consume_mask;
static z72_u32 mock_shutter_filter_mask;

static void cli_observe_shutter(z72_u32 ev)
{
    if (mock_shutter_obs_count < 8u) mock_shutter_events[mock_shutter_obs_count++] = ev;
}
static int cli_consume_shutter(z72_u32 ev) { return (mock_shutter_consume_mask & ev) != 0u; }
static int cli_filter_shutter(z72_u32 ev, z72_u32 idx) { (void)idx; return (mock_shutter_filter_mask & ev) != 0u; }

static void reset_pipeline_env(void)
{
    z72_mock_mmio_reset_all();
    memset(&mock_feat0, 0, sizeof(mock_feat0));
    memset(&mock_feat1, 0, sizeof(mock_feat1));
    memset(&mock_services, 0, sizeof(mock_services));
    memset(mock_mod_active, 0, sizeof(mock_mod_active));
    mock_powering_off = 0;
    mock_color_photo_mode_val = 1;
    mock_raw_status = 0;
    mock_jpeg_activity = FULL_JPEG_IDLE;
    mock_grain_busy = 0;
    mock_notice_visible_calls = 0;
    mock_update_grain_calls = 0;
    mock_lut_label_val = 0x200u;
    mock_picker_active_val = 0;
    mock_film_label_val = 0x300u;
    mock_glow_label_val = 0x400u;
    mock_film_last_combined = -1;
    mock_glow_last_combined = -1;
    mock_tick_ms = 1000u;
    mock_panel_visible = 0;
    mock_panel_id = 0;
    mock_native_warning = 0;
    mock_panel_post_calls = 0;
    mock_panel_dismiss_calls = 0;
    mock_last_posted_label = 0;
    memset(mock_last_posted_panel, 0, sizeof(mock_last_posted_panel));

    g_menu_byte[0] = 0;
    g_play_byte[0] = 0;
    for (unsigned i = 0; i < 8; ++i) {
        z72_u32 v = 0xa000u + i;
        memcpy(g_panel_tmpl + i * 4u, &v, 4u);
    }

    z72_mock_mem_map(0xb1824f0cu, g_menu_byte, sizeof(g_menu_byte));
    z72_mock_mem_map(0xb1828174u, g_play_byte, sizeof(g_play_byte));
    z72_mock_mem_map(0x1094104cu, g_panel_tmpl, sizeof(g_panel_tmpl));
    z72_mock_mem_map(0xb1864e0cu, g_file_slot, sizeof(g_file_slot));
    z72_mock_mem_map(0xb1888a9cu, g_image_slot, sizeof(g_image_slot));
    z72_mock_mem_map(0xb1821b34u, g_review_slot, sizeof(g_review_slot));
    z72_mock_mem_map(0xb202c017u, g_review_disp, sizeof(g_review_disp));
    z72_mock_mem_map(0xb23f7df8u, g_input_slot, sizeof(g_input_slot));
    z72_mock_mem_map(0xb23f7d94u, g_input_cbs, sizeof(g_input_cbs));
    z72_mock_mem_map(0x10228c94u, g_input_sig, sizeof(g_input_sig));

    Z72_MOCK_CALL_TABLE(calls,
        Z72_MOCK_CALL_ENTRY(0x1062e59du, stub_tick),
        Z72_MOCK_CALL_ENTRY(0x10712c25u, stub_panel_visible),
        Z72_MOCK_CALL_ENTRY(0x1071259fu, stub_panel_id),
        Z72_MOCK_CALL_ENTRY(0x107125a5u, stub_panel_dismiss),
        Z72_MOCK_CALL_ENTRY(0x106355a1u, stub_native_warning),
        Z72_MOCK_CALL_ENTRY(0x10711badu, stub_panel_post),
        Z72_MOCK_CALL_ENTRY(0x103cd163u, stub_native_file),
        Z72_MOCK_CALL_ENTRY(0x106d2f6du, stub_native_image),
        Z72_MOCK_CALL_ENTRY(0x104e6ee9u, stub_native_review),
        Z72_MOCK_CALL_ENTRY(0x104bf36fu, stub_review_pending),
        Z72_MOCK_CALL_ENTRY(0x1063c7d5u, stub_get_prop),
        Z72_MOCK_CALL_ENTRY(0x10633afbu, stub_review_blocked),
        Z72_MOCK_CALL_ENTRY(0x104bf377u, stub_review_read),
        Z72_MOCK_CALL_ENTRY(0x104bf399u, stub_review_ack),
        Z72_MOCK_CALL_ENTRY(0x10551cf3u, stub_review_show),
    );
    Z72_MOCK_CALL_INSTALL(calls);

    mock_native_file_calls = mock_native_image_calls = mock_native_review_calls = 0;
    mock_last_review_ev = mock_last_review_val = 0;
    mock_review_pending_val = 0;
    mock_prop_1b15 = 0;
    mock_review_blocked = 0;
    mock_review_read_ok = 1;
    mock_review_read_val = 3;
    mock_review_ack_calls = 0;
    mock_review_shown_val = 0;
    mock_before_file_calls = mock_after_file_calls = 0;
    mock_after_file_arg = 0;
    mock_defer_image_rc = 0;
    mock_defer_image_calls = 0;
    mock_defer_review_rc = 0;
    mock_defer_review_calls = 0;
    mock_shutter_obs_count = 0;
    mock_shutter_consume_mask = 0;
    mock_shutter_filter_mask = 0;
}

Z72_TEST(test_jpeg_pipeline_notice_all_states_and_guards)
{
    reset_pipeline_env();
    mock_services.lut_label = svc_lut_label;
    mock_services.picker_active = svc_picker_active;
    mock_services.film_label = svc_film_label;
    mock_services.glow_label = svc_glow_label;

    /* Powering off suppresses update_live/after_live notice. */
    mock_powering_off = 1;
    mock_jpeg_activity = FULL_JPEG_FILM;
    mock_grain_busy = 1;
    z72_jpeg_pipeline.before_live_idle();
    Z72_ASSERT_EQ(mock_panel_post_calls, 0u);
    mock_powering_off = 0;

    /* Native warning blocks posting. */
    mock_native_warning = 1;
    z72_jpeg_pipeline.after_live();
    Z72_ASSERT_EQ(mock_panel_post_calls, 0u);
    mock_native_warning = 0;

    /* Film grain activity posts film label and signals master_notice_visible. */
    mock_mod_active[Z72_INDEX_film_simulation] = 1;
    z72_jpeg_pipeline.update_live();
    Z72_ASSERT_EQ(mock_panel_post_calls, 1u);
    Z72_ASSERT_EQ(mock_last_posted_label, 0x300u);
    Z72_ASSERT_EQ(mock_last_posted_panel[0], 0x300u);
    Z72_ASSERT_EQ(mock_last_posted_panel[7], 0xa007u);
    Z72_ASSERT_EQ(mock_film_last_combined, 0);
    Z72_ASSERT_EQ(mock_notice_visible_calls, 1u);

    /* Calling again while same label stays posted reports master_notice_visible again. */
    z72_jpeg_pipeline.before_live_idle();
    Z72_ASSERT_EQ(mock_notice_visible_calls, 2u);
    Z72_ASSERT_EQ(mock_panel_dismiss_calls, 0u);

    /* Switching to combined label dismisses old panel, then next call posts new label. */
    mock_jpeg_activity = FULL_JPEG_COMBINED;
    z72_jpeg_pipeline.after_live();
    Z72_ASSERT_EQ(mock_update_grain_calls, 1u);
    Z72_ASSERT_EQ(mock_panel_dismiss_calls, 1u);
    Z72_ASSERT_EQ(mock_film_last_combined, 1);

    /* Glow combined activity. */
    mock_grain_busy = 0;
    mock_jpeg_activity = FULL_JPEG_GLOW_COMBINED;
    z72_jpeg_pipeline.after_live();
    Z72_ASSERT_EQ(mock_last_posted_label, 0x400u);
    Z72_ASSERT_EQ(mock_glow_last_combined, 1);

    /* Foreign panel clears posted tracking without calling dismiss. */
    mock_panel_id = 0x9999u;
    mock_jpeg_activity = FULL_JPEG_IDLE;
    z72_jpeg_pipeline.after_live();
    Z72_ASSERT_EQ(mock_panel_dismiss_calls, 1u);

    /* Menu/playback/picker hide posting. */
    mock_panel_visible = 0;
    mock_jpeg_activity = FULL_JPEG_LUT;
    g_menu_byte[0] = 1;
    z72_jpeg_pipeline.after_live();
    Z72_ASSERT_EQ(mock_last_posted_label, 0x400u);
    g_menu_byte[0] = 0;
    g_play_byte[0] = 2;
    z72_jpeg_pipeline.after_live();
    Z72_ASSERT_EQ(mock_last_posted_label, 0x400u);
    g_play_byte[0] = 0;
    mock_picker_active_val = 1;
    z72_jpeg_pipeline.after_live();
    Z72_ASSERT_EQ(mock_last_posted_label, 0x400u);
    mock_picker_active_val = 0;

    /* LUT status==2 error displays for 2000ms, then dismisses after expiry. */
    mock_jpeg_activity = FULL_JPEG_IDLE;
    mock_raw_status = 2;
    mock_tick_ms = 5000u;
    z72_jpeg_pipeline.after_live();
    Z72_ASSERT_EQ(mock_last_posted_label, 0x202u);
    mock_tick_ms = 6500u;
    z72_jpeg_pipeline.after_live();
    Z72_ASSERT_EQ(mock_panel_dismiss_calls, 1u);
    mock_tick_ms = 7500u;
    z72_jpeg_pipeline.after_live();
    Z72_ASSERT_EQ(mock_panel_dismiss_calls, 2u);
    Z72_ASSERT_NO_MMIO_FAULTS();
    Z72_ASSERT_NO_CALL_FAULTS();
}

Z72_TEST(test_photo_capture_hooks_install_dispatch_and_review)
{
    reset_pipeline_env();
    static struct z72_photo_capture_events events = {
        .notices = {
            [Z72_PHOTO_FILE_NOTICE] = { .before = cli_before_file, .after = cli_after_file },
        },
        .defer_image = cli_defer_image,
        .defer_review = cli_defer_review,
    };

    /* Without clients: ready() returns 1 and install() is a no-op. */
    Z72_ASSERT_EQ(z72_photo_capture_hooks_ready(), 1);
    z72_photo_capture_hooks_install();
    Z72_ASSERT_EQ(z72_mock_mem_read32(0xb1864e0cu), 0u);

    /* With client registered: verify ready checks native slot addresses. */
    mock_feat0.photo_events = &events;
    Z72_ASSERT_EQ(z72_photo_capture_hooks_ready(), 0);
    z72_mock_mem_write32(0xb1864e0cu, 0x103cd163u);
    z72_mock_mem_write32(0xb1888a9cu, 0x106d2f6du);
    z72_mock_mem_write32(0xb1821b34u, 0x104e6ee9u);
    Z72_ASSERT_EQ(z72_photo_capture_hooks_ready(), 1);

    z72_photo_capture_hooks_install();
    Z72_ASSERT_EQ(z72_photo_capture_hooks_active(), 1);

    void (*file_fn)(z72_u32, z72_u32) = (void (*)(z72_u32, z72_u32))(uintptr_t)z72_mock_mem_read32(0xb1864e0cu);
    void (*img_fn)(z72_u32, z72_u32) = (void (*)(z72_u32, z72_u32))(uintptr_t)z72_mock_mem_read32(0xb1888a9cu);
    void (*rev_fn)(z72_u32, z72_u32) = (void (*)(z72_u32, z72_u32))(uintptr_t)z72_mock_mem_read32(0xb1821b34u);

    /* File notice runs before, native, after. */
    file_fn(0x11u, 0x22u);
    Z72_ASSERT_EQ(mock_before_file_calls, 1u);
    Z72_ASSERT_EQ(mock_native_file_calls, 1u);
    Z72_ASSERT_EQ(mock_after_file_calls, 1u);
    Z72_ASSERT_EQ(mock_after_file_arg, 0x33u);

    /* Image notice: deferred vs passthrough, plus direct native helper. */
    mock_defer_image_rc = 1;
    img_fn(1u, 2u);
    Z72_ASSERT_EQ(mock_defer_image_calls, 1u);
    Z72_ASSERT_EQ(mock_native_image_calls, 0u);
    mock_defer_image_rc = 0;
    img_fn(3u, 4u);
    Z72_ASSERT_EQ(mock_native_image_calls, 1u);
    z72_photo_publish_image_native(5u, 6u);
    Z72_ASSERT_EQ(mock_native_image_calls, 2u);

    /* Review event: deferred vs passthrough. */
    mock_defer_review_rc = 1;
    rev_fn(6u, 1u);
    Z72_ASSERT_EQ(mock_native_review_calls, 0u);
    mock_defer_review_rc = 0;
    rev_fn(6u, 2u);
    Z72_ASSERT_EQ(mock_native_review_calls, 1u);
    Z72_ASSERT_EQ(mock_last_review_val, 2u);

    /* Review query/read/ack/replay/show helpers (raw 0xb202c017u is unmapped on host). */
    mock_review_pending_val = 1u;
    Z72_ASSERT_EQ(z72_photo_review_pending(), 1);
    Z72_ASSERT_EQ(z72_photo_review_allowed(), 1);
    z72_u32 rval = 0;
    mock_review_read_ok = 0u;
    mock_review_read_val = 3u;
    Z72_ASSERT_EQ(z72_photo_review_read(&rval), 0);
    mock_review_read_ok = 1u;
    mock_review_read_val = 7u; /* > 6 rejected */
    Z72_ASSERT_EQ(z72_photo_review_read(&rval), 0);
    mock_prop_1b15 = 1u;
    Z72_ASSERT_EQ(z72_photo_review_allowed(), 0);
    Z72_ASSERT_EQ(z72_photo_review_read(&rval), 0);

    z72_photo_review_ack();
    Z72_ASSERT_EQ(mock_review_ack_calls, 1u);
    z72_photo_review_replay();
    Z72_ASSERT_EQ(mock_last_review_ev, 6u);
    Z72_ASSERT_EQ(mock_last_review_val, 0u);
    z72_photo_review_show(3u);
    Z72_ASSERT_EQ(mock_review_shown_val, 3u);
    Z72_ASSERT_NO_MMIO_FAULTS();
    Z72_ASSERT_NO_CALL_FAULTS();
}

Z72_TEST(test_shutter_input_ready_install_and_dispatch)
{
    reset_pipeline_env();
    mock_feat0.observe_shutter = cli_observe_shutter;
    mock_feat0.consume_shutter = cli_consume_shutter;
    mock_feat1.filter_shutter = cli_filter_shutter;

    /* Bad slot or bad signature -> not ready. */
    z72_mock_mem_write32(0xb23f7df8u, 0xdeadbeefu);
    z72_mock_mem_write32(0x10228c94u, 0x41f0e92du);
    Z72_ASSERT_EQ(z72_shutter_input_ready(), 0);

    z72_mock_mem_write32(0xb23f7df8u, 0x10228c95u);
    Z72_ASSERT_EQ(z72_shutter_input_ready(), 1);
    Z72_ASSERT_EQ(z72_shutter_input_active(), 0);

    /* Bad signature rejects readiness even with native slot. */
    z72_mock_mem_write32(0x10228c94u, 0x0u);
    Z72_ASSERT_EQ(z72_shutter_input_ready(), 0);

    /* z72_shutter_notify dispatches to registered observers. */
    z72_shutter_notify(0x11u);
    z72_shutter_notify(0x22u);
    Z72_ASSERT_EQ(mock_shutter_obs_count, 2u);
    Z72_ASSERT_EQ(mock_shutter_events[0], 0x11u);
    Z72_ASSERT_EQ(mock_shutter_events[1], 0x22u);
    Z72_ASSERT_NO_MMIO_FAULTS();
    Z72_ASSERT_NO_CALL_FAULTS();
}

int main(void)
{
    Z72_RUN(test_jpeg_pipeline_notice_all_states_and_guards);
    Z72_RUN(test_photo_capture_hooks_install_dispatch_and_review);
    Z72_RUN(test_shutter_input_ready_install_and_dispatch);
    return z72_test_summary();
}
