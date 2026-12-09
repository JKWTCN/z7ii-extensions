/* SPDX-License-Identifier: MIT */
#include "bird_af.h"

typedef z72_u32 u32;
#define NATIVE(a,r,...) ((r (*)(__VA_ARGS__))(a))
#define LOAD(a) __atomic_load_n(&(a),__ATOMIC_ACQUIRE)
#define STORE(a,b) __atomic_store_n(&(a),b,__ATOMIC_RELEASE)

static struct z72_subject_af_task bird_assist_task;

#define BIRD_CASCADE_TRIAL /* Select the full-frame fixed-point operators in this unit. */
#include "bird_cascade_live.h"
#include "bird_fixed_parallel.h"

static int bird_detect(const unsigned char *frame,const struct z72_subject_af_roi *roi,
                       u32 epoch,struct z72_subject_af_hit *hit)
{
    return bird_cascade_detect(frame,roi,epoch,z72_subject_af_current,hit);
}

const struct z72_subject_af_detector bird_detector={
    .detect=bird_detect,.max_patch=24,.peer_model=Z72_SUBJECT_AF_BIRD
};

int bird_af_prepare(void)
{
    if (!z72_subject_af_prepare()) return 0;
    if (!LOAD(bird_assist_enabled)) {
        if ((int)bird_assist_event<=0) NATIVE(0x10361083u,void,u32 *)(&bird_assist_event);
        if ((int)bird_assist_event>0 && z72_subject_af_start_task(&bird_assist_task,1u,bird_assist_worker))
            STORE(bird_assist_enabled,1);
    }
    return 1;
}
