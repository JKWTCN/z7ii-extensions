/* SPDX-License-Identifier: MIT */
/* z72-test: include=tests/photo_lut_merge/plm_stub_inc */
/* z72-test: include=tests/photo_lut_merge/plm_live_stub_inc */
/* z72-test: include=extensions/plugins/live_lut */
/* z72-test: include=extensions/plugins/flexible_color */
/* z72-test: include=extensions/plugins/skin_softening */
/* z72-test: wrap-src=extensions/plugins/live_lut/still_jpeg.c strip-asm=1 guard-macros=WORD,HALF,BYTE,CALL */
/* z72-test: wrap-src=extensions/plugins/live_lut/jpeg_dma.h strip-asm=1 */
/* z72-test: wrap-src=extensions/plugins/live_lut/jpeg_wbwa.h strip-asm=1 */
/* z72-test: wrap-src=extensions/plugins/live_lut/jpeg_preview.c strip-asm=1 guard-macros=WORD */
/* z72-test: wrap-src=extensions/plugins/live_lut/master_grain.c strip-asm=1 guard-macros=WORD,HALF,BYTE,CALL */
/* z72-test: wrap-src=extensions/plugins/skin_softening/filter.c strip-asm=1 guard-macros=WORD,HALF */
/* z72-test: extra-src=tests/photo_lut_merge/plm_tu_still_jpeg.c */
/* z72-test: extra-src=tests/photo_lut_merge/plm_tu_jpeg_preview.c */
/* z72-test: extra-src=tests/photo_lut_merge/plm_tu_master_grain.c */
/* z72-test: extra-src=tests/photo_lut_merge/plm_tu_skin_filter.c */
/* z72-test: flags=-Wno-unused-parameter -Wno-unused-variable -Wno-sign-compare -Wno-uninitialized */

/* Deep real-TU tests for still_jpeg.c, jpeg_wbwa.h, jpeg_dma.h, jpeg_preview.c,
 * master_grain.c, skin_softening/filter.c, and flexible_style_tables.h. */
#define Z72_TEST_EXPORT
#include "z72_mock_mmio.h"
#include "z72.h"
#include "modules.h"
#include "inline_call.h"
#include "film_grain.h"
#include "lut_peer.h"
#include "skin.h"
#include "flexible_style_tables.h"

/* Globals referenced by plm_live_stub_inc headers */
uint32_t plm_peer_clean_calls;
uint32_t plm_peer_inv_calls;
uint32_t plm_peer_clean_inv_calls;
int plm_wake_lut_id;
int plm_wake_armed_val = 1;
struct plm_d64_loan { uint32_t lease, physical, mapped; } loan;
uint32_t direct_state;
int plm_d64_ctx_ok = 1;
int plm_d64_valid_ok = 1;
uint32_t plm_d64_xlate_val;
uint32_t plm_d64_begin_calls;
uint32_t plm_d64_close_calls;
int plm_backup_fail;
unsigned plm_backup_allocs;
unsigned plm_backup_frees;

/* Shared stubs required by jpeg_preview.c / master_grain.c / still_jpeg.c */
static uint32_t mock_preview_settings_val;
static uint32_t mock_master_settings_val;
static unsigned mock_native_encode_calls;
static unsigned mock_assist_wake_calls;
static unsigned mock_inline_install_calls;
static enum z72_inline_result mock_inline_install_rc = Z72_INLINE_READY;

uint32_t z72_film_slave_preview_settings(void);
uint32_t full_master_grain_settings(void) { return mock_master_settings_val; }
void full_assist_wake(unsigned index) { (void)index; ++mock_assist_wake_calls; }
uint32_t z72_native_jpeg_encode_host(uint32_t request, void *encoder)
{
    (void)request; (void)encoder;
    ++mock_native_encode_calls;
    return 0x42u;
}
enum z72_inline_result z72_inline_call_install(const struct z72_inline_site *site, uint32_t target)
{
    (void)site; (void)target;
    ++mock_inline_install_calls;
    return mock_inline_install_rc;
}
int z72_feature_registered(z72_u32 index) { (void)index; return 0; }
struct z72_buffer;
int z72_buffer_acquire(struct z72_buffer *b, z72_u32 bytes, z72_u32 flags)
{
    (void)b; (void)bytes; (void)flags;
    return 0;
}
void __aeabi_memclr4(void *dst, uint32_t bytes) { memset(dst, 0, bytes); }

/* Declared from secondary TUs */
extern int plm_sj_ram(uint32_t a, uint32_t sz);
extern int plm_sj_map_plane(uint32_t a, uint32_t sz);
extern int plm_sj_overlap(uint32_t a, uint32_t sa, uint32_t b, uint32_t sb);
extern int plm_sj_decode(uint32_t desc, uint32_t *out_w, uint32_t *out_h, int *out_cy, int *out_cuv);
extern int plm_sj_disjoint(uint32_t ay, uint32_t auv, uint32_t aw, uint32_t ah, uint32_t by, uint32_t buv, uint32_t bw, uint32_t bh);
extern void plm_sj_prepare_table(uint32_t core, uint32_t *tbl, uint32_t bytes);
extern void plm_sj_reset_table_ready(void);
extern uint32_t plm_sj_table_ready(void);
extern int plm_sj_tile_idle(unsigned idx, uint32_t serial, uint32_t completed);
extern void plm_sj_copy_line(unsigned char *dst, const unsigned char *src, uint32_t n);
extern void plm_sj_set_ready(uint32_t ready, uint32_t reserve_seq, uint32_t alloc_addr, uint32_t alloc_seq);
extern void z72_jpeg_reserve(void);
extern void plm_sj_set_raw_stream(uint32_t ticket, uint32_t sent, uint32_t seed, uint32_t checksum, uint32_t ack_ticket, uint32_t ack_recv);
extern int plm_sj_raw_live(void);
extern void plm_sj_raw_finish(int ok);
extern uint32_t plm_sj_ack_ready(void);
extern uint32_t plm_sj_ack_received(void);
extern void plm_sj_check_lease_owner(uint32_t ready_flag, uint32_t dstate, uint32_t lease_val, uint32_t beat, uint32_t enabled);
extern uint32_t plm_sj_release_cause(void);
extern uint32_t plm_sj_resident_held(void);
extern void plm_sj_warm_wait(uint32_t lease_val, uint32_t delay_ticks, uint32_t proc_flag);
extern void plm_sj_wbwa_guards(uint32_t retired, uint32_t width, uint32_t pitch_y, uint32_t pitch_uv, int cy, int cuv, int chroma);
extern int plm_sj_wbwa_mapped(void);
extern uint32_t plm_sj_row_alias_test(uint32_t addr, uint32_t w, uint32_t slot0, uint32_t slot1);
extern uint32_t plm_sj_plane_alias_test(uint32_t addr, uint32_t bytes, uint32_t slot0, uint32_t slot1);
extern void plm_sj_wbwa_release_empty(void);
extern void plm_sj_adapt_columns_guard(int wrefs, unsigned edge, int exp, int cuv, uint32_t w, uint32_t h);
extern void plm_sj_forget_extra(void);
extern void plm_sj_grade_grain_rows(unsigned char *y, uint32_t w, uint32_t h, uint32_t pitch, int cached, uint32_t first, uint32_t count);
extern void plm_sj_apply_glow(unsigned char *y, uint32_t w, uint32_t h, uint32_t pitch, int cached, uint32_t mode, uint32_t strength);
extern int plm_sj_dma_identity(uint32_t a, uint32_t bytes);
extern int plm_sj_dma_acquire(uint32_t channels[2], int limit);
extern void plm_sj_dma_reset(int ready, int disabled);
extern int plm_sj_dma_check(void);
extern int plm_sj_queue_preview(uint32_t mw, uint32_t mh, uint32_t sw, uint32_t sh, uint32_t *out_rows);
extern int plm_sj_grade_capture_err(uint32_t req, uint32_t weight, uint32_t level, uint32_t glow_mode);
extern uint32_t plm_sj_jpeg_busy_skip(uint32_t req, uint32_t a, uint32_t b, uint32_t c);
extern uint32_t plm_sj_jpeg_run(uint32_t req, uint32_t a, uint32_t b, uint32_t c, uint32_t enabled, uint32_t weight, uint32_t grain_packed, uint32_t *tbl);
extern void plm_sj_start(void);
extern uint32_t plm_sj_ready(void);
extern void plm_sj_transfer_tile_cached(unsigned char *y, unsigned char *uv, uint32_t w, uint32_t h, unsigned char *tile, uint32_t rows, int use_lane);
extern void plm_sj_adapt_columns_run(unsigned char *uv, uint32_t w, uint32_t h);
extern int plm_sj_reserve_with_alloc(uint32_t seq);
extern void plm_sj_grade_lut_check(uint32_t req);

extern uint32_t plm_prev_encode(uint32_t request, uint32_t owner);
extern uint32_t plm_prev_grain_weight(uint32_t owner, uint32_t width, uint32_t *size);
extern void plm_prev_grade_grain_row(unsigned char *row, uint32_t width, struct film_grain grain, uint32_t weight);
extern void plm_prev_copy_pixels(unsigned char *dst, const unsigned char *src, uint32_t bytes);
extern void plm_prev_invalidate_span(const volatile void *d, uint32_t bytes);
extern void plm_prev_clean_span(const volatile void *d, uint32_t bytes);
extern int plm_prev_plane_cache(uint32_t addr, uint32_t bytes);
extern int plm_prev_context(uint32_t addr, uint32_t bytes);
extern void plm_prev_set_busy(uint32_t v);

extern int plm_mg_identity_plane(uint32_t addr, uint32_t bytes);
extern int plm_mg_main_luma(uint32_t req, uint32_t *out_w, uint32_t *out_h);
extern void plm_mg_copy_bytes(unsigned char *to, const unsigned char *from, uint32_t width);
extern void plm_mg_queue_tile(unsigned index, uint32_t width, const unsigned char *src, uint32_t rows);
extern uint32_t plm_mg_tile_state(unsigned index);
extern void plm_mg_set_busy(uint32_t v);
extern uint32_t plm_mg_notice_visible(void);
extern void plm_mg_grain_rows(unsigned char *y, uint32_t w, uint32_t h, uint32_t pitch, int cached, uint32_t first, uint32_t count);
extern void plm_mg_transfer(unsigned char *y, uint32_t w, uint32_t pitch, int cached, uint32_t first, unsigned char *tile, int commit);
extern uint32_t plm_mg_master_jpeg(uint32_t req, uint32_t owner);
extern void plm_mg_master_grain(unsigned char *y, uint32_t w, uint32_t h, uint32_t pitch, uint32_t workers);
extern void plm_mg_set_hook_ready(void);
extern void plm_mg_set_hook_busy(void);
extern int full_master_grain_busy(void);
extern int full_master_glow_only(void);
extern void full_master_grain_notice_visible(void);
extern int full_master_grain_worker(unsigned index);
extern int full_master_grain_install(void);

extern void plm_skin_set_busy(uint32_t v);
extern unsigned plm_skin_merge_span(unsigned lefts[4], unsigned rights[4], unsigned count, unsigned nl, unsigned nr);
extern void plm_skin_copy_span(unsigned char *dst, const unsigned char *src, unsigned n);

/* Mock firmware call counters & backing buffers */
Z72_MOCK_MEM_DEFINE_REGION(g_still_pt, 16384u);
Z72_MOCK_MEM_DEFINE_REGION(g_master_pt, 16384u);
Z72_MOCK_MEM_DEFINE_REGION(g_desc, 64u);
Z72_MOCK_MEM_DEFINE_REGION(g_owner, 0x430u);
Z72_MOCK_MEM_DEFINE_REGION(g_output, 0x100u);
Z72_MOCK_MEM_DEFINE_REGION(g_dma_event, 4u);
Z72_MOCK_MEM_DEFINE_REGION(g_dma_lock, 4u);
Z72_MOCK_MEM_DEFINE_REGION(g_dma_pool, 80u);
Z72_MOCK_MEM_DEFINE_REGION(g_skin_block, 512u);
Z72_MOCK_MEM_DEFINE_REGION(g_pool0_hdr, 64u);
Z72_MOCK_MEM_DEFINE_REGION(g_sj_sig, 16u);
Z72_MOCK_MEM_DEFINE_REGION(g_dma_sigs, 64u);
Z72_MOCK_MEM_DEFINE_REGION(g_req_hdr, 64u);

static unsigned mock_memcpy_calls;
static unsigned mock_slp_calls;
static int mock_last_slp;
static unsigned mock_dly_calls;
static uint32_t mock_last_dly;
static int mock_lock_ok = 1;
static unsigned mock_native_jpeg_calls;
static int mock_mode_ok;
static int mock_cre_tsk_id = 77;
static int mock_sta_tsk_rc;

static void stub_copy(void *d, const void *s, uint32_t n) { ++mock_memcpy_calls; memcpy(d, s, n); }
static int stub_dly(uint32_t ms) { ++mock_dly_calls; mock_last_dly = ms; return 0; }
static int stub_slp(int tmout) { ++mock_slp_calls; mock_last_slp = tmout; return 0; }
static void stub_sleep_void(uint32_t ms) { ++mock_dly_calls; mock_last_dly = ms; }
static int stub_lock(uint32_t id, uint32_t t) { (void)id; (void)t; return mock_lock_ok; }
static void stub_unlock(uint32_t id) { (void)id; }
static uint32_t stub_pa(uint32_t va) { return va; }
static uint32_t stub_native_jpeg(uint32_t r, uint32_t a, uint32_t b, uint32_t c)
{
    (void)r; (void)a; (void)b; (void)c;
    ++mock_native_jpeg_calls;
    return 0x1234u;
}
static uint32_t stub_main_jpeg(uint32_t r) { (void)r; ++mock_native_jpeg_calls; return 0x5678u; }
static int stub_mode_ok(uint32_t s) { (void)s; return mock_mode_ok; }
static void *stub_slave_alloc(uint32_t b, uint32_t p) { (void)b; (void)p; return 0; }
static void stub_slave_free(void *p) { (void)p; }
static int stub_cre_tsk(const void *t) { (void)t; return mock_cre_tsk_id; }
static int stub_sta_tsk(int id, uint32_t a) { (void)id; (void)a; return mock_sta_tsk_rc; }

static void setup_env(void)
{
    z72_mock_mmio_reset_all();
    plm_peer_clean_calls = plm_peer_inv_calls = plm_peer_clean_inv_calls = 0;
    plm_wake_lut_id = -1;
    plm_wake_armed_val = 1;
    loan.lease = 0; loan.physical = 0; loan.mapped = 0;
    direct_state = 0;
    plm_d64_ctx_ok = 1;
    plm_d64_valid_ok = 1;
    plm_d64_xlate_val = 0;
    plm_d64_begin_calls = plm_d64_close_calls = 0;
    plm_backup_fail = 0;
    plm_backup_allocs = plm_backup_frees = 0;
    mock_preview_settings_val = 0;
    mock_master_settings_val = 0;
    mock_native_encode_calls = 0;
    mock_assist_wake_calls = 0;
    mock_inline_install_calls = 0;
    mock_inline_install_rc = Z72_INLINE_READY;
    mock_memcpy_calls = mock_slp_calls = mock_dly_calls = mock_native_jpeg_calls = 0;
    mock_last_slp = 0;
    mock_last_dly = 0;
    mock_lock_ok = 1;
    mock_mode_ok = 0;
    mock_cre_tsk_id = 77;
    mock_sta_tsk_rc = 0;

    memset(g_still_pt, 0, sizeof(g_still_pt));
    memset(g_master_pt, 0, sizeof(g_master_pt));
    memset(g_desc, 0, sizeof(g_desc));
    memset(g_owner, 0, sizeof(g_owner));
    memset(g_output, 0, sizeof(g_output));
    memset(g_dma_pool, 0, sizeof(g_dma_pool));
    memset(g_skin_block, 0, sizeof(g_skin_block));
    memset(g_pool0_hdr, 0, sizeof(g_pool0_hdr));
    memset(g_sj_sig, 0, sizeof(g_sj_sig));
    memset(g_dma_sigs, 0, sizeof(g_dma_sigs));
    memset(g_req_hdr, 0, sizeof(g_req_hdr));

    /* Populate identity page table entries for 0xc8000000..0xc8f00000 (cached & uncached). */
    for (uint32_t page = 0xc80u; page < 0xc90u; ++page) {
        uint32_t ent = (page << 20) | ((page & 1u) ? 0x14426u : 0x14422u);
        memcpy(g_still_pt + page * 4u, &ent, 4u);
    }
    for (uint32_t page = 0xb60u; page < 0xb70u; ++page) {
        uint32_t ent = (page << 20) | ((page & 1u) ? 0x14426u : 0x14422u);
        memcpy(g_master_pt + page * 4u, &ent, 4u);
    }
    z72_mock_mem_map(0xc18e4000u, g_still_pt, sizeof(g_still_pt));
    z72_mock_mem_map(0xb2b74000u, g_master_pt, sizeof(g_master_pt));
    z72_mock_mem_map(0xc1007874u, g_dma_event, 4u);
    z72_mock_mem_map(0xc1007878u, g_dma_lock, 4u);
    z72_mock_mem_map(0xc100787cu, g_dma_pool, sizeof(g_dma_pool));
    z72_mock_mem_map(0xc167b6b8u, g_pool0_hdr, sizeof(g_pool0_hdr));
    z72_mock_mem_map(0x1012daccu, g_sj_sig, sizeof(g_sj_sig));
    z72_mock_mem_map(0x10065428u, g_dma_sigs, 4u);
    z72_mock_mem_map(0xc1000000u, g_req_hdr, sizeof(g_req_hdr));

    Z72_MOCK_CALL_TABLE(calls,
        Z72_MOCK_CALL_ENTRY(0x101675b8u, stub_copy),
        Z72_MOCK_CALL_ENTRY(0x10360facu, stub_copy),
        Z72_MOCK_CALL_ENTRY(0x10036009u, stub_dly),
        Z72_MOCK_CALL_ENTRY(0x1003edd0u, stub_slp),
        Z72_MOCK_CALL_ENTRY(0x103dc539u, stub_sleep_void),
        Z72_MOCK_CALL_ENTRY(0x100f972bu, stub_lock),
        Z72_MOCK_CALL_ENTRY(0x100f970fu, stub_unlock),
        Z72_MOCK_CALL_ENTRY(0x10065a7bu, stub_pa),
        Z72_MOCK_CALL_ENTRY(0x1012dacdu, stub_native_jpeg),
        Z72_MOCK_CALL_ENTRY(0x102b3363u, stub_main_jpeg),
        Z72_MOCK_CALL_ENTRY(0x10135ac1u, stub_mode_ok),
        Z72_MOCK_CALL_ENTRY(0x10069db9u, stub_slave_alloc),
        Z72_MOCK_CALL_ENTRY(0x10069e07u, stub_slave_free),
        Z72_MOCK_CALL_ENTRY(0x1003bc3cu, stub_cre_tsk),
        Z72_MOCK_CALL_ENTRY(0x1003c2f0u, stub_sta_tsk),
    );
    Z72_MOCK_CALL_INSTALL(calls);
}

Z72_TEST(test_still_jpeg_core_helpers_wbwa_and_dma)
{
    setup_env();
    /* ram(), overlap(), disjoint() */
    Z72_ASSERT_EQ(plm_sj_ram(0xc1000000u, 16u), 1);
    Z72_ASSERT_EQ(plm_sj_ram(0xc1000001u, 16u), 0);
    Z72_ASSERT_EQ(plm_sj_ram(0xb1000000u, 16u), 0);
    Z72_ASSERT_EQ(plm_sj_overlap(100u, 50u, 120u, 10u), 1);
    Z72_ASSERT_EQ(plm_sj_overlap(100u, 20u, 120u, 10u), 0);
    Z72_ASSERT_EQ(plm_sj_disjoint(0x1000u, 0x2000u, 64u, 8u, 0x3000u, 0x4000u, 64u, 8u), 1);
    Z72_ASSERT_EQ(plm_sj_disjoint(0x1000u, 0x2000u, 64u, 8u, 0x1040u, 0x4000u, 64u, 8u), 0);

    /* map_plane(): uncached(0), cached(1), mixed(2), invalid(-1) */
    Z72_ASSERT_EQ(plm_sj_map_plane(0xc8000000u, 4096u), 0);
    Z72_ASSERT_EQ(plm_sj_map_plane(0xc8100000u, 4096u), 1);
    Z72_ASSERT_EQ(plm_sj_map_plane(0xc80f0000u, 0x20000u), 2);
    Z72_ASSERT_EQ(plm_sj_map_plane(0xc8000001u, 4096u), -1);
    Z72_ASSERT_EQ(plm_sj_map_plane(0xc7000000u, 4096u), -1);

    /* decode(): odd width, unaligned cached pitch, valid uncached, valid cached */
    uintptr_t daddr = (uintptr_t)g_desc;
    z72_mock_mem_map(daddr, g_desc, sizeof(g_desc));
    g_desc[0] = 1u;
    *(uint16_t *)(g_desc + 2u) = 192u;
    *(uint16_t *)(g_desc + 4u) = 192u;
    *(uint16_t *)(g_desc + 10u) = 161u; /* odd width rejected */
    *(uint16_t *)(g_desc + 12u) = 64u;
    *(uint32_t *)(g_desc + 0x14u) = 0xc8000000u;
    *(uint32_t *)(g_desc + 0x18u) = 0xc8200000u;
    uint32_t ow = 0, oh = 0; int cy = 0, cuv = 0;
    Z72_ASSERT_EQ(plm_sj_decode((uint32_t)daddr, &ow, &oh, &cy, &cuv), 0);
    *(uint16_t *)(g_desc + 10u) = 160u;
    Z72_ASSERT_EQ(plm_sj_decode((uint32_t)daddr, &ow, &oh, &cy, &cuv), 1);
    Z72_ASSERT_EQ(ow, 160u);
    Z72_ASSERT_EQ(cy, 0);
    /* Cached plane with 32B-only pitch (160) rejected; 64B pitch (192) accepted. */
    *(uint32_t *)(g_desc + 0x14u) = 0xc8100000u;
    *(uint16_t *)(g_desc + 2u) = 160u;
    Z72_ASSERT_EQ(plm_sj_decode((uint32_t)daddr, &ow, &oh, &cy, &cuv), 0);
    *(uint16_t *)(g_desc + 2u) = 192u;
    Z72_ASSERT_EQ(plm_sj_decode((uint32_t)daddr, &ow, &oh, &cy, &cuv), 1);
    Z72_ASSERT_EQ(cy, 1);

    /* prepare_table(), tile_idle(), copy_line() (0B, 32B aligned, 4B aligned, unaligned) */
    uint32_t tbl[32] = {0};
    plm_sj_reset_table_ready();
    plm_sj_prepare_table(0u, tbl, sizeof(tbl));
    Z72_ASSERT_EQ(plm_sj_table_ready(), 1u);
    plm_sj_prepare_table(1u, tbl, sizeof(tbl));
    Z72_ASSERT_EQ(plm_sj_table_ready(), 3u);
    Z72_ASSERT_EQ(plm_sj_tile_idle(0u, 5u, 5u), 1);
    Z72_ASSERT_EQ(plm_sj_tile_idle(0u, 5u, 4u), 0);

    static _Alignas(64) unsigned char sbuf[128], dbuf[128];
    for (unsigned i = 0; i < sizeof(sbuf); ++i) sbuf[i] = (unsigned char)(i + 7u);
    plm_sj_copy_line(dbuf, sbuf, 0u);
    plm_sj_copy_line(dbuf, sbuf, 64u);
    Z72_ASSERT_MEM_EQ(dbuf, sbuf, 64u);
    plm_sj_copy_line(dbuf, sbuf, 20u);
    Z72_ASSERT_EQ(mock_memcpy_calls, 1u);
    plm_sj_copy_line(dbuf + 1u, sbuf + 3u, 15u);
    Z72_ASSERT_MEM_EQ(dbuf + 1u, sbuf + 3u, 15u);

    /* z72_jpeg_reserve() guards & warm_wait() all branches */
    plm_sj_set_ready(0u, 1u, 0u, 0u);
    z72_jpeg_reserve();
    plm_sj_set_ready(1u, 1u, 0u, 0u);
    z72_jpeg_reserve(); /* pools empty -> cleanly skips */
    plm_sj_warm_wait(1u, 0u, 0u);
    Z72_ASSERT_EQ(mock_last_slp, 200);
    plm_sj_warm_wait(0u, 3u, 0u);
    Z72_ASSERT_EQ(mock_last_slp, 75);
    plm_sj_warm_wait(0u, 0u, 1u);
    Z72_ASSERT_EQ(mock_last_slp, 50);
    plm_sj_warm_wait(0u, 0u, 0u);
    Z72_ASSERT_EQ(mock_last_slp, -1);
    plm_wake_armed_val = 0;
    plm_sj_warm_wait(1u, 0u, 0u);
    Z72_ASSERT_EQ(mock_last_dly, 100u);
    plm_sj_warm_wait(0u, 2u, 0u);
    Z72_ASSERT_EQ(mock_last_dly, 50u);
    plm_sj_warm_wait(0u, 0u, 1u);
    Z72_ASSERT_EQ(mock_last_dly, 50u);
    plm_sj_warm_wait(0u, 0u, 0u);
    Z72_ASSERT_EQ(mock_last_dly, 50u);
    plm_wake_armed_val = 1;

    /* transfer_tile cached Y/UV + lane publish, and grade_lut_surfaces raw rejection */
    static _Alignas(64) unsigned char y_c[128u * 16u], uv_c[128u * 16u], tile_c[2u * 128u * 16u];
    memset(y_c, 0x33, sizeof(y_c));
    memset(uv_c, 0x80, sizeof(uv_c));
    plm_sj_transfer_tile_cached(y_c, uv_c, 128u, 16u, tile_c, 16u, 1);
    plm_sj_grade_lut_check(0u);
    Z72_ASSERT_GT(plm_peer_clean_inv_calls, 0u);
    Z72_ASSERT_GT(plm_peer_clean_calls, 0u);

    /* raw_live() / raw_finish() & check_lease_owner() */
    plm_sj_set_raw_stream(9u, 0u, 1u, 2u, 9u, 3u);
    Z72_ASSERT_EQ(plm_sj_raw_live(), 1);
    plm_sj_raw_finish(1);
    Z72_ASSERT_EQ(plm_sj_ack_ready(), 1u);
    plm_sj_raw_finish(0);
    Z72_ASSERT_EQ(plm_sj_ack_ready(), 2u);
    plm_sj_set_raw_stream(0u, 0u, 0u, 0u, 0u, 0u);
    plm_sj_check_lease_owner(1u, 9u, 1u, 0u, 1u); /* !beat -> cause 2 */
    Z72_ASSERT_EQ(plm_sj_release_cause(), 2u);
    Z72_ASSERT_EQ(plm_sj_resident_held(), 0u);
    plm_sj_check_lease_owner(1u, 9u, 1u, 5u, 0u); /* !enabled -> cause 1 */
    Z72_ASSERT_EQ(plm_sj_release_cause(), 1u);

    /* wbwa_begin() guards, row_alias(), plane_alias(), wbwa_release() */
    plm_sj_wbwa_guards(1u, 4096u, 4096u, 4096u, 0, 0, 1);
    Z72_ASSERT_EQ(plm_sj_wbwa_mapped(), 0);
    plm_sj_wbwa_guards(0u, 1920u, 1920u, 1920u, 0, 0, 1);
    Z72_ASSERT_EQ(plm_sj_wbwa_mapped(), 0);
    plm_sj_wbwa_guards(0u, 4096u, 4096u, 4096u, 1, 0, 1);
    Z72_ASSERT_EQ(plm_sj_wbwa_mapped(), 0);
    plm_sj_wbwa_guards(0u, 4096u, 4096u, 4096u, 0, 1, 1);
    Z72_ASSERT_EQ(plm_sj_wbwa_mapped(), 0);
    plm_d64_ctx_ok = 0;
    plm_sj_wbwa_guards(0u, 4096u, 4096u, 4096u, 0, 0, 1);
    Z72_ASSERT_EQ(plm_sj_wbwa_mapped(), 0);
    plm_d64_ctx_ok = 1;
    Z72_ASSERT_EQ(plm_sj_row_alias_test(0xc80ff000u, 8192u, 0x50000000u, 0x50100000u), 0x500ff000u);
    Z72_ASSERT_EQ(plm_sj_row_alias_test(0xc80ff000u, 8192u, 0x50000000u, 0x50900000u), 0u);
    Z72_ASSERT_EQ(plm_sj_plane_alias_test(0xc80ff000u, 0x2000u, 0x50000000u, 0x50100000u), 0x500ff000u);
    Z72_ASSERT_EQ(plm_sj_plane_alias_test(0xc80ff000u, 0x2000u, 0x50000000u, 0x50300000u), 0u);
    plm_sj_wbwa_release_empty();

    /* adapt_columns() guard, forget_extra(), queue_preview() */
    plm_sj_adapt_columns_guard(0, 64u, 1, 0, 4096u, 512u);
    plm_sj_adapt_columns_guard(1, 32u, 1, 0, 4096u, 512u);
    plm_sj_forget_extra();
    uint32_t qrows = 0;
    Z72_ASSERT_EQ(plm_sj_queue_preview(4096u, 2048u, 1920u, 1280u, &qrows), 1);
    Z72_ASSERT_GT(qrows, 0u);
    Z72_ASSERT_EQ(plm_sj_queue_preview(4096u, 2048u, 1921u, 1280u, &qrows), 0);

    /* grade_grain_rows() & apply_glow() on host uncached non-16-multiple image */
    static _Alignas(64) unsigned char img[130u * 64u];
    memset(img, 140, sizeof(img));
    plm_sj_grade_grain_rows(img, 130u, 64u, 130u, 0, 0u, 4u);
    plm_sj_apply_glow(img, 128u, 64u, 128u, 0, 1u, 2u);

    /* dma_identity(), dma_acquire(), dma_check() */
    Z72_ASSERT_EQ(plm_sj_dma_identity(0xc8000000u, 512u), 1);
    Z72_ASSERT_EQ(plm_sj_dma_identity(0xc8000001u, 512u), 0);
    Z72_ASSERT_EQ(plm_sj_dma_identity(0xc7000000u, 512u), 0);
    uint32_t chs[2] = {99u, 99u};
    z72_mock_mem_write32(0xc1007874u, 1u);
    z72_mock_mem_write32(0xc1007878u, 1u);
    mock_lock_ok = 0;
    Z72_ASSERT_EQ(plm_sj_dma_acquire(chs, 2), 0);
    mock_lock_ok = 1;
    plm_sj_dma_reset(0, 0);
    Z72_ASSERT_EQ(plm_sj_dma_check(), 0); /* signature mismatch disables dma cleanly */
    Z72_ASSERT_EQ(plm_sj_dma_check(), 0); /* cached disabled */

    /* grade_capture() error paths, jpeg() busy & off paths, z72_jpeg_start() guard */
    Z72_ASSERT_EQ(plm_sj_grade_capture_err(0u, 1u, 0u, 0u), LUT_JPEG_CONTEXT);
    Z72_ASSERT_EQ(plm_sj_grade_capture_err(0xc1000000u, 1u, 0u, 0u), LUT_JPEG_CONTEXT);
    Z72_ASSERT_EQ(plm_sj_jpeg_busy_skip(0u, 0u, 0u, 0u), 0x1234u);
    Z72_ASSERT_EQ(plm_sj_jpeg_run(0u, 0u, 0u, 0u, 0u, 0u, 0u, tbl), 0x1234u);
    Z72_ASSERT_EQ(plm_sj_jpeg_run(0xc1000000u, 0u, 0u, 0u, 0u, 0u, 2u, tbl), 0x1234u);
    plm_sj_set_ready(0u, 0u, 0u, 0u);
    plm_sj_start();
    Z72_ASSERT_EQ(plm_sj_ready(), 0u);
    Z72_ASSERT_NO_MMIO_FAULTS();
    Z72_ASSERT_NO_CALL_FAULTS();
}

Z72_TEST(test_jpeg_preview_and_master_grain_real_tus)
{
    setup_env();
    /* jpeg_preview.c helpers */
    Z72_ASSERT_EQ(plm_prev_context(0xb1800000u, 0x30u), 1);
    Z72_ASSERT_EQ(plm_prev_context(0xb0000000u, 0x30u), 0);
    Z72_ASSERT_EQ(plm_prev_plane_cache(0xb6000000u, 4096u), 0);
    Z72_ASSERT_EQ(plm_prev_plane_cache(0xb6100000u, 4096u), 1);
    Z72_ASSERT_EQ(plm_prev_plane_cache(0xb5000000u, 4096u), -1);

    uintptr_t oaddr = (uintptr_t)g_owner;
    uintptr_t outaddr = (uintptr_t)g_output;
    z72_mock_mem_map(oaddr, g_owner, sizeof(g_owner));
    z72_mock_mem_map(outaddr, g_output, sizeof(g_output));
    *(uint32_t *)(g_owner + 0x41cu) = (uint32_t)outaddr;

    /* Test preview_grain_weight across full, coarse, medium, fine, and invalid full_width */
    uint32_t sz = FILM_GRAIN_COARSE;
    *(uint16_t *)(g_output + 0x3au) = 0u;
    Z72_ASSERT_EQ(plm_prev_grain_weight((uint32_t)oaddr, 1620u, &sz), 0u);
    *(uint16_t *)(g_output + 0x3au) = 4096u;
    Z72_ASSERT_EQ(plm_prev_grain_weight((uint32_t)oaddr, 4096u, &sz), 256u);
    sz = FILM_GRAIN_COARSE;
    Z72_ASSERT_GT(plm_prev_grain_weight((uint32_t)oaddr, 1620u, &sz), 0u);
    sz = FILM_GRAIN_FINE + 1u;
    Z72_ASSERT_GT(plm_prev_grain_weight((uint32_t)oaddr, 1620u, &sz), 0u);
    sz = FILM_GRAIN_FINE;
    Z72_ASSERT_GT(plm_prev_grain_weight((uint32_t)oaddr, 640u, &sz), 0u);

    static _Alignas(64) unsigned char row[130], ref[130];
    for (unsigned i = 0; i < sizeof(row); ++i) row[i] = ref[i] = (unsigned char)(80u + (i & 63u));
    plm_prev_copy_pixels(row, ref, 130u);
    struct film_grain fg = { 0x112233u, 0x0f0f0f0fu, 0u, FILM_GRAIN_FINE, FILM_GRAIN_BIAS_DEFAULT };
    plm_prev_grade_grain_row(row, 130u, fg, 128u);
    plm_prev_invalidate_span(row + 3u, 50u);
    plm_prev_clean_span(row + 3u, 50u);
    Z72_ASSERT_GT(plm_peer_clean_inv_calls, 0u);
    Z72_ASSERT_GT(plm_peer_clean_calls, 0u);

    /* encode_preview early returns: off, invalid level clamped, invalid request */
    mock_preview_settings_val = 0u;
    Z72_ASSERT_EQ(plm_prev_encode(0u, 0u), 0x42u);
    mock_preview_settings_val = 99u; /* > FILM_GRAIN_HIGH -> clamped to 0 */
    Z72_ASSERT_EQ(plm_prev_encode(0u, 0u), 0x42u);
    mock_preview_settings_val = 2u;
    Z72_ASSERT_EQ(plm_prev_encode(0u, 0u), 0x42u);
    Z72_ASSERT_EQ(mock_native_encode_calls, 3u);

    /* master_grain.c helpers & worker */
    Z72_ASSERT_EQ(plm_mg_identity_plane(0xb6000000u, 4096u), 0);
    Z72_ASSERT_EQ(plm_mg_identity_plane(0xb6100000u, 4096u), 1);
    Z72_ASSERT_EQ(plm_mg_identity_plane(0xb5000000u, 4096u), -1);
    uint32_t mw = 0, mh = 0;
    Z72_ASSERT_EQ(plm_mg_main_luma(0u, &mw, &mh), 0);

    plm_mg_set_busy(0u);
    Z72_ASSERT_EQ(full_master_grain_busy(), 0);
    Z72_ASSERT_EQ(full_master_glow_only(), 0);
    full_master_grain_notice_visible();
    Z72_ASSERT_EQ(plm_mg_notice_visible(), 0u);
    plm_mg_set_busy(2u); /* JPEG_GRAINING */
    Z72_ASSERT_EQ(full_master_grain_busy(), 1);
    full_master_grain_notice_visible();
    Z72_ASSERT_EQ(plm_mg_notice_visible(), 1u);
    plm_mg_set_busy(3u); /* JPEG_GLOWING */
    Z72_ASSERT_EQ(full_master_glow_only(), 1);
    plm_mg_set_busy(0u);

    /* Full worker tile execution + master_grain scheduling */
    static _Alignas(64) unsigned char tile_src[128u * 128u];
    static _Alignas(64) unsigned char tile_buf[128u * 32u];
    memset(tile_src, 128, sizeof(tile_src));
    Z72_ASSERT_EQ(full_master_grain_worker(0u), 0);
    plm_mg_queue_tile(0u, 128u, tile_src, 32u);
    Z72_ASSERT_EQ(full_master_grain_worker(0u), 1);
    Z72_ASSERT_EQ(plm_mg_tile_state(0u), 3u); /* DONE */
    plm_mg_copy_bytes(tile_buf, tile_src, 128u);
    plm_mg_copy_bytes(tile_buf, tile_src, 15u);
    plm_mg_transfer(tile_src, 128u, 128u, 0, 0u, tile_buf, 0);
    plm_mg_transfer(tile_src, 128u, 160u, 1, 0u, tile_buf, 1);
    plm_mg_grain_rows(tile_src, 128u, 128u, 128u, 1, 0u, 4u);
    plm_mg_master_grain(tile_src, 128u, 128u, 128u, 3u);
    Z72_ASSERT_GT(mock_assist_wake_calls, 0u);

    /* master_jpeg fallback & full_master_grain_install */
    mock_master_settings_val = 2u;
    Z72_ASSERT_EQ(plm_mg_master_jpeg(0u, 0u), 0x5678u);
    plm_mg_set_hook_busy();
    Z72_ASSERT_EQ(full_master_grain_install(), 1);
    Z72_ASSERT_EQ(mock_inline_install_calls, 1u);
    Z72_ASSERT_NO_MMIO_FAULTS();
    Z72_ASSERT_NO_CALL_FAULTS();
}

Z72_TEST(test_skin_softening_read_faces_and_filter_errors)
{
    setup_env();
    uintptr_t baddr = (uintptr_t)g_skin_block;
    z72_mock_mem_map(baddr, g_skin_block, sizeof(g_skin_block));

    /* Invalid dimensions and count > 16 */
    struct z72_skin_faces faces = {0};
    *(uint16_t *)(g_skin_block + 6u) = 32u;
    *(uint16_t *)(g_skin_block + 8u) = 128u;
    Z72_ASSERT_EQ(z72_skin_read_faces((uint32_t)baddr, &faces), 0);

    *(uint16_t *)(g_skin_block + 6u) = 1920u;
    *(uint16_t *)(g_skin_block + 8u) = 1280u;
    *(uint32_t *)(g_skin_block + 12u) = 17u;
    Z72_ASSERT_EQ(z72_skin_read_faces((uint32_t)baddr, &faces), 0);

    /* Valid 3 entries: 1 valid, 1 too small (w=8), 1 out-of-bounds x */
    *(uint32_t *)(g_skin_block + 12u) = 3u;
    *(uint16_t *)(g_skin_block + 0x10u + 0u) = 200u;
    *(uint16_t *)(g_skin_block + 0x10u + 2u) = 200u;
    *(uint16_t *)(g_skin_block + 0x10u + 4u) = 120u;
    *(uint16_t *)(g_skin_block + 0x10u + 6u) = 120u;
    *(uint16_t *)(g_skin_block + 0x10u + 18u + 4u) = 8u;
    *(uint16_t *)(g_skin_block + 0x10u + 18u + 6u) = 80u;
    *(uint16_t *)(g_skin_block + 0x10u + 36u + 0u) = 2000u;
    *(uint16_t *)(g_skin_block + 0x10u + 36u + 4u) = 80u;
    *(uint16_t *)(g_skin_block + 0x10u + 36u + 6u) = 80u;
    Z72_ASSERT_EQ(z72_skin_read_faces((uint32_t)baddr, &faces), 1);
    Z72_ASSERT_EQ(faces.count, 1u);

    /* merge_span & copy_span */
    unsigned l[4] = {10u}, r[4] = {20u};
    Z72_ASSERT_EQ(plm_skin_merge_span(l, r, 1u, 18u, 30u), 1u);
    Z72_ASSERT_EQ(r[0], 30u);
    Z72_ASSERT_EQ(plm_skin_merge_span(l, r, 1u, 40u, 50u), 2u);
    unsigned char s[16] = {1, 2, 3, 4, 5}, d[16] = {0};
    plm_skin_copy_span(d, s, 5u);
    Z72_ASSERT_MEM_EQ(d, s, 5u);

    /* z72_skin_filter error paths */
    uint32_t elapsed = 99u;
    Z72_ASSERT_EQ(z72_skin_filter(0, &faces, 0u, 0u, 0u, &elapsed), SKIN_NO_MATCH);
    Z72_ASSERT_EQ(elapsed, 0u);
    Z72_ASSERT_EQ(z72_skin_filter(0, &faces, SKIN_LEVELS, 0u, 0u, &elapsed), SKIN_NO_MATCH);
    faces.count = 0u;
    Z72_ASSERT_EQ(z72_skin_filter(0, &faces, 1u, 0u, 0u, &elapsed), SKIN_NO_MATCH);
    faces.count = 1u;
    struct z72_skin_surface surf = { .width = 100u, .height = 100u };
    Z72_ASSERT_EQ(z72_skin_filter(&surf, &faces, 1u, 0u, 0u, &elapsed), SKIN_UNSUPPORTED);
    surf.width = 8256u; surf.height = 5504u;
    faces.width = 1000u; faces.height = 1000u; /* aspect mismatch */
    Z72_ASSERT_EQ(z72_skin_filter(&surf, &faces, 1u, 0u, 0u, &elapsed), SKIN_UNSUPPORTED);
    faces.width = 1920u; faces.height = 1280u;
    plm_skin_set_busy(1u);
    Z72_ASSERT_EQ(z72_skin_filter(&surf, &faces, 1u, 0u, 0u, &elapsed), SKIN_BUSY);
    plm_skin_set_busy(0u);
    Z72_ASSERT_NO_MMIO_FAULTS();
    Z72_ASSERT_NO_CALL_FAULTS();
}

Z72_TEST(test_flexible_style_tables_all_modes_and_clamping)
{
    Z72_ASSERT_EQ(z72_style_valid(0), 0);
    struct z72_style_fixed style;
    memset(&style, 0, sizeof(style));
    for (unsigned c = 0; c < 3; ++c)
        for (unsigned i = 0; i < 129; ++i)
            style.rgb[c][i] = (uint16_t)(i == 128 ? 4095u : i * 32u);
    Z72_ASSERT_EQ(z72_style_valid(&style), 1);

    /* >4095 and non-monotonic rejected */
    style.rgb[1][50] = 4096u;
    Z72_ASSERT_EQ(z72_style_valid(&style), 0);
    style.rgb[1][50] = style.rgb[1][49] - 1u;
    Z72_ASSERT_EQ(z72_style_valid(&style), 0);
    style.rgb[1][50] = (uint16_t)(50u * 32u);

    /* div31 & rgb interpolation (including knot 127 and >=4095) */
    Z72_ASSERT_EQ(z72_style_div31(0), 0);
    Z72_ASSERT_EQ(z72_style_div31(31), 1);
    Z72_ASSERT_EQ(z72_style_div31(-31), -1);
    Z72_ASSERT_EQ(z72_style_div31(16), 1);
    Z72_ASSERT_EQ(z72_style_div31(-16), -1);
    style.rgb[0][127] = 4095u;
    style.rgb[0][128] = 4000u; /* descending last interval */
    Z72_ASSERT_EQ(z72_style_rgb(style.rgb[0], 4095u), 4000u);
    Z72_ASSERT_LT(z72_style_rgb(style.rgb[0], 4080u), 4095u);
    style.rgb[0][127] = 127u * 32u;
    style.rgb[0][128] = 4095u;
    Z72_ASSERT_EQ(z72_style_rgb(style.rgb[0], 4094u), 4094u);

    /* Paired delta clamping (low, high, and out-of-range base rejection) */
    struct z72_style_state st;
    memset(&st, 0, sizeof(st));
    st.cpxs[0][0] = 500;
    st.cpxs[1][0] = 400;
    style.cpxs_delta[0][0] = 100;
    Z72_ASSERT_EQ(z72_style_delta(&st, &style, 0, 0, 1), 11);
    st.cpxs[0][0] = -500;
    st.cpxs[1][0] = -400;
    style.cpxs_delta[0][0] = -100;
    Z72_ASSERT_EQ(z72_style_delta(&st, &style, 0, 0, 1), -12);
    st.cpxs[0][0] = 600;
    Z72_ASSERT_EQ(z72_style_delta(&st, &style, 0, 0, 1), 0);
    st.cpxs[0][0] = 0; st.cpxs[1][0] = 0;
    style.cpxs_delta[0][0] = 10;

    /* Coefficient & knot across all chroma modes */
    Z72_ASSERT_EQ(z72_style_coefficient(&st, &style, 0, 0, 0, Z72_STYLE_LUT_BASE), 256);
    Z72_ASSERT_EQ(z72_style_coefficient(&st, &style, 0, 0, 0, Z72_STYLE_LUT_PREVIEW), 266);
    Z72_ASSERT_EQ(z72_style_coefficient(&st, &style, 2, 0, 0, Z72_STYLE_LUT_BASE), 0);
    st.rgb_mode = 1;
    Z72_ASSERT_EQ(z72_style_knot(&st, &style, 0, 64, Z72_STYLE_LUT_BASE), 4095u);
    st.rgb_mode = 2;
    Z72_ASSERT_EQ(z72_style_knot(&st, &style, 1, 62, Z72_STYLE_LUT_BASE), 4095u);

    /* z72_style_prepare / commit / ram bounds */
    struct z72_style_transaction tx;
    Z72_ASSERT_EQ(z72_style_prepare(0, &tx, 0, &style, 1, Z72_STYLE_CHROMA_NORMAL), -1);
    Z72_ASSERT_EQ(z72_style_ram(0xb0000000u, 16u), 1);
    Z72_ASSERT_EQ(z72_style_ram(0xb0000002u, 16u), 0);
    Z72_ASSERT_EQ(z72_style_ram(0x10000000u, 16u), 0);
    z72_style_commit(&st, &tx);
    (void)st;
}

int main(void)
{
    Z72_RUN(test_still_jpeg_core_helpers_wbwa_and_dma);
    Z72_RUN(test_jpeg_preview_and_master_grain_real_tus);
    Z72_RUN(test_skin_softening_read_faces_and_filter_errors);
    Z72_RUN(test_flexible_style_tables_all_modes_and_clamping);
    return z72_test_summary();
}
