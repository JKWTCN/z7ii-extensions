/* SPDX-License-Identifier: MIT */
/* Secondary TU compiling the wrapped real extensions/plugins/pixel_merge/job.c. */
#define Z72_TEST_EXTERN
#include "z72_mock_mmio.h"
#include "z72.h"

#define CALL(a, r, ...) Z72_MOCK_CALL(a, r, __VA_ARGS__)

#include "job.c"

void plm_job_call_wake_cb(void) { wake_helper_cb(&helper_wake); }
void plm_job_call_show_earlier(int hs, int ready, int blocked, int busy)
{
    helper_started = hs;
    (void)ready; (void)blocked; (void)busy;
    show_earlier();
}
void plm_job_set_state(unsigned s) { STORE(job.state, s); }
void plm_job_set_helper_event(z72_u32 ev) { helper_wake.event = ev; }
void plm_job_set_assist_state(unsigned s) { ps_assist_set_state(&assist, s); }
void plm_job_reset(void)
{
    helper_started = 0;
    memset(&job, 0, sizeof(job));
    memset(&assist, 0, sizeof(assist));
    worker_wake.event = 0;
    watcher_wake.event = 0;
    helper_wake.event = 0;
}
