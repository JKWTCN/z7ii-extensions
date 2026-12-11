/* SPDX-License-Identifier: MIT */
#ifndef Z72_COLOR_PUBLISHER_H
#define Z72_COLOR_PUBLISHER_H
#include "z72.h"
#include "inline_call.h"
typedef z72_u32 (*z72_color_processor)(z72_u32,const z72_u32 *,z72_u32,z72_u32);
typedef const z72_u32 *(*z72_color_filter)(z72_u32,const z72_u32 *);

/* One owner of the C 1.70 entry shared by live and capture color uploads.
 * A processor composes its changes then calls forward. The final filter runs
 * under the service mutex through synchronous native completion. */
int z72_color_publisher_prepare(void);
enum z72_inline_result z72_color_publisher_install(void);
void z72_color_publisher_bind(z72_color_processor processor);
void z72_color_publisher_filter(z72_color_filter filter);
z72_u32 z72_color_publisher_forward(z72_u32 handle,const z72_u32 *root,z72_u32 a,z72_u32 b);
void z72_color_publisher_rgb(z72_u32 handle,const z72_u32 *pointers,const void *matrix);
int z72_color_photo_mode(void);
int z72_color_photo_ready(void);
#endif
