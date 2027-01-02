/* SPDX-License-Identifier: MIT */
/* z72-test: flags=-Wno-sign-compare */
/* Host C test harness compiled by test_user_settings.py against the real
 * extensions/sdk/settings/user_settings.c (copied with CALL/asm redirected). */
#include "z72.h"
#include "z72_test.h"

typedef z72_u32 u32;

static void *harness_call(u32 address);

/* Mock headers before user_settings.c includes them. */
#define Z72_NATIVE_TASK_H
static int mock_task_template_ok = 1;
static unsigned char mock_template_buf[28];
static void (*mock_spawned_worker)(void *);
static int mock_task_spawns;
static int mock_task_start_fail;

static inline const unsigned char *z72_native_task_template(void)
{
    return mock_task_template_ok ? mock_template_buf : 0;
}

static inline int z72_native_task_start(const unsigned char *original, unsigned char *descriptor,
                                        z72_u32 *control, void (*worker)(void *), unsigned char core)
{
    (void)original; (void)descriptor; (void)core;
    if (mock_task_start_fail) {
        control[0] = (mock_task_start_fail == 2) ? 99u : 0u;
        return 0;
    }
    control[0] = (z72_u32)(++mock_task_spawns);
    mock_spawned_worker = worker;
    z72_mock_rtos_task_spawn();
    return 1;
}

#define Z72_MENU_INPUT_H
static int mock_menu_wake_calls;
void z72_menu_input_wake(void) { ++mock_menu_wake_calls; }

/* Feature registry stub (2 features with 3 profiles). */
#define Z72_FEATURE_REGISTRY_H
#define Z72_FEATURE_COUNT 2u
#define Z72_MODULE_COUNT 1u
#include "features.h"
#include "extension_settings_internal.h"
#include "inline_call.h"

/* Stub menu/inline/settings dependencies */
static int mock_refresh_calls;
void z72_photo_menu_refresh_status(const struct z72_feature_setup *s) { (void)s; ++mock_refresh_calls; }
void z72_movie_menu_refresh_status(const struct z72_feature_setup *s) { (void)s; ++mock_refresh_calls; }
void z72_setup_menu_refresh_status(const struct z72_feature_setup *s) { (void)s; ++mock_refresh_calls; }

enum z72_inline_result z72_inline_call_install(const struct z72_inline_site *s, z72_u32 fn)
{
    (void)s; (void)fn;
    return Z72_INLINE_READY;
}
enum z72_inline_result z72_inline_entry_install(const struct z72_inline_site *s, z72_u32 fn)
{
    (void)s; (void)fn;
    return Z72_INLINE_READY;
}

/* Mock extension_settings_internal.h storage backend */
static extension_settings_save_route routed_save;
static char mock_module_drive = 'A';
static int mock_slot_exists[4] = { 1, 1, 0, 0 };
static int mock_clear_fail_countdown;
static int mock_clear_calls[4];
static int mock_write_fail;
static int mock_write_calls;
static int mock_write_slot_calls[4];
static u32 mock_store[3][4][Z72_SETTINGS_RECORD_WORDS];
static u32 mock_store_count[3][4];

static struct extension_settings_file file_apply;
static struct extension_settings_file file_snap;
static struct extension_settings_file file_reg;

static int file_index(const struct extension_settings_file *f)
{
    if (f == &file_apply) return 0;
    if (f == &file_snap) return 1;
    if (f == &file_reg) return 2;
    return -1;
}

int extension_settings_record_valid(const struct extension_settings_file *settings,
                                    const z72_u32 *words, z72_u32 count, extension_record_valid valid)
{
    return valid ? valid(words, count) : count == 1 && settings->valid && settings->valid(words[0]);
}

char extension_settings_module_drive(void) { return mock_module_drive; }
int extension_settings_slot_exists(z72_u32 slot) { return slot < 4 ? mock_slot_exists[slot] : 0; }

int extension_settings_clear_slot(z72_u32 slot)
{
    if (slot < 4) ++mock_clear_calls[slot];
    if (mock_clear_fail_countdown > 0) {
        --mock_clear_fail_countdown;
        return 0;
    }
    for (int f = 0; f < 3; ++f) mock_store_count[f][slot] = 0;
    return 1;
}

z72_u32 extension_settings_read_slot(struct extension_settings_file *settings, z72_u32 *words,
                                     z72_u32 capacity, extension_record_valid valid, z72_u32 slot)
{
    (void)valid;
    int idx = file_index(settings);
    if (idx < 0 || slot >= 4) return 0;
    u32 n = mock_store_count[idx][slot];
    if (n > capacity) return 0;
    for (u32 i = 0; i < n; ++i) words[i] = mock_store[idx][slot][i];
    return n;
}

z72_u32 extension_settings_load_record(struct extension_settings_file *settings, z72_u32 *words,
                                       z72_u32 capacity, extension_record_valid valid)
{
    return extension_settings_read_slot(settings, words, capacity, valid, 0);
}

int extension_settings_write_slot(const struct extension_settings_file *settings, const z72_u32 *words,
                                  z72_u32 count, extension_record_valid valid, z72_u32 slot)
{
    (void)valid;
    ++mock_write_calls;
    if (slot < 4) ++mock_write_slot_calls[slot];
    if (mock_write_fail) return 0;
    int idx = file_index(settings);
    if (idx < 0 || slot >= 4) return 0;
    mock_store_count[idx][slot] = count;
    for (u32 i = 0; i < count; ++i) mock_store[idx][slot][i] = words[i];
    return 1;
}

void extension_settings_route_saves(extension_settings_save_route route) { routed_save = route; }

int extension_settings_save_record(const struct extension_settings_file *settings, const z72_u32 *words,
                                   z72_u32 count, extension_record_valid valid)
{
    int r = routed_save ? routed_save(settings, words, count, valid) : -1;
    return r >= 0 ? r : extension_settings_write_slot(settings, words, count, valid, 0);
}

int extension_settings_save(const struct extension_settings_file *settings, z72_u32 value)
{
    return extension_settings_save_record(settings, &value, 1, 0);
}

/* Profile callbacks */
static u32 apply_val;
static int apply_calls;
static int snap_allow = 1;
static u32 snap_val = 55u;
static int snap_restore_allow = 1;
static int snap_restore_calls;
static int reg_snap_allow = 1;
static u32 reg_snap_val = 10u;
static int reg_restore_allow = 1;
static int reg_restore_calls;

static int valid_word(u32 v) { return v <= 1000u; }
static void cb_apply(const u32 *w, u32 n) { (void)n; apply_val = w[0]; ++apply_calls; }
static int cb_snap(u32 *w, u32 n)
{
    (void)n;
    if (!snap_allow) return 0;
    w[0] = snap_val;
    return 1;
}
static int cb_snap_restore(const u32 *w, u32 n)
{
    (void)w; (void)n;
    ++snap_restore_calls;
    return snap_restore_allow;
}
static int cb_reg_snap(u32 *w, u32 n)
{
    (void)n;
    w[0] = reg_snap_val;
    return 1;
}
static int cb_reg_regular_snap(u32 *v, int entering_user)
{
    (void)entering_user;
    if (!reg_snap_allow) return 0;
    *v = reg_snap_val;
    return 1;
}
static int cb_reg_restore(const u32 *w, u32 n)
{
    (void)w; (void)n;
    ++reg_restore_calls;
    return reg_restore_allow;
}
static int cb_reg_resume(u32 v) { return v >= 10u; }

static struct extension_settings_file file_apply = Z72_EXTENSION_SETTINGS("APPLY", 0x11111111u, valid_word);
static struct extension_settings_file file_snap = Z72_EXTENSION_SETTINGS("SNAP", 0x22222222u, valid_word);
static struct extension_settings_file file_reg = Z72_EXTENSION_SETTINGS("REG", 0x33333333u, valid_word);
static const u32 def_apply[1] = { 1u };
static const u32 def_snap[1] = { 2u };
static const u32 def_reg[1] = { 10u };

static const struct extension_settings_profile feat0_profiles[] = {
    { .file = &file_apply, .defaults = def_apply, .count = 1, .apply = cb_apply },
    { .file = &file_snap, .defaults = def_snap, .count = 1, .restore = cb_snap_restore, .snapshot = cb_snap },
    { 0 },
};
static const struct extension_settings_profile feat1_profiles[] = {
    { .file = &file_reg, .defaults = def_reg, .count = 1, .restore = cb_reg_restore,
      .snapshot = cb_reg_snap, .regular_snapshot = cb_reg_regular_snap, .resume_on_boot = cb_reg_resume },
    { 0 },
};

static const struct z72_feature feat0 = { .settings_profiles = feat0_profiles };
static const struct z72_feature feat1 = { .settings_profiles = feat1_profiles };
const struct z72_feature *z72_feature_registry[Z72_FEATURE_COUNT] = { &feat0, &feat1 };

/* Include the preprocessed real user_settings.c right here in this TU! */
static int worker_stop_requested;
#include "user_settings_under_test.c"

/* ------------------------------------------------------------- RTOS / FW mocks */
static u32 mock_dial_mode; /* 0 = regular, 7/8/9 = U1/U2/U3 */
static int mock_clock_calls;
static int mock_native_save_slot_calls;
static int mock_event_create_calls;
static int mock_event_set_calls;
static int mock_event_clear_calls;
static int mock_event_wait_calls;

static u32 fw_clock(void)
{
    ++mock_clock_calls;
    return z72_mock_rtos.now_ms;
}

static void fw_sleep(u32 ms)
{
    z72_mock_rtos_sleep(ms);
}

static u32 fw_read_mode(u32 arg) { (void)arg; return mock_dial_mode; }
static u32 fw_native_save_slot(u32 slot) { (void)slot; ++mock_native_save_slot_calls; return 1u; }
static u32 fw_native_reset_other(u32 slot) { (void)slot; return 1u; }
static u32 fw_native_reset_active(u32 req) { (void)req; return 1u; }

static void fw_event_create(u32 *ev)
{
    ++mock_event_create_calls;
    *ev = (u32)z72_mock_event_create(0);
}

static void fw_event_set(u32 *ev, u32 bits)
{
    ++mock_event_set_calls;
    z72_mock_event_set((int)*ev, bits);
}

static void fw_event_clear(u32 *ev, u32 bits)
{
    ++mock_event_clear_calls;
    z72_mock_event_clear_bits((int)*ev, bits);
}

static void fw_event_wait_forever(u32 *ev, u32 bits, u32 *out)
{
    ++mock_event_wait_calls;
    z72_u32 fired = 0;
    if (z72_mock_event_wait((int)*ev, bits, 1, 0, &fired) == Z72_MOCK_RTOS_E_OK) {
        if (out) *out = fired;
        return;
    }
    /* Would block at 0 Hz waiting for signal: stop test stepping cleanly. */
    worker_stop_requested = 1;
}

static int fw_event_wait_timeout(u32 *ev, u32 bits, u32 *out, u32 timeout_ms)
{
    ++mock_event_wait_calls;
    z72_u32 fired = 0;
    int forever = (timeout_ms == 0xffffffffu);
    if (z72_mock_event_wait((int)*ev, bits, forever, timeout_ms, &fired) == Z72_MOCK_RTOS_E_OK) {
        if (out) *out = fired;
        return 1;
    }
    if (forever) worker_stop_requested = 1;
    return 0;
}

static void *harness_call(u32 address)
{
    switch (address) {
    case 0x1062e59du: return (void *)fw_clock;
    case 0x103dc539u: return (void *)fw_sleep;
    case 0x1063c7d5u: return (void *)fw_read_mode;
    case 0x103e3e1du: return (void *)fw_native_save_slot;
    case 0x103e3e38u: return (void *)fw_native_reset_other;
    case 0x1042f1edu: return (void *)fw_native_reset_active;
    case 0x10361083u: return (void *)fw_event_create;
    case 0x103610cdu: return (void *)fw_event_set;
    case 0x103610d3u: return (void *)fw_event_clear;
    case 0x103610dbu: return (void *)fw_event_wait_forever;
    case 0x10361117u: return (void *)fw_event_wait_timeout;
    default:
        fprintf(stderr, "Unstubbed user_settings call 0x%08x\n", address);
        abort();
    }
}

static void reset_all(void)
{
    z72_mock_rtos_reset();
    z72_mock_rtos.now_ms = 1000u;
    memset(profiles, 0, sizeof(profiles));
    profile_count = 0;
    current_slot = 0;
    busy = 0;
    pending_hooks = 0;
    requested_resets = 0;
    restore_after = 0;
    restore_waiting = 0;
    save_pages_ready = 0;
    routed_save = 0;

    mock_dial_mode = 0;
    mock_module_drive = 'A';
    mock_slot_exists[0] = 1; mock_slot_exists[1] = 1; mock_slot_exists[2] = 0; mock_slot_exists[3] = 0;
    mock_clear_fail_countdown = 0;
    memset(mock_clear_calls, 0, sizeof(mock_clear_calls));
    mock_write_fail = 0;
    mock_write_calls = 0;
    memset(mock_write_slot_calls, 0, sizeof(mock_write_slot_calls));
    memset(mock_store, 0, sizeof(mock_store));
    memset(mock_store_count, 0, sizeof(mock_store_count));

    apply_val = 0; apply_calls = 0;
    snap_allow = 1; snap_val = 55u;
    snap_restore_allow = 1; snap_restore_calls = 0;
    reg_snap_allow = 1; reg_snap_val = 10u;
    reg_restore_allow = 1; reg_restore_calls = 0;

    mock_clock_calls = 0;
    mock_native_save_slot_calls = 0;
    mock_menu_wake_calls = 0;
    mock_refresh_calls = 0;
    mock_event_create_calls = 0;
    mock_event_set_calls = 0;
    mock_event_clear_calls = 0;
    mock_event_wait_calls = 0;
    mock_task_template_ok = 1;
    mock_task_start_fail = 0;
    mock_spawned_worker = 0;
    mock_task_spawns = 0;
    worker_stop_requested = 0;
    harness_reset_extra();

    Z72_ASSERT_EQ(z72_user_settings_load(), 1);
    /* Complete initial restore so all profiles start settled. */
    z72_user_settings_update();
    mock_write_calls = 0;
    memset(mock_write_slot_calls, 0, sizeof(mock_write_slot_calls));
    mock_clock_calls = 0;
    z72_mock_rtos.sleep_calls = 0;
    z72_mock_rtos.sleep_total_ms = 0;
}

static u32 release_busy_at_ms;
static void release_busy_on_sleep(u32 ms, u32 total_ms, void *ctx)
{
    (void)ms; (void)total_ms; (void)ctx;
    if (z72_mock_rtos.now_ms >= release_busy_at_ms) {
        __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
    }
}

/* -------------------------------------------------------------------- tests */
Z72_TEST(test_save_profile_waits_for_busy_instead_of_dropping)
{
    reset_all();
    /* Simulate another task holding busy for 20 ms during card I/O. */
    __atomic_store_n(&busy, 1, __ATOMIC_RELEASE);
    release_busy_at_ms = z72_mock_rtos.now_ms + 20u;
    z72_mock_rtos.on_sleep = release_busy_on_sleep;

    int ok = extension_settings_save(&file_apply, 77u);
    z72_mock_rtos.on_sleep = 0;

    Z72_ASSERT_EQ(ok, 1);
    Z72_ASSERT_EQ(apply_val, 77u);
    Z72_ASSERT_EQ(mock_store[0][0][0], 77u);
    Z72_ASSERT_GT(z72_mock_rtos.sleep_calls, 0u);
    Z72_ASSERT_LE(z72_mock_rtos.sleep_total_ms, 500u);
}

Z72_TEST(test_save_slot_waits_for_busy_instead_of_dropping)
{
    reset_all();
    __atomic_store_n(&busy, 1, __ATOMIC_RELEASE);
    release_busy_at_ms = z72_mock_rtos.now_ms + 16u;
    z72_mock_rtos.on_sleep = release_busy_on_sleep;

    u32 res = save_slot(1);
    z72_mock_rtos.on_sleep = 0;

    Z72_ASSERT_EQ(res, 1u);
    Z72_ASSERT_EQ(mock_native_save_slot_calls, 1);
    Z72_ASSERT_EQ(mock_store[0][1][0], 1u);
    Z72_ASSERT_GT(z72_mock_rtos.sleep_calls, 0u);
}

Z72_TEST(test_update_stays_nonblocking_when_busy)
{
    reset_all();
    __atomic_store_n(&busy, 1, __ATOMIC_RELEASE);
    z72_user_settings_update();
    Z72_ASSERT_EQ(z72_mock_rtos.sleep_calls, 0u);
    __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
}

Z72_TEST(test_snapshot_zero_clean_skip_in_save_slot)
{
    reset_all();
    /* Pre-populate U1 record for file_snap with previous value 88. */
    mock_store_count[1][1] = 1;
    mock_store[1][1][0] = 88u;
    profiles[1].saved[1].count = 1;
    profiles[1].saved[1].words[0] = 88u;

    /* snapshot() returns 0 => must leave previous record intact and NOT fail save_slot! */
    snap_allow = 0;
    u32 res = save_slot(1);

    Z72_ASSERT_EQ(res, 1u);
    Z72_ASSERT_EQ(mock_store[1][1][0], 88u);
    Z72_ASSERT_EQ(profiles[1].saved[1].words[0], 88u);
    Z72_ASSERT_EQ(mock_store[0][1][0], 1u);
}

Z72_TEST(test_requested_resets_retried_after_transient_io_failure)
{
    reset_all();
    mock_store_count[0][1] = 1;
    mock_store[0][1][0] = 99u;
    mock_clear_fail_countdown = 1; /* First clear fails transiently; second succeeds. */

    Z72_ASSERT_EQ(reset_active(0x0fu), 1u);

    /* First attempt fails transiently: bit MUST remain queued in requested_resets! */
    z72_user_settings_update();
    Z72_ASSERT_EQ(mock_clear_calls[1], 1);
    Z72_ASSERT_NE(__atomic_load_n(&requested_resets, __ATOMIC_ACQUIRE) & (1u << 1), 0u);

    /* Immediate next 60 Hz frame should NOT hammer card I/O during retry backoff. */
    z72_mock_rtos_advance_ms(16u);
    z72_user_settings_update();
    Z72_ASSERT_EQ(mock_clear_calls[1], 1);

    /* After backoff expires (1000 ms), retry clears slot 1 cleanly! */
    z72_mock_rtos_advance_ms(1000u);
    z72_user_settings_update();
    Z72_ASSERT_EQ(mock_clear_calls[1], 2);
    Z72_ASSERT_EQ(__atomic_load_n(&requested_resets, __ATOMIC_ACQUIRE), 0u);
    Z72_ASSERT_EQ(mock_store_count[0][1], 0u);
}

Z72_TEST(test_reset_active_wakes_menu_for_immediate_flush)
{
    reset_all();
    Z72_ASSERT_EQ(reset_active(0x0fu), 1u);
    Z72_ASSERT_GT(mock_menu_wake_calls, 0);
}

Z72_TEST(test_reset_other_flushes_immediately)
{
    reset_all();
    mock_store_count[0][2] = 1;
    mock_store[0][2][0] = 44u;

    /* Inactive slot reset on menu task clears slot immediately without waiting for next input. */
    Z72_ASSERT_EQ(reset_other(2), 1u);
    Z72_ASSERT_EQ(mock_clear_calls[2], 1);
    Z72_ASSERT_EQ(__atomic_load_n(&requested_resets, __ATOMIC_ACQUIRE), 0u);
    Z72_ASSERT_EQ(mock_store_count[0][2], 0u);
}

Z72_TEST(test_restore_pending_o1_skip_when_no_pending)
{
    reset_all();
    /* Force a profile into pending + restore_waiting=1, then clear via save_profile(). */
    snap_restore_allow = 0;
    mock_dial_mode = 7u; /* U1 */
    z72_user_settings_update();
    Z72_ASSERT_EQ(restore_waiting, 1);

    /* User explicitly saves file_snap, clearing the only pending profile. */
    Z72_ASSERT_EQ(extension_settings_save(&file_snap, 66u), 1);

    /* Now zero profiles are pending! On subsequent frames, restore_pending() must
     * immediately clear restore_waiting in O(1) without calling clock or scanning. */
    mock_clock_calls = 0;
    snap_restore_calls = 0;
    reg_restore_calls = 0;
    for (int f = 0; f < 60; ++f) {
        z72_user_settings_update();
    }
    Z72_ASSERT_EQ(restore_waiting, 0);
    Z72_ASSERT_EQ(mock_clock_calls, 0);
    Z72_ASSERT_EQ(snap_restore_calls, 0);
    Z72_ASSERT_EQ(reg_restore_calls, 0);
}

static void step_worker_until_idle(void)
{
    Z72_ASSERT(mock_spawned_worker != 0);
    worker_stop_requested = 0;
    mock_spawned_worker(0);
}

Z72_TEST(test_snapshot_regular_offloaded_and_entering_user_sync)
{
    reset_all();
    /* Advance past SAMPLE_MS (50ms) and change regular-mode value 10 -> 20. */
    z72_mock_rtos_advance_ms(60u);
    reg_snap_val = 20u;
    int writes_before = mock_write_calls;

    z72_user_settings_update();

    /* dispatch_live MUST NOT have blocked performing synchronous slot-0 card writes! */
    Z72_ASSERT_EQ(mock_write_calls, writes_before);
    Z72_ASSERT(mock_spawned_worker != 0);
    Z72_ASSERT_GT(mock_event_set_calls, 0);

    /* Now run the event-driven worker until it blocks again at 0 Hz. */
    z72_mock_rtos.sleep_calls = 0;
    step_worker_until_idle();
    Z72_ASSERT_EQ(mock_write_slot_calls[0], 1);
    Z72_ASSERT_EQ(mock_store[2][0][0], 20u);
    Z72_ASSERT_ZERO_IDLE_POLLING();

    /* Queue another regular change 20 -> 30, then enter U1 BEFORE worker runs,
     * with regular_snapshot(..., entering_user=1) returning 0: snapshot_regular(1)
     * MUST synchronously flush the pending pre-U value 30! */
    z72_mock_rtos_advance_ms(60u);
    reg_snap_val = 30u;
    z72_user_settings_update();
    Z72_ASSERT_EQ(mock_write_slot_calls[0], 1); /* Still deferred off live view. */

    reg_snap_allow = 0; /* Entering U1: native c2 already switched, callback returns 0. */
    mock_dial_mode = 7u; /* Switch dial to U1! */
    z72_user_settings_update();
    Z72_ASSERT_EQ(mock_write_slot_calls[0], 2); /* Synchronously flushed pre-U regular state! */
    Z72_ASSERT_EQ(mock_store[2][0][0], 30u);

    /* Stepping worker afterward must NOT perform a duplicate write. */
    step_worker_until_idle();
    Z72_ASSERT_EQ(mock_write_slot_calls[0], 2);
}

Z72_TEST(test_finish_resets_waits_for_busy_and_lock_timeout_bounded)
{
    reset_all();
    mock_store_count[0][3] = 1;
    mock_store[0][3][0] = 71u;
    __atomic_fetch_or(&requested_resets, 1u << 3, __ATOMIC_RELEASE);

    /* Hold busy for 12ms; z72_user_settings_finish_resets() must wait instead of dropping! */
    __atomic_store_n(&busy, 1, __ATOMIC_RELEASE);
    release_busy_at_ms = z72_mock_rtos.now_ms + 12u;
    z72_mock_rtos.on_sleep = release_busy_on_sleep;
    z72_user_settings_finish_resets();
    z72_mock_rtos.on_sleep = 0;

    Z72_ASSERT_EQ(mock_clear_calls[3], 1);
    Z72_ASSERT_EQ(__atomic_load_n(&requested_resets, __ATOMIC_ACQUIRE), 0u);

    /* If busy stays permanently held, save_profile() must bound wait at LOCK_WAIT_MS (500ms). */
    __atomic_store_n(&busy, 1, __ATOMIC_RELEASE);
    z72_mock_rtos.sleep_total_ms = 0;
    Z72_ASSERT_EQ(extension_settings_save(&file_apply, 99u), 0);
    Z72_ASSERT_EQ(z72_mock_rtos.sleep_total_ms, 500u);
    __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
}

Z72_TEST(test_flush_worker_failure_retries_and_fallback_when_no_template)
{
    reset_all();
    /* Worker write fails once -> sets 1000ms retry backoff, does not spin. */
    z72_mock_rtos_advance_ms(60u);
    reg_snap_val = 40u;
    mock_write_fail = 1;
    z72_user_settings_update();
    Z72_ASSERT_EQ(mock_write_slot_calls[0], 0);
    step_worker_until_idle();
    Z72_ASSERT_EQ(mock_write_slot_calls[0], 1); /* Attempted and failed. */
    Z72_ASSERT_ZERO_IDLE_POLLING();

    /* Within 1000ms backoff, no retry is queued. */
    mock_write_fail = 0;
    z72_mock_rtos_advance_ms(500u);
    z72_user_settings_update();
    step_worker_until_idle();
    Z72_ASSERT_EQ(mock_write_slot_calls[0], 1);

    /* After 1000ms backoff expires, retry writes 40 cleanly! */
    z72_mock_rtos_advance_ms(600u);
    z72_user_settings_update();
    step_worker_until_idle();
    Z72_ASSERT_EQ(mock_write_slot_calls[0], 2);
    Z72_ASSERT_EQ(mock_store[2][0][0], 40u);

    /* Fallback when task template unavailable: saves synchronously without losing update. */
    reset_all();
    mock_task_template_ok = 0;
    z72_mock_rtos_advance_ms(60u);
    reg_snap_val = 50u;
    z72_user_settings_update();
    Z72_ASSERT_EQ(mock_write_slot_calls[0], 1);
    Z72_ASSERT_EQ(mock_store[2][0][0], 50u);
}

Z72_TEST(test_flush_worker_start_fail_sync_retry_and_slot_save_clears_pending)
{
    /* Worker task start fails with control[0]>0 -> caches -1 and falls back to sync write + retry backoff (194-196, 235-237). */
    reset_all();
    mock_task_template_ok = 1;
    mock_task_start_fail = 2;
    mock_write_fail = 1;
    z72_mock_rtos_advance_ms(60u);
    reg_snap_val = 60u;
    z72_user_settings_update();
    Z72_ASSERT_EQ(flush_worker_state, -1);
    Z72_ASSERT_EQ(mock_write_slot_calls[0], 1);

    /* Next update before backoff expires stays idle; after backoff retries sync write cleanly. */
    mock_write_fail = 0;
    z72_mock_rtos_advance_ms(1100u);
    z72_user_settings_update();
    Z72_ASSERT_EQ(mock_write_slot_calls[0], 2);
    Z72_ASSERT_EQ(mock_store[2][0][0], 60u);

    /* Verify restore_waiting checks clock (258) and save_slot_profile clears pending (336). */
    reset_all();
    snap_restore_allow = 0;
    mock_store_count[1][1] = 1;
    mock_store[1][1][0] = 77u;
    mock_dial_mode = 7u; /* U1 */
    z72_user_settings_update();
    Z72_ASSERT_EQ(restore_waiting, 1);
    mock_clock_calls = 0;
    z72_user_settings_update();
    Z72_ASSERT_GT(mock_clock_calls, 0);
    Z72_ASSERT_EQ(save_slot(1u), 1u);
    Z72_ASSERT_EQ(pending_count, 0u);
}

int main(void)
{
    Z72_RUN(test_save_profile_waits_for_busy_instead_of_dropping);
    Z72_RUN(test_save_slot_waits_for_busy_instead_of_dropping);
    Z72_RUN(test_update_stays_nonblocking_when_busy);
    Z72_RUN(test_snapshot_zero_clean_skip_in_save_slot);
    Z72_RUN(test_requested_resets_retried_after_transient_io_failure);
    Z72_RUN(test_reset_active_wakes_menu_for_immediate_flush);
    Z72_RUN(test_reset_other_flushes_immediately);
    Z72_RUN(test_restore_pending_o1_skip_when_no_pending);
    Z72_RUN(test_snapshot_regular_offloaded_and_entering_user_sync);
    Z72_RUN(test_finish_resets_waits_for_busy_and_lock_timeout_bounded);
    Z72_RUN(test_flush_worker_failure_retries_and_fallback_when_no_template);
    Z72_RUN(test_flush_worker_start_fail_sync_retry_and_slot_save_clears_pending);
    return z72_test_summary();
}
