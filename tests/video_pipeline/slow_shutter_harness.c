/* SPDX-License-Identifier: MIT */
/* Host C test harness executing real extensions/plugins/movie_slow_shutter/movie_slow_shutter.c + sdk/movie/movie_capture.c. */
#include "z72.h"
#include "z72_test.h"

typedef z72_u32 u32;
typedef unsigned char u8;

static void *harness_call(u32 address);
static void *harness_mem(u32 address);
static volatile int worker_stop;

/* ---- Pre-include mocks ---- */
#define Z72_INLINE_CALL_H
enum z72_inline_result { Z72_INLINE_BUSY = 0, Z72_INLINE_READY = 1, Z72_INLINE_MISMATCH = 2 };
struct z72_inline_site { z72_u32 site, original, continuation, island; };
static enum z72_inline_result z72_inline_call_install(const struct z72_inline_site *s, z72_u32 t)
{ (void)s; (void)t; return Z72_INLINE_READY; }

#define Z72_CODE_COPY_H
#include "diagnostics.h"
#include "features.h"

/* Mock settings.c helpers */
static int mock_save_settings_ok = 1;
int z72_slow_shutter_save_settings(z72_u32 value) { (void)value; return mock_save_settings_ok; }
void z72_slow_shutter_collect_settings(struct z72_diagnostic_log *log) { (void)log; }
int z72_movie_capture_owned(void) { return 0; }
int z72_property_reader_ready(void) { return 1; }
int z72_slow_shutter_owns_capture(void);
__attribute__((visibility("hidden"))) const struct z72_feature z72_slow_shutter = { .owns_movie_capture = z72_slow_shutter_owns_capture };
__attribute__((visibility("hidden"))) const struct z72_feature *z72_feature_registry[Z72_FEATURE_COUNT] = { &z72_slow_shutter };

/* Frame producer slot mock for real movie_capture.c */
static u32 mock_encoder_slot = 0x10485e77u; /* ENCODER_NATIVE */
static u32 mock_graph_slot = 0x10269f0du;   /* GRAPH_NATIVE */
static u32 mock_vfr_codec_slot = 0x1075bb95u; /* VFR_CODEC_NATIVE */
#define Z72_FRAME_PRODUCERS_H
volatile z72_u32 *z72_frame_target_slot(z72_u32 slot, z72_u32 expected)
{
    (void)expected;
    if (slot == 0xb1f58dfcu) return &mock_encoder_slot;
    if (slot == 0xb2bd0fa4u) return &mock_graph_slot;
    if (slot == 0xb1d41b2cu) return &mock_vfr_codec_slot;
    return 0;
}

/* Include preprocessed real movie_slow_shutter.c */
#include "slow_shutter_under_test.c"

/* ---- Simulated hardware & RTOS ---- */
static u8 mock_power_b0, mock_power_b1, mock_power_b2;
static u32 mock_shooting_mode = 1u; /* 1 = Movie, 0 = Photo */
static u8 mock_movie_phase = 0, mock_encoder_phase = 0;
static u32 mock_dial_active = 1u;
static u32 mock_pending_stop = 0;
static u8 mock_capture_type = 0x1du; /* HD preview */
static u8 mock_sensor_state[256];
static u32 mock_sensor_events_id = 1u;
static u8 mock_sensor_bytes[256];
static u8 mock_sensor_req[128];
static u32 mock_tv_value = TV_25;
static u32 mock_range_values[RANGE_CAPACITY];
static u32 mock_range_count = 0;
static u32 mock_range_flags = 0;
static int mock_write_range_ok = 1;
static int mock_sensor_post_count = 0;
static u32 mock_tick_ms = 1000u;
static u32 mock_sleep_calls = 0;
static u32 mock_wait_forever_calls = 0;
static u32 mock_wait_timed_calls = 0;
static u32 mock_task_template[7] = { 1, 20, 4096, 0, 0, 0, 0 };

/* Ready check constants for slow_shutter_ready() */
static u32 mock_ready_shooting = SHOOTING_MODE;
static unsigned short mock_ready_timing = 0xe92du;
static unsigned short mock_ready_ev = 0x3020u;
static u32 mock_ready_read = 0x4615b538u;
static unsigned short mock_ready_write = 0xb508u;
static unsigned short mock_ready_set = 0xb510u;

static void *harness_mem(u32 address)
{
    if (address == 0xb2098509u) return &mock_power_b0;
    if (address == 0xb2098521u) return &mock_power_b1;
    if (address == 0xb20984e8u) return &mock_power_b2;
    if (address == SHOOTING_MODE) return &mock_shooting_mode;
    if (address == RAW_MOVIE_PHASE) return &mock_movie_phase;
    if (address == RAW_ENCODER_PHASE) return &mock_encoder_phase;
    if (address == DIAL_ACTIVE) return &mock_dial_active;
    if (address == PENDING_STOP) return &mock_pending_stop;
    if (address == CAPTURE_TYPE) return &mock_capture_type;
    if (address == ENCODER_SLOT) return &mock_encoder_slot;
    if (address == GRAPH_SLOT) return &mock_graph_slot;
    if (address == VFR_CODEC_SLOT) return &mock_vfr_codec_slot;
    if (address == SENSOR_EVENTS + 0x20u) return &mock_sensor_events_id;
    if (address >= SENSOR_STATE && address < SENSOR_STATE + sizeof(mock_sensor_state))
        return mock_sensor_state + (address - SENSOR_STATE);
    if (address >= SENSOR && address < SENSOR + sizeof(mock_sensor_bytes))
        return mock_sensor_bytes + (address - SENSOR);
    if (address >= SENSOR_REQUEST && address < SENSOR_REQUEST + sizeof(mock_sensor_req))
        return mock_sensor_req + (address - SENSOR_REQUEST);
    if (address == 0x11901f2cu) return &mock_ready_shooting;
    if (address == (NATIVE_TIMING & ~1u)) return &mock_ready_timing;
    if (address == 0x103606e4u) return &mock_ready_ev;
    if (address == 0x101011f4u) return &mock_ready_read;
    if (address == 0x1010142eu) return &mock_ready_write;
    if (address == 0x106342deu) return &mock_ready_set;
    static u32 dummy[64];
    return &dummy[(address >> 2) & 63u];
}

static u32 fn_tick(void) { return mock_tick_ms; }
static void fn_sleep(u32 ms)
{
    ++mock_sleep_calls;
    mock_tick_ms += ms;
    if (mock_sleep_calls >= 10u) worker_stop = 1;
}
static void fn_event_create(u32 *ev) { *ev = (u32)z72_mock_event_create(0); }
static void fn_event_set(u32 *ev, u32 bits) { z72_mock_event_set((int)*ev, bits); }
static void fn_event_clear(u32 *ev, u32 bits) { z72_mock_event_clear_bits((int)*ev, bits); }
static void fn_event_wait_forever(u32 *ev, u32 bits, u32 *out)
{
    ++mock_wait_forever_calls;
    u32 got = 0;
    int rc = z72_mock_event_wait((int)*ev, bits, 1, 0, &got);
    if (out) *out = got;
    if (rc != Z72_MOCK_RTOS_E_OK) worker_stop = 1;
}
static int fn_event_wait_timed(u32 *ev, u32 bits, u32 *out, u32 timeout_ms)
{
    ++mock_wait_timed_calls;
    int id = (int)*ev;
    if (id > 0 && id <= Z72_MOCK_RTOS_MAX_EVENTS && z72_mock_rtos.events[id - 1].active) {
        u32 cur = z72_mock_rtos.events[id - 1].bits;
        if (cur & bits) {
            if (out) *out = cur;
            return 1;
        }
    }
    mock_tick_ms += timeout_ms;
    if (out) *out = 0;
    if (mock_wait_timed_calls >= 10u) worker_stop = 1;
    return 0;
}
static u32 fn_property(u32 id) { return id == MOVIE_MODE ? 1u : 0u; }
static u32 fn_manual_mode_ok(void) { return 1u; }
static u32 fn_setting(u32 id)
{
    if (id == MOVIE_AREA) return 4u;
    if (id == MOVIE_SIZE) return 1u; /* HD */
    if (id == MOVIE_RATE) return 5u; /* 25p */
    if (id == MOVIE_SLOW_MOTION) return 0u;
    return 0u;
}
static int fn_get_tv(u32 prop, u32 *out) { (void)prop; *out = mock_tv_value; return 1; }
static u32 fn_set_tv(u32 prop, u32 val) { (void)prop; mock_tv_value = val; return 0; }
static int fn_read_range(u32 prop, struct shutter_range *r, u32 bytes)
{
    (void)bytes;
    r->property = prop;
    r->flags = mock_range_flags;
    r->count = mock_range_count;
    for (u32 i = 0; i < mock_range_count; ++i) r->values[i] = mock_range_values[i];
    return 1;
}
static u32 fn_write_range(const struct shutter_range *r)
{
    if (!mock_write_range_ok) return 0;
    mock_range_flags = r->flags;
    mock_range_count = r->count;
    for (u32 i = 0; i < r->count; ++i) mock_range_values[i] = r->values[i];
    return 1;
}
static u32 fn_post_sensor(u32 ev, u32 mask)
{
    (void)ev; (void)mask;
    ++mock_sensor_post_count;
    return 0;
}
static const u32 *fn_task_template(u32 id) { (void)id; return mock_task_template; }
static int fn_task_create(void *ctrl, void (*entry)(void *), void *desc)
{ (void)entry; (void)desc; ((u32 *)ctrl)[0] = 1u; return 0; }
static int fn_task_start(void *ctrl) { (void)ctrl; return 0; }

static void *harness_call(u32 address)
{
    switch (address) {
    case 0x1062e59du: return (void *)fn_tick;
    case 0x103dc539u: return (void *)fn_sleep;
    case 0x10361083u: return (void *)fn_event_create;
    case 0x103610cdu: return (void *)fn_event_set;
    case 0x103610d3u: return (void *)fn_event_clear;
    case 0x103610dbu: return (void *)fn_event_wait_forever;
    case 0x10361117u: return (void *)fn_event_wait_timed;
    case 0x10634177u: return (void *)fn_property;
    case 0x10779877u: return (void *)fn_manual_mode_ok;
    case 0x1063c7d5u: return (void *)fn_setting;
    case 0x101017d9u: return (void *)fn_get_tv;
    case 0x106342dfu: return (void *)fn_set_tv;
    case 0x101011f5u: return (void *)fn_read_range;
    case 0x1010142fu: return (void *)fn_write_range;
    case 0x103606e5u: return (void *)fn_post_sensor;
    case 0x103d3dffu: return (void *)fn_task_template;
    case 0x103dc46bu: return (void *)fn_task_create;
    case 0x103606dfu: return (void *)fn_task_start;
    default:
        fprintf(stderr, "Unexpected slow_shutter call 0x%08x\n", address);
        fflush(stderr);
        abort();
    }
}

static void reset_slow(void)
{
    z72_mock_rtos_reset();
    z72_movie_mode_release(Z72_MOVIE_RAW);
    z72_movie_mode_release(Z72_MOVIE_SLOW);
    z72_movie_mode_release(Z72_MOVIE_OPEN_GATE);
    z72_movie_mode_release(Z72_MOVIE_NLOG);

    mock_power_b0 = mock_power_b1 = mock_power_b2 = 0;
    mock_shooting_mode = 1u;
    mock_movie_phase = mock_encoder_phase = 0;
    mock_dial_active = 1u;
    mock_pending_stop = 0;
    mock_capture_type = 0x1du;
    memset(mock_sensor_state, 0, sizeof(mock_sensor_state));
    memset(mock_sensor_bytes, 0, sizeof(mock_sensor_bytes));
    memset(mock_sensor_req, 0, sizeof(mock_sensor_req));
    mock_sensor_bytes[0] = 9u; /* HD mode 9 */
    mock_sensor_bytes[0x5a] = 5u;
    mock_sensor_req[0x24] = 5u;
    mock_encoder_slot = ENCODER_NATIVE;
    mock_tv_value = TV_25;
    mock_range_flags = 0;
    mock_range_count = 3u;
    mock_range_values[0] = TV_25;
    mock_range_values[1] = TV_30;
    mock_range_values[2] = 128u;
    mock_write_range_ok = 1;
    mock_sensor_post_count = 0;
    mock_tick_ms = 1000u;
    mock_sleep_calls = 0;
    mock_wait_forever_calls = 0;
    mock_wait_timed_calls = 0;
    worker_stop = 0;

    enabled = 0;
    capture = CAPTURE_IDLE;
    capture_fault = 0;
    stock_count = 0;
    added_speeds = 0;
    range_rate = 0;
    preview_rate = 0;
    worker_running = 0;
    timing_installed = 0;
    slow_wake.event = 0;
    slow_mode_claimed = 0;
    mock_graph_slot = GRAPH_NATIVE;
    mock_vfr_codec_slot = VFR_CODEC_NATIVE;
    graph_installed = 0;
    vfr_codec_installed = 0;
    output.codec_slot = 0;
    memset(task_control, 0, sizeof(task_control));
}

/* ==== TEST 1 (Item 6B): Z72_MOVIE_SLOW must NOT release until sync_range restores preview, range & encoder ==== */
Z72_TEST(test_06b_slow_shutter_deferred_mode_release)
{
    reset_slow();
    Z72_ASSERT_EQ(z72_slow_shutter_set(1, 1), 1);
    Z72_ASSERT_EQ(z72_movie_mode_claimed(Z72_MOVIE_SLOW), 1);

    /* Run sync_range() in Movie mode -> installs extra slow speeds + ENCODER_SLOT hook */
    sync_range();
    Z72_ASSERT_EQ(mock_encoder_slot, (u32)(uintptr_t)encoder_task);
    Z72_ASSERT_EQ(mock_range_count, 3u + EXTRA_SPEEDS);
    Z72_ASSERT_NE(range_rate, (const struct movie_rate *)0);

    /* Simulate active slow preview timing */
    preview_rate = range_rate;

    /* Disable slow shutter from menu task! */
    Z72_ASSERT_EQ(z72_slow_shutter_set(0, 1), 1);
    Z72_ASSERT_EQ(z72_slow_shutter_enabled(), 0u);

    /* CRITICAL (Item 6B): Before worker runs sync_range(), ENCODER_SLOT is STILL hooked!
     * Z72_MOVIE_SLOW MUST remain claimed so Open Gate cannot race on ENCODER_SLOT (0xb1f58dfc)! */
    Z72_ASSERT_EQ(mock_encoder_slot, (u32)(uintptr_t)encoder_task);
    Z72_ASSERT_EQ(z72_movie_mode_claimed(Z72_MOVIE_SLOW), 1);
    Z72_ASSERT_EQ(z72_movie_mode_available(Z72_MOVIE_OPEN_GATE), 0);

    /* First sync_range(): restore_preview posts timing request and returns 0 (still pending) -> MUST stay claimed! */
    sync_range();
    Z72_ASSERT_EQ(z72_movie_mode_claimed(Z72_MOVIE_SLOW), 1);

    /* Native timing completes -> clears preview_rate; next sync_range() restores range + uninstalls encoder + releases! */
    preview_rate = 0;
    sync_range();
    Z72_ASSERT_EQ(mock_encoder_slot, ENCODER_NATIVE);
    Z72_ASSERT_EQ(mock_range_count, 3u);
    Z72_ASSERT_EQ(z72_movie_mode_claimed(Z72_MOVIE_SLOW), 0);
    Z72_ASSERT_EQ(z72_movie_mode_available(Z72_MOVIE_OPEN_GATE), 1);
}

/* ==== TEST 2 (Item 9): Slow shutter worker 0 Hz when disabled AND in Photo mode ==== */
Z72_TEST(test_09_slow_shutter_worker_0hz_disabled_and_photo)
{
    reset_slow();
    Z72_ASSERT_EQ(z72_slow_shutter_set(1, 1), 1);
    sync_range();

    /* 1) Switch to Photo mode (SHOOTING_MODE = 0) while still enabled:
     * worker must restore range/encoder and enter 0 Hz Z72_WAKE_FOREVER wait! */
    mock_shooting_mode = 0u;
    worker_stop = 0;
    mock_sleep_calls = 0;
    mock_wait_forever_calls = 0;
    mock_wait_timed_calls = 0;
    worker(0);
    Z72_ASSERT_EQ(mock_encoder_slot, ENCODER_NATIVE);
    Z72_ASSERT_EQ(mock_sleep_calls, 0u);
    Z72_ASSERT_GT(mock_wait_forever_calls, 0u);

    /* 2) Disable slow shutter in Photo mode: must unwind & enter 0 Hz Z72_WAKE_FOREVER wait! */
    Z72_ASSERT_EQ(z72_slow_shutter_set(0, 1), 1);
    worker_stop = 0;
    mock_sleep_calls = 0;
    mock_wait_forever_calls = 0;
    mock_wait_timed_calls = 0;
    worker(0);
    Z72_ASSERT_EQ(z72_movie_mode_claimed(Z72_MOVIE_SLOW), 0);
    Z72_ASSERT_EQ(mock_sleep_calls, 0u);
    Z72_ASSERT_GT(mock_wait_forever_calls, 0u);
}

Z72_TEST(test_slow_shutter_set_rollback_and_live_wake)
{
    reset_slow();
    /* Enabling with capture_fault set must fail and release Z72_MOVIE_SLOW claim */
    capture_fault = 1u;
    Z72_ASSERT_EQ(z72_slow_shutter_set(1, 0), 0);
    Z72_ASSERT_EQ(slow_mode_claimed, 0u);
    Z72_ASSERT_EQ(z72_movie_mode_claimed(Z72_MOVIE_SLOW), 0);

    capture_fault = 0u;
    Z72_ASSERT_EQ(z72_slow_shutter_set(1, 1), 1);
    /* update_live while enabled in movie mode without range_rate signals slow_wake */
    range_rate = 0u;
    mock_shooting_mode = 1u;
    z72_slow_shutter_update_live();
    /* worker() while active in movie mode takes timed 40ms wait */
    worker_stop = 0;
    mock_wait_timed_calls = 0;
    worker(0);
    Z72_ASSERT_GT(mock_wait_timed_calls, 0u);

    /* update_live while disabled but still claimed signals slow_wake */
    enabled = 0u;
    slow_mode_claimed = 1u;
    z72_slow_shutter_update_live();
    enabled = 0u;
    slow_mode_claimed = 0u;
}

int main(void)
{
    Z72_RUN(test_06b_slow_shutter_deferred_mode_release);
    Z72_RUN(test_09_slow_shutter_worker_0hz_disabled_and_photo);
    Z72_RUN(test_slow_shutter_set_rollback_and_live_wake);
    return z72_test_summary();
}
