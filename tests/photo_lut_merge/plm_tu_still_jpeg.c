/* SPDX-License-Identifier: MIT */
/* Secondary TU compiling the wrapped real extensions/plugins/live_lut/still_jpeg.c. */
#define Z72_TEST_EXTERN
#include "z72_mock_mmio.h"

#define WORD(a) z72_mock_word(a)
#define HALF(a) z72_mock_half(a)
#define BYTE(a) z72_mock_byte(a)
#define CALL(a, r, ...) Z72_MOCK_CALL(a, r, __VA_ARGS__)

static uint32_t unpack_raw(uint32_t *out, const unsigned char *in, uint32_t hash)
{
    (void)out; (void)in;
    return hash;
}
int z72_film_slave_preview_install(void) { return 1; }

#define z72_main plm_unused_slave_main_decl
#include "slave.h"
#undef z72_main
#define z72_main plm_unused_host_main_decl
#include "z72.h"
#undef z72_main

#include "still_jpeg.c"

int plm_sj_ram(u32 a, u32 sz) { return ram(a, sz); }
int plm_sj_map_plane(u32 a, u32 sz) { return map_plane(a, sz); }
int plm_sj_overlap(u32 a, u32 sa, u32 b, u32 sb) { return overlap(a, sa, b, sb); }
int plm_sj_decode(u32 desc, u32 *out_w, u32 *out_h, int *out_cy, int *out_cuv)
{
    struct surface s = {0};
    int ok = decode(desc, &s);
    if (ok) {
        *out_w = s.width;
        *out_h = s.height;
        *out_cy = s.cached_y;
        *out_cuv = s.cached_uv;
    }
    return ok;
}
int plm_sj_disjoint(u32 ay, u32 auv, u32 aw, u32 ah, u32 by, u32 buv, u32 bw, u32 bh)
{
    struct surface a = { .y = ay, .uv = auv, .pitch_y = aw, .pitch_uv = aw, .width = aw, .height = ah };
    struct surface b = { .y = by, .uv = buv, .pitch_y = bw, .pitch_uv = bw, .width = bw, .height = bh };
    return disjoint(&a, &b);
}
void plm_sj_prepare_table(u32 core, u32 *tbl, u32 bytes)
{
    jpeg_table = tbl;
    shared.control.bytes = bytes;
    prepare_table(core);
}
void plm_sj_reset_table_ready(void) { table_ready = 0; }
u32 plm_sj_table_ready(void) { return table_ready; }
int plm_sj_tile_idle(unsigned idx, u32 serial, u32 completed)
{
    shared.lanes[idx].job.serial = serial;
    shared.lanes[idx].completed = completed;
    return tile_idle(&shared.lanes[idx]);
}
void plm_sj_copy_line(unsigned char *dst, const unsigned char *src, u32 n)
{
    copy_line(dst, src, n);
}
void plm_sj_set_ready(u32 ready, u32 reserve_seq, u32 alloc_addr, u32 alloc_seq)
{
    shared.ready = ready;
    shared.reserve = reserve_seq;
    shared.allocation.address = alloc_addr;
    shared.allocation.sequence = alloc_seq;
}
void plm_sj_set_raw_stream(u32 ticket, u32 sent, u32 seed, u32 checksum, u32 ack_ticket, u32 ack_recv)
{
    shared.stream.ticket = ticket;
    shared.stream.sent = sent;
    shared.stream.seed = seed;
    shared.stream.checksum = checksum;
    shared.ack.ticket = ack_ticket;
    shared.ack.received = ack_recv;
    raw_ticket = ticket;
}
int plm_sj_raw_live(void) { return raw_live(); }
void plm_sj_raw_finish(int ok) { raw_finish(ok); }
u32 plm_sj_ack_ready(void) { return shared.ack.ready; }
u32 plm_sj_ack_received(void) { return shared.ack.received; }
void plm_sj_check_lease_owner(u32 ready_flag, u32 dstate, u32 lease_val, u32 beat, u32 enabled)
{
    direct_ready = ready_flag;
    direct_state = dstate;
    loan.lease = lease_val;
    shared.heartbeat = beat;
    shared.control.enabled = enabled;
    lease_guard = 0;
    last_beat = beat;
    heartbeat_tick = 0;
    check_lease_owner();
}
u32 plm_sj_release_cause(void) { return shared.resident.release_cause; }
u32 plm_sj_resident_held(void) { return shared.resident.held; }
void plm_sj_warm_wait(u32 lease_val, u32 delay_ticks, u32 proc_flag)
{
    loan.lease = lease_val;
    processing = proc_flag;
    warm_wait(delay_ticks);
}
void plm_sj_wbwa_guards(u32 retired, u32 width, u32 pitch_y, u32 pitch_uv, int cy, int cuv, int chroma)
{
    window_retired = (int)retired;
    mapped_surface = 0;
    struct surface s = { .y = 0xc8000000u, .uv = 0xc9000000u, .pitch_y = pitch_y, .pitch_uv = pitch_uv,
                         .width = width, .height = 64u, .cached_y = cy, .cached_uv = cuv };
    wbwa_begin(&s, chroma);
}
int plm_sj_wbwa_mapped(void) { return mapped_surface != 0; }
u32 plm_sj_row_alias_test(u32 addr, u32 w, u32 slot0, u32 slot1)
{
    u32 idx = (addr >> 20) - WB_FIRST;
    aliases[idx] = slot0;
    if (idx + 1u < WB_COUNT) aliases[idx + 1u] = slot1;
    return row_alias(addr, w);
}
u32 plm_sj_plane_alias_test(u32 addr, u32 bytes, u32 slot0, u32 slot1)
{
    u32 first = (addr >> 20) - WB_FIRST;
    if (first < WB_COUNT) aliases[first] = slot0;
    if (first + 1u < WB_COUNT) aliases[first + 1u] = slot1;
    return plane_alias(addr, bytes);
}
void plm_sj_wbwa_release_empty(void) { temporary_count = 0; wbwa_release(); }
void plm_sj_adapt_columns_guard(int wrefs, unsigned edge, int exp, int cuv, u32 w, u32 h)
{
    static const full_pair dummy_refs[1] = {0};
    static uint32_t dummy_exp[1] = {0};
    wide_refs = wrefs ? dummy_refs : 0;
    cache_edge = edge;
    expanded = exp ? dummy_exp : 0;
    struct surface s = { .width = w, .height = h, .cached_uv = cuv };
    adapt_columns(&s);
}
void plm_sj_forget_extra(void) { extra_count = 0; forget_extra(); }
void plm_sj_grade_grain_rows(unsigned char *y, u32 w, u32 h, u32 pitch, int cached, u32 first, u32 count)
{
    mapped_surface = 0;
    struct surface s = {
        .y = (u32)(uintptr_t)y, .pitch_y = pitch, .width = w, .height = h, .cached_y = cached,
        .grain = { 0x5555u, 0x07070707u, 0u, FILM_GRAIN_FINE, FILM_GRAIN_BIAS_DEFAULT }
    };
    grade_grain_rows(&s, first, count);
}
void plm_sj_apply_glow(unsigned char *y, u32 w, u32 h, u32 pitch, int cached, u32 mode, u32 strength)
{
    mapped_surface = 0;
    struct surface s = { .y = (u32)(uintptr_t)y, .pitch_y = pitch, .width = w, .height = h, .cached_y = cached };
    struct glow_settings g = { .mode = mode, .strength = strength };
    apply_glow(&s, g);
}
int plm_sj_dma_identity(u32 a, u32 bytes) { return dma_identity(a, bytes); }
int plm_sj_dma_acquire(u32 channels[2], int limit) { return dma_acquire(channels, limit); }
void plm_sj_dma_reset(int ready, int disabled) { dma_ready = ready; dma_disabled = disabled; }
int plm_sj_dma_check(void) { return dma_check(); }
int plm_sj_queue_preview(u32 mw, u32 mh, u32 sw, u32 sh, u32 *out_rows)
{
    struct surface imgs[2] = {
        { .width = mw, .height = mh },
        { .width = sw, .height = sh },
    };
    u32 next[THUMBNAILS] = {0};
    struct pending_tile job = {0};
    int ok = queue_preview(imgs, 2u, next, &job);
    *out_rows = ok ? job.rows : 0u;
    return ok;
}
int plm_sj_grade_capture_err(u32 req, u32 weight, u32 level, u32 glow_mode)
{
    capture_weight = weight;
    struct glow_settings g = { .mode = glow_mode, .strength = 1 };
    return (int)grade_capture(req, level, FILM_GRAIN_FINE, FILM_GRAIN_BIAS_DEFAULT, g);
}
u32 plm_sj_jpeg_busy_skip(u32 req, u32 a, u32 b, u32 c)
{
    processing = 1;
    u32 rc = jpeg(req, a, b, c);
    processing = 0;
    return rc;
}
u32 plm_sj_jpeg_run(u32 req, u32 a, u32 b, u32 c, u32 enabled, u32 weight, u32 grain_packed, u32 *tbl)
{
    processing = 0;
    jpeg_table = tbl;
    shared.control.enabled = enabled;
    shared.control.weight = weight;
    shared.control.bytes = 128u;
    shared.control.workers = 0;
    shared.grain = grain_packed;
    return jpeg(req, a, b, c);
}
void plm_sj_start(void) { z72_jpeg_start(); }
u32 plm_sj_ready(void) { return shared.ready; }
void plm_sj_transfer_tile_cached(unsigned char *y, unsigned char *uv, u32 w, u32 h, unsigned char *tile, u32 rows, int use_lane)
{
    dma_ready = 0;
    dma_disabled = 1;
    capture_weight = 128u;
    struct surface s = {
        .y = (u32)(uintptr_t)y, .uv = (u32)(uintptr_t)uv,
        .pitch_y = w, .pitch_uv = w, .width = w, .height = h,
        .cached_y = 1, .cached_uv = 1,
        .grain = { 0x1111u, 0x07070707u, 0u, FILM_GRAIN_FINE, FILM_GRAIN_BIAS_DEFAULT }
    };
    transfer_tile(&s, 0u, 0, tile, rows, use_lane ? &shared.lanes[0] : 0, 0);
}
void plm_sj_adapt_columns_run(unsigned char *uv, u32 w, u32 h)
{
    static const full_pair dummy_refs[1] = {0};
    static uint32_t dummy_exp[1] = {0};
    wide_refs = dummy_refs;
    cache_edge = 64u;
    expanded = dummy_exp;
    shared.helper[0].value = IDLE;
    shared.helper[1].value = IDLE;
    struct surface s = { .uv = (u32)(uintptr_t)uv, .pitch_uv = w, .width = w, .height = h, .cached_uv = 0 };
    adapt_columns(&s);
}
int plm_sj_reserve_with_alloc(u32 seq)
{
    shared.ready = 1u;
    shared.reserve = seq;
    shared.allocation.address = 0u;
    shared.allocation.sequence = 0u;
    z72_jpeg_reserve();
    return shared.allocation.address != 0u;
}
void plm_sj_grade_lut_check(u32 req)
{
    (void)req;
    struct surface s = { .width = 128u, .height = 64u, .pitch_y = 128u, .pitch_uv = 128u, .cached_y = 0, .cached_uv = 0 };
    static _Alignas(64) unsigned char buf[128u * 64u];
    s.y = (u32)(uintptr_t)buf;
    s.uv = (u32)(uintptr_t)buf;
    struct glow_settings g = { .mode = 0u, .strength = 0u };
    shared.control.bytes = RAW_BYTES;
    shared.stream.ticket = 99u;
    shared.control.ticket = 1u;
    (void)grade_lut_surfaces(&s, 1u, 1u, g);
}
