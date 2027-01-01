/* SPDX-License-Identifier: MIT */
#ifndef Z72_PEOPLE_PARALLEL_H
#define Z72_PEOPLE_PARALLEL_H
#include "subject_af_slave_task.h"

/* Only the slave AF worker submits layers. The second core takes the lower
 * half. Finish each layer before reusing either side of the workspace union. */
enum { ROWS_IDLE, ROWS_READY, ROWS_RUNNING };
static _Alignas(64) struct {
    unsigned state, layer;
    int id;
} people_rows;

/* The depthwise layers need full-image coordinates at the split. */
static void people_half(unsigned layer, unsigned lower, const unsigned char *pixels)
{
    const struct bird_ts_layer *l = &people_ts_s1_layers[layer];
    int16_t *d = people_ts_ws.s1.p3;
    switch (layer) {
    case 0:
        /* Single fused streaming pass over S4-SAD8 stem + s4_dw + p3_dw + p3_pw. */
        people_ts_stream_s4_rows(pixels, lower ? 120u : 0u, d,
                                 lower * 16u, lower * 16u + 16u,
                                 &people_ts_ws.s1.scratch.stream.ring[lower]);
        break;
    case 4:
    case 6: {
        /* Fuse the following pointwise layer on these same output rows.
         * Neither half may overwrite the other half's depthwise input. */
        int16_t *p4 = people_ts_ws.s1.scratch.net.p4;
        int16_t *t = people_ts_ws.s1.scratch.net.t0;
        int16_t *out = layer == 4 ? p4 : people_ts_ws.s1.scratch.net.aux.p4_ctx;
        unsigned offset = lower * 8u * 24u;
        bird_ts_conv_dw_rows(layer == 4 ? d : p4, t, layer == 4 ? 48u : 24u,
                             layer == 4 ? 32u : 16u, l, lower * 8u, lower * 8u + 8u);
        bird_ts_conv_pw(t + offset * l->in, out + offset * 36u, 24u, 8u, l + 1, 1);
        break;
    }
    case 20:
        /* Row-fused P3 smooth + head_p3; original P3 stays intact until both halves finish. */
        people_ts_stream_p3_head(d, people_ts_ws.s1.scratch.fine.row_feat[lower],
                                 people_ts_ws.s1.scratch.fine.map,
                                 lower * 16u, lower * 16u + 16u);
        break;
    }
}

#define PEOPLE_RTOS(addr,...) ((int (*)(__VA_ARGS__))(addr))
static void people_helper(void)
{
    for (;;) {
        if (PEOPLE_RTOS(0x1003edd0u,int)(-1) < 0) {
            PEOPLE_RTOS(0x10036009u,unsigned)(5u);
            continue;
        }
        unsigned expected = ROWS_READY;
        if (!__atomic_compare_exchange_n(&people_rows.state, &expected, ROWS_RUNNING, 0,
                                         __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) continue;
        people_half(people_rows.layer, 1u, people_ts_ws.s1.scratch.stream.lower_pixels);
        __atomic_store_n(&people_rows.state, ROWS_IDLE, __ATOMIC_RELEASE);
    }
}

static int people_parallel_split(unsigned layer, const unsigned char *pixels)
{
    if (people_rows.id > 0) {
        people_rows.layer = layer;
        __atomic_store_n(&people_rows.state, ROWS_READY, __ATOMIC_RELEASE);
        PEOPLE_RTOS(0x1003f000u,int)(people_rows.id);
    }
    people_half(layer, 0u, pixels);
    unsigned expected = ROWS_READY;
    if (people_rows.id < 0 ||
        __atomic_compare_exchange_n(&people_rows.state, &expected, ROWS_IDLE, 0,
                                    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        people_half(layer, 1u, pixels + 120u * FACE_IMAGE_WIDTH);
        return 1;
    }
    for (unsigned n = 0; __atomic_load_n(&people_rows.state, __ATOMIC_ACQUIRE) != ROWS_IDLE; ++n) {
        if (n == 32u) {
            people_rows.id = -1;
            return 0;
        }
        PEOPLE_RTOS(0x10036009u,unsigned)(1u);
    }
    return 1;
}

static int people_parallel_stem(const unsigned char *pixels)
{
    static const struct z72_af_slave_task task = Z72_AF_SLAVE_TASK(people_helper,1);
    /* A timed-out helper retains the entire workspace until its release. */
    if (__atomic_load_n(&people_rows.state, __ATOMIC_ACQUIRE) != ROWS_IDLE) return 0;
    if (!people_rows.id) {
        int id = PEOPLE_RTOS(0x1003bc3cu,const void *)(&task);
        people_rows.id = id > 0 && PEOPLE_RTOS(0x1003c2f0u,int,unsigned)(id,0) >= 0 ? id : -1;
    }
    if (people_rows.id > 0) {
        /* Copy rows 120..255 (lower half + 2 S4 halo rows) into workspace so a late
         * helper never reads the shared mailbox after a timed-out frame returns. */
        bird_word *copy = (bird_word *)people_ts_ws.s1.scratch.stream.lower_pixels;
        const bird_word *source = (const bird_word *)(pixels + 120u * FACE_IMAGE_WIDTH);
        for (unsigned i = 0; i < (136u * FACE_IMAGE_WIDTH) / sizeof(*copy); ++i) copy[i] = source[i];
    }
    return people_parallel_split(0u, pixels);
}
#undef PEOPLE_RTOS
#endif
