/* SPDX-License-Identifier: MIT */
/* Secondary TU compiling the wrapped real extensions/plugins/movie_limit/movie_limit.c. */
#define Z72_TEST_EXTERN
#include "z72_mock_mmio.h"
#include "z72.h"

#define ML_WORD(a) z72_mock_word(a)
#define ML_BYTE(a) z72_mock_byte(a)
#define ML_CALL(a, r, ...) Z72_MOCK_CALL(a, r, __VA_ARGS__)

const struct z72_movie_timing *z72_active_movie_timing(void) { return 0; }

#include "movie_limit.c"

void vp_movie_limit_record(z72_u32 events) { movie_limit_record(events); }
