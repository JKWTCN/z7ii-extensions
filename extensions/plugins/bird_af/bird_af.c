/* SPDX-License-Identifier: MIT */
#include "bird_af.h"

typedef z72_u32 u32;
#define NATIVE(a,r,...) ((r (*)(__VA_ARGS__))(a))
#define LOAD(a) __atomic_load_n(&(a),__ATOMIC_ACQUIRE)
#define STORE(a,b) __atomic_store_n(&(a),b,__ATOMIC_RELEASE)

enum { FACE_WIDTH=Z72_SUBJECT_AF_WIDTH,FACE_HEIGHT=Z72_SUBJECT_AF_HEIGHT };
static struct z72_subject_af_task bird_assist_task;

#define BIRD_CASCADE_TRIAL /* Select the full-frame fixed-point operators in this unit. */
#include "bird_cascade_live.h"

const struct z72_subject_af_detector bird_detector={
    .detect=bird_fixed_detect,.max_patch=24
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
