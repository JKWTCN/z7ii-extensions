/* SPDX-License-Identifier: MIT */
#ifndef Z72_BIRD_FIXED_PARALLEL_H
#define Z72_BIRD_FIXED_PARALLEL_H

enum { BIRD_LAYER_IDLE,BIRD_LAYER_READY,BIRD_LAYER_JOINED };
static u32 bird_assist_event,bird_assist_enabled;
static _Alignas(64) struct {
    const int16_t *src;
    int16_t *dst;
    const struct bird_fixed_layer *layer;
    unsigned width,height,rows,next,state;
    int relu;
} bird_layer_job;

static void bird_layer_run(void)
{
    for (;;) {
        unsigned row=__atomic_fetch_add(&bird_layer_job.next,1u,__ATOMIC_RELAXED);
        if (row>=bird_layer_job.rows) break;
        bird_fixed_conv_rows(bird_layer_job.src,bird_layer_job.dst,bird_layer_job.width,
            bird_layer_job.height,bird_layer_job.layer,bird_layer_job.relu,row,row+1u);
    }
}

static void bird_assist_worker(void *unused)
{
    (void)unused;
    for (;;) {
        u32 events=0;
        if (NATIVE(0x10361117u,int,u32 *,u32,u32 *,u32)(&bird_assist_event,1u,&events,1000u))
            NATIVE(0x103610d3u,void,u32 *,u32)(&bird_assist_event,1u);
        u32 state=BIRD_LAYER_READY;
        if (__atomic_compare_exchange_n(&bird_layer_job.state,&state,BIRD_LAYER_JOINED,0,
                                         __ATOMIC_ACQUIRE,__ATOMIC_RELAXED)) {
            bird_layer_run();
            STORE(bird_layer_job.state,BIRD_LAYER_IDLE);
        }
    }
}

static int bird_fixed_parallel(const int16_t *src,int16_t *dst,unsigned width,unsigned height,
                               const struct bird_fixed_layer *layer,int relu)
{
    unsigned shift=layer->stride-1u,rows=height>>shift;
    unsigned products=(width>>shift)*rows*layer->out*(layer->depthwise ? 9u : layer->in*layer->kernel*layer->kernel);
    /* The compressed context layers have fewer rows. Avoid waking the second
     * worker for tiny layers, but include the full-frame depthwise passes. */
    unsigned cutoff=layer->depthwise ? 80000u : 110000u;
    if (!LOAD(bird_assist_enabled) || products<cutoff) return 0;
    bird_layer_job.src=src;
    bird_layer_job.dst=dst;
    bird_layer_job.layer=layer;
    bird_layer_job.width=width;
    bird_layer_job.height=height;
    bird_layer_job.rows=rows;
    bird_layer_job.relu=relu;
    STORE(bird_layer_job.next,0);
    STORE(bird_layer_job.state,BIRD_LAYER_READY);
    NATIVE(0x103610cdu,void,u32 *,u32)(&bird_assist_event,1u);
    bird_layer_run();
    u32 state=BIRD_LAYER_READY;
    if (!__atomic_compare_exchange_n(&bird_layer_job.state,&state,BIRD_LAYER_IDLE,0,
                                    __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) {
        while (LOAD(bird_layer_job.state)==BIRD_LAYER_JOINED)
            NATIVE(0x103dc539u,void,u32)(1u);
    }
    return 1;
}
#endif
