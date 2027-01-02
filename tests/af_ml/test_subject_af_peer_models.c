/* SPDX-License-Identifier: MIT */
/* z72-test: wrap-src=extensions/sdk/core/subject_af_peer.c as=subject_af_peer_w.c strip-asm=1 guard-macros=CALL */
/* z72-test: wrap-src=extensions/plugins/people_af/parallel.h as=people_parallel_w.c strip-asm=1 guard-macros=PEOPLE_RTOS */
/* z72-test: include=extensions/sdk/core */
/* z72-test: include=extensions/sdk/abi */
/* z72-test: include=extensions/plugins/people_af */
/* z72-test: include=extensions/plugins/bird_af */
/* z72-test: flags=-DZ72_BIRD_S4 -Wno-sign-compare -Wno-missing-field-initializers -Wno-strict-aliasing */
/* Engineering host C tests covering subject_af_peer.c, subject_af_peer_timing.h,
 * subject_af_occlusion.h, subject_af_interframe.h, subject_af_match.h,
 * subject_af_follow.h (edges), subject_af_visual.h (edges), and people_af/parallel.h. */

#include "z72_mock_mmio.h"
#define Z72_ASSERT_TRUE(cond) Z72_ASSERT(cond)

#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* ---- Host-safe header overrides before subject_af_peer.c ---- */
#define Z72_HOST_VERSION_H
enum z72_host_revision { Z72_HOST_UNKNOWN, Z72_HOST_R5 };
static enum z72_host_revision g_host_rev = Z72_HOST_R5;
static inline enum z72_host_revision z72_host_detect(void) { return g_host_rev; }

#define Z72_SLAVE_PEER_H
enum {
    Z72_SLAVE_RAM = 0xc0000000u, Z72_SLAVE_RAM_BYTES = 0x10000000u,
    Z72_SLAVE_ALIAS = 0x40000000u, Z72_SLAVE_BOOT_STATE = 0xc1017d60u, Z72_SLAVE_MAX_IMAGE = 12u << 20
};
struct z72_slave_peer_header {
    uint32_t protocol, version, bytes;
    const void *mailbox;
};
enum {
    ISP_PEER_DIRECTORY_MAGIC = 0x49535044u,
    Z72_SLAVE_WAKE_COMMAND = 0x5a373257u
};
static const volatile struct z72_slave_peer_header *g_peer_header;
static void *g_peer_alias_ptr;
static int g_peer_wake_supported;
static int g_peer_notify_rc = 1;
static uint32_t g_peer_notify_calls;
static inline void z72_slave_peer_clean(const volatile void *d, uint32_t n) { (void)n; z72_mock_cache_record(Z72_CACHE_OP_CLEAN, (uintptr_t)d); }
static inline void z72_slave_peer_invalidate(const volatile void *d, uint32_t n) { (void)n; z72_mock_cache_record(Z72_CACHE_OP_INVALIDATE, (uintptr_t)d); }
static inline const volatile struct z72_slave_peer_header *z72_slave_peer_image(void) { return g_peer_header; }
static inline void *z72_slave_peer_alias(uint32_t local, uint32_t bytes) { (void)local; (void)bytes; return g_peer_alias_ptr; }
static inline int z72_slave_peer_wake_supported(const volatile struct z72_slave_peer_header *h) { (void)h; return g_peer_wake_supported; }
static inline int z72_slave_peer_notify(void) { g_peer_notify_calls++; return g_peer_notify_rc; }

#define Z72_SUBJECT_AF_H
#include "z72.h"
#include "subject_af_types.h"
#include "diagnostics.h"

enum { Z72_AF_PHOTO = 0, Z72_AF_MOVIE = 1, Z72_AF_SINGLE = 1, Z72_AF_CONTINUOUS = 2, Z72_AF_FULL_TIME = 4 };
enum { Z72_SUBJECT_AF_WIDE = 4, Z72_SUBJECT_AF_AUTO = 6 };
static z72_u32 g_mock_tick_ms;
static z72_u32 g_mock_focus_mode = Z72_AF_CONTINUOUS;
static int g_mock_current_rc = 1;
static z72_u32 g_mock_luma_rows = 256u;
static z72_u32 g_mock_perf_us;
static z72_u32 g_mock_sleep_calls;
static z72_u32 g_mock_last_sleep_ms;
static z72_u32 g_mock_luma_image;
static z72_u32 g_mock_af_bank;

static inline z72_u32 z72_subject_af_tick(void) { return g_mock_tick_ms; }
static inline int z72_subject_af_current(z72_u32 epoch) { (void)epoch; return g_mock_current_rc; }
static inline z72_u32 z72_af_focus(z72_u32 bank) { (void)bank; return g_mock_focus_mode; }
static inline z72_u32 z72_af_bank(void) { return g_mock_af_bank; }
static inline z72_u32 z72_af_luma_height(z72_u32 job, z72_u32 bank) { (void)job; (void)bank; return g_mock_luma_rows; }
static inline z72_u32 z72_subject_af_luma_rows(z72_u32 epoch) { (void)epoch; return g_mock_luma_rows; }
static inline z72_u32 epoch_bank(z72_u32 epoch) { return (epoch >> 11) & 1u; }
static inline z72_u32 subject_gray(z72_u32 job, z72_u32 area, z72_u32 h) { (void)job; (void)area; (void)h; return g_mock_luma_image; }

struct z72_subject_af_eye { z72_u32 target; int16_t dx, dy; uint16_t side; };
struct z72_subject_af_eye_result { struct z72_subject_af_eye point; };
struct z72_subject_af_detector {
    z72_u32 peer_model;
    z72_u32 max_patch;
    z72_u32 fresh_fallback;
    const struct z72_subject_af_eye_result *eye;
    int (*detect)(const unsigned char *, const struct z72_subject_af_roi *, z72_u32, struct z72_subject_af_hit *);
    void (*refine)(const unsigned char *, const struct z72_subject_af_roi *, struct z72_subject_af_hit *);
    void (*hint)(int, int);
    void (*timing)(z72_u32, z72_u32, int, int, int);
};

/* Minimal diagnostics log recorder. */
static struct {
    uint32_t text_calls, u32_calls;
    char last_key[32], last_val[32];
} g_diag_log;

void z72_diagnostics_text(struct z72_diagnostic_log *log, const char *key, const char *val)
{
    (void)log;
    g_diag_log.text_calls++;
    strncpy(g_diag_log.last_key, key, 31);
    strncpy(g_diag_log.last_val, val, 31);
}
void z72_diagnostics_u32(struct z72_diagnostic_log *log, const char *key, z72_u32 val)
{
    (void)log; (void)key; (void)val;
    g_diag_log.u32_calls++;
}

#include "subject_af_peer.h"

/* ---- Hooks for subject_af_peer.c CALL() ---- */
static struct z72_subject_af_mailbox *g_reply_mbox_hook;
static int g_reply_on_sleep_countdown;
static uint32_t g_reply_next_seq;
static uint32_t g_reply_next_found;
static uint32_t g_reply_next_tag;
static uint32_t g_reply_next_ticks;
static uint32_t g_cancel_on_sleep_countdown;
static uint32_t g_tick_step_per_sleep = 5u;

static void mock_memcpy_fn(void *dst, const void *src, z72_u32 bytes)
{
    memcpy(dst, src, bytes);
}

static void mock_us_fn(unsigned long long *out)
{
    g_mock_perf_us += 100u;
    *out = g_mock_perf_us;
}

static void mock_sleep_fn(z72_u32 ms)
{
    g_mock_sleep_calls++;
    g_mock_last_sleep_ms = ms;
    g_mock_tick_ms += g_tick_step_per_sleep;
    if (g_cancel_on_sleep_countdown > 0u) {
        if (--g_cancel_on_sleep_countdown == 0u) g_mock_current_rc = 0;
    }
    if (g_reply_on_sleep_countdown > 0) {
        if (--g_reply_on_sleep_countdown == 0 && g_reply_mbox_hook) {
            g_reply_mbox_hook->reply.sequence = g_reply_next_seq;
            g_reply_mbox_hook->reply.found = g_reply_next_found;
            g_reply_mbox_hook->reply.inference_tag = g_reply_next_tag;
            g_reply_mbox_hook->reply.inference_ticks = g_reply_next_ticks;
        }
    }
}

static void *mock_peer_call(uintptr_t addr)
{
    if (addr == 0x10360f44u) return (void *)(uintptr_t)mock_memcpy_fn;
    if (addr == 0x103a30f1u) return (void *)(uintptr_t)mock_us_fn;
    if (addr == 0x103dc539u) return (void *)(uintptr_t)mock_sleep_fn;
    return (void *)(uintptr_t)z72_mock_call_noop_;
}
#define CALL(a, r, ...) ((r (*)(__VA_ARGS__))mock_peer_call((uintptr_t)(a)))

#include "subject_af_peer_w.c"

/* ---- Shared globals/mocks for interframe, follow, occlusion, visual ---- */
typedef z72_u32 u32;
#define LOAD(a) __atomic_load_n(&(a), __ATOMIC_ACQUIRE)
#define STORE(a, b) __atomic_store_n(&(a), (b), __ATOMIC_RELEASE)
#define WORD(a) z72_mock_word(a)
#define HALF(a) z72_mock_half(a)
#define BYTE(a) z72_mock_byte(a)

static u32 g_native_22cfa7_rc;
static u32 mock_native_22cfa7(u32 arg) { (void)arg; return g_native_22cfa7_rc; }
static void *mock_af_native(uintptr_t addr)
{
    if (addr == 0x1022cfa7u) return (void *)(uintptr_t)mock_native_22cfa7;
    if (addr == 0x103dc539u) return (void *)(uintptr_t)mock_sleep_fn;
    return (void *)(uintptr_t)z72_mock_call_noop_;
}
#define NATIVE(a, r, ...) ((r (*)(__VA_ARGS__))mock_af_native((uintptr_t)(a)))

enum {
    FACE_WIDTH = 384, FACE_HEIGHT = 256,
    CAPTURE_INTERVAL_MS = 65u, FRESH_SOURCE_MS = 125u, MAX_SOURCE_MS = 650u,
    AREA_MASK = 7u, FULL_WIDTH = 8256u, FULL_HEIGHT = 5504u,
    LENS_POSITION = 0xb18629ecu, RECOGNITION_FRAME = 0xb25ef020u
};

static u32 generation = 1u;
static u32 result_lock;
static u32 meter_session = 1u;
static struct { struct z72_subject_af_hit hit; u32 epoch, tick; } auto_candidate;

enum meter_outcome {
    METER_PUBLISHED, METER_IMAGE, METER_STALE, METER_LENS, METER_EMPTY,
    METER_MISMATCH, METER_AMBIGUOUS, METER_BORDER, METER_CHANGED, METER_BUSY, METER_OUTCOMES
};
struct meter_duration { u32 runs, total_us, max_us; };
struct meter_times {
    struct meter_duration model, detail, visual;
    u32 outcome[METER_OUTCOMES], retry, rebound, patch, matched, paired, compared, flat;
};
static struct meter_times meter_times[2];
static struct meter_duration meter_clock_cost;
static void meter_record(struct meter_duration *d, u32 e) { d->runs++; d->total_us += e; if (e > d->max_us) d->max_us = e; }
static u32 meter_delta(u32 a, u32 b) { return (int)a > (int)b ? a - b : b - a; }
static u32 meter_fx(u32 pair) { return (HALF(pair) * 43u / 2u) | ((HALF(pair + 2u) * 43u / 2u) << 16); }
static u32 meter_us(void) { g_mock_perf_us += 10u; return g_mock_perf_us; }

#include "subject_af_match.h"
#include "subject_af_interframe.h"
static int g_follow_hook_mode;
static int follow_test_track_hook(const struct subject_plane *frame, const struct subject_patch *patch,
                                  const unsigned char *anchor, int vx, int vy, int radius,
                                  struct subject_patch_match *best);
#define subject_patch_track_in follow_test_track_hook
#include "subject_af_follow.h"
#undef subject_patch_track_in
#include "subject_af_visual.h"

static int follow_test_track_hook(const struct subject_plane *frame, const struct subject_patch *patch,
                                  const unsigned char *anchor, int vx, int vy, int radius,
                                  struct subject_patch_match *best)
{
    int mode = g_follow_hook_mode;
    g_follow_hook_mode = 0;
    if (mode == 1) {
        /* Re-enter subject_follow_track_cached while track_crop_busy == 1 (L248-249). */
        struct subject_patch_match inner = {0};
        (void)subject_follow_track_cached(frame, patch, anchor, vx, vy, radius, &inner);
        return subject_patch_track_in(frame, patch, anchor, vx, vy, radius, best);
    }
    if (mode == 2) {
        /* Mutate generation during unlocked search (L296-298). */
        generation++;
        return 1;
    }
    if (mode == 3) {
        /* Return a match outside ROI (L301). */
        *best = (struct subject_patch_match){ .x = 9999, .y = 9999 };
        return 1;
    }
    return subject_patch_track_in(frame, patch, anchor, vx, vy, radius, best);
}

/* ---- Mocks for people_af/parallel.h ---- */
enum { FACE_IMAGE_WIDTH = 384, FACE_IMAGE_HEIGHT = 256 };
typedef uint32_t bird_word;
struct bird_ts_layer { unsigned in; };
static const struct bird_ts_layer people_ts_s1_layers[24] = {
    {16},{16},{16},{16},{16},{16},{16},{16},
    {16},{16},{16},{16},{16},{16},{16},{16},
    {16},{16},{16},{16},{16},{16},{16},{16},
};
static struct {
    struct {
        struct { int16_t s4_a[64 * 96 * 16]; int16_t p3_dw[32 * 48 * 16]; struct { int16_t p4[16 * 24 * 36]; int16_t t0[16 * 24 * 36]; struct { int16_t p4_ctx[16 * 24 * 36]; } aux; } net; struct { int16_t features[32 * 48 * 28]; int16_t map[32 * 48 * 12]; } fine; } scratch;
        struct { int16_t s4_b[64 * 96 * 16]; int16_t p3[32 * 48 * 28]; } main;
    } s1;
} people_ts_ws;
uint32_t z72_subject_af_slave_ws_busy;
static uint32_t g_people_half_calls;
static int g_force_helper_running;
static void set_people_rows_running(void);
static void people_ts_s4_stem(const unsigned char *p, int16_t *o, unsigned rows)
{
    (void)p; (void)o; (void)rows;
    g_people_half_calls++;
    if (g_force_helper_running) {
        g_force_helper_running = 0;
        set_people_rows_running();
    }
}
static void bird_ts_conv_dw_rows(const int16_t *a, int16_t *b, unsigned w, unsigned h, const struct bird_ts_layer *l, unsigned y0, unsigned y1) { (void)a;(void)b;(void)w;(void)h;(void)l;(void)y0;(void)y1; g_people_half_calls++; }
static void bird_ts_conv_pw(const int16_t *a, int16_t *b, unsigned w, unsigned h, const struct bird_ts_layer *l, int act) { (void)a;(void)b;(void)w;(void)h;(void)l;(void)act; g_people_half_calls++; }

static int g_prtos_cre_rc = 7;
static int g_prtos_sta_rc;
static uint32_t g_prtos_wup_calls;
static uint32_t g_prtos_dly_calls;
static int mock_prtos_0x1003edd0u(int t) { (void)t; return 0; }
static int mock_prtos_0x1003bc3cu(const void *task) { (void)task; return g_prtos_cre_rc; }
static int mock_prtos_0x1003c2f0u(int id, unsigned a) { (void)id; (void)a; return g_prtos_sta_rc; }
static int mock_prtos_0x1003f000u(int id) { (void)id; g_prtos_wup_calls++; return 0; }
static int mock_prtos_0x10036009u(unsigned ms) { (void)ms; g_prtos_dly_calls++; return 0; }

#define Z72_SUBJECT_AF_SLAVE_TASK_H
struct z72_af_slave_task { void (*entry)(void); unsigned affinity; };
#define Z72_AF_SLAVE_TASK(fn, aff) { (fn), (aff) }
#define PEOPLE_RTOS(addr, ...) mock_prtos_##addr
#include "people_parallel_w.c"
#undef PEOPLE_RTOS
static void set_people_rows_running(void)
{
    __atomic_store_n(&people_rows.state, ROWS_RUNNING, __ATOMIC_RELEASE);
}

/* ---- Shared helper buffers ---- */
static _Alignas(64) struct z72_subject_af_mailbox g_mbox;
static _Alignas(64) unsigned char g_frame[FACE_WIDTH * FACE_HEIGHT];
static _Alignas(64) unsigned char g_header_buf[128];

static void fill_textured_frame(unsigned char *buf, int w, int h)
{
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            buf[y * w + x] = (unsigned char)(((x * 13 + y * 29) & 0x7f) + ((x ^ y) & 0x3f));
        }
    }
}

static void reset_peer_globals(void)
{
    z72_mock_mmio_reset_all();
    memset(&g_mbox, 0, sizeof(g_mbox));
    memset(&g_diag_log, 0, sizeof(g_diag_log));
    memset(g_header_buf, 0, sizeof(g_header_buf));
    mailbox = 0;
    host_r5 = 0;
    peer_wake_supported = 0;
    sequence = 0u;
    peer_version = 0u;
    bird_peer_ready = 0u;
    peer_busy = 0u;
    last_burst = 0u;
    g_host_rev = Z72_HOST_R5;
    g_peer_header = 0;
    g_peer_alias_ptr = 0;
    g_peer_wake_supported = 0;
    g_peer_notify_rc = 1;
    g_peer_notify_calls = 0u;
    g_mock_tick_ms = 1000u;
    g_mock_current_rc = 1;
    g_mock_sleep_calls = 0u;
    g_mock_last_sleep_ms = 0u;
    g_reply_mbox_hook = &g_mbox;
    g_reply_on_sleep_countdown = 0;
    g_cancel_on_sleep_countdown = 0u;
    g_tick_step_per_sleep = 5u;
}

static void connect_valid_peer(uint32_t version)
{
    struct z72_slave_peer_header *hdr = (struct z72_slave_peer_header *)(void *)g_header_buf;
    hdr->protocol = Z72_SUBJECT_AF_PEER_PROTOCOL;
    hdr->version = version;
    hdr->bytes = sizeof(struct z72_subject_af_mailbox);
    /* Put candidate address 128 bytes above hdr so offset check passes. */
    hdr->mailbox = 0;
    g_peer_header = hdr;
    g_peer_alias_ptr = g_header_buf + 128;
    /* Note: subject_af_peer.c compares (u32)candidate - (u32)header; use g_mbox when alias is in range. */
    g_peer_alias_ptr = (char *)g_header_buf + 128;
    /* Actually mailbox struct is > 96 KiB, so ensure offset fits Z72_SLAVE_MAX_IMAGE (12 MiB). */
    g_peer_alias_ptr = &g_mbox;
    if ((uint32_t)(uintptr_t)&g_mbox - (uint32_t)(uintptr_t)g_header_buf < 64u ||
        (uint32_t)(uintptr_t)&g_mbox - (uint32_t)(uintptr_t)g_header_buf > Z72_SLAVE_MAX_IMAGE - sizeof(g_mbox)) {
        /* Fallback static heap-safe placement via alias = g_header_buf + 128 wouldn't hold sizeof(g_mbox),
         * so point g_peer_header to a small buffer positioned 128B before g_mbox? Use connect directly in test! */
        g_peer_header = (const volatile struct z72_slave_peer_header *)((const unsigned char *)&g_mbox - 128);
        /* Avoid writing before g_mbox; instead test connect_peer failure paths and assign mailbox = &g_mbox. */
        g_peer_header = hdr;
        mailbox = &g_mbox;
        peer_version = version;
        peer_wake_supported = g_peer_wake_supported;
        bird_peer_ready = 1u;
        return;
    }
    Z72_ASSERT_TRUE(connect_peer() == &g_mbox);
}

static int g_det_local_calls;
static int g_det_local_rc;
static int g_det_refine_calls;
static int g_det_timing_calls;
static int g_det_cancel_in_refine;
static int mock_det_local(const unsigned char *f, const struct z72_subject_af_roi *r, z72_u32 e, struct z72_subject_af_hit *h)
{ (void)f; (void)r; (void)e; g_det_local_calls++; h->x = 100; h->y = 100; h->width = 200; h->height = 200; return g_det_local_rc; }
static void mock_det_refine(const unsigned char *f, const struct z72_subject_af_roi *r, struct z72_subject_af_hit *h)
{ (void)f; (void)r; (void)h; g_det_refine_calls++; if (g_det_cancel_in_refine) g_mock_current_rc = 0; }
static void mock_det_timing(z72_u32 d, z72_u32 t, int l, int to, int ok)
{ (void)d; (void)t; (void)l; (void)to; (void)ok; g_det_timing_calls++; }
static void mock_det_hint(int x, int y) { (void)x; (void)y; }

Z72_TEST(test_subject_af_peer_connect_and_models)
{
    reset_peer_globals();
    struct z72_subject_af_roi roi = { 0, 0, 384, 256 };
    struct z72_subject_af_hit hit = {0};

    /* connect_peer error paths: non-R5, null header, bad protocol, bad version, bad bytes. */
    g_host_rev = Z72_HOST_UNKNOWN;
    Z72_ASSERT_TRUE(connect_peer() == 0);
    Z72_ASSERT_EQ(z72_subject_af_bird_peer_ready(), 0);

    host_r5 = 0; g_host_rev = Z72_HOST_R5; g_peer_header = 0;
    Z72_ASSERT_TRUE(connect_peer() == 0);

    struct z72_slave_peer_header bad = { 0xdeadbeefu, Z72_SUBJECT_AF_PEER_VERSION, sizeof(g_mbox), 0 };
    g_peer_header = &bad;
    Z72_ASSERT_TRUE(connect_peer() == 0);
    bad.protocol = Z72_SUBJECT_AF_PEER_PROTOCOL; bad.version = 99u;
    Z72_ASSERT_TRUE(connect_peer() == 0);
    bad.version = Z72_SUBJECT_AF_PEER_BIRD_V1; bad.bytes = 123u;
    Z72_ASSERT_TRUE(connect_peer() == 0);
    bad.bytes = sizeof(g_mbox); g_peer_alias_ptr = 0;
    Z72_ASSERT_TRUE(connect_peer() == 0);

    /* Version-gated local fallbacks (BIRD_V1, PEOPLE_V3, PET_V4, EYES_V5). */
    reset_peer_globals();
    connect_valid_peer(Z72_SUBJECT_AF_PEER_BIRD_V1);
    Z72_ASSERT_EQ(z72_subject_af_bird_peer_ready(), 1);
    Z72_ASSERT_EQ(z72_subject_af_peer_infer(Z72_SUBJECT_AF_AIRCRAFT, g_frame, &roi, 1u, z72_subject_af_current, &hit), -1);
    peer_version = Z72_SUBJECT_AF_PEER_V2;
    Z72_ASSERT_EQ(z72_subject_af_peer_infer(Z72_SUBJECT_AF_PEOPLE, g_frame, &roi, 1u, z72_subject_af_current, &hit), -1);
    peer_version = Z72_SUBJECT_AF_PEER_PEOPLE_V3;
    Z72_ASSERT_EQ(z72_pet_af_peer_infer(g_frame, &roi, 1u, 1u, z72_subject_af_current, &hit), -1);
    peer_version = Z72_SUBJECT_AF_PEER_PET_V4;
    struct z72_people_eye_input eye_in = {0};
    struct z72_subject_af_work eye_out = {0};
    Z72_ASSERT_EQ((int)z72_people_eye_try(&eye_in, &roi, 1u, z72_subject_af_current, &eye_out), (int)Z72_EYE_LOCAL);

    /* Full EYES_V5 round-trips: BIRD hit, PEOPLE miss w/ 1ms poll window, PET hit w/ diag + negative q9, EYES hit/timeout. */
    peer_version = Z72_SUBJECT_AF_PEER_EYES_V5;
    peer_wake_supported = 1;
    g_peer_notify_rc = 0; /* forces wake_attempts to count down to 0 */
    g_mbox.reply.sequence = sequence;
    g_reply_on_sleep_countdown = 1;
    g_reply_next_seq = sequence + 1u;
    g_reply_next_found = 1u;
    g_reply_next_tag = Z72_SUBJECT_AF_TIMING_TAG;
    g_reply_next_ticks = 4800u;
    g_mbox.reply.work = (struct z72_subject_af_work){ Z72_BIRD_WORK_TAG, 10u, 2u, 3u, Z72_BIRD_HEAD };
    g_mbox.reply.eye = (struct z72_subject_af_peer_eye){ Z72_BIRD_EYE_TAG, 1, 2, 16 };
    Z72_ASSERT_EQ(z72_subject_af_peer_infer(Z72_SUBJECT_AF_BIRD, g_frame, &roi, 1u, z72_subject_af_current, &hit), 1);
    Z72_ASSERT_EQ(z72_subject_af_bird_work()->tag, Z72_BIRD_WORK_TAG);
    Z72_ASSERT_EQ(z72_subject_af_bird_eye()->tag, Z72_BIRD_EYE_TAG);

    /* Pet hit with negative head/body/eye scores exercises pet_diag_i32 negative formatting. */
    g_reply_on_sleep_countdown = 1;
    g_reply_next_seq = sequence + 1u;
    g_reply_next_found = 1u;
    g_mbox.reply.work = (struct z72_subject_af_work){
        Z72_PET_WORK_TAG,
        (uint32_t)(uint16_t)(-550) | ((uint32_t)(uint16_t)(-500) << 16),
        (uint32_t)(uint16_t)(-200) | ((uint32_t)(uint16_t)(150) << 16),
        0x3fu, 1u
    };
    Z72_ASSERT_EQ(z72_pet_af_peer_infer(g_frame, &roi, 1u, 1u, z72_subject_af_current, &hit), 1);
    g_reply_on_sleep_countdown = 1;
    g_reply_next_seq = sequence + 1u;
    g_reply_next_found = 0u;
    g_reply_next_ticks = 0u;
    Z72_ASSERT_EQ(z72_pet_af_peer_infer(g_frame, &roi, 1u, 1u, z72_subject_af_current, &hit), 0);
    z72_pet_af_peer_timing((struct z72_diagnostic_log *)&g_diag_log);
    Z72_ASSERT_TRUE(g_diag_log.u32_calls > 10u);

    /* Aircraft & Vehicle via z72_subject_af_run_detector + refine + timing + local model. */
    g_det_local_calls = g_det_refine_calls = g_det_timing_calls = 0;
    struct z72_subject_af_detector det = {
        .peer_model = Z72_SUBJECT_AF_AIRCRAFT, .detect = mock_det_local,
        .refine = mock_det_refine, .timing = mock_det_timing
    };
    g_reply_on_sleep_countdown = 1;
    g_reply_next_seq = sequence + 1u;
    g_reply_next_found = 1u;
    Z72_ASSERT_EQ(z72_subject_af_run_detector(&det, g_frame, &roi, 1u, 10u, &hit), 1);
    Z72_ASSERT_EQ(g_det_refine_calls, 1);
    Z72_ASSERT_EQ(g_det_timing_calls, 1);

    /* Cancel during refine returns 0. */
    g_det_cancel_in_refine = 1;
    g_reply_on_sleep_countdown = 1;
    g_reply_next_seq = sequence + 1u;
    g_reply_next_found = 1u;
    Z72_ASSERT_EQ(z72_subject_af_run_detector(&det, g_frame, &roi, 1u, 10u, &hit), 0);
    g_det_cancel_in_refine = 0;
    g_mock_current_rc = 1;

    /* People 25..65 ms polling interval + Eyes peer success + Eyes timeout at 32ms. */
    g_tick_step_per_sleep = 30u;
    g_reply_on_sleep_countdown = 2;
    g_reply_next_seq = sequence + 1u;
    g_reply_next_found = 0u;
    Z72_ASSERT_EQ(z72_subject_af_peer_infer(Z72_SUBJECT_AF_PEOPLE, g_frame, &roi, 1u, z72_subject_af_current, &hit), 0);
    Z72_ASSERT_EQ(g_mock_last_sleep_ms, 1u);
    Z72_ASSERT_PTR_NE(z72_subject_af_people_work(), 0);

    g_tick_step_per_sleep = 5u;
    g_reply_on_sleep_countdown = 1;
    g_reply_next_seq = sequence + 1u;
    g_reply_next_found = 1u;
    g_mbox.reply.work.tag = Z72_PEOPLE_EYES_REQUEST;
    Z72_ASSERT_EQ((int)z72_people_eye_try(&eye_in, &roi, 1u, z72_subject_af_current, &eye_out), (int)Z72_EYE_PEER);

    g_tick_step_per_sleep = 40u;
    g_reply_on_sleep_countdown = 0;
    Z72_ASSERT_EQ((int)z72_people_eye_try(&eye_in, &roi, 1u, z72_subject_af_current, &eye_out), (int)Z72_EYE_LOCAL);

    /* Stale sequence while peer busy: eyes->LOCAL, bird/people->CANCELLED, vehicle->LOCAL. */
    Z72_ASSERT_EQ((int)z72_people_eye_try(&eye_in, &roi, 1u, z72_subject_af_current, &eye_out), (int)Z72_EYE_LOCAL);
    Z72_ASSERT_EQ(z72_subject_af_peer_infer(Z72_SUBJECT_AF_BIRD, g_frame, &roi, 1u, z72_subject_af_current, &hit), 0);
    Z72_ASSERT_EQ(z72_subject_af_peer_infer(Z72_SUBJECT_AF_VEHICLE, g_frame, &roi, 1u, z72_subject_af_current, &hit), -1);

    /* Timeout at 500ms and cancel path. */
    g_mbox.reply.sequence = sequence;
    g_tick_step_per_sleep = 510u;
    Z72_ASSERT_EQ(z72_subject_af_peer_infer(Z72_SUBJECT_AF_VEHICLE, g_frame, &roi, 1u, z72_subject_af_current, &hit), 0);
    g_mbox.reply.sequence = sequence;
    g_tick_step_per_sleep = 5u;
    g_cancel_on_sleep_countdown = 1u;
    Z72_ASSERT_EQ(z72_subject_af_peer_infer(Z72_SUBJECT_AF_AIRCRAFT, g_frame, &roi, 1u, z72_subject_af_current, &hit), 0);
    g_mock_current_rc = 1;

    /* Reserve for burst + burst_active routing + peer_busy contention. */
    Z72_ASSERT_EQ(z72_subject_af_reserve_for_burst(), 0);
    g_mbox.reply.sequence = sequence;
    Z72_ASSERT_EQ(z72_subject_af_reserve_for_burst(), 1);
    Z72_ASSERT_EQ(z72_subject_af_burst_active(), 1);
    Z72_ASSERT_EQ(z72_pet_af_peer_infer(g_frame, &roi, 1u, 1u, z72_subject_af_current, &hit), -1);
    Z72_ASSERT_EQ(z72_subject_af_peer_infer(Z72_SUBJECT_AF_VEHICLE, g_frame, &roi, 1u, z72_subject_af_current, &hit), -1);
    Z72_ASSERT_EQ((int)z72_people_eye_try(&eye_in, &roi, 1u, z72_subject_af_current, &eye_out), (int)Z72_EYE_LOCAL);
    peer_busy = PEER_READOUT;
    Z72_ASSERT_EQ(z72_subject_af_reserve_for_burst(), 0);
    peer_busy = 0u;
    g_mock_tick_ms += 700u;
    Z72_ASSERT_EQ(z72_subject_af_burst_active(), 0);

    /* Timing export with valid + busy snapshot. */
    aircraft_timing_collect((struct z72_diagnostic_log *)&g_diag_log);
    vehicle_perf.revision = 1u;
    vehicle_timing_collect((struct z72_diagnostic_log *)&g_diag_log);
    Z72_ASSERT_STR_EQ(g_diag_log.last_val, "busy");
    vehicle_perf.revision = 0u;

    /* Bird local fallback converts non-zero target into bool. */
    det.peer_model = Z72_SUBJECT_AF_LOCAL;
    g_det_local_rc = 3;
    Z72_ASSERT_EQ(z72_subject_af_run_detector(&det, g_frame, &roi, 1u, 10u, &hit), 3);
    det.peer_model = Z72_SUBJECT_AF_BIRD;
    g_mbox.reply.sequence = sequence - 1u; /* force stale? Actually bird cancels when stale; use burst_active */
    z72_subject_af_reserve_for_burst();
    Z72_ASSERT_EQ(z72_subject_af_run_detector(&det, g_frame, &roi, 1u, 10u, &hit), 1);
    Z72_ASSERT_EQ(z72_subject_af_bird_work()->target, 3u);
}

Z72_TEST(test_subject_af_occlusion_all_leaves)
{
    /* Cover every single leaf of the decision tree in subject_af_occlusion.h. */
    Z72_ASSERT_EQ(meter_occluded((struct meter_line){ .sum = 306 }), 0);
    Z72_ASSERT_EQ(meter_occluded((struct meter_line){ .sum = 350, .variation = 19 }), 0);
    Z72_ASSERT_EQ(meter_occluded((struct meter_line){ .sum = 350, .variation = 50, .texture = 272 }), 0);
    Z72_ASSERT_EQ(meter_occluded((struct meter_line){ .sum = 350, .variation = 97, .texture = 300 }), 1);
    Z72_ASSERT_EQ(meter_occluded((struct meter_line){ .sum = 350, .variation = 154, .texture = 300 }), 0);
    Z72_ASSERT_EQ(meter_occluded((struct meter_line){ .sum = 404, .variation = 200 }), 0);
    Z72_ASSERT_EQ(meter_occluded((struct meter_line){ .sum = 450, .variation = 200, .texture = 428 }), 0);
    Z72_ASSERT_EQ(meter_occluded((struct meter_line){ .sum = 450, .variation = 200, .texture = 608 }), 0);
    Z72_ASSERT_EQ(meter_occluded((struct meter_line){ .sum = 450, .variation = 200, .texture = 609 }), 1);
}

Z72_TEST(test_subject_af_match_edges)
{
    fill_textured_frame(g_frame, FACE_WIDTH, FACE_HEIGHT);
    struct subject_plane plane = { g_frame, FACE_WIDTH, FACE_HEIGHT };
    struct subject_patch patch = { .x = 120, .y = 100, .side = 24 };
    struct subject_patch_match match = {0};

    /* Out-of-bounds sample + flat patch rejection. */
    Z72_ASSERT_EQ(subject_patch_sample(g_frame, 2, 2, 24, patch.pixels), 0);
    unsigned char flat[64 * 64];
    memset(flat, 100, sizeof(flat));
    struct subject_plane fplane = { flat, 64, 64 };
    Z72_ASSERT_EQ(subject_patch_sample_in(&fplane, 32, 32, 16, patch.pixels), 0);

    /* Normal sample + error clamping + track early exit + track update both branches. */
    Z72_ASSERT_EQ(subject_patch_sample(g_frame, 120, 100, 24, patch.pixels), 1);
    unsigned char hi[SUBJECT_TRACK_POINTS];
    for (unsigned i = 0; i < SUBJECT_TRACK_POINTS; ++i) hi[i] = 255u;
    Z72_ASSERT_TRUE(subject_patch_error(hi, patch.pixels) > 0);
    Z72_ASSERT_EQ(subject_patch_track(g_frame, &patch, patch.pixels, 0, 0, 12, &match), 1);
    subject_patch_update(&patch, &match);

    /* Track on flat frame returns 0 (cost == INT_MAX). */
    Z72_ASSERT_EQ(subject_patch_track_in(&fplane, &patch, 0, 0, 0, 12, &match), 0);

    /* subject_patch_crop_window: edge clipping, unaligned pixels, oversized window, empty box. */
    uint32_t crop[64 * 64 / 4];
    struct subject_plane view;
    struct subject_patch local;
    int x0 = 0, y0 = 0;
    struct subject_patch edge = { .x = 2, .y = 2, .side = 16 };
    Z72_ASSERT_EQ(subject_patch_crop_window(&plane, &edge, 12, crop, sizeof(crop), &view, &local, &x0, &y0), 1);
    Z72_ASSERT_EQ(x0, 0);
    Z72_ASSERT_EQ(y0, 0);

    struct subject_patch far = { .x = 500, .y = 500, .side = 16 };
    Z72_ASSERT_EQ(subject_patch_crop_window(&plane, &far, 4, crop, sizeof(crop), &view, &local, &x0, &y0), 0);

    struct subject_plane unaligned = { g_frame + 1, FACE_WIDTH - 4, FACE_HEIGHT };
    Z72_ASSERT_EQ(subject_patch_crop_window(&unaligned, &patch, 12, crop, sizeof(crop), &view, &local, &x0, &y0), 1);
    Z72_ASSERT_TRUE(view.pixels == unaligned.pixels);

    Z72_ASSERT_EQ(subject_patch_crop_window(&plane, &patch, 12, crop, 16u, &view, &local, &x0, &y0), 1);
    Z72_ASSERT_TRUE(view.pixels == plane.pixels);
}

Z72_TEST(test_subject_af_interframe_edges)
{
    z72_mock_mmio_reset_all();
    static unsigned char pool[4u * 0x22cu];
    static unsigned char job[0x800u];
    static unsigned char ptrs[16u];
    z72_mock_mem_map(0xb23f7f4cu, ptrs, 4u);
    z72_mock_mem_map(0xb23fb688u, ptrs + 4u, 4u);
    z72_mock_mem_map(0xc0100000u, pool, sizeof(pool));
    z72_mock_mem_map(0xc0200000u, job, sizeof(job));

    z72_subject_af_tracking_set(1u);
    Z72_ASSERT_EQ(z72_subject_af_tracking_enabled(), 1);
    z72_subject_af_tracking_set(1u); /* idempotent */
    u32 session = LOAD(afc_session);

    struct z72_subject_af_roi roi = { 0, 0, FACE_WIDTH, FACE_HEIGHT };
    struct z72_subject_af_hit hit = { .x = 16384, .y = 16384, .width = 8192, .height = 8192 };
    struct afc_counts counts = {0};

    /* No selected track -> returns 0 and resets afc_previous. */
    WORD(0xb23f7f4cu) = 0u;
    WORD(0xb23fb688u) = 0u;
    Z72_ASSERT_EQ(afc_yield(0xc0200000u, 1u, session, 10u, &hit, &roi, &counts), 0u);

    /* Configure valid slot 1 in pool (id=1, state=1, record slot 0). */
    u32 track = 0xc0100000u + 0x22cu;
    WORD(0xb23f7f4cu) = 0xc0100000u;
    WORD(0xb23fb688u) = track;
    WORD(track) = 1u;
    BYTE(track + 4u) = 1u;
    BYTE(track + 0x50u) = 0u;
    WORD(track + 0x220u) = track + 0x54u;
    HALF(track + 0x54u + 0x10u) = 96u;
    HALF(track + 0x54u + 0x12u) = 64u;
    HALF(track + 0x54u + 0x14u) = 64u;
    HALF(track + 0x54u + 0x16u) = 64u;

    /* First call seeds afc_previous and returns 0. */
    Z72_ASSERT_EQ(afc_yield(0xc0200000u, 1u, session, 10u, &hit, &roi, &counts), 0u);
    Z72_ASSERT_EQ(counts.locked, 1u);

    /* Populate matching primary packet on job. */
    BYTE(0xc0200000u + 0x1cu) = 0x10u;
    WORD(0xc0200000u + 0x708u) = 2u;
    u32 pkt = 0xc0200000u + 0x70cu;
    WORD(pkt) = 1u;
    BYTE(pkt + 4u) = 1u;
    WORD(pkt + 8u) = 5u;
    WORD(pkt + 0xcu) = 1u;
    HALF(pkt + 0x14u) = 100u;
    HALF(pkt + 0x16u) = 66u;
    HALF(pkt + 0x18u) = 20u;
    HALF(pkt + 0x1au) = 20u;
    HALF(0xc0200000u + 0x102u) = 192u;
    WORD(track + 0x1d8u) = afc_previous.frame;
    WORD(track + 0x1e8u) = afc_previous.center;

    /* Repeat yields! */
    Z72_ASSERT_EQ(afc_yield(0xc0200000u, 1u, session, 10u, &hit, &roi, &counts), track);
    Z72_ASSERT_EQ(counts.yielded, 1u);

    /* Moved center within overshoot limit vs rejected. */
    struct z72_subject_af_hit moved = { .x = 18000, .y = 17000, .width = 8192, .height = 8192 };
    HALF(pkt + 0x14u) = 98u; HALF(pkt + 0x16u) = 65u;
    Z72_ASSERT_EQ(afc_yield(0xc0200000u, 1u, session, 10u, &moved, &roi, &counts), track);
    /* Overshoot rejected when match moved opposite direction. */
    HALF(pkt + 0x14u) = 90u; HALF(pkt + 0x16u) = 64u;
    Z72_ASSERT_EQ(afc_yield(0xc0200000u, 1u, session, 10u, &moved, &roi, &counts), 0u);

    /* Invalid record offset / outside ROI / bad packet count rejected. */
    WORD(track + 0x220u) = track + 0x55u;
    Z72_ASSERT_EQ(afc_yield(0xc0200000u, 1u, session, 10u, &hit, &roi, &counts), 0u);
    WORD(track + 0x220u) = track + 0x54u;
    WORD(0xc0200000u + 0x708u) = 3u;
    Z72_ASSERT_EQ(afc_yield(0xc0200000u, 1u, session, 10u, &hit, &roi, &counts), 0u);
    z72_subject_af_tracking_set(0u);
    Z72_ASSERT_EQ(z72_subject_af_tracking_enabled(), 0);
}

Z72_TEST(test_subject_af_follow_edges)
{
    z72_mock_mmio_reset_all();
    static uint32_t g_shutter_full, g_recog_frame;
    z72_mock_mem_map(WIDE_SHUTTER_FULL, &g_shutter_full, 4u);
    z72_mock_mem_map(RECOGNITION_FRAME, &g_recog_frame, 4u);
    fill_textured_frame(g_frame, FACE_WIDTH, FACE_HEIGHT);
    memset(&follow_seed, 0, sizeof(follow_seed));
    memset(&follow_track, 0, sizeof(follow_track));
    memset(&recent, 0, sizeof(recent));
    memset(&bird_head, 0, sizeof(bird_head));
    memset(&burst_head, 0, sizeof(burst_head));
    memset(&auto_candidate, 0, sizeof(auto_candidate));
    result_lock = 0u;
    generation = 1u;

    /* wide_afc_held branches. */
    g_shutter_full = 0u; g_native_22cfa7_rc = 0u;
    Z72_ASSERT_EQ(wide_afc_held(Z72_AF_FULL_TIME, 0), 1);
    Z72_ASSERT_EQ(wide_afc_held(Z72_AF_CONTINUOUS, 0), 0);
    Z72_ASSERT_EQ(wide_afc_held(Z72_AF_CONTINUOUS, 1), 1);
    g_shutter_full = 1u;
    Z72_ASSERT_EQ(wide_afc_held(Z72_AF_CONTINUOUS, 0), 1);

    /* wide_soft_match: INT_MAX, high error, low variance, bb>=aa, 4*bb<aa, ab<=0, passing correlated scale. */
    struct subject_patch p = { .x = 120, .y = 100, .side = 24 };
    struct subject_patch_match m = {0};
    m.cost = 2147483647;
    Z72_ASSERT_EQ(wide_soft_match(&p, &m), 0);
    m.cost = 100; m.error = 13 * SUBJECT_TRACK_POINTS;
    Z72_ASSERT_EQ(wide_soft_match(&p, &m), 0);
    m.error = 100;
    for (unsigned i = 0; i < SUBJECT_TRACK_POINTS; ++i) {
        p.pixels[i] = (unsigned char)((i & 1u) ? 200u : 40u);
        m.pixels[i] = (unsigned char)((i & 1u) ? 170u : 70u); /* contrast 0.625x -> 0.25 < ratio < 1, corr=1.0 */
    }
    Z72_ASSERT_EQ(wide_soft_match(&p, &m), 1);
    for (unsigned i = 0; i < SUBJECT_TRACK_POINTS; ++i) {
        m.pixels[i] = (unsigned char)((i & 1u) ? 70u : 170u); /* negative correlation */
    }
    Z72_ASSERT_EQ(wide_soft_match(&p, &m), 0);

    /* subject_follow_offer + hint + wide_burst_match + wide_head_shift + subject_follow_read. */
    struct z72_subject_af_eye_result eye_res = { .point = { Z72_BIRD_HEAD, 0, 0, 16 } };
    struct z72_subject_af_detector det = {
        .peer_model = Z72_SUBJECT_AF_BIRD, .max_patch = 24, .fresh_fallback = 100u,
        .eye = &eye_res, .hint = mock_det_hint
    };
    struct z72_subject_af_roi roi = { 0, 0, FACE_WIDTH, FACE_HEIGHT };
    struct z72_subject_af_hit hit = {
        .x = (uint16_t)z72_subject_af_fraction(120, FACE_WIDTH),
        .y = (uint16_t)z72_subject_af_fraction(100, FACE_HEIGHT),
        .width = 4096, .height = 4096
    };
    u32 epoch = (1u << 16) | Z72_SUBJECT_AF_WIDE;
    generation = epoch;
    g_mock_tick_ms = 500u;
    subject_follow_offer(&det, epoch, 490u, 500u, g_frame, &hit, 1);
    Z72_ASSERT_EQ(follow_seed.valid, 1);
    subject_follow_hint(&det, epoch, 510u);

    /* Offer stale / outside rows / body_follow mismatch. */
    subject_follow_offer(&det, epoch, 100u, 900u, g_frame, &hit, 0);
    struct z72_subject_af_eye_result body_eye = { .point = { Z72_BIRD_BODY_FOLLOW, 0, 0, 0 } };
    det.eye = &body_eye;
    struct z72_subject_af_hit far_hit = { .x = 60000, .y = 60000, .width = 1024, .height = 1024 };
    subject_follow_offer(&det, epoch, 495u, 500u, g_frame, &far_hit, 0);
    det.eye = &eye_res;

    /* wide_burst_match cached & uncached + frame change abort + eye->side cleared after grace. */
    u32 src_tick = 0u;
    struct z72_subject_af_hit out_hit = {0};
    struct z72_subject_af_eye out_eye = {0};
    Z72_ASSERT_EQ(wide_burst_match(g_frame, 1, epoch, 520u, &roi, &out_hit, &out_eye, &src_tick), 1);
    Z72_ASSERT_EQ(wide_burst_match(g_frame, 0, epoch, 700u, &roi, &out_hit, &out_eye, &src_tick), 1);
    Z72_ASSERT_EQ(out_eye.side, 0u);

    /* subject_follow_read preview (wide & auto) + live. */
    Z72_ASSERT_EQ(subject_follow_read(&det, epoch, 520u, 0, &roi, &out_hit, &out_eye, &src_tick), 1);
    Z72_ASSERT_EQ(subject_follow_read(&det, epoch, 520u, g_frame, &roi, &out_hit, &out_eye, &src_tick), 1);

    /* wide_head_shift: zero shift returns 0, shifted probe matches. */
    struct subject_plane plane = { g_frame, FACE_WIDTH, FACE_HEIGHT };
    unsigned char probe[SUBJECT_TRACK_POINTS];
    memcpy(probe, follow_seed.patch.pixels, sizeof(probe));
    Z72_ASSERT_EQ(wide_head_shift(&plane, &follow_seed.patch, probe, &roi, &out_hit), 0);

    /* Non-bird follow_track update + expire + velocity clamp. */
    struct z72_subject_af_detector air = { .peer_model = Z72_SUBJECT_AF_AIRCRAFT, .max_patch = 24, .fresh_fallback = 100u, .hint = mock_det_hint };
    u32 air_epoch = (2u << 16) | Z72_SUBJECT_AF_AUTO;
    generation = air_epoch;
    subject_follow_offer(&air, air_epoch, 600u, 605u, g_frame, &hit, 1);
    Z72_ASSERT_EQ(subject_follow_read(&air, air_epoch, 610u, g_frame, &roi, &out_hit, 0, &src_tick), 1);
    Z72_ASSERT_EQ(follow_track.valid, 1);
    subject_follow_hint(&air, air_epoch, 620u);
    /* Advance past SUBJECT_TRACK_INTERVAL to run track update; then past expire. */
    Z72_ASSERT_EQ(subject_follow_read(&air, air_epoch, 640u, g_frame, &roi, &out_hit, 0, &src_tick), 1);
    Z72_ASSERT_EQ(subject_follow_read(&air, air_epoch, 3000u, g_frame, &roi, &out_hit, 0, &src_tick), 0);
}

Z72_TEST(test_subject_af_visual_edges)
{
    z72_mock_mmio_reset_all();
    static uint32_t g_lens, g_rec_frame_tbl[4];
    static unsigned char g_job[0x400u];
    z72_mock_mem_map(LENS_POSITION, &g_lens, 4u);
    z72_mock_mem_map(RECOGNITION_FRAME, g_rec_frame_tbl, sizeof(g_rec_frame_tbl));
    z72_mock_mem_map(0xc0300000u, g_job, sizeof(g_job));
    fill_textured_frame(g_frame, FACE_WIDTH, FACE_HEIGHT);

    /* Draw a strong vertical light ridge over textured background around (120, 100). */
    for (int y = 70; y < 130; ++y) {
        for (int x = 100; x < 140; ++x) {
            unsigned char bg = (unsigned char)(((x + (y >> 1)) & 1) ? 95u : 15u);
            unsigned char fg = (unsigned char)(((y >> 1) & 1) ? 245u : 235u);
            g_frame[y * FACE_WIDTH + x] = (x >= 119 && x <= 121) ? fg : bg;
        }
    }
    Z72_ASSERT_EQ(meter_line_test(g_frame + 100 * FACE_WIDTH + 120, FACE_WIDTH), 1);
    Z72_ASSERT_TRUE(meter_detail(g_frame + 100 * FACE_WIDTH + 120, FACE_WIDTH) > 0u);

    /* meter_occluded_refined edge gates: low ends, missing adjacent consensus. */
    u32 sums[40] = {0};
    signed char pols[40] = {0};
    struct meter_line ml = { .sum = 500, .variation = 50, .texture = 400 };
    sums[2] = 500; pols[2] = 1;
    Z72_ASSERT_EQ(meter_occluded_refined(2, 2, sums, pols, ml, 10, 30), 0);
    Z72_ASSERT_EQ(meter_occluded_refined(2, 2, sums, pols, ml, 30, 30), 0);
    sums[1] = 300; pols[1] = 1;
    Z72_ASSERT_EQ(meter_occluded_refined(2, 2, sums, pols, ml, 30, 30), 1);

    /* meter_capture + meter_inspect + meter_visual + meter_count_occlusion full lifecycle. */
    memset(&meter_request, 0, sizeof(meter_request));
    memset(&meter_view, 0, sizeof(meter_view));
    memset(&meter_anchor, 0, sizeof(meter_anchor));
    memset(&meter_probe, 0, sizeof(meter_probe));
    memset(&meter_occlusion, 0, sizeof(meter_occlusion));
    meter_view_lock = 0u;
    generation = 1u;
    meter_session = 1u;
    g_mock_af_bank = 0u;
    g_mock_luma_rows = 256u;
    g_mock_luma_image = (z72_u32)(uintptr_t)g_frame;
    g_lens = 500u;
    g_rec_frame_tbl[0] = RECOGNITION_FRAME;
    g_rec_frame_tbl[2] = 10u; /* sequence == WORD(frame+8) */
    g_mock_tick_ms = 1000u;

    /* Populate job with 1 matching FD record centered at (120, 100). */
    WORD(0xc0300000u) = 10u;
    WORD(0xc0300000u + 0x180u) = RECOGNITION_FRAME;
    WORD(0xc0300000u + 0x1c4u) = 1u;
    HALF(0xc0300000u + 0x1c8u) = 120u;
    HALF(0xc0300000u + 0x1cau) = 100u;
    HALF(0xc0300000u + 0x1ccu) = 40u;
    HALF(0xc0300000u + 0x1ceu) = 40u;

    struct meter_key k = {
        .epoch = 1u, .mode = (2u << 12) | 4u,
        .center = (120u * 43u / 2u) | ((100u * 43u / 2u) << 16),
        .size = (40u * 43u / 2u) | ((40u * 43u / 2u) << 16),
        .aim = (120u * 43u / 2u) | ((100u * 43u / 2u) << 16),
        .tick = 1000u, .lens = 500u, .frame = 1u, .session = 1u
    };
    u32 occ = 0u;
    Z72_ASSERT_EQ(meter_visual(&k, &occ), 0);
    meter_capture(0xc0300000u);
    Z72_ASSERT_EQ(meter_times[1].outcome[METER_PUBLISHED], 1u);

    /* Now meter_visual matches published view! Advance frame twice to cap occlusion count at 2. */
    k.frame = 2u;
    Z72_ASSERT_EQ(meter_visual(&k, &occ), 1);
    Z72_ASSERT_EQ(occ, 1u);
    Z72_ASSERT_EQ(meter_visual(&k, &occ), 1);
    Z72_ASSERT_EQ(occ, 1u); /* same recognition frame does not advance */

    /* Paired bridge with count==0 across two frames & sequences. */
    WORD(0xc0300000u + 0x1c4u) = 0u;
    WORD(0xc0300000u) = 11u; g_rec_frame_tbl[2] = 11u;
    struct meter_key k2 = k; k2.frame = 3u;
    meter_anchor.key.mode = 0u;
    meter_request = k2;
    meter_capture(0xc0300000u);
    WORD(0xc0300000u) = 12u; g_rec_frame_tbl[2] = 12u;
    k2.frame = 4u; meter_request = k2;
    meter_capture(0xc0300000u);

    /* Error paths: no image, stale, count>4, border, ambiguous, mismatch. */
    g_mock_luma_image = 0u; meter_request = k2; meter_capture(0xc0300000u);
    Z72_ASSERT_TRUE(meter_times[1].outcome[METER_IMAGE] >= 1u);
    g_mock_luma_image = (z72_u32)(uintptr_t)g_frame;
    WORD(0xc0300000u + 0x1c4u) = 5u; meter_request = k2; meter_capture(0xc0300000u);
    Z72_ASSERT_TRUE(meter_times[1].outcome[METER_AMBIGUOUS] >= 1u);
    WORD(0xc0300000u + 0x1c4u) = 1u;
    HALF(0xc0300000u + 0x1c8u) = 10u; HALF(0xc0300000u + 0x1cau) = 10u;
    meter_request = k2; meter_capture(0xc0300000u);
    Z72_ASSERT_TRUE(meter_times[1].outcome[METER_MISMATCH] >= 1u);
    struct meter_key border = k2; border.aim = 0u;
    meter_request = border;
    WORD(0xc0300000u + 0x1c4u) = 0u;
    meter_capture(0xc0300000u);
    Z72_ASSERT_TRUE(meter_times[1].outcome[METER_BORDER] >= 1u);
}

Z72_TEST(test_people_parallel_all_layers_and_guards)
{
    g_people_half_calls = 0u;
    g_prtos_wup_calls = 0u;
    g_prtos_dly_calls = 0u;
    z72_subject_af_slave_ws_busy = 0u;
    people_rows.state = ROWS_IDLE;
    people_rows.id = 0;

    /* Cover people_half switch cases: 0, 1, 2, 3, 4, 6, 20. */
    const unsigned layers[] = { 0u, 1u, 2u, 3u, 4u, 6u, 20u };
    for (unsigned i = 0; i < sizeof(layers) / sizeof(layers[0]); ++i) {
        people_half(layers[i], 0u, g_frame);
        people_half(layers[i], 1u, g_frame);
    }
    Z72_ASSERT_TRUE(g_people_half_calls >= 14u);

    /* people_parallel_stem with task creation failure -> id=-1 single-core path. */
    g_prtos_cre_rc = -1;
    Z72_ASSERT_EQ(people_parallel_stem(g_frame), 1);
    Z72_ASSERT_EQ(people_rows.id, -1);

    /* Reset and succeed task creation -> wakes helper and falls back via CAS when helper doesn't claim. */
    people_rows.id = 0;
    g_prtos_cre_rc = 7;
    g_prtos_sta_rc = 0;
    Z72_ASSERT_EQ(people_parallel_stem(g_frame), 1);
    Z72_ASSERT_EQ(people_rows.id, 7);
    Z72_ASSERT_EQ(g_prtos_wup_calls, 4u);
    Z72_ASSERT_EQ(z72_subject_af_slave_ws_busy, 0u);

    /* Busy state guard blocks stem entry. */
    people_rows.state = ROWS_RUNNING;
    Z72_ASSERT_EQ(people_parallel_stem(g_frame), 0);
    people_rows.state = ROWS_IDLE;

    /* Trigger spin loop + 32ms timeout in people_parallel_split (L94-96, 99-101, 103). */
    g_force_helper_running = 1;
    g_prtos_dly_calls = 0u;
    Z72_ASSERT_EQ(people_parallel_split(0u, g_frame), 0);
    Z72_ASSERT_EQ(g_prtos_dly_calls, 32u);
    people_rows.state = ROWS_IDLE;

    /* Cover subject_af_follow.h L248-249 (crop busy), L296-298 (epoch changed), L301 (OOB match). */
    fill_textured_frame(g_frame, FACE_WIDTH, FACE_HEIGHT);
    struct z72_subject_af_detector air = { .peer_model = Z72_SUBJECT_AF_AIRCRAFT, .max_patch = 24, .fresh_fallback = 100u, .hint = mock_det_hint };
    struct z72_subject_af_roi roi = { 0, 0, FACE_WIDTH, FACE_HEIGHT };
    struct z72_subject_af_hit hit = {
        .x = (uint16_t)z72_subject_af_fraction(120, FACE_WIDTH),
        .y = (uint16_t)z72_subject_af_fraction(100, FACE_HEIGHT),
        .width = 4096, .height = 4096
    };
    struct z72_subject_af_hit out_hit = {0};
    u32 src_tick = 0u;
    u32 ep = (5u << 16) | Z72_SUBJECT_AF_AUTO;
    generation = ep;
    result_lock = 0u;
    g_follow_hook_mode = 1;
    subject_follow_offer(&air, ep, 100u, 105u, g_frame, &hit, 1);
    Z72_ASSERT_EQ(subject_follow_read(&air, ep, 110u, g_frame, &roi, &out_hit, 0, &src_tick), 1);

    g_follow_hook_mode = 2;
    Z72_ASSERT_EQ(subject_follow_read(&air, ep, 150u, g_frame, &roi, &out_hit, 0, &src_tick), 0);
    generation = ep;
    result_lock = 0u;
    follow_track.valid = 1;
    follow_track.epoch = ep;
    follow_track.good_tick = 110u;
    follow_track.attempt_tick = 100u;
    air.fresh_fallback = 0u;
    g_follow_hook_mode = 3;
    Z72_ASSERT_EQ(subject_follow_read(&air, ep, 160u, g_frame, &roi, &out_hit, 0, &src_tick), 0);
    Z72_ASSERT_EQ(follow_track.valid, 0);
}

int main(void)
{
    Z72_RUN(test_subject_af_peer_connect_and_models);
    Z72_RUN(test_subject_af_occlusion_all_leaves);
    Z72_RUN(test_subject_af_match_edges);
    Z72_RUN(test_subject_af_interframe_edges);
    Z72_RUN(test_subject_af_follow_edges);
    Z72_RUN(test_subject_af_visual_edges);
    Z72_RUN(test_people_parallel_all_layers_and_guards);
    return Z72_TEST_SUMMARY();
}
