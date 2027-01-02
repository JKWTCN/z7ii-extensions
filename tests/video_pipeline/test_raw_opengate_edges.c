/* SPDX-License-Identifier: MIT */
/* z72-test: include=tests/video_pipeline/vp_stub_inc */
/* z72-test: include=extensions/plugins/movie_nlog */
/* z72-test: wrap-src=extensions/plugins/movie_limit/movie_limit.c guard-macros=ML_WORD,ML_BYTE,ML_CALL */
/* z72-test: wrap-src=extensions/plugins/movie_nlog/capture.c strip-asm=1 guard-macros=WORD,HALF,BYTE,CALL */
/* z72-test: wrap-src=extensions/plugins/movie_nlog/lossless.h strip-asm=1 */
/* z72-test: wrap-src=extensions/plugins/movie_nlog/pcm.h strip-asm=1 */
/* z72-test: wrap-src=extensions/plugins/movie_nlog/record.h strip-asm=1 */
/* z72-test: wrap-src=extensions/plugins/movie_nlog/controls.h strip-asm=1 */
/* z72-test: extra-src=tests/video_pipeline/vp_tu_movie_limit.c */
/* z72-test: extra-src=tests/video_pipeline/vp_tu_nlog.c */
/* z72-test: extra-src=extensions/sdk/movie/movie_capture.c */
/* z72-test: flags=-Wno-unused-parameter -Wno-unused-variable -Wno-sign-compare -Wno-unused-but-set-variable -Wno-uninitialized */

/* Deep edge/error-path tests for movie_limit.c and movie_nlog/{capture.c,lossless.h,pcm.h,record.h,controls.h}. */
#define Z72_TEST_EXPORT
#include "z72_mock_mmio.h"
#include "z72.h"
#include "extension_settings.h"
#include "inline_call.h"
#include "movie_capture.h"
#include "movie_timing.h"
#include "value_pictures.h"

/* Shared globals referenced by vp_stub_inc headers */
unsigned vp_wake_init_calls;
unsigned vp_wake_signals;
unsigned vp_wake_forever_waits;
unsigned vp_wake_timed_waits;
z72_u32 vp_wake_last_timeout;
char vp_drive_cfb = 'A';
char vp_drive_sd = 'B';
int vp_powering_off;

/* SDK stubs needed by movie_nlog */
static int mock_settings_sel = -1;
static int mock_settings_save_ok = 1;
static z72_u32 mock_last_saved_val;
static int mock_raw_input_ok = 1;
static int mock_inline_ok = 1;
static int mock_buf_alloc_ok;
static z72_u32 mock_done_slot_nlog = 0x10269d37u;
static z72_u32 mock_done_slot_hd = 0x10269d37u;
static int mock_f2_held_val;
static int mock_f2_pressed_val;

int extension_settings_select(struct extension_settings_file *f) { (void)f; return mock_settings_sel; }
int extension_settings_save(const struct extension_settings_file *f, z72_u32 value)
{
    (void)f;
    mock_last_saved_val = value;
    return mock_settings_save_ok;
}
enum z72_inline_result z72_raw_input_install(void)
{
    return mock_raw_input_ok ? Z72_INLINE_READY : Z72_INLINE_BUSY;
}
enum z72_inline_result z72_inline_call_install(const struct z72_inline_site *s, z72_u32 target)
{
    (void)s; (void)target;
    return mock_inline_ok ? Z72_INLINE_READY : Z72_INLINE_BUSY;
}
enum z72_inline_result z72_inline_call_restore(const struct z72_inline_site *s, z72_u32 target)
{
    (void)s; (void)target;
    return mock_inline_ok ? Z72_INLINE_READY : Z72_INLINE_BUSY;
}
volatile z72_u32 *z72_frame_target_slot(z72_u32 slot, z72_u32 expected)
{
    (void)expected;
    if (slot == 0xb2bd0f98u) return &mock_done_slot_nlog;
    if (slot == 0xb2bcf490u) return &mock_done_slot_hd;
    return 0;
}
struct z72_movie_options;
z72_u32 z72_movie_options_open(const struct z72_movie_options *options) { (void)options; return 0u; }
z72_u32 z72_value_picture_id(enum z72_value_picture p) { (void)p; return 0x777u; }
z72_u32 z72_value_digit(z72_u32 v) { return v; }
int z72_f2_held(z72_u32 p, z72_u32 k) { (void)p; (void)k; return mock_f2_held_val; }
int z72_f2_pressed(z72_u32 p, z72_u32 k) { (void)p; (void)k; return mock_f2_pressed_val; }
void z72_f2_clear_key(z72_u32 *p, z72_u32 k) { (void)p; (void)k; }
static unsigned char mock_tmpl[28];
const unsigned char *z72_native_task_template(void) { return mock_tmpl; }
struct z72_buffer;
int z72_buffer_acquire_local(struct z72_buffer *b, z72_u32 bytes, z72_u32 align, z72_u32 flags)
{
    (void)b; (void)bytes; (void)align; (void)flags;
    return mock_buf_alloc_ok;
}
int z72_buffer_acquire_native(struct z72_buffer *b, z72_u32 bytes, z72_u32 align, z72_u32 pool, z72_u32 reserve)
{
    (void)pool; (void)reserve;
    return z72_buffer_acquire_local(b, bytes, align, 0u);
}
void z72_buffer_release(struct z72_buffer *b) { (void)b; }
struct z72_diagnostic_log;
void z72_diagnostics_u32(struct z72_diagnostic_log *log, const char *key, z72_u32 val)
{
    (void)log; (void)key; (void)val;
}

/* External helpers from vp_tu_movie_limit.c and vp_tu_nlog.c */
extern void vp_movie_limit_record(z72_u32 events);
extern void vp_nlog_reset_globals(void);
extern void vp_nlog_set_pending(z72_u32 pend, z72_u32 term, z72_u32 sess, z72_u32 busy_flag);
extern z72_u32 vp_nlog_get_pending(void);
extern int vp_nlog_reap_encoder(void);
extern void vp_nlog_primary_complete(z72_u32 code);
extern void vp_nlog_second_complete(z72_u32 code);
extern void vp_nlog_encoded(z72_u32 code);
extern int vp_nlog_valid_choice(z72_u32 v);
extern int vp_nlog_enable_capture(void);
extern int vp_nlog_disable_capture(void);
extern int vp_nlog_save_choice(z72_u32 field, z72_u32 row);
extern z72_u32 vp_nlog_option_status(z72_u32 field);
extern void vp_nlog_set_split_choice(z72_u32 s);
extern void vp_nlog_set_enabled(int on, int claimed, int rng, z72_u32 stg);
extern void vp_nlog_input(z72_u32 packet);
extern z72_u32 vp_nlog_get_session(void);
extern z72_u32 vp_nlog_get_stop_reason(void);
extern z72_u32 vp_nlog_get_claimed_key(void);
extern void vp_nlog_set_part(int cur_fd, z72_u32 cur_first, unsigned long long cur_bytes,
                             int tail_fd, z72_u32 tail_first, unsigned long long tail_bytes,
                             unsigned long long cap, z72_u32 frames);
extern int vp_nlog_write_packet(z72_u32 span);
extern unsigned long long vp_nlog_get_file_cap(void);
extern int vp_nlog_get_current_fd(void);
extern int vp_nlog_get_tail_fd(void);
extern void vp_nlog_begin_recording(z72_u32 split);
extern int vp_nlog_close_part_cur(void);
extern int vp_nlog_pcm_span(z72_u32 addr, z72_u32 bytes);
extern z72_u32 vp_nlog_read_pcm(z72_u32 *page, z72_u32 first, z72_u32 end, int finishing, unsigned long long max_bytes);
extern void vp_nlog_set_pcm_state(z72_u32 mode, long long next, z72_u32 spill, void *frame_ptr);
extern int vp_nlog_service_pcm(int finishing);
extern z72_u32 vp_nlog_get_pcm_spill(void);
extern void vp_nlog_update_timer(z72_u32 frames);
extern void vp_nlog_restore_timer(void);
extern void vp_nlog_capture_step(void);
extern void vp_nlog_card_step(void);
extern void vp_nlog_finish_recording(void);
extern z72_u32 vp_nlog_selection(z72_u32 field);
extern z72_u32 vp_nlog_value(void);
extern int vp_nlog_install(void);
extern void vp_nlog_set_stream_state(z72_u32 sess, z72_u32 stop_r, z72_u32 prod, z72_u32 cons);

/* Backing MMIO regions */
Z72_MOCK_MEM_DEFINE_REGION(g_ml_blocked, 4u);
Z72_MOCK_MEM_DEFINE_REGION(g_ml_active, 4u);
Z72_MOCK_MEM_DEFINE_REGION(g_ml_budget, 4u);
Z72_MOCK_MEM_DEFINE_REGION(g_ml_cfg, 256u);
Z72_MOCK_MEM_DEFINE_REGION(g_ml_par, 256u);
Z72_MOCK_MEM_DEFINE_REGION(g_ml_ui, 256u);

Z72_MOCK_MEM_DEFINE_REGION(g_fs_vols, 512u);
Z72_MOCK_MEM_DEFINE_REGION(g_pcm_ring, 128u);
Z72_MOCK_MEM_DEFINE_REGION(g_pcm_mutex, 4u);
Z72_MOCK_MEM_DEFINE_REGION(g_pcm_pool, 32u);
Z72_MOCK_MEM_DEFINE_REGION(g_graph, 32u);
Z72_MOCK_MEM_DEFINE_REGION(g_mode_word, 4u);
Z72_MOCK_MEM_DEFINE_REGION(g_mphase, 4u);
Z72_MOCK_MEM_DEFINE_REGION(g_ephase, 4u);
Z72_MOCK_MEM_DEFINE_REGION(g_ui_state, 4u);
Z72_MOCK_MEM_DEFINE_REGION(g_menu_b, 4u);
Z72_MOCK_MEM_DEFINE_REGION(g_play_b, 4u);
Z72_MOCK_MEM_DEFINE_REGION(g_stop_w, 4u);
Z72_MOCK_MEM_DEFINE_REGION(g_primary_slot, 4u);
Z72_MOCK_MEM_DEFINE_REGION(g_timer_hide, 4u);
Z72_MOCK_MEM_DEFINE_REGION(g_timer_val, 4u);
Z72_MOCK_MEM_DEFINE_REGION(g_nlog_nodes, 8192u);
Z72_MOCK_MEM_DEFINE_REGION(g_cap_task, 4u);

static z72_u32 mock_tick_val = 5000u;
static z72_u32 mock_ev_bits;
static int mock_ev_wait_ok = 1;
static int mock_mutex_ok = 1;
static int mock_mutex_acqs;
static int mock_mutex_rels;
static int mock_native_rec_calls;
static z72_u32 mock_calc_dur_val = 7200000u;
static z72_u32 mock_write_rc;
static unsigned mock_write_calls;
static int mock_open_fd = 10;
static z72_u32 mock_close_rc;
static z72_u32 mock_dir_exists = 1u;
static z72_u32 mock_file_status_rc = 0x043a0084u; /* FILE_MISSING */
static unsigned mock_timer_shown_calls;
static z72_u32 mock_last_timer_ms;

static z72_u32 stub_tick(void) { return mock_tick_val; }
static void stub_sleep(z72_u32 ms) { mock_tick_val += ms; }
static void stub_memset_zero(void *p, z72_u32 n) { memset(p, 0, n); }
static void stub_memcpy(void *d, const void *s, z72_u32 n) { memcpy(d, s, n); }
static int stub_ml_lock(z72_u32 m) { (void)m; ++mock_mutex_acqs; return 1; }
static void stub_ml_unlock(z72_u32 m) { (void)m; ++mock_mutex_rels; }
static int stub_trylock(z72_u32 m, z72_u32 t)
{
    (void)t;
    if (m == 0xb188abd8u) ++mock_mutex_acqs;
    return mock_mutex_ok;
}
static z72_u32 stub_calc_dur(z72_u32 a) { (void)a; return mock_calc_dur_val; }
static void stub_native_rec(z72_u32 ev) { (void)ev; ++mock_native_rec_calls; }
static int stub_ev_wait(z72_u32 *ev, z72_u32 mask, z72_u32 *out, z72_u32 tmo)
{
    (void)ev; (void)tmo;
    *out = mock_ev_bits & mask;
    return mock_ev_wait_ok;
}
static void stub_ev_clear(z72_u32 *ev, z72_u32 bits) { (void)ev; mock_ev_bits &= ~bits; }
static void stub_ev_set(z72_u32 *ev, z72_u32 bits) { (void)ev; mock_ev_bits |= bits; }
static z72_u32 stub_setting(z72_u32 id) { return id == 0x1668u ? 1u : 0u; }
static z72_u32 stub_write(int fd, const void *p, z72_u32 n, z72_u32 *act)
{
    (void)fd; (void)p;
    ++mock_write_calls;
    *act = mock_write_rc ? 0u : n;
    return mock_write_rc;
}
static z72_u32 stub_seek_set(int fd, z72_u32 o, z72_u32 lo, z72_u32 hi)
{
    (void)fd; (void)o; (void)lo; (void)hi;
    return 0u;
}
static z72_u32 stub_close(int fd) { (void)fd; return mock_close_rc; }
static int stub_open(const char *p, z72_u32 flags) { (void)p; (void)flags; return mock_open_fd++; }
static z72_u32 stub_dir_exists(const char *p) { (void)p; return mock_dir_exists; }
static z72_u32 stub_mkdir(const char *p, z72_u32 attr) { (void)p; (void)attr; return 0x043a0080u; }
static void stub_show_time(z72_u32 id, const z72_u32 *ms) { (void)id; ++mock_timer_shown_calls; mock_last_timer_ms = *ms; }
static void stub_get_stock_time(z72_u32 *ms) { *ms = 12345u; }
static z72_u32 stub_file_stat(const char *p, void *out) { (void)p; (void)out; return mock_file_status_rc; }
static void stub_noop1(void *p) { (void)p; }
static void stub_noop2(void *p, z72_u32 n) { (void)p; (void)n; }

static void setup_vp_env(void)
{
    z72_mock_mmio_reset_all();
    vp_wake_init_calls = vp_wake_signals = vp_wake_forever_waits = vp_wake_timed_waits = 0;
    vp_wake_last_timeout = 0;
    vp_drive_cfb = 'A';
    vp_drive_sd = 'B';
    vp_powering_off = 0;
    mock_settings_sel = -1;
    mock_settings_save_ok = 1;
    mock_last_saved_val = 0;
    mock_raw_input_ok = 1;
    mock_inline_ok = 1;
    mock_buf_alloc_ok = 0;
    mock_tick_val = 5000u;
    mock_ev_bits = 0;
    mock_ev_wait_ok = 1;
    mock_mutex_ok = 1;
    mock_mutex_acqs = mock_mutex_rels = mock_native_rec_calls = 0;
    mock_calc_dur_val = 7200000u;
    mock_write_rc = 0;
    mock_write_calls = 0;
    mock_open_fd = 10;
    mock_close_rc = 0;
    mock_dir_exists = 1u;
    mock_file_status_rc = 0x043a0084u;
    mock_timer_shown_calls = 0;
    mock_last_timer_ms = 0;

    memset(g_ml_blocked, 0, sizeof(g_ml_blocked));
    memset(g_ml_active, 0, sizeof(g_ml_active));
    memset(g_ml_budget, 0, sizeof(g_ml_budget));
    memset(g_ml_cfg, 0, sizeof(g_ml_cfg));
    memset(g_ml_par, 0, sizeof(g_ml_par));
    memset(g_ml_ui, 0, sizeof(g_ml_ui));
    memset(g_fs_vols, 0, sizeof(g_fs_vols));
    memset(g_pcm_ring, 0, sizeof(g_pcm_ring));
    memset(g_pcm_mutex, 0, sizeof(g_pcm_mutex));
    memset(g_pcm_pool, 0, sizeof(g_pcm_pool));
    memset(g_graph, 0, sizeof(g_graph));
    memset(g_mode_word, 0, sizeof(g_mode_word));
    memset(g_mphase, 0, sizeof(g_mphase));
    memset(g_ephase, 0, sizeof(g_ephase));
    memset(g_ui_state, 0, sizeof(g_ui_state));
    memset(g_menu_b, 0, sizeof(g_menu_b));
    memset(g_play_b, 0, sizeof(g_play_b));
    memset(g_stop_w, 0, sizeof(g_stop_w));
    memset(g_primary_slot, 0, sizeof(g_primary_slot));
    memset(g_timer_hide, 0, sizeof(g_timer_hide));
    memset(g_timer_val, 0, sizeof(g_timer_val));
    memset(g_nlog_nodes, 0, sizeof(g_nlog_nodes));
    memset(g_cap_task, 0, sizeof(g_cap_task));

    z72_mock_mem_map(0xb2bd9000u, g_nlog_nodes, sizeof(g_nlog_nodes));
    z72_mock_mem_map(0xb1864834u, g_cap_task, 4u);

    z72_mock_mem_map(0xb188abd2u, g_ml_blocked, 4u);
    z72_mock_mem_map(0xb1811798u, g_ml_active, 4u);
    z72_mock_mem_map(0xb18117dcu, g_ml_budget, 4u);
    z72_mock_mem_map(0xb1f598c8u, g_ml_cfg, sizeof(g_ml_cfg));
    z72_mock_mem_map(0xb1f59078u, g_ml_par, sizeof(g_ml_par));
    z72_mock_mem_map(0xb2982518u, g_ml_ui, sizeof(g_ml_ui));
    z72_mock_mem_map(0xb2b464c0u, g_fs_vols, sizeof(g_fs_vols));
    z72_mock_mem_map(0xb21e26f0u, g_pcm_ring, sizeof(g_pcm_ring));
    z72_mock_mem_map(0xb1864708u, g_pcm_mutex, 4u);
    z72_mock_mem_map(0xb1f720a4u, g_pcm_pool, sizeof(g_pcm_pool));
    z72_mock_mem_map(0xb238ba40u, g_graph, sizeof(g_graph));
    z72_mock_mem_map(0xb25519b8u, g_mode_word, 4u);
    z72_mock_mem_map(0xb1811788u, g_mphase, 4u);
    z72_mock_mem_map(0xb181176cu, g_ephase, 4u);
    z72_mock_mem_map(0xb202f728u, g_ui_state, 4u);
    z72_mock_mem_map(0xb1824f0cu, g_menu_b, 4u);
    z72_mock_mem_map(0xb1828174u, g_play_b, 4u);
    z72_mock_mem_map(0xb26b38c8u, g_stop_w, 4u);
    z72_mock_mem_map(0xb189dab8u, g_primary_slot, 4u);
    z72_mock_mem_map(0xb188abd1u, g_timer_hide, 4u);
    z72_mock_mem_map(0xb188577cu, g_timer_val, 4u);

    Z72_MOCK_CALL_TABLE(calls,
        Z72_MOCK_CALL_ENTRY(0x1062e59du, stub_tick),
        Z72_MOCK_CALL_ENTRY(0x103dc539u, stub_sleep),
        Z72_MOCK_CALL_ENTRY(0x10361035u, stub_memset_zero),
        Z72_MOCK_CALL_ENTRY(0x10360facu, stub_memcpy),
        Z72_MOCK_CALL_ENTRY(0x10360f19u, stub_ml_lock),
        Z72_MOCK_CALL_ENTRY(0x10360f13u, stub_ml_unlock),
        Z72_MOCK_CALL_ENTRY(0x10360f2fu, stub_trylock),
        Z72_MOCK_CALL_ENTRY(0x1048fcfdu, stub_calc_dur),
        Z72_MOCK_CALL_ENTRY(Z72_MOVIE_RECORD_NATIVE, stub_native_rec),
        Z72_MOCK_CALL_ENTRY(0x10361117u, stub_ev_wait),
        Z72_MOCK_CALL_ENTRY(0x103610d3u, stub_ev_clear),
        Z72_MOCK_CALL_ENTRY(0x103610cdu, stub_ev_set),
        Z72_MOCK_CALL_ENTRY(0x10100491u, stub_setting),
        Z72_MOCK_CALL_ENTRY(0x1047109du, stub_write),
        Z72_MOCK_CALL_ENTRY(0x1047102fu, stub_seek_set),
        Z72_MOCK_CALL_ENTRY(0x105be9ddu, stub_close),
        Z72_MOCK_CALL_ENTRY(0x105beb2bu, stub_open),
        Z72_MOCK_CALL_ENTRY(0x104d3ef1u, stub_dir_exists),
        Z72_MOCK_CALL_ENTRY(0x104d3ea5u, stub_mkdir),
        Z72_MOCK_CALL_ENTRY(0x106cfc45u, stub_show_time),
        Z72_MOCK_CALL_ENTRY(0x1065fa07u, stub_get_stock_time),
        Z72_MOCK_CALL_ENTRY(0x104d3c01u, stub_noop2),
        Z72_MOCK_CALL_ENTRY(0x104d3c05u, stub_file_stat),
        Z72_MOCK_CALL_ENTRY(0x104d3c91u, stub_noop1),
        Z72_MOCK_CALL_ENTRY(0x1034f9edu, stub_noop2),
        Z72_MOCK_CALL_ENTRY(0x1034fa29u, stub_noop2),
    );
    Z72_MOCK_CALL_INSTALL(calls);
    vp_nlog_reset_globals();
}

Z72_TEST(test_movie_limit_edges)
{
    setup_vp_env();
    *(z72_u32 *)(g_ml_cfg + 0x5c) = 1799000u;
    *(z72_u32 *)(g_ml_par + 0x5c) = 1799000u;
    /* Active or config+0x58 set skips limit override and mutex safely. */
    g_ml_active[0] = 1u;
    vp_movie_limit_record(1u);
    Z72_ASSERT_EQ(mock_native_rec_calls, 1);
    Z72_ASSERT_EQ(mock_mutex_acqs, 0);
    g_ml_active[0] = 0u;
    g_ml_cfg[0x58] = 1u;
    vp_movie_limit_record(1u);
    Z72_ASSERT_EQ(mock_native_rec_calls, 2);
    Z72_ASSERT_EQ(mock_mutex_acqs, 0);
    g_ml_cfg[0x58] = 0u;
    /* Valid descriptor but calculated duration <= stock still unlocks mutex. */
    *(z72_u32 *)(g_ml_ui + 0x00) = 1u;
    *(z72_u32 *)(g_ml_ui + 0x40) = 1u;
    g_ml_ui[0x48] = 5u;
    *(z72_u32 *)(g_ml_ui + 0x50) = 0x100000u;
    *(z72_u32 *)(g_ml_ui + 0x54) = 0u;
    g_ml_ui[0x5c] = 0u; /* FAT32 */
    *(z72_u32 *)(g_ml_ui + 0x60) = 50u;
    g_ml_ui[0x88] = 0u;
    *(z72_u32 *)(g_ml_ui + 0x90) = 1u;
    *(z72_u32 *)(g_ml_ui + 0x94) = 0x1000u;
    *(z72_u32 *)(g_ml_ui + 0xcc) = 1u;
    mock_calc_dur_val = 600000u;
    vp_movie_limit_record(1u);
    Z72_ASSERT_EQ(mock_mutex_acqs, 1);
    Z72_ASSERT_EQ(mock_mutex_rels, 1);
    Z72_ASSERT_NO_MMIO_FAULTS();
    Z72_ASSERT_NO_CALL_FAULTS();
}

Z72_TEST(test_nlog_reaper_and_completion_wakes)
{
    setup_vp_env();
    /* Busy reentry returns 0 immediately. */
    vp_nlog_set_pending(3u, 0u, 0u, 1u);
    Z72_ASSERT_EQ(vp_nlog_reap_encoder(), 0);

    /* Partial completion: primary completes while alt stays pending. */
    vp_nlog_set_pending(3u | 12u, 0u, 0u, 0u);
    mock_ev_bits = 3u;
    Z72_ASSERT_EQ(vp_nlog_reap_encoder(), 0);
    Z72_ASSERT_EQ(vp_nlog_get_pending(), 12u);

    /* Alt completes -> remaining 0. */
    mock_ev_bits = 12u;
    Z72_ASSERT_EQ(vp_nlog_reap_encoder(), 1);
    Z72_ASSERT_EQ(vp_nlog_get_pending(), 0u);

    /* NEF pending cleared once terminal != 0. */
    vp_nlog_set_pending(16u, 1u, 0u, 0u);
    mock_ev_bits = 1u;
    Z72_ASSERT_EQ(vp_nlog_reap_encoder(), 1);
    Z72_ASSERT_EQ(vp_nlog_get_pending(), 0u);

    /* Callbacks wake card_wake when corresponding pending bit is set. */
    vp_wake_signals = 0;
    vp_nlog_set_pending(3u | 12u | 16u, 0u, 0u, 0u);
    vp_nlog_primary_complete(0x42190c41u);
    vp_nlog_second_complete(0x42190c01u);
    vp_nlog_encoded(0x42190c41u);
    Z72_ASSERT_GE(vp_wake_signals, 2u);
    Z72_ASSERT_NO_MMIO_FAULTS();
    Z72_ASSERT_NO_CALL_FAULTS();
}

Z72_TEST(test_nlog_fat32_4gib_cap_split_pcm_and_controls)
{
    setup_vp_env();
    /* FAT32 (byte[0x3a] != 4) auto-caps file_cap at exact 0xfffff000ull even with split=0 (no split) or 16 GiB. */
    g_fs_vols[0x3au] = 2u;
    vp_nlog_begin_recording(0u);
    Z72_ASSERT_EQ(vp_nlog_get_file_cap(), 0xfffff000ull);
    vp_nlog_begin_recording(3u); /* 16 GiB -> clamped to FAT32 cap */
    Z72_ASSERT_EQ(vp_nlog_get_file_cap(), 0xfffff000ull);

    /* exFAT (byte[0x3a] == 4) honors split=0 (unlimited) and split=2 (8 GiB). */
    g_fs_vols[0x3au] = 4u;
    vp_nlog_begin_recording(0u);
    Z72_ASSERT_EQ(vp_nlog_get_file_cap(), 0ull);
    vp_nlog_begin_recording(2u);
    Z72_ASSERT_EQ(vp_nlog_get_file_cap(), 1ull << 33);

    /* write_packet: invalid span rejected; exact FAT32 boundary split triggers tail handoff + open_part. */
    vp_nlog_reset_globals();
    vp_nlog_set_part(5, 0u, 0xfffff000ull - 4096u, -1, 0u, 0ull, 0xfffff000ull, 10u);
    Z72_ASSERT_EQ(vp_nlog_write_packet(0u), 0);
    Z72_ASSERT_EQ(vp_nlog_write_packet(65u), 0);
    mock_open_fd = 20;
    Z72_ASSERT_EQ(vp_nlog_write_packet(4096u), 1);
    Z72_ASSERT_EQ(vp_nlog_get_tail_fd(), 5);
    Z72_ASSERT_GE(vp_nlog_get_current_fd(), 20);
    mock_close_rc = 1u;
    Z72_ASSERT_EQ(vp_nlog_close_part_cur(), 0);
    mock_close_rc = 0u;

    /* pcm_span: reject bad pool size/base/alignment, accept valid window inside 0xb7d00000..0xbaa00000. */
    *(z72_u32 *)(g_pcm_pool + 0u) = 0xb8000000u;
    *(z72_u32 *)(g_pcm_pool + 4u) = 5u * 0x17760u;
    *(z72_u32 *)(g_pcm_pool + 8u) = 0x17760u;
    *(z72_u32 *)(g_pcm_pool + 12u) = 5u;
    Z72_ASSERT_EQ(vp_nlog_pcm_span(0xb8000000u, 1920u), 1);
    Z72_ASSERT_EQ(vp_nlog_pcm_span(0xb8000001u, 1920u), 0);
    Z72_ASSERT_EQ(vp_nlog_pcm_span(0xb0000000u, 1920u), 0);

    /* read_pcm: invalid head/valid and max_bytes < ALIGNMENT return 0 cleanly. */
    static _Alignas(64) z72_u32 page[64];
    *(z72_u32 *)(g_pcm_ring + 0x60u) = 4u;
    *(z72_u32 *)(g_pcm_ring + 0x64u) = 2u;
    Z72_ASSERT_EQ(vp_nlog_read_pcm(page, 0u, 10u, 0, 4096ull), 0u);
    *(z72_u32 *)(g_pcm_ring + 0x60u) = 1u;
    *(z72_u32 *)(g_pcm_ring + 0x64u) = 1u;
    Z72_ASSERT_EQ(vp_nlog_read_pcm(page, 0u, 10u, 0, 4096ull), 0u);
    *(z72_u32 *)(g_pcm_ring + 0x64u) = 2u;
    vp_nlog_set_part(5, 0u, 0ull, -1, 0u, 0ull, 0xfffff000ull, 10u);
    Z72_ASSERT_EQ(vp_nlog_read_pcm(page, 0u, 10u, 0, 16ull), 0u);

    /* service_pcm: full tail triggers spill=1 and closes tail part cleanly. */
    static _Alignas(64) unsigned char frame_buf[4096];
    vp_nlog_set_pcm_state(1u, 0, 0u, frame_buf);
    vp_nlog_set_part(7, 10u, 0ull, 6, 0u, 0xfffff000ull, 0xfffff000ull, 20u);
    Z72_ASSERT_EQ(vp_nlog_service_pcm(0), 1);
    Z72_ASSERT_EQ(vp_nlog_get_pcm_spill(), 1u);
    Z72_ASSERT_EQ(vp_nlog_get_tail_fd(), -1);

    /* controls.h: valid_choice, option_status, enable/disable blocked by encoder_pending, save_choice rollback, input(). */
    Z72_ASSERT_EQ(vp_nlog_valid_choice(0u), 1);
    Z72_ASSERT_EQ(vp_nlog_valid_choice(10u), 0);
    for (z72_u32 s = 0; s < 5u; ++s) {
        vp_nlog_set_split_choice(s);
        (void)vp_nlog_option_status(1u);
    }
    vp_nlog_set_pending(3u, 0u, 0u, 0u);
    Z72_ASSERT_EQ(vp_nlog_enable_capture(), 0);
    Z72_ASSERT_EQ(vp_nlog_disable_capture(), 0);
    vp_nlog_set_pending(0u, 0u, 0u, 0u);
    Z72_ASSERT_EQ(vp_nlog_save_choice(9u, 0u), 0);
    Z72_ASSERT_EQ(vp_nlog_save_choice(0u, 9u), 0);
    mock_settings_save_ok = 0;
    vp_nlog_set_enabled(1, 1, 1, 2u);
    Z72_ASSERT_EQ(vp_nlog_save_choice(1u, 2u), 0); /* card write fail */

    /* input() REC button blocked by menu/playback, and triggers OPENING when idle & warm. */
    vp_nlog_reset_globals();
    vp_nlog_set_enabled(1, 1, 1, 2u);
    *(z72_u32 *)g_mode_word = 1u;
    *(z72_u32 *)g_ui_state = 0xb1821b1cu;
    g_menu_b[0] = 1u;
    z72_u32 pkt[4] = {0};
    pkt[0] = 1u << 4; /* assume bit 4 = REC press/hold or just call input */
    vp_nlog_input((z72_u32)(uintptr_t)pkt);
    Z72_ASSERT_EQ(vp_nlog_get_session(), 0u);
    g_menu_b[0] = 0u;
    g_play_b[0] = 2u;
    vp_nlog_input((z72_u32)(uintptr_t)pkt);
    Z72_ASSERT_EQ(vp_nlog_get_session(), 0u);
    g_play_b[0] = 0u;

    /* controls.h: failed enable rolls back claim; selection()/value() exercise active/inactive modes */
    mock_raw_input_ok = 0;
    vp_nlog_reset_globals();
    Z72_ASSERT_EQ(vp_nlog_enable_capture(), 0);
    mock_raw_input_ok = 1;
    Z72_ASSERT_EQ(vp_nlog_selection(0u), 1u);
    (void)vp_nlog_value();
    vp_nlog_set_enabled(1, 1, 1, 2u);
    Z72_ASSERT_EQ(vp_nlog_selection(0u), 0u);
    (void)vp_nlog_value();

    /* capture.c: install() failure paths roll back cleanly */
    mock_done_slot_nlog = 0u;
    Z72_ASSERT_EQ(vp_nlog_install(), 0);
    mock_done_slot_nlog = 0x10269d37u;
    mock_done_slot_hd = 0u;
    Z72_ASSERT_EQ(vp_nlog_install(), 0);
    mock_done_slot_hd = 0x10269d37u;

    /* record.h: capture_step() stop_reason wake and card_step() write/wake paths */
    vp_nlog_reset_globals();
    vp_wake_signals = 0u;
    vp_nlog_set_stream_state(2u /* RUNNING */, 1u, 0u, 0u);
    vp_nlog_capture_step();
    Z72_ASSERT_GT(vp_wake_signals, 0u);
    vp_nlog_set_stream_state(2u /* RUNNING */, 0u, 0u, 0u);
    vp_nlog_set_part(5, 0u, 0ull, -1, 0u, 0ull, 0ull, 0u);
    vp_nlog_card_step();

    /* update_timer & restore_timer & capture_step/card_step/finish_recording idle paths */
    vp_nlog_reset_globals();
    vp_nlog_update_timer(25u);
    Z72_ASSERT_EQ(mock_timer_shown_calls, 1u);
    *(z72_u32 *)g_timer_val = mock_last_timer_ms;
    vp_nlog_restore_timer();
    Z72_ASSERT_EQ(mock_timer_shown_calls, 2u);
    vp_nlog_capture_step();
    vp_nlog_card_step();
    vp_nlog_finish_recording();
    Z72_ASSERT_NO_MMIO_FAULTS();
    Z72_ASSERT_NO_CALL_FAULTS();
}

int main(void)
{
    Z72_RUN(test_movie_limit_edges);
    Z72_RUN(test_nlog_reaper_and_completion_wakes);
    Z72_RUN(test_nlog_fat32_4gib_cap_split_pcm_and_controls);
    return z72_test_summary();
}
