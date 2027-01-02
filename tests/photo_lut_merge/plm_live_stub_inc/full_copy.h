/* SPDX-License-Identifier: MIT */
#ifndef PLM_LIVE_STUB_FULL_COPY_H
#define PLM_LIVE_STUB_FULL_COPY_H
#include <stdint.h>
#include <string.h>
static inline unsigned full_cache_stride(void) { return 64u; }
static inline void full_tile_sync(unsigned char *data, unsigned bytes, int clean) {
    (void)data; (void)bytes; (void)clean;
}
static inline void full_copy_aligned(unsigned char *dst, const unsigned char *src, unsigned bytes) {
    memcpy(dst, src, bytes);
}
#endif
