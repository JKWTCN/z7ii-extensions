/* SPDX-License-Identifier: MIT */
/* Secondary TU compiling the wrapped real extensions/plugins/live_lut/jpeg_preview.c. */
#define Z72_TEST_EXTERN
#include "z72_mock_mmio.h"
#include "z72.h"

#define WORD(a) z72_mock_word(a)

#include "slave_peer.h"
#include "jpeg_backup.h"
#include "../photo_xpan/jpeg_crop.h"
extern uint32_t z72_native_jpeg_encode_host(uint32_t request, void *encoder);
#define z72_native_jpeg_encode z72_native_jpeg_encode_host

#define __attribute__(x)
#include "jpeg_preview.c"
#undef __attribute__
#undef z72_native_jpeg_encode

u32 plm_prev_encode(u32 request, u32 owner) { return encode_preview(request, owner); }
u32 plm_prev_grain_weight(u32 owner, u32 width, u32 *size) { return preview_grain_weight(owner, width, size); }
void plm_prev_grade_grain_row(byte *row, u32 width, struct film_grain grain, u32 weight)
{
    grade_grain_row(row, width, grain, weight);
}
void plm_prev_copy_pixels(byte *dst, const byte *src, u32 bytes) { copy_pixels(dst, src, bytes); }
void plm_prev_invalidate_span(const volatile void *d, u32 bytes) { invalidate_span(d, bytes); }
void plm_prev_clean_span(const volatile void *d, u32 bytes) { clean_span(d, bytes); }
int plm_prev_plane_cache(u32 addr, u32 bytes) { return plane_cache(addr, bytes); }
int plm_prev_context(u32 addr, u32 bytes) { return context(addr, bytes); }
void plm_prev_set_busy(u32 v) { busy = v; }
