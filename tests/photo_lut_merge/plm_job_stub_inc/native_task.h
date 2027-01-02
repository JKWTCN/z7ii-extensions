/* SPDX-License-Identifier: MIT */
#ifndef Z72_NATIVE_TASK_H
#define Z72_NATIVE_TASK_H
#include "z72.h"
static unsigned char plm_job_mock_tmpl[28];
static inline const unsigned char *z72_native_task_template(void) { return plm_job_mock_tmpl; }
static inline int z72_native_task_start(const unsigned char *o, unsigned char *d, z72_u32 *c,
                                        void (*w)(void *), unsigned char core)
{
    (void)o; (void)d; (void)w; (void)core;
    c[0] = 1u;
    return 1;
}
#endif
