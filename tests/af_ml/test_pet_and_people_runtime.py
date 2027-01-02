# SPDX-License-Identifier: MIT
"""Red -> Green tests for Pet AF & People AF Master runtime:
- Item 5b: pet_af/pet.c worker() 0 Hz task_wake.h blocking wait (signaled from supplement()/capture())
           AND zero 0x1063c7d5 property DB reads inside snapshot_current() during Slave wait.
- Item 7b: pet_af/pet.c supplement() releases result_lock and uses cached 32-bit word crop during tracking.
- Item 7c: people_af/people.c apply()/locate() releases slot->busy and uses cached 32-bit word crop during tracking.
"""

from __future__ import annotations

from pathlib import Path
import re
import sys
import tempfile
import unittest

TESTS_DIR = Path(__file__).resolve().parents[1]
REPO_ROOT = TESTS_DIR.parent
if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))

import run_tests  # noqa: E402


TASK_WAKE_MOCK_H = r"""
#ifndef Z72_TASK_WAKE_H
#define Z72_TASK_WAKE_H
#include "z72.h"
#define Z72_WAKE_FOREVER 0xffffffffu
struct z72_task_wake { z72_u32 event; };
static inline int z72_task_wake_init(struct z72_task_wake *w)
{
    if (!w) return 0;
    if ((int)__atomic_load_n(&w->event,__ATOMIC_ACQUIRE)<=0) {
        ((void (*)(z72_u32 *))harness_call(0x10361083u))(&w->event);
        __atomic_thread_fence(__ATOMIC_RELEASE);
    }
    return (int)__atomic_load_n(&w->event,__ATOMIC_ACQUIRE)>0;
}
static inline void z72_task_wake_signal(struct z72_task_wake *w)
{
    if (!w || (int)__atomic_load_n(&w->event,__ATOMIC_ACQUIRE)<=0) return;
    ((void (*)(z72_u32 *,z72_u32))harness_call(0x103610cdu))(&w->event,1u);
}
static inline int z72_task_wake_wait(struct z72_task_wake *w,z72_u32 timeout_ms)
{
    if (!w || (int)__atomic_load_n(&w->event,__ATOMIC_ACQUIRE)<=0) {
        z72_u32 delay=timeout_ms==Z72_WAKE_FOREVER || timeout_ms>50u ? 50u : timeout_ms;
        if (delay) ((void (*)(z72_u32))harness_call(0x103dc539u))(delay);
        return 0;
    }
    z72_u32 bits=0;
    int woke;
    if (timeout_ms==Z72_WAKE_FOREVER) {
        ((void (*)(z72_u32 *,z72_u32,z72_u32 *))harness_call(0x103610dbu))(&w->event,1u,&bits);
        woke=(bits&1u)!=0;
    } else {
        woke=((int (*)(z72_u32 *,z72_u32,z72_u32 *,z72_u32))harness_call(0x10361117u))(
            &w->event,1u,&bits,timeout_ms)!=0 && (bits&1u)!=0;
    }
    if (woke) ((void (*)(z72_u32 *,z72_u32))harness_call(0x103610d3u))(&w->event,1u);
    return woke;
}
#endif
"""

PET_HARNESS_C = r"""
/* SPDX-License-Identifier: MIT */
#include "z72_test.h"
#include "z72.h"

static void *harness_call(z72_u32 addr);
static volatile z72_u32 *harness_word(z72_u32 addr);
struct subject_plane;
static z72_u32 harness_get_pet_lock(void);
static void harness_on_pet_track(z72_u32 lock_val, const struct subject_plane *frame);

/* Count every call to 0x1063c7d5 property DB! */
static uint32_t g_prop_db_reads = 0;
static z72_u32 g_selector_bank = 0;
static z72_u32 g_pet_mode_epoch = 5u; /* odd/nonzero = enabled */
static volatile int g_worker_stop = 0;
static int g_worker_waits = 0, g_worker_max_waits = 2;
static int g_peer_infer_calls = 0;
static int g_peer_poll_iters = 10;

/* Mocked job / face output */
static z72_u32 g_face_write_calls = 0;
static unsigned g_face_write_x = 0, g_face_write_y = 0, g_face_write_w = 0, g_face_write_h = 0;
static const unsigned char *g_input_image = NULL;

/* Tracking observer */
static int g_track_calls = 0;
static z72_u32 g_track_lock_val = 99u;
static const unsigned char *g_track_plane_ptr = NULL;
static int g_track_plane_w = 0;

static z72_u32 mock_prop_read(z72_u32 id)
{
    g_prop_db_reads++;
    switch (id) {
    case 0x168cu: return g_selector_bank;
    case 0x56bu: case 0xc29u: return 2u; /* AF-C */
    case 0x56cu: case 0xc2au: return 6u; /* AUTO */
    case 0x58au: case 0x58bu: case 0xc3bu: case 0xc3cu: return 2u; /* ANIMALS */
    default: return 0u;
    }
}
static z72_u32 mock_tick(void) { return z72_mock_rtos.now_ms; }
static void mock_sleep(z72_u32 ms)
{
    z72_mock_rtos_sleep(ms);
    if (++g_worker_waits >= g_worker_max_waits) g_worker_stop = 1;
}
static void mock_event_create(z72_u32 *ev) { *ev = (z72_u32)z72_mock_event_create(0u); }
static void mock_event_set(z72_u32 *ev, z72_u32 bits) { z72_mock_event_set((int)*ev, bits); }
static void mock_event_clear(z72_u32 *ev, z72_u32 bits) { z72_mock_event_clear_bits((int)*ev, bits); }
static void mock_event_wait_forever(z72_u32 *ev, z72_u32 bits, z72_u32 *out)
{
    z72_mock_event_wait((int)*ev, bits, 1, 0u, out);
    if (++g_worker_waits >= g_worker_max_waits) g_worker_stop = 1;
}
static int mock_event_wait_timed(z72_u32 *ev, z72_u32 bits, z72_u32 *out, z72_u32 ms)
{
    int rc = z72_mock_event_wait((int)*ev, bits, 0, ms, out);
    if (++g_worker_waits >= g_worker_max_waits) g_worker_stop = 1;
    return rc == Z72_MOCK_RTOS_E_OK;
}

static void *harness_call(z72_u32 addr)
{
    switch (addr) {
    case 0x1063c7d5u: return (void *)mock_prop_read;
    case 0x1062e59du: return (void *)mock_tick;
    case 0x103dc539u: return (void *)mock_sleep;
    case 0x10361083u: return (void *)mock_event_create;
    case 0x103610cdu: return (void *)mock_event_set;
    case 0x103610d3u: return (void *)mock_event_clear;
    case 0x103610dbu: return (void *)mock_event_wait_forever;
    case 0x10361117u: return (void *)mock_event_wait_timed;
    default: return (void *)mock_tick;
    }
}

static volatile z72_u32 *harness_word(z72_u32 a)
{
    return (volatile z72_u32 *)(uintptr_t)a;
}

#include "pet_under_test.c"

static z72_u32 harness_get_pet_lock(void) { return __atomic_load_n(&result_lock, __ATOMIC_ACQUIRE); }

/* Stubs for pet.c dependencies — note pet_af_enabled_epoch / z72_face_focus / z72_face_area
 * mirror real menu.c & subject_af_face.c property DB calls! */
z72_u32 pet_af_enabled_epoch(void)
{
    (void)mock_prop_read(0x168cu); /* mirrors z72_af_bank() */
    return g_pet_mode_epoch;
}
z72_u32 pet_af_mode(void) { return g_pet_mode_epoch & 3u; }
int pet_af_poll_current(z72_u32 focus, z72_u32 epoch)
{
    /* Exact mirror of menu.c pet_af_poll_current: zero property DB calls! */
    z72_u32 bank = focus >> 8;
    return bank <= 1u && bank == g_selector_bank && epoch == g_pet_mode_epoch;
}
z72_u32 z72_face_focus(void)
{
    z72_u32 bank = mock_prop_read(0x168cu);
    z72_u32 focus = mock_prop_read(bank ? 0xc29u : 0x56bu);
    return (bank << 8) | focus;
}
z72_u32 z72_face_area(z72_u32 focus, unsigned subject)
{
    (void)subject;
    z72_u32 bank = focus >> 8;
    z72_u32 area = mock_prop_read(bank ? 0xc2au : 0x56cu);
    (void)mock_prop_read(bank ? 0xc3cu : 0x58bu);
    return area;
}
static int g_use_roi_override;
static struct z72_subject_af_roi g_face_roi_override;
const unsigned char *z72_face_input(z72_u32 job, z72_u32 focus, z72_u32 area,
                                    struct z72_subject_af_roi *roi, z72_u32 *height)
{
    (void)job; (void)focus; (void)area;
    *roi = g_use_roi_override ? g_face_roi_override
        : (struct z72_subject_af_roi){0u, 0u, Z72_SUBJECT_AF_WIDTH, Z72_SUBJECT_AF_HEIGHT};
    *height = Z72_SUBJECT_AF_HEIGHT;
    return g_input_image;
}
void z72_face_copy_luma(unsigned char *out, const unsigned char *img, z72_u32 h)
{
    memcpy(out, img, h * Z72_SUBJECT_AF_WIDTH);
}
void z72_face_write(z72_u32 job, unsigned x, unsigned y, unsigned w, unsigned h)
{
    (void)job;
    g_face_write_calls++;
    g_face_write_x = x; g_face_write_y = y; g_face_write_w = w; g_face_write_h = h;
}
int z72_face_stage_ready(unsigned s) { (void)s; return 1; }
void z72_face_stage_register(unsigned s, void (*fn)(z72_u32, z72_u32, z72_u32)) { (void)s; (void)fn; }
int z72_subject_af_start_task(struct z72_subject_af_task *t, unsigned a, void (*e)(void *))
{
    (void)a; (void)e;
    t->started = 1;
    return 1;
}
static int g_peer_infer_rc = 1;
static z72_u32 g_peer_hit_x = 192u, g_peer_hit_y = 128u;
int z72_pet_af_peer_infer(const unsigned char *frame, const struct z72_subject_af_roi *roi,
                          uint32_t epoch, uint32_t mode, int (*is_cur)(uint32_t),
                          struct z72_subject_af_hit *hit)
{
    (void)frame; (void)roi; (void)mode;
    g_peer_infer_calls++;
    /* Simulate Slave wait polling snapshot_current() every 5ms for 50ms (10 polls). */
    for (int i = 0; i < g_peer_poll_iters; ++i) {
        if (!is_cur(epoch)) return -1;
    }
    if (!g_peer_infer_rc) return 0;
    *hit = (struct z72_subject_af_hit){
        (uint16_t)(((g_peer_hit_x << 16) + 192u) / Z72_SUBJECT_AF_WIDTH),
        (uint16_t)(((g_peer_hit_y << 16) + 128u) / Z72_SUBJECT_AF_HEIGHT),
        6827u, 10240u
    };
    return 1;
}
void z72_pet_af_peer_timing(struct z72_diagnostic_log *l) { (void)l; }
void z72_diagnostics_u32(struct z72_diagnostic_log *l, const char *k, z72_u32 v) { (void)l; (void)k; (void)v; }
void z72_diagnostics_text(struct z72_diagnostic_log *l, const char *k, const char *v) { (void)l; (void)k; (void)v; }

static void harness_on_pet_track(z72_u32 lock_val, const struct subject_plane *frame)
{
    g_track_calls++;
    g_track_lock_val = lock_val;
    g_track_plane_ptr = frame->pixels;
    g_track_plane_w = frame->width;
}

static void reset_pet_state(void)
{
    z72_mock_rtos_reset();
    z72_mock_rtos.now_ms = 1000u;
    g_prop_db_reads = 0;
    g_selector_bank = 0;
    g_pet_mode_epoch = 5u;
    g_worker_stop = 0;
    g_worker_waits = 0;
    g_worker_max_waits = 2;
    g_peer_infer_calls = 0;
    g_face_write_calls = 0;
    g_track_calls = 0;
    g_track_lock_val = 99u;
    g_track_plane_ptr = NULL;
    g_track_plane_w = 0;
    snapshot_state = IDLE;
    result_lock = 0;
    native_generation = 0;
    last_tick = 0;
    last_epoch = 0;
    memset(&snapshot, 0, sizeof(snapshot));
    memset(&recent, 0, sizeof(recent));
    memset(&task, 0, sizeof(task));
    harness_reset_pet_extra();
    pet_af_install();
}

static _Alignas(64) unsigned char g_img0[Z72_SUBJECT_AF_WIDTH * Z72_SUBJECT_AF_HEIGHT];
static _Alignas(64) unsigned char g_img1[Z72_SUBJECT_AF_WIDTH * Z72_SUBJECT_AF_HEIGHT];

static void init_pet_images(void)
{
    for (unsigned y = 0; y < Z72_SUBJECT_AF_HEIGHT; ++y) {
        for (unsigned x = 0; x < Z72_SUBJECT_AF_WIDTH; ++x) {
            unsigned v = ((x * 19u + y * 23u) ^ ((x >> 2) * 37u)) & 0xffu;
            if (x >= 164 && x < 220 && y >= 100 && y < 156)
                v = (((x - 192) * (x - 192) + (y - 128) * (y - 128)) < 225) ? 235u : 25u;
            g_img0[y * Z72_SUBJECT_AF_WIDTH + x] = (unsigned char)v;
        }
    }
    for (unsigned y = 0; y < Z72_SUBJECT_AF_HEIGHT; ++y) {
        for (unsigned x = 0; x < Z72_SUBJECT_AF_WIDTH; ++x) {
            int sx = (int)x - 3, sy = (int)y + 2;
            if (sx < 0) sx = 0;
            if (sx >= Z72_SUBJECT_AF_WIDTH) sx = Z72_SUBJECT_AF_WIDTH - 1;
            if (sy < 0) sy = 0;
            if (sy >= Z72_SUBJECT_AF_HEIGHT) sy = Z72_SUBJECT_AF_HEIGHT - 1;
            g_img1[y * Z72_SUBJECT_AF_WIDTH + x] = g_img0[sy * Z72_SUBJECT_AF_WIDTH + sx];
        }
    }
}

/* ---- Item 5b-1: pet.c worker() blocks at 0 Hz when idle & wakes immediately on supplement() ---- */
static void wake_pet_on_wait(int id, uint32_t bits, int forever, uint32_t ms, uint32_t idx, void *ctx)
{
    (void)id; (void)bits; (void)forever; (void)ms; (void)ctx;
    if (idx == 0u) {
        static _Alignas(4) unsigned char job[0x200];
        static _Alignas(4) z72_u32 hdr[4] = {0, 0x200u, 0, 0};
        memset(job, 0, sizeof(job));
        *(z72_u32 *)(job + 0x0cu) = (z72_u32)(uintptr_t)hdr;
        g_input_image = g_img0;
        supplement((z72_u32)(uintptr_t)job, 2u, 6u);
    }
}

Z72_TEST(test_5b_pet_worker_zero_hz_and_wake)
{
    init_pet_images();
    reset_pet_state();

    /* Idle worker (even with pet_af enabled!): 0 sleeps, 0 property DB reads, blocks forever! */
    g_worker_max_waits = 2;
    worker(NULL);
    Z72_ASSERT_EQ(z72_mock_rtos.sleep_calls, 0u);
    Z72_ASSERT_EQ(g_prop_db_reads, 0u);
    Z72_ASSERT_GE(z72_mock_rtos.event_wait_forever_calls, 1u);

    /* Wakes immediately when supplement() captures a frame! */
    reset_pet_state();
    z72_mock_rtos.on_wait_block = wake_pet_on_wait;
    g_worker_max_waits = 2;
    worker(NULL);
    Z72_ASSERT_EQ(z72_mock_rtos.sleep_calls, 0u);
    Z72_ASSERT_GE(z72_mock_rtos.event_set_calls, 1u);
    Z72_ASSERT_EQ(g_peer_infer_calls, 1);

    /* Confirmed EMA smoothing (L125-137) and single-frame miss grace (L140-141). */
    reset_pet_state();
    recent.valid = 1;
    recent.confirmed = 0;
    recent.box = (struct z72_subject_af_box){192u, 128u, 40u, 40u};
    recent.sample = (struct pet_sample){
        .roi = {0u, 0u, Z72_SUBJECT_AF_WIDTH, Z72_SUBJECT_AF_HEIGHT},
        .epoch = g_pet_mode_epoch, .focus = 2u, .area = 6u, .tick = 1000u, .height = Z72_SUBJECT_AF_HEIGHT
    };
    g_peer_hit_x = 198u; g_peer_hit_y = 132u;
    static _Alignas(4) unsigned char job[0x200];
    static _Alignas(4) z72_u32 hdr[4] = {0, 0x200u, 0, 0};
    memset(job, 0, sizeof(job));
    *(z72_u32 *)(job + 0x0cu) = (z72_u32)(uintptr_t)hdr;
    g_input_image = g_img0;
    z72_mock_rtos.now_ms = 1020u;
    supplement((z72_u32)(uintptr_t)job, 2u, 6u);
    g_worker_max_waits = 1;
    worker(NULL);
    Z72_ASSERT_EQ(recent.confirmed, 1);

    /* Trigger single-frame miss grace by returning no peer hit. */
    g_peer_infer_rc = 0;
    z72_mock_rtos.now_ms = 1050u;
    supplement((z72_u32)(uintptr_t)job, 2u, 6u);
    g_worker_max_waits = 1;
    worker(NULL);
    Z72_ASSERT_EQ(recent.confirmed, 1);
    g_peer_infer_rc = 1;
}

/* ---- Item 5b-2: snapshot_current() must NOT call 0x1063c7d5 property DB during Slave wait ---- */
Z72_TEST(test_5b_pet_snapshot_current_zero_prop_db_reads)
{
    reset_pet_state();
    snapshot = (struct pet_sample){
        .roi = {0u, 0u, Z72_SUBJECT_AF_WIDTH, Z72_SUBJECT_AF_HEIGHT},
        .epoch = g_pet_mode_epoch, .native_generation = 0u,
        .focus = 2u, .area = 6u, .tick = 1000u, .height = Z72_SUBJECT_AF_HEIGHT
    };
    g_prop_db_reads = 0;
    for (int i = 0; i < 10; ++i) {
        Z72_ASSERT_EQ(snapshot_current(g_pet_mode_epoch), 1);
    }
    /* Unfixed calls 0x1063c7d5 5 times per poll = 50 reads; fixed = 0 reads! */
    Z72_ASSERT_EQ(g_prop_db_reads, 0u);
}

/* ---- Item 7b: pet.c supplement() unlocks result_lock & uses cached crop during tracking ---- */
Z72_TEST(test_7b_pet_supplement_unlocks_and_cached_crop)
{
    init_pet_images();
    reset_pet_state();

    /* Seed a confirmed recent pet result from g_img0 centered at (192, 128). */
    recent.sample = (struct pet_sample){
        .roi = {0u, 0u, Z72_SUBJECT_AF_WIDTH, Z72_SUBJECT_AF_HEIGHT},
        .epoch = g_pet_mode_epoch, .native_generation = 0u,
        .focus = 2u, .area = 6u, .tick = 1000u, .height = Z72_SUBJECT_AF_HEIGHT
    };
    recent.box = (struct z72_subject_af_box){192u, 128u, 40u, 40u};
    recent.patch.x = 192; recent.patch.y = 128; recent.patch.side = 40;
    const struct subject_plane p0 = {g_img0, Z72_SUBJECT_AF_WIDTH, Z72_SUBJECT_AF_HEIGHT};
    Z72_ASSERT_EQ(subject_patch_sample_in(&p0, 192, 128, 40, recent.patch.pixels), 1);
    recent.valid = 1;
    recent.confirmed = 1;

    /* Compute direct reference match on shifted g_img1. */
    const struct subject_plane p1 = {g_img1, Z72_SUBJECT_AF_WIDTH, Z72_SUBJECT_AF_HEIGHT};
    struct subject_patch_match ref_match;
    Z72_ASSERT_EQ(subject_patch_track_in(&p1, &recent.patch, 0, 0, 0, 8, &ref_match), 1);

    /* Run supplement() on g_img1 -> must unlock result_lock & track on small cached crop! */
    static _Alignas(4) unsigned char job[0x200];
    static _Alignas(4) z72_u32 hdr[4] = {0, 0x200u, 0, 0};
    memset(job, 0, sizeof(job));
    *(z72_u32 *)(job + 0x0cu) = (z72_u32)(uintptr_t)hdr;
    g_input_image = g_img1;
    z72_mock_rtos.now_ms = 1020u;
    g_track_calls = 0;
    g_track_lock_val = 99u;
    g_track_plane_ptr = NULL;
    g_track_plane_w = 0;

    supplement((z72_u32)(uintptr_t)job, 2u, 6u);

    Z72_ASSERT_EQ(g_track_calls, 1);
    Z72_ASSERT_EQ(g_track_lock_val, 0u);
    Z72_ASSERT_PTR_NE(g_track_plane_ptr, g_img1);
    Z72_ASSERT_LT(g_track_plane_w, Z72_SUBJECT_AF_WIDTH);
    Z72_ASSERT_EQ(g_face_write_calls, 1u);
    Z72_ASSERT_EQ(g_face_write_x, (unsigned)ref_match.x);
    Z72_ASSERT_EQ(g_face_write_y, (unsigned)ref_match.y);

    /* Flat image triggers skip_track (L211). */
    static _Alignas(4) unsigned char flat_img[Z72_SUBJECT_AF_WIDTH * Z72_SUBJECT_AF_HEIGHT];
    memset(flat_img, 100, sizeof(flat_img));
    memset(job, 0, sizeof(job));
    *(z72_u32 *)(job + 0x0cu) = (z72_u32)(uintptr_t)hdr;
    g_input_image = flat_img;
    z72_mock_rtos.now_ms = 1040u;
    supplement((z72_u32)(uintptr_t)job, 2u, 6u);
    Z72_ASSERT_EQ(skip_track, 1u);

    /* Out-of-bounds match relative to ROI triggers skip_bounds (L216). */
    memset(job, 0, sizeof(job));
    *(z72_u32 *)(job + 0x0cu) = (z72_u32)(uintptr_t)hdr;
    g_input_image = g_img1;
    g_face_roi_override = (struct z72_subject_af_roi){0u, 0u, 10u, 10u};
    recent.sample.roi = g_face_roi_override;
    g_use_roi_override = 1;
    z72_mock_rtos.now_ms = 1060u;
    supplement((z72_u32)(uintptr_t)job, 2u, 6u);
    g_use_roi_override = 0;
    Z72_ASSERT_GE(skip_bounds, 1u);
}

int main(void)
{
    Z72_RUN(test_5b_pet_worker_zero_hz_and_wake);
    Z72_RUN(test_5b_pet_snapshot_current_zero_prop_db_reads);
    Z72_RUN(test_7b_pet_supplement_unlocks_and_cached_crop);
    return Z72_TEST_SUMMARY();
}
"""

PEOPLE_HARNESS_C = r"""
/* SPDX-License-Identifier: MIT */
#define Z72_BIRD_S4 1
#include "z72_test.h"
#include "z72.h"

static void *harness_call(z72_u32 addr);
static volatile z72_u32 *harness_word(z72_u32 addr);
static const volatile unsigned char *harness_byte(z72_u32 addr);
struct subject_plane;
static z72_u32 harness_get_people_busy(void);
static void harness_on_people_track(z72_u32 slot_busy, const struct subject_plane *frame);

static int g_track_calls = 0;
static z72_u32 g_track_busy_val = 99u;
static const unsigned char *g_track_plane_ptr = NULL;
static int g_track_plane_w = 0;
static unsigned g_face_write_calls = 0, g_face_write_x = 0, g_face_write_y = 0;

static void mock_memcpy(void *d, const void *s, z72_u32 n) { memcpy(d, s, n); }
static z72_u32 mock_tick(void) { return z72_mock_rtos.now_ms; }
static void mock_noop(void) {}
static void *harness_call(z72_u32 addr)
{
    if (addr == 0x10360f44u) return (void *)mock_memcpy;
    if (addr == 0x1062e59du) return (void *)mock_tick;
    return (void *)mock_noop;
}
static volatile z72_u32 *harness_word(z72_u32 a) { return (volatile z72_u32 *)(uintptr_t)a; }
static const volatile unsigned char *harness_byte(z72_u32 a) { return (const volatile unsigned char *)(uintptr_t)a; }

#include "people_under_test.c"

static z72_u32 harness_get_people_busy(void) { return __atomic_load_n(&search.results[0].busy, __ATOMIC_ACQUIRE); }

z72_u32 people_af_enabled_epoch(void) { return 3u; }
int people_af_poll_current(z72_u32 f, z72_u32 e) { (void)f; return e == 3u; }
z72_u32 z72_face_focus(void) { return 2u; }
z72_u32 z72_face_area(z72_u32 f, unsigned s) { (void)f; (void)s; return Z72_SUBJECT_AF_WIDE; }
const unsigned char *z72_face_input(z72_u32 j, z72_u32 f, z72_u32 a, struct z72_subject_af_roi *r, z72_u32 *h)
{ (void)j; (void)f; (void)a; (void)r; (void)h; return NULL; }
void z72_face_copy_luma(unsigned char *o, const unsigned char *i, z72_u32 h) { memcpy(o, i, h * 384u); }
void z72_face_write(z72_u32 job, unsigned x, unsigned y, unsigned w, unsigned h)
{
    (void)job; (void)w; (void)h;
    g_face_write_calls++; g_face_write_x = x; g_face_write_y = y;
}
int z72_face_stage_ready(unsigned s) { (void)s; return 1; }
void z72_face_stage_register(unsigned s, void (*fn)(z72_u32, z72_u32, z72_u32)) { (void)s; (void)fn; }
int z72_subject_af_start_task(struct z72_subject_af_task *t, unsigned a, void (*e)(void *))
{ (void)a; (void)e; t->started = 1; return 1; }
int z72_subject_af_peer_infer_with_data(enum z72_subject_af_model m, const unsigned char *f,
    const struct z72_subject_af_roi *r, uint32_t e, uint32_t d, int (*c)(uint32_t), struct z72_subject_af_hit *h)
{ (void)m; (void)f; (void)r; (void)e; (void)d; (void)c; (void)h; return -1; }
enum z72_eye_route z72_people_eye_try(const struct z72_people_eye_input *i, const struct z72_subject_af_roi *r,
    uint32_t e, int (*c)(uint32_t), struct z72_subject_af_work *w)
{ (void)i; (void)r; (void)e; (void)c; (void)w; return Z72_EYE_LOCAL; }
const struct z72_subject_af_work *z72_subject_af_people_work(void) { static struct z72_subject_af_work w; return &w; }
void z72_diagnostics_u32(struct z72_diagnostic_log *l, const char *k, z72_u32 v) { (void)l; (void)k; (void)v; }
void z72_diagnostics_text(struct z72_diagnostic_log *l, const char *k, const char *v) { (void)l; (void)k; (void)v; }

static void harness_on_people_track(z72_u32 slot_busy, const struct subject_plane *frame)
{
    g_track_calls++;
    g_track_busy_val = slot_busy;
    g_track_plane_ptr = frame->pixels;
    g_track_plane_w = frame->width;
}

Z72_TEST(test_7c_people_apply_locate_unlocks_and_cached_crop)
{
    static _Alignas(64) unsigned char img0[FACE_IMAGE_WIDTH * FACE_IMAGE_HEIGHT];
    static _Alignas(64) unsigned char img1[FACE_IMAGE_WIDTH * FACE_IMAGE_HEIGHT];
    for (unsigned y = 0; y < FACE_IMAGE_HEIGHT; ++y) {
        for (unsigned x = 0; x < FACE_IMAGE_WIDTH; ++x) {
            unsigned v = ((x * 23u + y * 17u) ^ ((x >> 2) * 31u)) & 0xffu;
            if (x >= 164 && x < 220 && y >= 100 && y < 156)
                v = (((x - 192) * (x - 192) + (y - 128) * (y - 128)) < 225) ? 240u : 20u;
            img0[y * FACE_IMAGE_WIDTH + x] = (unsigned char)v;
        }
    }
    for (unsigned y = 0; y < FACE_IMAGE_HEIGHT; ++y) {
        for (unsigned x = 0; x < FACE_IMAGE_WIDTH; ++x) {
            int sx = (int)x - 3, sy = (int)y + 2;
            if (sx < 0) sx = 0;
            if (sx >= FACE_IMAGE_WIDTH) sx = FACE_IMAGE_WIDTH - 1;
            if (sy < 0) sy = 0;
            if (sy >= FACE_IMAGE_HEIGHT) sy = FACE_IMAGE_HEIGHT - 1;
            img1[y * FACE_IMAGE_WIDTH + x] = img0[sy * FACE_IMAGE_WIDTH + sx];
        }
    }

    z72_mock_rtos_reset();
    z72_mock_rtos.now_ms = 1000u;
    memset(&search, 0, sizeof(search));
    memset(&detail, 0, sizeof(detail));
    generation = 1u;

    /* Populate published search result for Wide-area head tracking (non-native face). */
    struct people_result *res = &search.results[0].value;
    res->sample = (struct people_sample){
        .box = {192u, 128u, 36u, 36u, 0},
        .roi = {0u, 0u, FACE_IMAGE_WIDTH, FACE_IMAGE_HEIGHT},
        .known_x = -1, .known_y = -1,
        .epoch = 3u, .focus = 2u, .area = Z72_SUBJECT_AF_WIDE,
        .tick = 1000u, .is_face = 0u, .generation = 1u, .height = FACE_IMAGE_HEIGHT,
    };
    res->valid = 1u;
    Z72_ASSERT_EQ(patch(img0, &res->sample.box, FACE_IMAGE_HEIGHT, res->patch), 1);
    seed_head(img0, res);
    Z72_ASSERT_GT(res->seed.side, 0);
    search.published = 0u;

    /* Direct reference match on shifted img1. */
    const struct subject_plane p1 = {img1, FACE_IMAGE_WIDTH, FACE_IMAGE_HEIGHT};
    struct subject_patch_match ref_match;
    Z72_ASSERT_EQ(subject_patch_track_in(&p1, &res->seed, 0, 0, 0, 8, &ref_match), 1);

    /* Run apply() on img1 -> slot->busy MUST be 0 during tracking & tracking MUST use cached crop! */
    static _Alignas(4) unsigned char job[0x240];
    memset(job, 0, sizeof(job));
    struct people_sample sample = res->sample;
    sample.tick = 1020u;

    g_track_calls = 0;
    g_track_busy_val = 99u;
    g_track_plane_ptr = NULL;
    g_track_plane_w = 0;
    g_face_write_calls = 0;

    apply((z72_u32)(uintptr_t)job, img1, &sample, 0);

    Z72_ASSERT_EQ(g_track_calls, 1);
    Z72_ASSERT_EQ(g_track_busy_val, 0u);
    Z72_ASSERT_PTR_NE(g_track_plane_ptr, img1);
    Z72_ASSERT_LT(g_track_plane_w, FACE_IMAGE_WIDTH);
    Z72_ASSERT_EQ(g_face_write_calls, 1u);
    Z72_ASSERT_EQ(g_face_write_x, (unsigned)ref_match.x);
    Z72_ASSERT_EQ(g_face_write_y, (unsigned)ref_match.y);
}

Z72_TEST(test_people_localize_and_portrait_refresh)
{
    static _Alignas(4) unsigned char dark_img[FACE_IMAGE_WIDTH * FACE_IMAGE_HEIGHT];
    for (unsigned y = 0; y < FACE_IMAGE_HEIGHT; ++y) {
        for (unsigned x = 0; x < FACE_IMAGE_WIDTH; ++x) {
            dark_img[y * FACE_IMAGE_WIDTH + x] = (unsigned char)((x + y) & 31u);
        }
    }
    z72_mock_rtos_reset();
    z72_mock_rtos.now_ms = 1000u;
    memset(&search, 0, sizeof(search));
    memset(&detail, 0, sizeof(detail));
    generation = 1u;
    local_busy = 0u;

    struct people_result next;
    memset(&next, 0, sizeof(next));
    next.sample = (struct people_sample){
        .box = {192u, 128u, 40u, 40u, 0},
        .roi = {0u, 0u, FACE_IMAGE_WIDTH, FACE_IMAGE_HEIGHT},
        .known_x = -1, .known_y = -1,
        .epoch = 3u, .focus = 2u, .area = Z72_SUBJECT_AF_WIDE,
        .tick = 1000u, .is_face = 1u, .generation = 1u, .height = FACE_IMAGE_HEIGHT,
    };
    /* Exercise portrait_refresh with dark scene (gain != 256 -> portrait_curve) and localize (is_face=1 -> eye_try). */
    portrait_refresh(&detail, &next, dark_img);
    Z72_ASSERT_EQ(local_busy, 0u);
    (void)localize(&detail, &next, dark_img, 0);
}

int main(void)
{
    Z72_RUN(test_7c_people_apply_locate_unlocks_and_cached_crop);
    Z72_RUN(test_people_localize_and_portrait_refresh);
    return Z72_TEST_SUMMARY();
}
"""


class TestPetAndPeopleRuntime(unittest.TestCase):
    def test_item5b_and_7b_pet_runtime(self) -> None:
        import z72_host_harness

        toolchain = run_tests.detect_host_toolchain(default_arch="i686")
        with tempfile.TemporaryDirectory(prefix="z72-pet-rt-") as tmp:
            work = Path(tmp)
            z72_host_harness.write_wrapped_source(
                "extensions/sdk/core/task_wake.h",
                work / "task_wake.h",
                transforms=[
                    (addr, f"harness_call({addr})")
                    for addr in (
                        "0x10361083u", "0x103610cdu", "0x103610dbu",
                        "0x10361117u", "0x103610d3u", "0x103dc539u",
                    )
                ],
            )
            z72_host_harness.write_wrapped_source(
                "extensions/sdk/core/subject_af.h",
                work / "subject_af.h",
                transforms=[(
                    "static inline z72_u32 z72_subject_af_tick(void) { return ((z72_u32 (*)(void))0x1062e59du)(); }",
                    "static inline z72_u32 z72_subject_af_tick(void) { return ((z72_u32 (*)(void))harness_call(0x1062e59du))(); }",
                )],
            )

            def _pet_extra(text: str) -> str:
                extra = []
                if re.search(r"\bworker_wake\b", text):
                    extra.append("worker_wake.event = 0;")
                if re.search(r"\bstatic\s+struct\s+z72_task_wake\s+wake\b", text):
                    extra.append("wake.event = 0;")
                return (
                    text
                    + "#undef subject_patch_track_in\n"
                    + "static void harness_reset_pet_extra(void) { " + " ".join(extra) + " }\n"
                )

            def _wrap_pet_track(text: str) -> str:
                return text.replace(
                    '#include "subject_af_match.h"',
                    '#include "subject_af_match.h"\n'
                    'static int pet_track_wrap(const struct subject_plane *frame,const struct subject_patch *patch,'
                    ' const unsigned char *anchor,int vx,int vy,int radius,struct subject_patch_match *best)'
                    ' { harness_on_pet_track(harness_get_pet_lock(), frame);'
                    ' return subject_patch_track_in(frame, patch, anchor, vx, vy, radius, best); }'
                    ' \n#define subject_patch_track_in pet_track_wrap',
                    1,
                )

            z72_host_harness.write_wrapped_source(
                "extensions/plugins/pet_af/pet.c",
                work / "pet_under_test.c",
                transforms=[
                    ("#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))", "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))"),
                    ("#define WORD(a) (*(volatile u32 *)(a))", "#define WORD(a) (*harness_word(a))"),
                    (
                        "static void worker(void *unused)\n{\n    (void)unused;\n    for (;;) {",
                        "static void worker(void *unused)\n{\n    (void)unused;\n    for (; !g_worker_stop;) {",
                    ),
                    _wrap_pet_track,
                    _pet_extra,
                ],
            )

            harness_file = work / "test_pet_rt_gen.c"
            harness_file.write_text(
                "/* z72-test: include=extensions/plugins/pet_af */\n" + PET_HARNESS_C,
                encoding="utf-8",
            )
            shim_cache = (
                run_tests.WindowsUcrtShimCache(toolchain, work)
                if toolchain.kind == "llvm-ucrt"
                else None
            )
            ok, _dt, out = run_tests.run_c_test(
                harness_file, toolchain, shim_cache, work, timeout=30, arch_override="i686"
            )
            self.assertTrue(ok, f"pet_af runtime test failed:\n{out}")

    def test_item7c_people_runtime(self) -> None:
        import z72_host_harness

        toolchain = run_tests.detect_host_toolchain(default_arch="i686")
        with tempfile.TemporaryDirectory(prefix="z72-people-rt-") as tmp:
            work = Path(tmp)
            z72_host_harness.write_wrapped_source(
                "extensions/sdk/core/subject_af.h",
                work / "subject_af.h",
                transforms=[(
                    "static inline z72_u32 z72_subject_af_tick(void) { return ((z72_u32 (*)(void))0x1062e59du)(); }",
                    "static inline z72_u32 z72_subject_af_tick(void) { return ((z72_u32 (*)(void))harness_call(0x1062e59du))(); }",
                )],
            )

            def _wrap_people_track(text: str) -> str:
                return text.replace(
                    '#include "subject_af_match.h"',
                    '#include "subject_af_match.h"\n'
                    'static int people_track_wrap(const struct subject_plane *frame,const struct subject_patch *patch,'
                    ' const unsigned char *anchor,int vx,int vy,int radius,struct subject_patch_match *best)'
                    ' { harness_on_people_track(harness_get_people_busy(), frame);'
                    ' return subject_patch_track_in(frame, patch, anchor, vx, vy, radius, best); }'
                    ' \n#define subject_patch_track_in people_track_wrap',
                    1,
                ) + "#undef subject_patch_track_in\n"

            z72_host_harness.write_wrapped_source(
                "extensions/plugins/people_af/people.c",
                work / "people_under_test.c",
                transforms=[
                    ("#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))", "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))"),
                    ("#define WORD(a) (*(volatile u32 *)(a))", "#define WORD(a) (*harness_word(a))"),
                    ("#define BYTE(a) (*(const volatile unsigned char *)(a))", "#define BYTE(a) (*harness_byte(a))"),
                    _wrap_people_track,
                ],
            )

            harness_file = work / "test_people_rt_gen.c"
            harness_file.write_text(
                "/* z72-test: include=extensions/plugins/people_af */\n"
                "/* z72-test: include=extensions/plugins/bird_af */\n" + PEOPLE_HARNESS_C,
                encoding="utf-8",
            )
            shim_cache = (
                run_tests.WindowsUcrtShimCache(toolchain, work)
                if toolchain.kind == "llvm-ucrt"
                else None
            )
            ok, _dt, out = run_tests.run_c_test(
                harness_file, toolchain, shim_cache, work, timeout=30, arch_override="i686"
            )
            self.assertTrue(ok, f"people_af runtime test failed:\n{out}")


if __name__ == "__main__":
    unittest.main()
