/* SPDX-License-Identifier: MIT */
#ifndef Z72_MOVIE_CAPTURE_H
#define Z72_MOVIE_CAPTURE_H
#include "z72.h"

/* RAW takes priority over slow shutter while both preferences are on.
 * Open Gate owns the entire pipeline until its worker finishes restoring it. */
enum z72_movie_mode { Z72_MOVIE_RAW=1, Z72_MOVIE_SLOW=2, Z72_MOVIE_OPEN_GATE=4 };
int z72_movie_mode_available(enum z72_movie_mode mode);
int z72_movie_mode_claimed(enum z72_movie_mode mode);
int z72_movie_mode_claim(enum z72_movie_mode mode);
void z72_movie_mode_release(enum z72_movie_mode mode);

/* A slot is lent only from the expected callback and returned only by its owner. */
int z72_movie_hook_replace(z72_u32 slot,z72_u32 expected,z72_u32 replacement);
#endif
