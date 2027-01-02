/* SPDX-License-Identifier: MIT */
/* z72-test: wrap-src=extensions/sdk/core/subject_af_slave.c strip-asm=1 guard-macros=CALL */
/* z72-test: flags=-DZ72_BIRD_S4 -DZ72_SUBJECT_AF_SLAVE -Wno-uninitialized -Wno-unused-variable -Wno-sign-compare -Wno-missing-field-initializers */
/* Host C tests for subject_af_slave.c and shared z72_subject_af_slave_ws cross-model switching + busy guard. */

#include "z72_mock_mmio.h"

#include <stddef.h>
#include <stdint.h>

/* Override slave_peer.h before subject_af_slave.c includes it so cache ops,
 * peer directory helpers, and inline asm stay host-safe without modifying production code. */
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
    Z72_SLAVE_WAKE_COMMAND = 0x5a373257u,
    Z72_SLAVE_WAKE_LUT = 0x5a373258u,
    Z72_SLAVE_WAKE_MERGE = 0x5a373259u
};
static uint32_t g_slave_clean_bytes, g_slave_inval_bytes;
static inline void z72_slave_peer_clean(const volatile void *data, uint32_t bytes)
{
    g_slave_clean_bytes += bytes;
    z72_mock_cache_record(Z72_CACHE_OP_CLEAN, (uintptr_t)data);
}
static inline void z72_slave_peer_invalidate(const volatile void *data, uint32_t bytes)
{
    g_slave_inval_bytes += bytes;
    z72_mock_cache_record(Z72_CACHE_OP_INVALIDATE, (uintptr_t)data);
}

#include "slave.h"
#include "subject_af_peer.h"

/* Stubbed model dispatch records cross-model switches and exercises shared workspace. */
static uint32_t g_model_calls[Z72_SUBJECT_AF_MODEL_COUNT];
static int g_model_last_eye_req;
static uint32_t g_last_model_ran;
static int g_task_create_rc = 9;
static int g_task_create_calls;
static int g_task_create_fail_first;
static int g_task_start_rc;
static const void *g_last_task_desc;

static int mock_model_run(enum z72_subject_af_model m, const unsigned char *pixels,
                          const struct z72_subject_af_roi *roi, struct z72_subject_af_hit *hit)
{
    (void)pixels;
    g_model_calls[m]++;
    g_last_model_ran = m;
    /* Touch shared workspace so cross-model switches verify exclusive reuse. */
    memset(z72_subject_af_slave_ws, (int)(0x10u + (unsigned)m), 256u);
    if (m == Z72_SUBJECT_AF_PEOPLE) {
        g_model_last_eye_req = z72_people_eye_request(
            m, z72_subject_af_request()->source_tick);
        struct z72_subject_af_work w = {
            .tag = g_model_last_eye_req ? Z72_PEOPLE_EYES_REQUEST : 0x1111u,
            .rows = 12u, .assisted = 3u, .core_mask = 1u, .target = Z72_BIRD_HEAD
        };
        z72_subject_af_report_work(&w);
    } else if (m == Z72_SUBJECT_AF_BIRD) {
        struct z72_subject_af_work w = {
            .tag = Z72_BIRD_WORK_TAG, .rows = 4u, .assisted = 1u, .core_mask = 2u, .target = Z72_BIRD_HEAD
        };
        struct z72_subject_af_peer_eye eye = { .tag = Z72_BIRD_EYE_TAG, .dx = -4, .dy = 2, .side = 16 };
        z72_subject_af_report_work(&w);
        z72_subject_af_report_eye(&eye);
    }
    hit->x = (uint16_t)(roi->left + 10u);
    hit->y = (uint16_t)(roi->top + 12u);
    hit->width = 40u;
    hit->height = 32u;
    return (m == Z72_SUBJECT_AF_VEHICLE) ? 0 : 1;
}

static int model_bird(const unsigned char *p, const struct z72_subject_af_roi *r, struct z72_subject_af_hit *h)
{ return mock_model_run(Z72_SUBJECT_AF_BIRD, p, r, h); }
static int model_aircraft(const unsigned char *p, const struct z72_subject_af_roi *r, struct z72_subject_af_hit *h)
{ return mock_model_run(Z72_SUBJECT_AF_AIRCRAFT, p, r, h); }
static int model_vehicle(const unsigned char *p, const struct z72_subject_af_roi *r, struct z72_subject_af_hit *h)
{ return mock_model_run(Z72_SUBJECT_AF_VEHICLE, p, r, h); }
static int model_people(const unsigned char *p, const struct z72_subject_af_roi *r, struct z72_subject_af_hit *h)
{ return mock_model_run(Z72_SUBJECT_AF_PEOPLE, p, r, h); }
static int model_pet(const unsigned char *p, const struct z72_subject_af_roi *r, struct z72_subject_af_hit *h)
{ return mock_model_run(Z72_SUBJECT_AF_PET, p, r, h); }

__attribute__((visibility("hidden"))) z72_subject_af_infer *const
z72_subject_af_slave_models[Z72_SUBJECT_AF_MODEL_COUNT] = {
    [Z72_SUBJECT_AF_LOCAL] = 0,
    [Z72_SUBJECT_AF_BIRD] = model_bird,
    [Z72_SUBJECT_AF_AIRCRAFT] = model_aircraft,
    [Z72_SUBJECT_AF_VEHICLE] = model_vehicle,
    [Z72_SUBJECT_AF_PEOPLE] = model_people,
    [Z72_SUBJECT_AF_PET] = model_pet,
};

static int mock_tk_cre_tsk(const void *desc)
{
    g_last_task_desc = desc;
    g_task_create_calls++;
    if (g_task_create_fail_first && g_task_create_calls == 1) return -1;
    return g_task_create_rc;
}

static int mock_tk_sta_tsk(int id, z72_slave_u32 arg)
{
    (void)id; (void)arg;
    return g_task_start_rc;
}

static void *mock_slave_call(uintptr_t addr)
{
    if (addr == 0x1003bc3cu) return (void *)(uintptr_t)mock_tk_cre_tsk;
    if (addr == 0x1003c2f0u) return (void *)(uintptr_t)mock_tk_sta_tsk;
    return (void *)(uintptr_t)z72_mock_call_noop_;
}

#define CALL(a, r, ...) ((r (*)(__VA_ARGS__))mock_slave_call((uintptr_t)(a)))

#include "subject_af_slave.c"

static void reset_slave_state(void)
{
    z72_mock_mmio_reset_all();
    memset(&mailbox, 0, sizeof(mailbox));
    memset(g_model_calls, 0, sizeof(g_model_calls));
    memset(z72_subject_af_slave_ws, 0, 512u);
    z72_subject_af_slave_ws_busy = 0u;
    g_model_last_eye_req = -1;
    g_last_model_ran = 0u;
    g_task_create_rc = 9;
    g_task_create_calls = 0;
    g_task_create_fail_first = 0;
    g_task_start_rc = 0;
    g_last_task_desc = 0;
}

Z72_TEST(test_slave_cross_model_switch_and_eye_req)
{
    reset_slave_state();
    const struct z72_subject_af_roi full = { 0u, 0u, Z72_SUBJECT_AF_WIDTH, Z72_SUBJECT_AF_HEIGHT };
    const enum z72_subject_af_model order[] = {
        Z72_SUBJECT_AF_BIRD,
        Z72_SUBJECT_AF_PET,
        Z72_SUBJECT_AF_AIRCRAFT,
        Z72_SUBJECT_AF_VEHICLE,
        Z72_SUBJECT_AF_PEOPLE,
    };

    for (unsigned i = 0; i < sizeof(order) / sizeof(order[0]); ++i) {
        mailbox.request.sequence = i + 1u;
        mailbox.request.model = order[i];
        mailbox.request.roi = full;
        mailbox.request.source_tick = 100u + i;
        process_frame();
        Z72_ASSERT_EQ(mailbox.reply.sequence, i + 1u);
        Z72_ASSERT_EQ(g_model_calls[order[i]], 1u);
        Z72_ASSERT_EQ(g_last_model_ran, (uint32_t)order[i]);
        Z72_ASSERT_EQ(z72_subject_af_slave_ws[0], (unsigned char)(0x10u + (unsigned)order[i]));
        if (order[i] == Z72_SUBJECT_AF_VEHICLE) {
            Z72_ASSERT_EQ(mailbox.reply.found, 0u);
            Z72_ASSERT_EQ(mailbox.reply.inference_tag, Z72_SUBJECT_AF_TIMING_TAG);
        } else if (order[i] == Z72_SUBJECT_AF_AIRCRAFT || order[i] == Z72_SUBJECT_AF_PET) {
            Z72_ASSERT_EQ(mailbox.reply.found, 1u);
            Z72_ASSERT_EQ(mailbox.reply.inference_tag, Z72_SUBJECT_AF_TIMING_TAG);
        } else if (order[i] == Z72_SUBJECT_AF_BIRD) {
            Z72_ASSERT_EQ(mailbox.reply.found, 1u);
            Z72_ASSERT_EQ(mailbox.reply.inference_tag, 0u);
            Z72_ASSERT_EQ(mailbox.reply.work.tag, Z72_BIRD_WORK_TAG);
            Z72_ASSERT_EQ(mailbox.reply.eye.tag, Z72_BIRD_EYE_TAG);
        } else if (order[i] == Z72_SUBJECT_AF_PEOPLE) {
            Z72_ASSERT_EQ(mailbox.reply.found, 1u);
            Z72_ASSERT_EQ(g_model_last_eye_req, 0);
        }
    }

    /* People eyes request invalidates only the 2312-byte crop prefix. */
    z72_mock_cache_reset();
    g_slave_inval_bytes = 0u;
    mailbox.request.sequence = 10u;
    mailbox.request.model = Z72_SUBJECT_AF_PEOPLE;
    mailbox.request.source_tick = Z72_PEOPLE_EYES_REQUEST;
    process_frame();
    Z72_ASSERT_EQ(mailbox.reply.sequence, 10u);
    Z72_ASSERT_EQ(g_model_last_eye_req, 1);
    Z72_ASSERT_EQ(mailbox.reply.work.tag, Z72_PEOPLE_EYES_REQUEST);
    Z72_ASSERT_EQ(g_slave_inval_bytes,
                  sizeof(mailbox.request) + sizeof(struct z72_people_eye_input));
}

Z72_TEST(test_slave_busy_guard_and_roi_clipping)
{
    reset_slave_state();
    const struct z72_subject_af_roi valid = { 10u, 20u, 384u, 256u };

    /* Sequence 0 and duplicate sequence are ignored cleanly. */
    mailbox.request.sequence = 0u;
    process_frame();
    Z72_ASSERT_EQ(mailbox.reply.sequence, 0u);

    /* Busy guard blocks all models when People Core-1 helper still owns shared workspace. */
    z72_subject_af_slave_ws_busy = 1u;
    mailbox.request.sequence = 1u;
    mailbox.request.model = Z72_SUBJECT_AF_BIRD;
    mailbox.request.roi = valid;
    process_frame();
    Z72_ASSERT_EQ(mailbox.reply.sequence, 1u);
    Z72_ASSERT_EQ(mailbox.reply.found, 0u);
    Z72_ASSERT_EQ(g_model_calls[Z72_SUBJECT_AF_BIRD], 0u);

    /* Re-submitting same sequence is skipped without running model. */
    z72_subject_af_slave_ws_busy = 0u;
    process_frame();
    Z72_ASSERT_EQ(g_model_calls[Z72_SUBJECT_AF_BIRD], 0u);

    /* Out-of-range model ID and invalid/local model. */
    mailbox.request.sequence = 2u;
    mailbox.request.model = Z72_SUBJECT_AF_MODEL_COUNT + 3u;
    process_frame();
    Z72_ASSERT_EQ(mailbox.reply.found, 0u);
    Z72_ASSERT_EQ(mailbox.reply.sequence, 2u);

    mailbox.request.sequence = 3u;
    mailbox.request.model = Z72_SUBJECT_AF_LOCAL;
    process_frame();
    Z72_ASSERT_EQ(mailbox.reply.found, 0u);

    /* ROI clipping boundary checks: left==right, top==bottom, left>right, right>384, bottom>256. */
    const struct z72_subject_af_roi bad_rois[] = {
        { 10u, 20u, 10u, 40u },
        { 10u, 20u, 50u, 20u },
        { 60u, 20u, 50u, 40u },
        { 10u, 20u, 385u, 256u },
        { 10u, 20u, 384u, 257u },
    };
    for (unsigned i = 0; i < sizeof(bad_rois) / sizeof(bad_rois[0]); ++i) {
        mailbox.request.sequence = 10u + i;
        mailbox.request.model = Z72_SUBJECT_AF_PET;
        mailbox.request.roi = bad_rois[i];
        process_frame();
        Z72_ASSERT_EQ(mailbox.reply.sequence, 10u + i);
        Z72_ASSERT_EQ(mailbox.reply.found, 0u);
        Z72_ASSERT_EQ(g_model_calls[Z72_SUBJECT_AF_PET], 0u);
    }

    /* Exact maximum valid boundary (right==384, bottom==256) succeeds. */
    mailbox.request.sequence = 20u;
    mailbox.request.model = Z72_SUBJECT_AF_PET;
    mailbox.request.roi = (struct z72_subject_af_roi){ 383u, 255u, 384u, 256u };
    process_frame();
    Z72_ASSERT_EQ(mailbox.reply.found, 1u);
    Z72_ASSERT_EQ(g_model_calls[Z72_SUBJECT_AF_PET], 1u);
}

Z72_TEST(test_slave_main_abi_and_task_fallback)
{
    reset_slave_state();
    struct z72_slave_api bad_abi = { Z72_SLAVE_ABI + 1u, sizeof(bad_abi), Z72_SLAVE_TARGET };
    Z72_ASSERT_EQ(z72_main(&bad_abi), 1u);

    struct z72_slave_api bad_size = { Z72_SLAVE_ABI, sizeof(bad_size) - 1u, Z72_SLAVE_TARGET };
    Z72_ASSERT_EQ(z72_main(&bad_size), 1u);

    struct z72_slave_api bad_target = { Z72_SLAVE_ABI, sizeof(bad_target), 0x1234u };
    Z72_ASSERT_EQ(z72_main(&bad_target), 1u);

    /* First affinity-bound task create fails -> falls back to unbound_task. */
    struct z72_slave_api ok = { Z72_SLAVE_ABI, sizeof(ok), Z72_SLAVE_TARGET };
    g_task_create_fail_first = 1;
    g_task_create_rc = 5;
    Z72_ASSERT_EQ(z72_main(&ok), 0u);
    Z72_ASSERT_EQ(g_task_create_calls, 2);
    Z72_ASSERT_PTR_EQ(g_last_task_desc, &unbound_task);

    /* Both task creates fail -> returns 1. */
    reset_slave_state();
    g_task_create_rc = -1;
    Z72_ASSERT_EQ(z72_main(&ok), 1u);

    /* Task start fails -> returns 1. */
    reset_slave_state();
    g_task_create_rc = 3;
    g_task_start_rc = -1;
    Z72_ASSERT_EQ(z72_main(&ok), 1u);

    /* Wake stub helpers (non-ISP build). */
    z72_slave_wake_register_lut(4);
    z72_slave_wake_register_merge(5);
    Z72_ASSERT_EQ(z72_slave_wake_armed(), 0);
}

int main(void)
{
    Z72_RUN(test_slave_cross_model_switch_and_eye_req);
    Z72_RUN(test_slave_busy_guard_and_roi_clipping);
    Z72_RUN(test_slave_main_abi_and_task_fallback);
    return Z72_TEST_SUMMARY();
}
