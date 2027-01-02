/* SPDX-License-Identifier: MIT */
#ifndef Z72_MOVIE_CAPTURE_H
#define Z72_MOVIE_CAPTURE_H
#include "z72.h"

/* RAW and N-Log share the encoder and take priority over slow shutter.
 * Open Gate owns the entire pipeline until its worker finishes restoring it. */
enum z72_movie_mode { Z72_MOVIE_RAW=1, Z72_MOVIE_SLOW=2, Z72_MOVIE_OPEN_GATE=4, Z72_MOVIE_LOG3G10=16 };
int z72_movie_mode_available(enum z72_movie_mode mode);
int z72_movie_mode_claimed(enum z72_movie_mode mode);
int z72_movie_mode_claim(enum z72_movie_mode mode);
void z72_movie_mode_release(enum z72_movie_mode mode);

/* A slot is lent only from the expected callback and returned only by its owner. */
int z72_movie_hook_replace(z72_u32 slot,z72_u32 expected,z72_u32 replacement);

/* Shared inline hook dispatcher for internal 12-bit movie recorders (N-Log / Log3G10). */
struct z72_movie_log_hooks {
    void (*calibrate)(const z72_u32 *args,z72_u32 *out);
    void (*submit)(z72_u32 graph,z72_u32 config,z72_u32 work);
    void (*upload)(z72_u32 engine,z72_u32 table);
    void (*configure_writer)(z72_u32 config,z72_u32 params);
    z72_u32 (*wait_stop)(z72_u32 event,z72_u32 mask,z72_u32 result,z72_u32 timeout);
    void (*build_graph)(z72_u32 config);
    z72_u32 (*refresh_writer)(z72_u32 work,z72_u32 count,z72_u32 config);
    void (*side_cadence)(z72_u32 source,z72_u32 target,z72_u32 count,z72_u32 pool,z72_u32 work);
    z72_u32 (*red_rec_frame)(void);
};
int z72_movie_log_hooks_install(const struct z72_movie_log_hooks *client);
int z72_movie_log_hooks_uninstall(const struct z72_movie_log_hooks *client);
#endif
