/* SPDX-License-Identifier: MIT */
#ifndef Z72_SUBJECT_AF_SLAVE_PARALLEL_H
#define Z72_SUBJECT_AF_SLAVE_PARALLEL_H

#include <stdint.h>

typedef void (*z72_slave_half_fn)(void *ctx, unsigned lower);

struct z72_slave_parallel_stats {
    uint32_t rows, assisted, core_mask;
};

/* Returns 1 if the workspace is free to use (dual-core ready or serial
 * fallback), 0 if a timed-out helper still owns this exact workspace. */
int z72_slave_parallel_begin(const void *owner, int *dual_ready,
                             struct z72_slave_parallel_stats *stats);

/* Runs fn(ctx, 0) on core 1 and fn(ctx, 1) on core 0 when available,
 * falling back to serial if core 0 does not claim the half in time.
 * Returns 1 on completion, 0 if core 0 timed out while running fn(ctx, 1). */
int z72_slave_parallel_split(const void *owner, z72_slave_half_fn fn, void *ctx,
                             unsigned stage_rows, struct z72_slave_parallel_stats *stats);

#endif
