/* SPDX-License-Identifier: MIT */
#ifndef Z72_MOVIE_OPTIONS_H
#define Z72_MOVIE_OPTIONS_H
#include "features.h"

struct z72_movie_option {
    z72_u32 title,count;
    z72_u32 choices[5]; /* Indices in the feature's own label block. */
};

struct z72_movie_options {
    const struct z72_movie_option *fields;
    z72_u32 count;
    z72_u32 (*selection)(z72_u32 field);
    z72_u32 (*status)(z72_u32 field); /* Native status resource for each row. */
    int (*save)(z72_u32 field,z72_u32 choice);
};

struct z72_menu_page z72_movie_options_bind(z72_u32 index,const struct z72_movie_options *options,
                                            z72_u32 text,z72_u32 *status,z72_u32 row);
z72_u32 z72_movie_options_open(const struct z72_movie_options *options);
void z72_movie_options_refresh(const struct z72_movie_options *options);
int z72_movie_options_valid(const struct z72_movie_options *options);
#endif
