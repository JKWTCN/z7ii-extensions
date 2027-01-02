/* SPDX-License-Identifier: MIT */
/* Secondary TU compiling the wrapped real extensions/plugins/live_lut/master_grain.c. */
#define Z72_TEST_EXTERN
#include "z72_mock_mmio.h"
#include "z72.h"

#define WORD(a) z72_mock_word(a)
#define HALF(a) z72_mock_half(a)
#define BYTE(a) z72_mock_byte(a)
#define CALL(a, r, ...) Z72_MOCK_CALL(a, r, __VA_ARGS__)

#define __attribute__(x)
#include "master_grain.c"
#undef __attribute__

int plm_mg_identity_plane(u32 addr, u32 bytes) { return identity_plane(addr, bytes); }
int plm_mg_main_luma(u32 req, u32 *out_w, u32 *out_h)
{
    struct luma_surface s = {0};
    int ok = main_luma(req, &s);
    if (ok) { *out_w = s.width; *out_h = s.height; }
    return ok;
}
void plm_mg_copy_bytes(unsigned char *to, const unsigned char *from, u32 width)
{
    copy_bytes(to, from, width);
}
void plm_mg_queue_tile(unsigned index, u32 width, const unsigned char *src, u32 rows)
{
    tiles[index].width = width;
    tiles[index].grain = (struct film_grain){0x12345u, 0x07070707u, 0u, FILM_GRAIN_FINE, FILM_GRAIN_BIAS_DEFAULT};
    if (rows > TILE_ROWS) rows = TILE_ROWS;
    memcpy(tiles[index].data, src, width * rows);
    __atomic_store_n(&tiles[index].state, QUEUED, __ATOMIC_RELEASE);
}
u32 plm_mg_tile_state(unsigned index) { return __atomic_load_n(&tiles[index].state, __ATOMIC_ACQUIRE); }
void plm_mg_set_busy(u32 v) { __atomic_store_n(&busy, v, __ATOMIC_RELEASE); }
u32 plm_mg_notice_visible(void) { return __atomic_load_n(&notice_visible, __ATOMIC_ACQUIRE); }
void plm_mg_grain_rows(unsigned char *y, u32 w, u32 h, u32 pitch, int cached, u32 first, u32 end)
{
    struct luma_surface s = { .address = (u32)(uintptr_t)y, .width = w, .height = h, .pitch = pitch, .cached = cached };
    struct film_grain g = { 0x9999u, 0x0f0f0f0fu, 0u, FILM_GRAIN_FINE, FILM_GRAIN_BIAS_DEFAULT };
    grain_rows(&s, g, first, end);
}
void plm_mg_transfer(unsigned char *y, u32 w, u32 pitch, int cached, u32 first, unsigned char *tile, int commit)
{
    struct luma_surface s = { .address = (u32)(uintptr_t)y, .width = w, .height = TILE_ROWS, .pitch = pitch, .cached = cached };
    transfer(&s, first, tile, commit);
}
u32 plm_mg_master_jpeg(u32 req, u32 owner) { return master_jpeg(req, owner); }
void plm_mg_master_grain(unsigned char *y, u32 w, u32 h, u32 pitch, u32 workers)
{
    struct luma_surface s = { .address = (u32)(uintptr_t)y, .width = w, .height = h, .pitch = pitch, .cached = 0 };
    struct film_grain g = { 0xabcdu, 0x07070707u, 0u, FILM_GRAIN_FINE, FILM_GRAIN_BIAS_DEFAULT };
    master_grain(&s, g, workers);
}
void plm_mg_set_hook_ready(void) { hook = Z72_INLINE_READY; }
void plm_mg_set_hook_busy(void) { hook = Z72_INLINE_BUSY; }
