/* SPDX-License-Identifier: MIT */
#ifndef Z72_MOVIE_TIMING_H
#define Z72_MOVIE_TIMING_H
#include "z72.h"

typedef z72_u32 (*z72_movie_finish)(z72_u32 context,z72_u32 flags);
struct z72_movie_timing {
    int (*active)(void);
    void (*record)(z72_u32 events);
    z72_u32 (*finish)(z72_u32 context,z72_u32 flags,z72_movie_finish next);
};
const struct z72_movie_timing *z72_active_movie_timing(void);
int z72_movie_ui_prepare(void);
void z72_movie_ui_install(void);
int z72_movie_capture_owned(void);
int z72_movie_record_owned(void);
int z72_movie_mux_owned(void);
int z72_movie_mux_ensure(void);
void z72_movie_before_mux_header(z72_u32 context);
#endif
