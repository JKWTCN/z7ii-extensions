/* SPDX-License-Identifier: MIT */
/* Real-code Host C harness for Nikon Z 7II photo effect stacking, release-mode
 * restoration, shutter ownership arbitration, and H+ + subject_af routing.
 *
 * Compiled in two modes by tests/combinations/test_photo_af_combinations.py
 * (with real repo sources wrapped via z72_host_harness.write_wrapped_source):
 *   -DCOMBO_SUITE=1 : effect stacking, pipeline order, crop+orientation+stamp,
 *                     and S-single / burst / self-timer restoration
 *   -DCOMBO_SUITE=2 : shutter ownership & release-mode arbitration across
 *                     pre_capture, pixel_shift, c_series, trap_focus,
 *                     auto_capture, hplus, and subject_af_peer
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "z72_test.h"
#include "z72.h"
#include "features.h"
#include "services.h"
#include "photo_capture_state.h"

#ifndef ASSERT_TRUE
#define ASSERT_TRUE(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        return 1; \
    } \
} while (0)
#endif
#ifndef ASSERT_EQ
#define ASSERT_EQ(a, b) do { \
    long long _av = (long long)(a), _bv = (long long)(b); \
    if (_av != _bv) { \
        fprintf(stderr, "FAIL %s:%d: %s (%lld) != %s (%lld)\n", __FILE__, __LINE__, #a, _av, #b, _bv); \
        return 1; \
    } \
} while (0)
#endif
#ifndef FAIL
#define FAIL(msg) do { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, (msg)); return 1; } while (0)
#endif

/* =========================================================================
 * Shared mock firmware state, properties, ticks, and call trace
 * ========================================================================= */

#define TRACE_MAX 64
static const char *g_trace[TRACE_MAX];
static int g_trace_len;

void combo_trace_reset(void) { g_trace_len = 0; }
void combo_trace(const char *tag)
{
    if (g_trace_len > 0 && strcmp(g_trace[g_trace_len - 1], tag) == 0) return;
    if (g_trace_len < TRACE_MAX) g_trace[g_trace_len++] = tag;
}
static int trace_find(const char *tag)
{
    for (int i = 0; i < g_trace_len; ++i)
        if (strcmp(g_trace[i], tag) == 0) return i;
    return -1;
}
static void trace_dump(void)
{
    fprintf(stderr, "trace[%d]:", g_trace_len);
    for (int i = 0; i < g_trace_len; ++i) fprintf(stderr, " %s", g_trace[i]);
    fprintf(stderr, "\n");
}

/* Shared global clocks & firmware flags */
static z72_u32 g_tick_ms = 1000u;
static z72_u32 g_micros = 1000000u;
static z72_u32 g_powering_off = 0;
static z72_u32 g_color_photo_mode = 1;
static z72_u32 g_capture_phase = 2; /* 0xb23f6a80: 2 = idle */
static z72_u32 g_capture_busy = 0;  /* 0xb23f6a81 */
static z72_u32 g_card_busy_a = 0;   /* 0xb1869364 */
static z72_u32 g_card_busy_b = 0;   /* 0xb1869365 */
static z72_u32 g_card_busy_c = 0;   /* 0xb186936b */
static z72_u32 g_card_ptr_a = 0;    /* 0xb18693a8 */
static z72_u32 g_card_ptr_b = 0;    /* 0xb18693ac */
static z72_u32 g_movie_mode = 0;    /* 0xb25519b8 */
static z72_u32 g_output_bits = 1;   /* 0xb181d3a4 */
static z72_u32 g_scene = 0;         /* 0xb181da91 */
static z72_u32 g_menu = 0;          /* 0xb1824f0c */
static z72_u32 g_review = 0;        /* 0xb1828174 */
static z72_u32 g_standby = 0;       /* 0xb1821b18 */
static z72_u32 g_live_block_a = 0;  /* 0xb202c016 */
static z72_u32 g_live_block_b = 0;  /* 0xb202c017 */
static z72_u32 g_shutter_half = 0;  /* 0xb18698e4 / key 0x58 */
static z72_u32 g_shutter_full = 0;  /* 0xb18698e8 / key 0x59 */
static z72_u32 g_af_on = 0;         /* 0xb18698f4 / key 0x5a */
static z72_u32 g_inhibit = 0;       /* 0xb23f7e70 */
static z72_u32 g_half_busy = 0;     /* 0xb18698ec */
static z72_u32 g_full_busy = 0;     /* 0xb18698f0 */
static z72_u32 g_afon_gate = 0;     /* 0xb23f7ee0 */
static z72_u32 g_drive_a = 1;       /* DRIVE+0x22: 1=continuous */
static z72_u32 g_drive_b = 2;       /* DRIVE+0x25: 2=H+ */
static z72_u32 g_c_flash_busy = 0;  /* 0xb23f7e84 */
static z72_u32 g_c_sensor_src = 2;  /* 0xb1864834: 2=photo live */
static z72_u32 g_movie_busy_a = 0;  /* 0xb1811788 */
static z72_u32 g_movie_busy_b = 0;  /* 0xb181176c */

/* Simple property table indexed by Nikon property ID */
enum { MAX_PROPS = 64 };
struct prop_entry { z72_u32 id, val; };
static struct prop_entry g_props[MAX_PROPS];
static int g_prop_count;
static int g_fail_set_prop = -1;
static int g_fail_native_release_write = 0;
static int g_fail_save_record = 0;

static void prop_reset(void)
{
    memset(g_props, 0, sizeof(g_props));
    g_prop_count = 0;
    g_fail_set_prop = -1;
    g_fail_native_release_write = 0;
    g_fail_save_record = 0;
}

static void prop_set_raw(z72_u32 id, z72_u32 val)
{
    for (int i = 0; i < g_prop_count; ++i) {
        if (g_props[i].id == id) { g_props[i].val = val; return; }
    }
    if (g_prop_count < MAX_PROPS) {
        g_props[g_prop_count].id = id;
        g_props[g_prop_count].val = val;
        ++g_prop_count;
    }
}

z72_u32 combo_prop_get(z72_u32 id)
{
    for (int i = 0; i < g_prop_count; ++i)
        if (g_props[i].id == id) return g_props[i].val;
    return 0;
}
#define prop_get combo_prop_get

int combo_prop_set(z72_u32 id, z72_u32 val)
{
    if (g_fail_set_prop >= 0 && (z72_u32)g_fail_set_prop == id) return 0;
    prop_set_raw(id, val);
    return 1;
}

z72_u32 combo_native_release_write(z72_u32 id, z72_u32 val)
{
    if (g_fail_native_release_write) return 1;
    prop_set_raw(id, val);
    return 0;
}

z72_u32 combo_tick(void) { return g_tick_ms; }
void combo_micros(unsigned long long *out) { *out = g_micros; }
z72_u32 combo_key_pressed(z72_u32 key)
{
    if (key == 0x58u) return g_shutter_half;
    if (key == 0x59u) return g_shutter_full;
    if (key == 0x5au) return g_af_on;
    return 0;
}
int combo_powering_off(void) { return (int)g_powering_off; }
int combo_color_photo_mode(void) { return (int)g_color_photo_mode; }
int combo_capture_idle(void)
{
    return g_capture_phase == 2 && !g_capture_busy &&
           !g_card_busy_a && !g_card_busy_b && !g_card_busy_c &&
           !g_card_ptr_a && !g_card_ptr_b;
}
int combo_f2_photo_context(void)
{
    return !g_movie_mode && !(g_menu >= 1 && g_menu <= 3) && !(g_review >= 1 && g_review <= 3);
}

/* Mock backing bytes for raw address lookups */
static z72_u32 g_dummy_word = 0;
static unsigned char g_dummy_byte = 0;
static uint16_t g_dummy_half = 0;

static z72_u32 g_pixel_review_cache = 0;
static z72_u32 g_shutter_slot = 0x10228c95u;
static z72_u32 g_shutter_callbacks[16] = {
    0x1022aa83u, 0x1022aa5du, 0x1022aa25u, 0x1022a9edu,
    0x1022d0a7u, 0x1022d08fu
};
static z72_u32 g_af_result_slot = 0x1022bb69u;
static z72_u32 g_release_subs[2] = { 0x103ed471u, 0 };
static unsigned char g_release_sub_count = 1;
static z72_u32 g_card_slot = 0x102c109fu;
static z72_u32 g_stream_slot = 0x103b9849u;
static z72_u32 g_capture_ui_slot = 0x104be90bu;
static z72_u32 g_c_series_slot = 0x103cdb15u;
static z72_u32 g_frame_owner = 0;
static z72_u32 g_native_ifd_get = 0x104fbf73u;
static z72_u32 g_native_ifd_count = 0x104fbf9fu;
static z72_u32 g_hplus_flags = 0, g_hplus_retired = 0, g_hplus_deferred = 0;
static z72_u32 g_hplus_shot = 0, g_hplus_owner = 0, g_hplus_comp = 0;
static z72_u32 g_hplus_rel[16];
static z72_u32 g_pre_accepted = 0;
static unsigned char g_drive_buf[0x40];

static z72_u32 g_synth_half_down_cnt, g_synth_half_up_cnt;
static z72_u32 g_synth_full_down_cnt, g_synth_full_up_cnt;
static z72_u32 g_synth_afon_down_cnt, g_synth_afon_up_cnt;
static z72_u32 g_shutter_replay_calls, g_shutter_replay_last;

volatile z72_u32 *combo_word(z72_u32 addr)
{
    if (addr >= 0xb23f7d94u && addr < 0xb23f7d94u + 64u)
        return &g_shutter_callbacks[(addr - 0xb23f7d94u) / 4u];
    if (addr >= 0xb23f6848u && addr < 0xb23f6848u + sizeof(g_hplus_rel))
        return &g_hplus_rel[(addr - 0xb23f6848u) / 4u];
    if (addr == 0xb1869908u) return &g_release_subs[0];
    if (addr == 0xb186990cu) return &g_release_subs[1];
    switch (addr) {
    case 0xb18698e4u: return &g_shutter_half;
    case 0xb18698e8u: return &g_shutter_full;
    case 0xb18698f4u: return &g_af_on;
    case 0xb25519b8u: return &g_movie_mode;
    case 0xb181d3a4u: return &g_output_bits;
    case 0xb23f7e70u: return &g_inhibit;
    case 0xb18698ecu: return &g_half_busy;
    case 0xb18698f0u: return &g_full_busy;
    case 0xb23f7ee0u: return &g_afon_gate;
    case 0xb18693a8u: return &g_card_ptr_a;
    case 0xb18693acu: return &g_card_ptr_b;
    case 0xb1861434u: return &g_af_result_slot;
    case 0xb23f7df8u: return &g_shutter_slot;
    case 0xb23af25cu: return &g_card_slot;
    case 0xb18695b8u: return &g_stream_slot;
    case 0xb181c5a0u: return &g_capture_ui_slot;
    case 0xb186488cu: return &g_c_series_slot;
    case 0xb257586cu: return &g_pixel_review_cache;
    case 0xb25ef020u: return &g_frame_owner;
    case 0xb18897c4u: return &g_native_ifd_get;
    case 0xb18897c8u: return &g_native_ifd_count;
    case 0xb1868ca0u: return &g_hplus_flags;
    case 0xb1868c90u: return &g_hplus_retired;
    case 0xb1868c94u: return &g_hplus_deferred;
    case 0xb23efce8u: return &g_hplus_shot;
    case 0xb23f0468u: return &g_hplus_owner;
    case 0xb23f6344u: return &g_hplus_comp;
    case 0xb18693a0u: return &g_pre_accepted;
    case 0x10228c94u: { static z72_u32 op = 0x41f0e92du; return &op; }
    default:
        /* Allow real host pointers inside wrapped tests to be dereferenced directly */
        if (addr >= 0x10000u && addr < 0xa0000000u) return (volatile z72_u32 *)(uintptr_t)addr;
        if (addr >= 0xc0000000u) return (volatile z72_u32 *)(uintptr_t)addr;
        g_dummy_word = 0;
        return &g_dummy_word;
    }
}

volatile unsigned char *combo_byte(z72_u32 addr)
{
    g_drive_buf[0x22] = (unsigned char)g_drive_a;
    g_drive_buf[0x25] = (unsigned char)g_drive_b;
    if (addr == 0xb23f7e64u + 0x22u) return &g_drive_buf[0x22];
    if (addr == 0xb23f7e64u + 0x25u) return &g_drive_buf[0x25];
    switch (addr) {
    case 0xb1824f0cu: return (volatile unsigned char *)&g_menu;
    case 0xb181da91u: return (volatile unsigned char *)&g_scene;
    case 0xb1828174u: return (volatile unsigned char *)&g_review;
    case 0xb1821b18u: return (volatile unsigned char *)&g_standby;
    case 0xb202c016u: return (volatile unsigned char *)&g_live_block_a;
    case 0xb202c017u: return (volatile unsigned char *)&g_live_block_b;
    case 0xb23f6a80u: return (volatile unsigned char *)&g_capture_phase;
    case 0xb23f6a81u: return (volatile unsigned char *)&g_capture_busy;
    case 0xb1869364u: return (volatile unsigned char *)&g_card_busy_a;
    case 0xb1869365u: return (volatile unsigned char *)&g_card_busy_b;
    case 0xb186936bu: return (volatile unsigned char *)&g_card_busy_c;
    case 0xb18698cdu: return &g_release_sub_count;
    case 0xb23f7e84u: return (volatile unsigned char *)&g_c_flash_busy;
    case 0xb1864834u: return (volatile unsigned char *)&g_c_sensor_src;
    case 0xb1811788u: return (volatile unsigned char *)&g_movie_busy_a;
    case 0xb181176cu: return (volatile unsigned char *)&g_movie_busy_b;
    default:
        if (addr >= 0x10000u && addr < 0xa0000000u) return (volatile unsigned char *)(uintptr_t)addr;
        if (addr >= 0xc0000000u) return (volatile unsigned char *)(uintptr_t)addr;
        g_dummy_byte = 0;
        return &g_dummy_byte;
    }
}

volatile uint16_t *combo_half(z72_u32 addr)
{
    if (addr >= 0x10000u && addr < 0xa0000000u) return (volatile uint16_t *)(uintptr_t)addr;
    if (addr >= 0xc0000000u) return (volatile uint16_t *)(uintptr_t)addr;
    g_dummy_half = 0;
    return &g_dummy_half;
}

/* Native call shims */
static void nop_half_down(void) { ++g_synth_half_down_cnt; combo_trace("HALF_DOWN"); }
static void nop_half_up(void)   { ++g_synth_half_up_cnt;   combo_trace("HALF_UP"); }
static void nop_full_down(void) { ++g_synth_full_down_cnt; combo_trace("FULL_DOWN"); }
static void nop_full_up(void)   { ++g_synth_full_up_cnt;   combo_trace("FULL_UP"); }
static void nop_afon_down(void) { ++g_synth_afon_down_cnt; combo_trace("AFON_DOWN"); }
static void nop_afon_up(void)   { ++g_synth_afon_up_cnt;   combo_trace("AFON_UP"); }
static void nop_release_native(z72_u32 e, const void *a) { (void)e; (void)a; }
static void nop_af_result_native(z72_u32 e, const unsigned char *r) { (void)e; (void)r; }
static void nop_shutter_native(z72_u32 flags) { ++g_shutter_replay_calls; g_shutter_replay_last = flags; }
static void nop_post_sync(void (*fn)(void *), const void *arg, z72_u32 n)
{
    (void)n;
    fn((void *)(uintptr_t)arg);
}
static void nop_sleep(z72_u32 ms) { g_tick_ms += ms; }
static void nop_mutex(z72_u32 *m) { (void)m; }
static void nop_copy(void *d, const void *s, z72_u32 n) { memcpy(d, s, n); }
static void nop_zero(void *d, z72_u32 n) { memset(d, 0, n); }
static z72_u32 ret_zero(z72_u32 a) { (void)a; return 0; }
static z72_u32 ret_zero_v(void) { return 0; }
static z72_u32 combo_orient_native(unsigned short *entry, const z72_u32 *metadata, void *writer)
{
    (void)writer;
    const unsigned char *capture = (const unsigned char *)(uintptr_t)metadata[2];
    z72_u32 pose = capture[0x2855];
    /* Exact match to stock C 1.70 ROM 0x104f6c0e: 1->6, 2->8, else->1. */
    entry[4] = pose == 1 ? 6 : pose == 2 ? 8 : 1;
    return 0;
}
static z72_u32 combo_roll_level_check(const z72_u32 *angles, z72_u32 mode)
{
    /* Exact match to stock C 1.70 ROM 0x103d41c4 for mode==3 (angles[1] pitch). */
    if (mode == 3u) {
        z72_u32 pitch = angles[1];
        if ((z72_u32)(pitch - 0x002d0001u) < 0x0059ffffu) return 1u;
        if ((z72_u32)(pitch - 0x00e10001u) < 0x0059ffffu) return 2u;
    }
    return 0;
}
static z72_u32 combo_jpeg_mode_ok(z72_u32 p) { (void)p; return 1; }
static z72_u32 combo_encode_stub(z72_u32 req)
{
    combo_trace("jpeg_encode");
    if (req) {
        z72_u32 *r = (z72_u32 *)(uintptr_t)req;
        if (r[11]) *(z72_u32 *)(uintptr_t)r[11] = 1u;
        if (r[1])  ((z72_u32 *)(uintptr_t)r[1])[3] = 1u;
    }
    return 1u;
}
static void *combo_call(z72_u32 addr)
{
    switch (addr) {
    case 0x1062e59du: return (void *)combo_tick;
    case 0x103a30f1u: return (void *)combo_micros;
    case 0x1022cfa7u: return (void *)combo_key_pressed;
    case 0x10100491u: return (void *)combo_prop_get;
    case 0x1034ffbfu: return (void *)combo_prop_get;
    case 0x106342dfu: return (void *)combo_native_release_write;
    case 0x1022aa83u: return (void *)nop_half_down;
    case 0x1022a9edu: return (void *)nop_half_up;
    case 0x1022aa5du: return (void *)nop_full_down;
    case 0x1022aa25u: return (void *)nop_full_up;
    case 0x1022d0a7u: return (void *)nop_afon_down;
    case 0x1022d08fu: return (void *)nop_afon_up;
    case 0x103ed471u: return (void *)nop_release_native;
    case 0x1022bb69u: return (void *)nop_af_result_native;
    case 0x10228c95u: return (void *)nop_shutter_native;
    case 0x10228d3bu: return (void *)nop_post_sync;
    case 0x10228d59u: return (void *)nop_post_sync;
    case 0x103dc539u: return (void *)nop_sleep;
    case 0x103d5919u: return (void *)nop_mutex;
    case 0x103d58fbu: return (void *)nop_mutex;
    case 0x10360f44u: return (void *)nop_copy;
    case 0x10360facu: return (void *)nop_copy;
    case 0x10361035u: return (void *)nop_zero;
    case 0x10350d87u: return (void *)ret_zero;
    case 0x104f6c0fu: return (void *)combo_orient_native;
    case 0x103d41c5u: return (void *)combo_roll_level_check;
    case 0x10135ac1u: return (void *)combo_jpeg_mode_ok;
    case 0x103ad5c1u: return (void *)combo_jpeg_mode_ok;
    case 0x102b3363u: return (void *)combo_encode_stub;
    case 0x1011600fu: return (void *)combo_encode_stub;
    case 0x1012dacdu: return (void *)combo_encode_stub;
    case 0x104d1e8bu: return (void *)ret_zero_v;
    default: return (void *)ret_zero_v;
    }
}

/* Global helper used by wrapped TUs */
void *harness_call(z72_u32 a) { return combo_call(a); }
volatile z72_u32 *harness_word(z72_u32 a) { return combo_word(a); }
volatile unsigned char *harness_byte(z72_u32 a) { return combo_byte(a); }
volatile uint16_t *harness_half(z72_u32 a) { return combo_half(a); }

/* Stubbed services / modules / extension settings */
static struct z72_services g_services_storage;
const struct z72_services *const z72_services = &g_services_storage;
static int g_mod_active[32];
int combo_mod_active(int id) { return (id >= 0 && id < 32) ? g_mod_active[id] : 0; }
void combo_set_mod_active(int id, int on) { if (id >= 0 && id < 32) g_mod_active[id] = on; }
int z72_feature_registered(z72_u32 index) { return index < 32u ? g_mod_active[index] : 0; }

int extension_settings_load_record(void *f, z72_u32 *w, z72_u32 n, void *v)
{ (void)f; (void)w; (void)n; (void)v; return 0; }
int extension_settings_save_record(void *f, const z72_u32 *w, z72_u32 n, void *v)
{ (void)f; (void)w; (void)n; (void)v; return !g_fail_save_record; }
int extension_settings_save(void *f, z72_u32 v) { (void)f; (void)v; return !g_fail_save_record; }
int extension_settings_select(void *f) { (void)f; return 0; }
char extension_settings_module_drive(void) { return 'A'; }

/* Shared cache-coherency no-ops */
void z72_slave_peer_clean(const void *p, z72_u32 n) { (void)p; (void)n; }
void z72_slave_peer_invalidate(const void *p, z72_u32 n) { (void)p; (void)n; }
void z72_slave_peer_clean_invalidate(const void *p, z72_u32 n) { (void)p; (void)n; }
void *z72_slave_peer_alias(z72_u32 a, z72_u32 n) { (void)n; return (void *)(uintptr_t)a; }
const void *z72_slave_peer_image(void) { return 0; }
int z72_slave_peer_notify(void) { return 1; }
int z72_slave_peer_notify_command(z72_u32 c) { (void)c; return 1; }
int z72_slave_peer_wake_supported(const void *h) { (void)h; return 1; }

/* Task wake no-ops */
static int g_wake_signals;
void z72_task_wake_init(void *w) { (void)w; }
void z72_task_wake_signal(void *w) { (void)w; ++g_wake_signals; }
int z72_task_wake_wait(void *w, z72_u32 ms) { (void)w; (void)ms; return 0; }

/* Host detect */
int z72_host_detect(void) { return 1; /* Z72_HOST_R5 */ }

static void reset_common(void)
{
    combo_trace_reset();
    prop_reset();
    g_tick_ms = 1000u;
    g_micros = 1000000u;
    g_powering_off = 0;
    g_color_photo_mode = 1;
    g_capture_phase = 2;
    g_capture_busy = 0;
    g_card_busy_a = g_card_busy_b = g_card_busy_c = 0;
    g_card_ptr_a = g_card_ptr_b = 0;
    g_movie_mode = 0;
    g_output_bits = 1;
    g_scene = 0;
    g_menu = 0;
    g_review = 0;
    g_standby = 0;
    g_live_block_a = g_live_block_b = 0;
    g_shutter_half = g_shutter_full = g_af_on = 0;
    g_inhibit = g_half_busy = g_full_busy = g_afon_gate = 0;
    g_drive_a = 1;
    g_drive_b = 2;
    g_c_flash_busy = 0;
    g_c_sensor_src = 2;
    g_movie_busy_a = g_movie_busy_b = 0;
    g_synth_half_down_cnt = g_synth_half_up_cnt = 0;
    g_synth_full_down_cnt = g_synth_full_up_cnt = 0;
    g_synth_afon_down_cnt = g_synth_afon_up_cnt = 0;
    g_shutter_replay_calls = g_shutter_replay_last = 0;
    g_wake_signals = 0;
    memset(&g_services_storage, 0, sizeof(g_services_storage));
    memset(g_mod_active, 0, sizeof(g_mod_active));
}

/* =========================================================================
 * COMBO_SUITE == 1 : Photo Effect Stacking & Release-Mode Restoration
 * ========================================================================= */
#if COMBO_SUITE == 1

#include "stamp.h"
#include "skin.h"
#include "lut_peer.h"
#include "glow_settings.h"
#include "film_grain.h"
#include "film_glow.h"
#include "jpeg_crop.h"

/* Real wrapped TU symbols from full_master.c */
extern void fm_harness_reset(void);
extern void fm_harness_set_remote(struct lut_peer *peer);
extern void fm_harness_set_release_hook_ready(int ready);
extern void fm_harness_set_lut_selected(z72_u32 selected, z72_u32 loaded);
extern void fm_harness_set_enabled(z72_u32 en);
extern void fm_harness_set_base_paused(z72_u32 paused);
extern void fm_harness_set_saved_release(z72_u32 timer, z72_u32 burst);
extern z72_u32 fm_harness_saved_timer(void);
extern z72_u32 fm_harness_saved_burst(void);
extern int fm_harness_requires_single(void);
extern int fm_harness_single_release(void);
extern z72_u32 fm_harness_release_write(z72_u32 prop, z72_u32 val);
extern int fm_harness_guard_shutter(z72_u32 cb);
extern void fm_harness_update_release(void);
extern void fm_harness_set_grain(z72_u32 on);
extern void fm_harness_set_glow(z72_u32 mode);
extern z72_u32 fm_harness_master_grain_settings(void);

/* Real wrapped TU symbols from master_grain.c */
extern z72_u32 mg_harness_master_jpeg(z72_u32 request, z72_u32 owner);
extern void mg_harness_set_busy(z72_u32 b);
int full_master_grain_busy_val = 0;

/* Real wrapped TU symbols from still_jpeg.c */
extern z72_u32 sj_harness_jpeg(z72_u32 request, z72_u32 a, z72_u32 b, z72_u32 c);
extern void sj_harness_reset(void);
extern void sj_harness_set_processing(z72_u32 p);
extern void sj_harness_set_table(z72_u32 *t);
extern struct lut_peer z72_jpeg_mailbox;

/* Real wrapped TU symbols from date_stamp/render.c */
struct stamp_plan_summary {
    int ok;
    z72_u32 left, top, right, bottom, unit, orientation;
};
extern int ds_harness_plan_stamp(const struct z72_xpan_nv16 *s, const struct stamp_style *style,
                                 const unsigned char *date, z72_u32 orientation, int preview,
                                 struct stamp_plan_summary *out);
extern z72_u32 ds_harness_resolve_orientation(z72_u32 meta);
extern int ds_harness_transfer(const struct z72_xpan_nv16 *s, const struct stamp_style *style,
                               const unsigned char *date, z72_u32 orientation, int preview,
                               unsigned char *backup, z72_u32 backup_bytes, int restore);
extern z72_u32 ds_harness_stamp_encode_real(z72_u32 request, struct stamp_jpeg *job);
extern z72_u32 ds_harness_stamp_previews_real(z72_u32 request, z72_u32 (*native)(z72_u32),
                                              const struct stamp_style *style);

/* Real wrapped TU symbols from photo_orientation/photo_file.c */
extern void po_harness_write(unsigned short *entry, const z72_u32 *metadata, void *writer);

/* Mock state for effect hooks */
static int g_date_stamp_on = 0;
static z72_u32 g_skin_level_val = 0;
static z72_u32 g_lut_strength_val = 100;
static z72_u32 g_xpan_area_val = 0;
static int g_photo_owned_val = 0;
static int g_skin_skip_busy_cnt = 0;

/* Hooks referenced by full_master.c / master_grain.c / still_jpeg.c */
int z72_stamp_enabled(void) { return g_date_stamp_on; }
z72_u32 z72_skin_level(void) { return g_skin_level_val; }
z72_u32 cloud_lut_strength(void) { return g_lut_strength_val; }
z72_u32 cloud_style_mutex[2];
int cloud_picker_is_active(void) { return 0; }
int z72_photo_capture_owned(const struct z72_feature *except) { (void)except; return g_photo_owned_val; }
z72_u32 z72_xpan_capture_area(void) { return g_xpan_area_val; }

void z72_skin_jpeg(z72_u32 owner, const struct z72_skin_surface *img)
{ (void)owner; (void)img; combo_trace("skin"); }
void z72_skin_slave_jpeg(struct z72_skin_peer *p, z72_u32 req, z72_u32 own, z72_u32 set,
                         const struct z72_skin_surface *img)
{ (void)p; (void)req; (void)own; (void)set; (void)img; combo_trace("skin"); }
void z72_skin_slave_skip(struct z72_skin_peer *p, z72_u32 req, enum z72_skin_result res)
{ (void)p; (void)req; if (res == SKIN_BUSY) ++g_skin_skip_busy_cnt; combo_trace("skin_skip_busy"); }

int z72_stamp_master_snapshot(struct stamp_style *style)
{
    if (!g_date_stamp_on) return 0;
    memset(style, 0, sizeof(*style));
    style->enabled = 1; style->size = 2; style->margin = 2; style->opacity = 255;
    style->horizontal = 100; style->vertical = 100;
    style->format[0] = STAMP_YEAR; style->format[1] = '-'; style->format[2] = STAMP_MONTH;
    return 1;
}
int z72_color_photo_mode(void) { return combo_color_photo_mode(); }
int z72_xpan_slave_prepare(void) { return 1; }
int z72_xpan_rgb_preview_install(void) { return 1; }
int z72_xpan_nef_preview_install(void) { return 1; }
void photo_orientation_peer_write(z72_u32 e, z72_u32 p) { (void)e; (void)p; }
z72_u32 z72_xpan_slave_encode(z72_u32 req, z72_u32 a, z72_u32 b, z72_u32 c)
{
    (void)a; (void)b; (void)c;
    struct stamp_jpeg stamp;
    stamp.encoder = 0x1011600fu;
    stamp.owner = 0;
    if (g_xpan_area_val) combo_trace("xpan_crop");
    if (z72_stamp_slave_snapshot(&stamp.style))
        return z72_xpan_crop_jpeg(req, z72_stamp_encode, &stamp, 0x10000u, 0xa0000000u, g_xpan_area_val);
    return z72_xpan_crop_jpeg(req, z72_native_jpeg_encode, (void *)0x1011600fu, 0x10000u, 0xa0000000u, g_xpan_area_val);
}

/* Mock glow/grain/lut trace hooks */
void combo_glow_trace(void) { combo_trace("soft_glow"); }
void combo_grain_trace(void) { combo_trace("film_grain"); }
void combo_lut_trace(void) { combo_trace("lut"); }

/* Real pixel buffers for master_jpeg / still_jpeg tests */
static _Alignas(64) unsigned char g_y_plane[256 * 128];
static _Alignas(64) unsigned char g_uv_plane[256 * 128];
static z72_u32 g_lut_table[16];
static struct lut_peer g_remote_peer;

static void reset_suite1(void)
{
    reset_common();
    memset(&g_remote_peer, 0, sizeof(g_remote_peer));
    memset(g_y_plane, 128, sizeof(g_y_plane));
    memset(g_uv_plane, 128, sizeof(g_uv_plane));
    g_date_stamp_on = 0;
    g_skin_level_val = 0;
    g_lut_strength_val = 100;
    g_xpan_area_val = 0;
    g_photo_owned_val = 0;
    g_skin_skip_busy_cnt = 0;
    /* Mark all 5 effect modules registered */
    for (int i = 0; i < 32; ++i) g_mod_active[i] = 1;
    fm_harness_reset();
    fm_harness_set_remote(&g_remote_peer);
    fm_harness_set_release_hook_ready(1);
    mg_harness_set_busy(0);
    sj_harness_reset();
}

static int test_effect_stack_master_order(void)
{
    reset_suite1();
    g_skin_level_val = SKIN_STANDARD;
    g_date_stamp_on = 1;
    g_xpan_area_val = Z72_VIEW_XPAN;
    fm_harness_set_glow(GLOW_BLACK);
    fm_harness_set_grain(1);
    fm_harness_set_lut_selected(0, 0); /* Master owns glow + grain */

    ASSERT_TRUE(fm_harness_master_grain_settings() != 0);

    static struct z72_xpan_nv16 desc;
    desc = (struct z72_xpan_nv16){
        .format = 1, .pitch_y = 256, .pitch_uv = 256,
        .width = 256, .height = 128,
        .y = (z72_u32)(uintptr_t)g_y_plane, .uv = (z72_u32)(uintptr_t)g_uv_plane
    };
    static z72_u32 dest[4];
    dest[0] = 0; dest[1] = (256u) | (128u << 16); dest[2] = 0; dest[3] = 0;
    static z72_u32 result[24];
    static z72_u32 req[12];
    memset(result, 0, sizeof(result));
    memset(req, 0, sizeof(req));
    req[0] = (z72_u32)(uintptr_t)&desc;
    req[1] = (z72_u32)(uintptr_t)dest;
    req[11] = (z72_u32)(uintptr_t)result;

    combo_trace_reset();
    z72_u32 ok = mg_harness_master_jpeg((z72_u32)(uintptr_t)req, 0);
    ASSERT_EQ(ok, 1u);

    int i_skin = trace_find("skin");
    int i_glow = trace_find("soft_glow");
    int i_grain = trace_find("film_grain");
    int i_stamp = trace_find("date_stamp");
    int i_enc = trace_find("jpeg_encode");
    if (!(i_skin >= 0 && i_skin < i_glow && i_glow < i_grain && i_grain < i_stamp && i_stamp < i_enc)) {
        trace_dump();
        FAIL("Expected master order skin < soft_glow < film_grain < date_stamp < jpeg_encode");
    }

    /* When LUT L-slot is active with nonzero strength, Master MUST yield glow+grain to Slave */
    fm_harness_set_lut_selected(1, 1);
    g_lut_strength_val = 100;
    ASSERT_EQ(fm_harness_master_grain_settings(), 0u);
    combo_trace_reset();
    mg_harness_master_jpeg((z72_u32)(uintptr_t)req, 0);
    ASSERT_EQ(trace_find("soft_glow"), -1);
    ASSERT_EQ(trace_find("film_grain"), -1);
    ASSERT_TRUE(trace_find("skin") >= 0 && trace_find("date_stamp") > trace_find("skin"));

    /* When LUT L-slot is active with strength == 0, Master resumes glow+grain */
    g_lut_strength_val = 0;
    ASSERT_TRUE(fm_harness_master_grain_settings() != 0);
    return 0;
}

static int test_effect_stack_slave_order(void)
{
    reset_suite1();
    g_skin_level_val = SKIN_STANDARD;
    g_date_stamp_on = 1;
    g_xpan_area_val = Z72_VIEW_XPAN;

    /* Set up Slave mailbox for LUT + glow + grain */
    z72_jpeg_mailbox.control.enabled = 1;
    z72_jpeg_mailbox.control.weight = LUT_WEIGHT_FULL;
    z72_jpeg_mailbox.control.bytes = 1024;
    z72_jpeg_mailbox.control.generation = 1;
    z72_jpeg_mailbox.grain = (2u) | (FILM_GRAIN_FINE << 8) | (FILM_GRAIN_BIAS_DEFAULT << 16) |
                             (GLOW_WHITE << GLOW_MODE_SHIFT) | (GLOW_MEDIUM << GLOW_STRENGTH_SHIFT);
    z72_jpeg_mailbox.xpan_ready = LUT_XPAN_JPEG_READY | LUT_XPAN_PREVIEWS_READY;
    z72_jpeg_mailbox.xpan_area = Z72_VIEW_XPAN;
    sj_harness_set_table(g_lut_table);

    struct z72_xpan_nv16 desc = {
        .format = 1, .pitch_y = 256, .pitch_uv = 256,
        .width = 256, .height = 128,
        .y = (z72_u32)(uintptr_t)g_y_plane, .uv = (z72_u32)(uintptr_t)g_uv_plane
    };
    static unsigned char settings_buf[0x2c10];
    static z72_u32 output_buf[18];
    static z72_u32 image_buf[16];
    static z72_u32 ctx_buf[0x140];
    static unsigned char req_buf[0x4be0];
    memset(settings_buf, 0, sizeof(settings_buf));
    memset(output_buf, 0, sizeof(output_buf));
    memset(image_buf, 0, sizeof(image_buf));
    memset(ctx_buf, 0, sizeof(ctx_buf));
    memset(req_buf, 0, sizeof(req_buf));
    memcpy((unsigned char *)image_buf + 0x18u, &desc, sizeof(desc));
    ctx_buf[0x408u / 4] = (z72_u32)(uintptr_t)image_buf;
    ctx_buf[0x41cu / 4] = (z72_u32)(uintptr_t)output_buf;
    ctx_buf[0x4f4u / 4] = (z72_u32)(uintptr_t)settings_buf;
    *(z72_u32 *)(req_buf + 0x0cu) = (z72_u32)(uintptr_t)ctx_buf;

    combo_trace_reset();
    sj_harness_jpeg((z72_u32)(uintptr_t)req_buf, 0, 0, 0);

    int i_skin  = trace_find("skin");
    int i_glow  = trace_find("soft_glow");
    int i_lut   = trace_find("lut");
    int i_grain = trace_find("film_grain");
    int i_crop  = trace_find("xpan_crop");
    int i_stamp = trace_find("date_stamp");
    int i_enc   = trace_find("jpeg_encode");
    if (!(i_skin >= 0 && i_skin < i_glow && i_glow < i_lut && i_lut < i_grain &&
          i_grain < i_crop && i_crop < i_stamp && i_stamp < i_enc)) {
        trace_dump();
        FAIL("Expected slave order skin < soft_glow < lut < film_grain < xpan_crop < date_stamp < jpeg_encode");
    }

    /* When Slave processing mutex is busy, skin skips with SKIN_BUSY and
     * glow/LUT/grain are skipped, while xpan_crop + date_stamp still run. */
    combo_trace_reset();
    sj_harness_set_processing(1);
    sj_harness_jpeg((z72_u32)(uintptr_t)req_buf, 0, 0, 0);
    ASSERT_EQ(g_skin_skip_busy_cnt, 1);
    ASSERT_EQ(trace_find("soft_glow"), -1);
    ASSERT_EQ(trace_find("lut"), -1);
    ASSERT_EQ(trace_find("film_grain"), -1);
    ASSERT_TRUE(trace_find("xpan_crop") >= 0 && trace_find("date_stamp") > trace_find("xpan_crop"));
    return 0;
}

static int test_crop_and_orientation_stamp(void)
{
    reset_suite1();
    struct stamp_style style;
    memset(&style, 0, sizeof(style));
    style.enabled = 1; style.size = 3; style.margin = 2; style.opacity = 255;
    style.horizontal = 100; style.vertical = 100;
    style.format[0] = STAMP_YEAR; style.format[1] = '-';
    style.format[2] = STAMP_MONTH; style.format[3] = '-'; style.format[4] = STAMP_DAY;
    const unsigned char date[7] = { 0xeb, 0x07, 1, 2, 12, 0, 0 }; /* 2027-01-02 */

    const z72_u32 areas[] = { Z72_VIEW_XPAN, Z72_VIEW_SQUARE, Z72_VIEW_16_9 };
    for (unsigned a = 0; a < 3; ++a) {
        struct z72_aspect_crop w;
        ASSERT_TRUE(z72_aspect_crop(areas[a], 8256, 5504, &w));
        struct z72_xpan_nv16 cropped = {
            .format = 1, .pitch_y = 8256, .pitch_uv = 8256,
            .width = w.width, .height = w.height,
            .y = 0xb6000000u, .uv = 0xb9000000u
        };
        /* Verify date_stamp bounds fit strictly inside cropped frame for orient 0,1,2 */
        for (z72_u32 orient = 0; orient <= 2; ++orient) {
            struct stamp_plan_summary p;
            ASSERT_TRUE(ds_harness_plan_stamp(&cropped, &style, date, orient, 0, &p));
            ASSERT_TRUE(p.left < p.right && p.right <= cropped.width);
            ASSERT_TRUE(p.top < p.bottom && p.bottom <= cropped.height);
        }
        /* orient=0: bottom-right; orient=1 (90 CW -> EXIF 6): bottom-left of sensor;
         * orient=2 (270 CCW -> EXIF 8): top-right of sensor. */
        struct stamp_plan_summary p0, p1, p2;
        ASSERT_TRUE(ds_harness_plan_stamp(&cropped, &style, date, 0, 0, &p0));
        ASSERT_TRUE(ds_harness_plan_stamp(&cropped, &style, date, 1, 0, &p1));
        ASSERT_TRUE(ds_harness_plan_stamp(&cropped, &style, date, 2, 0, &p2));
        ASSERT_TRUE(p0.left > cropped.width / 2 && p0.top > cropped.height / 2);
        ASSERT_TRUE(p1.left < cropped.width / 2 && p1.top > cropped.height / 2);
        ASSERT_TRUE(p2.left > cropped.width / 2 && p2.top < cropped.height / 2);
    }

    /* Verify z72_xpan_crop_jpeg updates destination dims on success and restores request[0] */
    struct z72_aspect_crop xpan;
    ASSERT_TRUE(z72_aspect_crop(Z72_VIEW_XPAN, 8256, 5504, &xpan));
    static struct z72_xpan_nv16 full;
    full = (struct z72_xpan_nv16){
        .format = 1, .pitch_y = 8256, .pitch_uv = 8256,
        .width = 8256, .height = 5504,
        .y = 0xb6000000u, .uv = 0xb9000000u
    };
    static uint16_t dest[8];
    memset(dest, 0, sizeof(dest));
    dest[1] = 8256; dest[2] = 5504;
    static z72_u32 result[24];
    static z72_u32 req[12];
    memset(result, 0, sizeof(result));
    memset(req, 0, sizeof(req));
    req[0] = (z72_u32)(uintptr_t)&full;
    req[1] = (z72_u32)(uintptr_t)dest;
    req[11] = (z72_u32)(uintptr_t)result;
    struct stamp_jpeg job = { .encoder = 0x102b3363u, .owner = 0, .style = style };
    combo_trace_reset();
    ASSERT_EQ(z72_xpan_crop_jpeg((z72_u32)(uintptr_t)req, z72_stamp_encode, &job,
                                 0x10000u, 0xa0000000u, Z72_VIEW_XPAN), 1u);
    ASSERT_EQ(req[0], (z72_u32)(uintptr_t)&full);
    ASSERT_EQ(dest[1], xpan.width);
    ASSERT_EQ(dest[2], xpan.height);
    ASSERT_TRUE(trace_find("date_stamp") >= 0 && trace_find("jpeg_encode") > trace_find("date_stamp"));
    return 0;
}

static void set_all_five(int stamp, int skin, int glow, int grain, int lut)
{
    g_date_stamp_on = stamp;
    g_skin_level_val = skin ? SKIN_LOW : SKIN_OFF;
    fm_harness_set_glow(glow ? GLOW_BLACK : GLOW_OFF);
    fm_harness_set_grain(grain ? 1u : 0u);
    fm_harness_set_lut_selected(lut ? 1u : 0u, lut ? 1u : 0u);
}

static int test_release_mode_force_and_restore(void)
{
    /* Test ALL 5 partial disable orders: turning off 4 of 5 leaving each 1 effect ON */
    for (int last = 0; last < 5; ++last) {
        reset_suite1();
        /* Start in H+ burst (RELEASE_CONTINUOUS=1, CONTINUOUS_MODE=2) */
        prop_set_raw(Z72_PHOTO_RELEASE_MODE, 1);
        prop_set_raw(Z72_PHOTO_CONTINUOUS_MODE, 2);
        prop_set_raw(Z72_PHOTO_SELF_TIMER, 0);
        prop_set_raw(0x111cu, 5); /* TIMER_SHOT_COUNT=5 */

        set_all_five(1, 1, 1, 1, 1);
        ASSERT_EQ(fm_harness_requires_single(), 1);
        fm_harness_update_release();
        ASSERT_EQ(prop_get(Z72_PHOTO_RELEASE_MODE), 0u); /* forced S-single */
        ASSERT_EQ(prop_get(0x111cu), 1u);                /* forced timer shot count 1 */
        ASSERT_EQ(fm_harness_saved_burst(), 3u);         /* H+ encoded as 2+1 */
        ASSERT_EQ(fm_harness_saved_timer(), 5u);

        /* release_write coerces burst attempts back to S and blocks timer count > 1
         * (returning TIMER_SHOT_COUNT==1, i.e. 1u, without writing 4) */
        fm_harness_release_write(Z72_PHOTO_RELEASE_MODE, 1);
        ASSERT_EQ(prop_get(Z72_PHOTO_RELEASE_MODE), 0u);
        ASSERT_EQ(fm_harness_release_write(0x111cu, 4), 1u);
        ASSERT_EQ(prop_get(0x111cu), 1u);

        /* Disable 4 of 5 effects, leaving only `last` enabled */
        set_all_five(last == 0, last == 1, last == 2, last == 3, last == 4);
        fm_harness_set_enabled(0);
        ASSERT_EQ(fm_harness_requires_single(), 1);
        fm_harness_update_release();
        ASSERT_EQ(prop_get(Z72_PHOTO_RELEASE_MODE), 0u);
        ASSERT_EQ(prop_get(0x111cu), 1u);
        ASSERT_EQ(fm_harness_saved_burst(), 3u);
        ASSERT_EQ(fm_harness_saved_timer(), 5u);

        /* Turn off the 5th effect while busy -> MUST NOT restore yet */
        set_all_five(0, 0, 0, 0, 0);
        g_capture_phase = 6; /* busy exposure */
        fm_harness_update_release();
        ASSERT_EQ(prop_get(Z72_PHOTO_RELEASE_MODE), 0u);
        ASSERT_EQ(fm_harness_saved_burst(), 3u);

        g_capture_phase = 2; g_photo_owned_val = 1;
        fm_harness_update_release();
        ASSERT_EQ(prop_get(Z72_PHOTO_RELEASE_MODE), 0u);
        g_photo_owned_val = 0;

        g_shutter_half = 1;
        fm_harness_update_release();
        ASSERT_EQ(prop_get(Z72_PHOTO_RELEASE_MODE), 0u);
        g_shutter_half = 0;

        g_remote_peer.busy = LUT_GRADING;
        fm_harness_update_release();
        ASSERT_EQ(prop_get(Z72_PHOTO_RELEASE_MODE), 0u);
        g_remote_peer.busy = LUT_IDLE;

        mg_harness_set_busy(2); /* JPEG_GRAINING */
        fm_harness_update_release();
        ASSERT_EQ(prop_get(Z72_PHOTO_RELEASE_MODE), 0u);
        mg_harness_set_busy(0);

        /* Now all 5 off AND fully idle -> restores H+ burst & timer count 5 */
        fm_harness_update_release();
        ASSERT_EQ(prop_get(Z72_PHOTO_RELEASE_MODE), 1u);
        ASSERT_EQ(prop_get(Z72_PHOTO_CONTINUOUS_MODE), 2u);
        ASSERT_EQ(prop_get(Z72_PHOTO_SELF_TIMER), 0u);
        ASSERT_EQ(prop_get(0x111cu), 5u);
        ASSERT_EQ(fm_harness_saved_burst(), 0u);
        ASSERT_EQ(fm_harness_saved_timer(), 0u);
    }

    /* full_guard_shutter blocks FULL_DOWN while not single, pairs FULL_UP across effect toggle */
    reset_suite1();
    prop_set_raw(Z72_PHOTO_RELEASE_MODE, 1);
    prop_set_raw(Z72_PHOTO_CONTINUOUS_MODE, 1);
    g_date_stamp_on = 1;
    ASSERT_EQ(fm_harness_guard_shutter(0x1022aa5du), 1); /* blocked */
    g_date_stamp_on = 0;                                 /* toggled off before UP */
    ASSERT_EQ(fm_harness_guard_shutter(0x1022aa25u), 1); /* paired UP still consumed */
    ASSERT_EQ(fm_harness_guard_shutter(0x1022aa5du), 0); /* next DOWN allowed */
    return 0;
}

static int test_release_mode_timer_and_burst_switch(void)
{
    /* Burst -> enable effect -> user chooses self-timer (kept at 1 shot) -> disable all -> restores burst, clears timer */
    reset_suite1();
    prop_set_raw(Z72_PHOTO_RELEASE_MODE, 1);
    prop_set_raw(Z72_PHOTO_CONTINUOUS_MODE, 1); /* CH */
    prop_set_raw(0x111cu, 3);
    g_date_stamp_on = 1;
    fm_harness_update_release();
    ASSERT_EQ(prop_get(Z72_PHOTO_RELEASE_MODE), 0u);
    ASSERT_EQ(prop_get(0x111cu), 1u);
    /* User picks self-timer while limited */
    fm_harness_release_write(Z72_PHOTO_RELEASE_MODE, 4);
    prop_set_raw(Z72_PHOTO_SELF_TIMER, 1);
    ASSERT_EQ(prop_get(Z72_PHOTO_RELEASE_MODE), 4u);
    ASSERT_TRUE(fm_harness_single_release());
    g_date_stamp_on = 0;
    fm_harness_update_release();
    ASSERT_EQ(prop_get(Z72_PHOTO_SELF_TIMER), 0u);
    ASSERT_EQ(prop_get(Z72_PHOTO_RELEASE_MODE), 1u);
    ASSERT_EQ(prop_get(Z72_PHOTO_CONTINUOUS_MODE), 1u);
    ASSERT_EQ(prop_get(0x111cu), 3u);
    return 0;
}

static unsigned char g_enc_y_plane[320 * 240];
static unsigned char g_enc_uv_plane[320 * 240];
static unsigned char g_enc_y_snapshot[320 * 240];
static unsigned char g_enc_uv_snapshot[320 * 240];
static unsigned char g_enc_y_expected[320 * 240];
static int g_enc_saw_top_left;
static int g_enc_saw_bottom_right;

static z72_u32 inspect_top_left_encoder(z72_u32 req)
{
    (void)req;
    g_enc_saw_top_left = 0;
    g_enc_saw_bottom_right = 0;
    for (unsigned r = 0; r < 120; ++r)
        for (unsigned c = 0; c < 160; ++c)
            if (g_enc_y_plane[r * 320 + c] != 40) g_enc_saw_top_left = 1;
    for (unsigned r = 120; r < 240; ++r)
        for (unsigned c = 160; c < 320; ++c)
            if (g_enc_y_plane[r * 320 + c] != 40) g_enc_saw_bottom_right = 1;
    return 1u;
}

static int test_bug_date_stamp_photo_orientation_inverted(void)
{
    /* Verify parity between photo_orientation/photo_file.c:25-33 and
     * date_stamp/render.c (resolve_orientation, plan_stamp, transfer,
     * stamp_encode, and z72_stamp_encode_previews). */
    reset_suite1();
    static unsigned char capture[0x2d00];
    static z72_u32 angles[0x6c / 4];
    static unsigned char ds_meta_date[7] = { 0xeb, 0x07, 1, 2, 12, 0, 0 };
    struct {
        z72_u32 pose, roll, pitch, size;
        int pass_angles;
        z72_u32 exp_exif, exp_stamp;
    } cases[] = {
        { 0, 180u << 16,   0u << 16, 0x6cu, 1, 3u, 3u }, /* pose 0 + inverted -> 180 */
        { 4, 180u << 16,   0u << 16, 0x6cu, 1, 3u, 3u }, /* pose 4 + inverted -> 180 */
        { 4,   0u << 16,   0u << 16, 0x6cu, 1, 1u, 0u }, /* pose 4 upright -> 0 */
        { 3,   0u << 16,   0u << 16, 0x6cu, 1, 3u, 3u }, /* explicit pose 3 -> 180 */
        { 0, 180u << 16,  90u << 16, 0x6cu, 1, 1u, 0u }, /* straight up excluded */
        { 0, 180u << 16, 270u << 16, 0x6cu, 1, 1u, 0u }, /* straight down excluded */
        { 0, 180u << 16,   0u << 16, 0x68u, 1, 1u, 0u }, /* wrong angles size */
        { 0, 180u << 16,   0u << 16, 0x6cu, 0, 1u, 0u }, /* null angles */
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        memset(capture, 0, sizeof(capture));
        memset(angles, 0, sizeof(angles));
        memcpy(capture + 0x2864, ds_meta_date, sizeof(ds_meta_date));
        capture[0x2855] = (unsigned char)cases[i].pose;
        angles[0] = cases[i].roll;
        angles[1] = cases[i].pitch;
        *(z72_u32 *)(capture + 0x2c70) = cases[i].size;
        *(z72_u32 *)(capture + 0x2c74) = cases[i].pass_angles ? (z72_u32)(uintptr_t)angles : 0u;
        z72_u32 metadata[4] = { 0, 0, (z72_u32)(uintptr_t)capture, 0 };
        unsigned short ifd_entry[8] = {0};
        po_harness_write(ifd_entry, metadata, 0);
        ASSERT_EQ(ifd_entry[4], cases[i].exp_exif);
        ASSERT_EQ(ds_harness_resolve_orientation((z72_u32)(uintptr_t)capture), cases[i].exp_stamp);
    }

    struct stamp_style style;
    memset(&style, 0, sizeof(style));
    style.enabled = 1; style.size = 4; style.margin = 5; style.opacity = 255;
    style.horizontal = 100; style.vertical = 100;
    style.font = STAMP_SEGMENTS;
    style.y = 240; style.cb = 160; style.cr = 90;
    style.format[0] = STAMP_YEAR;
    const unsigned char date[7] = { 0xeb, 0x07, 1, 2, 12, 0, 0 };
    struct z72_xpan_nv16 frame = {
        .format = 1, .pitch_y = 6000, .pitch_uv = 6000,
        .width = 6000, .height = 4000,
        .y = 0xb6000000u, .uv = 0xb8000000u
    };
    struct stamp_plan_summary p0, p3, p4;
    ASSERT_TRUE(ds_harness_plan_stamp(&frame, &style, date, 0, 0, &p0));
    ASSERT_TRUE(ds_harness_plan_stamp(&frame, &style, date, 3, 0, &p3));
    ASSERT_TRUE(ds_harness_plan_stamp(&frame, &style, date, 4, 0, &p4));
    ASSERT_EQ(p3.orientation, 3u);
    ASSERT_EQ(p4.orientation, 0u);
    /* orient 4 matches orient 0 (bottom-right) */
    ASSERT_EQ(p4.left, p0.left); ASSERT_EQ(p4.right, p0.right);
    ASSERT_EQ(p4.top, p0.top);   ASSERT_EQ(p4.bottom, p0.bottom);
    /* orient 3 is top-left of sensor (180-deg mirrored from orient 0) */
    ASSERT_TRUE(p3.right < frame.width / 2 && p3.bottom < frame.height / 2);
    ASSERT_EQ(p3.left + p0.right, frame.width);
    ASSERT_EQ(p3.right + p0.left, frame.width);
    ASSERT_EQ(p3.top + p0.bottom, frame.height);
    ASSERT_EQ(p3.bottom + p0.top, frame.height);

    /* Pixel-level 180-degree rotation & bit-exact undo check (both glow=0 and glow=1) */
    static unsigned char backup[128 * 1024];
    struct z72_xpan_nv16 small = {
        .format = 1, .pitch_y = 320, .pitch_uv = 320,
        .width = 320, .height = 240,
        .y = (z72_u32)(uintptr_t)g_enc_y_plane, .uv = (z72_u32)(uintptr_t)g_enc_uv_plane
    };
    style.size = 6; style.margin = 5;
    for (int glow = 0; glow <= 1; ++glow) {
        style.glow = (uint8_t)glow;
        style.opacity = glow ? 200u : 255u;
        memset(g_enc_y_plane, 40, sizeof(g_enc_y_plane));
        memset(g_enc_uv_plane, 128, sizeof(g_enc_uv_plane));
        memcpy(g_enc_y_snapshot, g_enc_y_plane, sizeof(g_enc_y_plane));
        memcpy(g_enc_uv_snapshot, g_enc_uv_plane, sizeof(g_enc_uv_plane));
        ASSERT_TRUE(ds_harness_transfer(&small, &style, date, 0, 0, backup, sizeof(backup), 0));
        memcpy(g_enc_y_expected, g_enc_y_plane, sizeof(g_enc_y_plane));
        ASSERT_TRUE(ds_harness_transfer(&small, &style, date, 0, 0, backup, sizeof(backup), 1));
        ASSERT_EQ(memcmp(g_enc_y_plane, g_enc_y_snapshot, sizeof(g_enc_y_plane)), 0);
        ASSERT_EQ(memcmp(g_enc_uv_plane, g_enc_uv_snapshot, sizeof(g_enc_uv_plane)), 0);

        ASSERT_TRUE(ds_harness_transfer(&small, &style, date, 3, 0, backup, sizeof(backup), 0));
        int ink_diffs = 0;
        for (unsigned r = 0; r < 240; ++r) {
            for (unsigned c = 0; c < 320; ++c) {
                unsigned char a = g_enc_y_expected[r * 320 + c];
                unsigned char b = g_enc_y_plane[(239 - r) * 320 + (319 - c)];
                ASSERT_EQ(b, a);
                if (b != 40) ++ink_diffs;
            }
        }
        ASSERT_TRUE(ink_diffs > 20);
        ASSERT_TRUE(ds_harness_transfer(&small, &style, date, 3, 0, backup, sizeof(backup), 1));
        ASSERT_EQ(memcmp(g_enc_y_plane, g_enc_y_snapshot, sizeof(g_enc_y_plane)), 0);
        ASSERT_EQ(memcmp(g_enc_uv_plane, g_enc_uv_snapshot, sizeof(g_enc_uv_plane)), 0);
    }

    /* End-to-end stamp_encode() and z72_stamp_encode_previews() with pose=4 + inverted */
    style.glow = 0; style.opacity = 255;
    memset(capture, 0, sizeof(capture));
    memcpy(capture + 0x2864, ds_meta_date, sizeof(ds_meta_date));
    capture[0x2855] = 4;
    angles[0] = 180u << 16; angles[1] = 0;
    *(z72_u32 *)(capture + 0x2c70) = 0x6cu;
    *(z72_u32 *)(capture + 0x2c74) = (z72_u32)(uintptr_t)angles;
    static z72_u32 owner[0x500 / 4];
    static z72_u32 req[0x30 / 4];
    static unsigned char previews[0x68];
    memset(owner, 0, sizeof(owner));
    memset(req, 0, sizeof(req));
    memset(previews, 0, sizeof(previews));
    owner[0x4f4 / 4] = (z72_u32)(uintptr_t)capture;
    owner[0x418 / 4] = (z72_u32)(uintptr_t)previews;
    req[0] = (z72_u32)(uintptr_t)&small;
    struct stamp_jpeg job = {
        .encoder = 0x102b3363u,
        .owner = (z72_u32)(uintptr_t)owner,
        .style = style
    };
    memset(g_enc_y_plane, 40, sizeof(g_enc_y_plane));
    memset(g_enc_uv_plane, 128, sizeof(g_enc_uv_plane));
    /* Temporarily inspect inside stamp_encode via combo_encode_stub? Use previews native directly first. */
    *(z72_u32 *)(previews + 8) = 1u;
    memcpy(previews + 0x14, &small, sizeof(small));
    req[0x0c / 4] = (z72_u32)(uintptr_t)owner;
    ASSERT_EQ(ds_harness_stamp_previews_real((z72_u32)(uintptr_t)req, inspect_top_left_encoder, &style), 1u);
    ASSERT_TRUE(g_enc_saw_top_left && !g_enc_saw_bottom_right);
    /* And after return, previews plane is restored bit-exactly */
    ASSERT_EQ(memcmp(g_enc_y_plane, g_enc_y_snapshot, sizeof(g_enc_y_plane)), 0);
    ASSERT_EQ(memcmp(g_enc_uv_plane, g_enc_uv_snapshot, sizeof(g_enc_uv_plane)), 0);

    /* Also confirm stamp_encode() runs cleanly on pose=4 + inverted and restores planes */
    req[0] = (z72_u32)(uintptr_t)&small;
    req[0x0c / 4] = 0;
    ASSERT_EQ(ds_harness_stamp_encode_real((z72_u32)(uintptr_t)req, &job), 1u);
    ASSERT_EQ(memcmp(g_enc_y_plane, g_enc_y_snapshot, sizeof(g_enc_y_plane)), 0);
    ASSERT_EQ(memcmp(g_enc_uv_plane, g_enc_uv_snapshot, sizeof(g_enc_uv_plane)), 0);
    return 0;
}

int main(int argc, char **argv)
{
    const char *only = (argc > 1) ? argv[1] : 0;
    if (only) {
        if (strcmp(only, "effect_stack_master_order") == 0) return test_effect_stack_master_order();
        if (strcmp(only, "effect_stack_slave_order") == 0) return test_effect_stack_slave_order();
        if (strcmp(only, "crop_and_orientation_stamp") == 0) return test_crop_and_orientation_stamp();
        if (strcmp(only, "release_mode_force_and_restore") == 0) return test_release_mode_force_and_restore();
        if (strcmp(only, "release_mode_timer_and_burst_switch") == 0) return test_release_mode_timer_and_burst_switch();
        if (strcmp(only, "bug_date_stamp_photo_orientation_inverted") == 0) return test_bug_date_stamp_photo_orientation_inverted();
        fprintf(stderr, "Unknown suite1 test: %s\n", only);
        return 2;
    }
    if (test_effect_stack_master_order()) return 1;
    if (test_effect_stack_slave_order()) return 1;
    if (test_crop_and_orientation_stamp()) return 1;
    if (test_release_mode_force_and_restore()) return 1;
    if (test_release_mode_timer_and_burst_switch()) return 1;
    printf("PASS suite1 (5/5)\n");
    return 0;
}

/* =========================================================================
 * COMBO_SUITE == 2 : Shutter Ownership & Release-Mode Arbitration
 * ========================================================================= */
#elif COMBO_SUITE == 2

#include "photo_release.h"
#include "shutter_input.h"
#include "subject_af.h"
#include "subject_af_peer.h"
#include "pre_capture.h"
#include "pixel_shift.h"
#include "auto_capture.h"

/* Real feature structs from wrapped TUs */
extern const struct z72_feature z72_photo_release;
extern const struct z72_feature z72_auto_capture;
extern const struct z72_feature z72_pre_capture;
extern const struct z72_feature z72_pixel_shift;
extern const struct z72_feature z72_c_series;
static struct z72_feature g_hplus_feature;
static struct z72_feature g_empty_feature;

/* Feature registry for real features.c: z72_photo_capture_owned() */
const struct z72_feature *z72_feature_registry[Z72_FEATURE_COUNT];
const unsigned short z72_feature_start_order[Z72_FEATURE_COUNT];

/* Real wrapped accessors: photo_release.c */
extern void pr_harness_reset(void);
extern void pr_harness_set_ready(z72_u32 ready);
extern int pr_harness_detection_enabled(z72_u32 options);
extern void pr_harness_maintain_input(void);
extern int pr_harness_shutter_event(z72_u32 cb);
extern z72_u32 pr_harness_half_hold(void);
extern z72_u32 pr_harness_remaining(void);
extern z72_u32 pr_harness_auto_batch(void);
extern void pr_harness_set_maintenance(z72_u32 m);
extern void pr_harness_set_focus_seen(z72_u32 val);

/* Real wrapped accessors: auto_capture/capture.c */
extern void ac_harness_reset(void);
extern void ac_harness_set_observer_ready(z72_u32 ready);
extern void ac_harness_observe(z72_u32 job);
extern z72_u32 ac_harness_paused(void);
extern z72_u32 ac_harness_last_pause(void);
extern z72_u32 ac_harness_focus_waits(void);
extern z72_u32 ac_harness_triggers(void);
extern z72_u32 ac_harness_resumes(void);

/* Real wrapped accessors: pre_capture/capture.c */
extern void pc_harness_reset(void);
extern void pc_harness_set_enabled(z72_u32 en);
extern void pc_harness_set_enable_request(z72_u32 r);
extern void pc_harness_set_in_flight(z72_u32 f);
extern void pc_harness_set_restore_mask(z72_u32 m);
extern int pc_harness_can_enable(void);
extern int pc_harness_owns_photo(void);

/* Real wrapped accessors: pixel_shift/capture.c */
extern void ps_harness_reset(void);
extern void ps_harness_set_tasks_started(z72_u32 s);
extern void ps_harness_set_mode(z72_u32 mode);
extern void ps_harness_set_state(z72_u32 st);
extern void ps_harness_set_restore_mask(z72_u32 m);
extern void ps_harness_set_full_owned(z72_u32 f);
extern int ps_harness_start_tasks(void);
extern int ps_harness_shutter_event(z72_u32 cb);
extern int ps_harness_owns_photo(void);
extern int ps_harness_apply_profile(z72_u32 settings, z72_u32 mode);

/* Real wrapped accessors: c_series/burst.c */
extern void cs_harness_reset(void);
extern void cs_harness_set_series_on(z72_u32 on);
extern void cs_harness_set_enabled(z72_u32 choice);
extern void cs_harness_set_state(z72_u32 st);
extern int cs_harness_owns(void);
extern int cs_harness_free_camera(void);
extern int cs_harness_shutter(z72_u32 cb);

/* Real wrapped accessors: hplus/capture.c */
extern void hp_harness_reset(void);
extern void hp_harness_shutter(z72_u32 ev);
extern int hp_harness_burst(void);
extern z72_u32 hp_harness_fresh(void);
extern z72_u32 hp_harness_held(void);

/* Real wrapped accessors: subject_af_peer.c */
extern void saf_harness_reset(void);
extern void saf_harness_set_mailbox(struct z72_subject_af_mailbox *mb, z72_u32 ver);
extern void saf_harness_set_peer_busy(z72_u32 owner);
extern int saf_harness_burst_active(void);
extern int saf_harness_reserve_for_burst(void);
extern int saf_harness_run_detector(const struct z72_subject_af_detector *d,
                                    const unsigned char *frame,
                                    const struct z72_subject_af_roi *roi,
                                    z72_u32 epoch, z72_u32 tick,
                                    struct z72_subject_af_hit *hit);
extern int saf_harness_pet_peer_infer(const unsigned char *frame,
                                      const struct z72_subject_af_roi *roi,
                                      z72_u32 epoch, z72_u32 mode,
                                      int (*current)(z72_u32),
                                      struct z72_subject_af_hit *hit);
extern enum z72_eye_route saf_harness_people_eye_try(const struct z72_people_eye_input *in,
                                                     const struct z72_subject_af_roi *roi,
                                                     z72_u32 epoch,
                                                     int (*current)(z72_u32),
                                                     struct z72_subject_af_work *eyes);

/* Mock callbacks required by wrapped TUs */
static z72_u32 g_trap_opts_val = 0;
static z72_u32 g_auto_opts_val = AC_DEFAULT;
static z72_u32 svc_trap_options(void) { return g_trap_opts_val; }
static int svc_auto_armed(void) { return auto_armed(); }
z72_u32 auto_options(void) { return g_auto_opts_val; }
int z72_movie_capture_owned(void) { return 0; }
int z72_subject_af_current(z72_u32 epoch) { (void)epoch; return 1; }
z72_u32 combo_subject_af_tick(void) { return g_tick_ms; }
#include "subject_af_face_frame.h"
z72_u32 combo_people_af_frame(z72_u32 job, z72_u32 kind, z72_u32 frame, z72_u32 owner,
                              z72_u32 image, unsigned height)
{ (void)job; (void)kind; (void)frame; (void)owner; (void)image; (void)height; return ASSOC_NO_RESULT; }
void z72_photo_menu_refresh_status(const void *m) { (void)m; }
int hplus_enabled(z72_u32 type) { (void)type; return 1; }
void hplus_new_press(void) {}
void hplus_turns(z72_u32 on) { (void)on; }
int hplus_boosted(void) { return 1; }
int hplus_room(void) { return 1; }
void hplus_record(z72_u32 t, z72_u32 s, z72_u32 target) { (void)t; (void)s; (void)target; }
int z72_shutter_input_active(void) { return 1; }
int z72_shutter_input_ready(void) { return 1; }
int z72_shutter_input_install(void) { return 1; }
void z72_shutter_notify(z72_u32 ev) { (void)ev; }
int z72_subject_af_observe(void (*watch)(z72_u32)) { (void)watch; return 1; }
void z72_diagnostics_u32(void *l, const char *k, z72_u32 v) { (void)l; (void)k; (void)v; }
void z72_diagnostics_text(void *l, const char *k, const char *v) { (void)l; (void)k; (void)v; }
int z72_photo_capture_hooks_active(void) { return 1; }
int z72_card_peer_active(void) { return 1; }

static void init_registry(void)
{
    for (int i = 0; i < Z72_FEATURE_COUNT; ++i) z72_feature_registry[i] = &g_empty_feature;
    z72_feature_registry[0] = &z72_photo_release;
    z72_feature_registry[1] = &z72_auto_capture;
    z72_feature_registry[2] = &z72_pre_capture;
    z72_feature_registry[3] = &z72_pixel_shift;
    z72_feature_registry[4] = &z72_c_series;
    g_hplus_feature.observe_shutter = hp_harness_shutter;
    z72_feature_registry[5] = &g_hplus_feature;
}

static void reset_suite2(void)
{
    reset_common();
    init_registry();
    g_services_storage.trap_options = svc_trap_options;
    g_services_storage.auto_armed = svc_auto_armed;
    g_trap_opts_val = 0;
    g_auto_opts_val = AC_DEFAULT; /* subject size 1 */
    pr_harness_reset();
    pr_harness_set_ready(1);
    ac_harness_reset();
    ac_harness_set_observer_ready(1);
    pc_harness_reset();
    ps_harness_reset();
    cs_harness_reset();
    hp_harness_reset();
    saf_harness_reset();
    g_shutter_slot = 0x10228c95u;
    g_card_slot = 0x102c109fu;
    g_stream_slot = 0x103b9849u;
}

static int test_pre_capture_vs_pixel_shift(void)
{
    reset_suite2();
    ps_harness_set_tasks_started(1);
    /* Idle: both allowed */
    ASSERT_EQ(pc_harness_can_enable(), 1);
    ASSERT_EQ(ps_harness_start_tasks(), 1);

    /* Pre-capture active -> blocks pixel_shift, hplus, trap_focus, c_series */
    pc_harness_set_enabled(1);
    ASSERT_EQ(pc_harness_owns_photo(), 1);
    ASSERT_EQ(ps_harness_start_tasks(), 0);
    ASSERT_EQ(hp_harness_burst(), 0);
    ASSERT_EQ(pr_harness_detection_enabled(TRAP_ENABLED | (TRAP_CONTINUOUS << TRAP_START_SHIFT)), 0);
    ASSERT_EQ(cs_harness_free_camera(), 0);

    /* Pre-capture OFF but still draining in_flight -> MUST stay owned */
    pc_harness_set_enabled(0);
    pc_harness_set_in_flight(1);
    ASSERT_EQ(pc_harness_owns_photo(), 1);
    ASSERT_EQ(ps_harness_start_tasks(), 0);

    /* Draining done, settings restore pending -> MUST stay owned */
    pc_harness_set_in_flight(0);
    pc_harness_set_restore_mask(1);
    ASSERT_EQ(pc_harness_owns_photo(), 1);
    ASSERT_EQ(ps_harness_start_tasks(), 0);

    /* Fully idle -> pixel_shift allowed again */
    pc_harness_set_restore_mask(0);
    ASSERT_EQ(pc_harness_owns_photo(), 0);
    ASSERT_EQ(ps_harness_start_tasks(), 1);

    /* Pixel shift ON -> blocks pre_capture, hplus, trap_focus, c_series */
    ps_harness_set_mode(PIXEL_ONE);
    ASSERT_EQ(ps_harness_owns_photo(), 1);
    ASSERT_EQ(pc_harness_can_enable(), 0);
    ASSERT_EQ(hp_harness_burst(), 0);
    ASSERT_EQ(pr_harness_detection_enabled(TRAP_ENABLED | (TRAP_CONTINUOUS << TRAP_START_SHIFT)), 0);
    ASSERT_EQ(cs_harness_free_camera(), 0);

    /* Pixel shift OFF but restore mask still set -> still blocks pre_capture */
    ps_harness_set_mode(PIXEL_OFF);
    ps_harness_set_restore_mask(1);
    ASSERT_EQ(ps_harness_owns_photo(), 1);
    ASSERT_EQ(pc_harness_can_enable(), 0);

    ps_harness_set_restore_mask(0);
    ASSERT_EQ(pc_harness_can_enable(), 1);
    return 0;
}

static int test_c_series_arbitration(void)
{
    reset_suite2();
    ps_harness_set_tasks_started(1);
    cs_harness_set_series_on(1);
    cs_harness_set_enabled(1); /* C30 */

    /* While C30 is active (ARMED / ENCODING / SAVE), everyone else is blocked */
    const z72_u32 busy_states[] = { 1 /*ARMED*/, 2 /*ENCODING*/, 3 /*SAVE*/, 4 /*PENDING*/ };
    for (unsigned i = 0; i < 4; ++i) {
        cs_harness_set_state(busy_states[i]);
        ASSERT_EQ(cs_harness_owns(), 1);
        ASSERT_EQ(pc_harness_can_enable(), 0);
        ASSERT_EQ(ps_harness_start_tasks(), 0);
        ASSERT_EQ(hp_harness_burst(), 0);
        ASSERT_EQ(pr_harness_detection_enabled(TRAP_ENABLED | (TRAP_CONTINUOUS << TRAP_START_SHIFT)), 0);
    }

    /* When C30 returns to IDLE and pre_capture owns capture, C30 shutter yields */
    cs_harness_set_state(0 /*IDLE*/);
    ASSERT_EQ(cs_harness_owns(), 0);
    pc_harness_set_enabled(1);
    ASSERT_EQ(cs_harness_free_camera(), 0);
    ASSERT_EQ(cs_harness_shutter(0x1022aa5du), 0);

    /* Once pre_capture releases ownership, C30 claims shutter */
    pc_harness_set_enabled(0);
    ASSERT_EQ(cs_harness_free_camera(), 1);
    ASSERT_EQ(cs_harness_shutter(0x1022aa5du), 1);
    return 0;
}

static z72_u32 g_fake_job[0x200];
static z72_u32 g_fake_job_meta[4];
static unsigned char g_fake_img[384 * 256];

static void setup_fake_job(z72_u32 seq, int has_subject)
{
    memset(g_fake_job, 0, sizeof(g_fake_job));
    g_fake_job_meta[1] = 0x200u;
    g_fake_job[0] = seq;
    g_fake_job[0x0cu / 4] = (z72_u32)(uintptr_t)g_fake_job_meta;
    g_fake_job[0xdcu / 4] = (z72_u32)(uintptr_t)g_fake_img;
    g_fake_job[0x178u / 4] = 256u;
    g_fake_job[0x180u / 4] = seq;
    g_frame_owner = seq;
    if (has_subject) {
        g_fake_job[0x1c4u / 4] = 1;
        uint16_t *box = (uint16_t *)((unsigned char *)g_fake_job + 0x1c8u);
        box[0] = 192; box[1] = 128; box[2] = 120; box[3] = 120; /* well over 2.5% */
    }
}

static int test_trap_focus_and_auto_capture(void)
{
    reset_suite2();
    z72_u32 trap_opts = TRAP_ENABLED | (TRAP_CONTINUOUS << TRAP_START_SHIFT);
    g_trap_opts_val = trap_opts;
    ASSERT_EQ(pr_harness_detection_enabled(trap_opts), 1);

    /* Arm auto capture -> trap focus pauses */
    ASSERT_EQ(auto_arm(), 1);
    ASSERT_EQ(pr_harness_detection_enabled(trap_opts), 0);

    /* Auto capture starts paused; stays idle for 1000 ms then resumes */
    z72_u32 seq = 1;
    setup_fake_job(seq++, 0);
    ac_harness_observe((z72_u32)(uintptr_t)g_fake_job);
    ASSERT_EQ(ac_harness_paused(), 1u);
    g_tick_ms += 100;
    setup_fake_job(seq++, 0);
    ac_harness_observe((z72_u32)(uintptr_t)g_fake_job);
    ASSERT_EQ(ac_harness_paused(), 1u);
    /* Keep frame gap <= AC_FRAME_GAP_MS (400 ms) while passing 1000 ms */
    for (int i = 0; i < 4; ++i) {
        g_tick_ms += 300;
        setup_fake_job(seq++, 0);
        ac_harness_observe((z72_u32)(uintptr_t)g_fake_job);
    }
    ASSERT_EQ(ac_harness_paused(), 0u);
    ASSERT_EQ(ac_harness_resumes(), 1u);

    /* Subject detected on two frames -> auto capture requests focus hold */
    g_tick_ms += 100;
    setup_fake_job(seq++, 1);
    ac_harness_observe((z72_u32)(uintptr_t)g_fake_job);
    g_tick_ms += 100;
    setup_fake_job(seq++, 1);
    ac_harness_observe((z72_u32)(uintptr_t)g_fake_job);
    ASSERT_EQ(ac_harness_focus_waits(), 1u);
    ASSERT_EQ(pr_harness_half_hold(), 1u);

    /* Confirm auto capture does NOT block itself when firing burst while holding focus */
    g_tick_ms += 50;
    pr_harness_set_focus_seen((g_tick_ms << 2) | TRAP_FOCUS_READY);
    setup_fake_job(seq++, 1);
    ac_harness_observe((z72_u32)(uintptr_t)g_fake_job);
    ASSERT_EQ(ac_harness_triggers(), 1u);
    ASSERT_EQ(pr_harness_remaining(), 2u); /* AC_DEFAULT=3 shots; 1st shot submitted immediately */
    ASSERT_EQ(pr_harness_auto_batch(), 1u);
    /* End the synthetic burst cleanly before testing manual override */
    trap_cancel_burst();
    pr_harness_maintain_input();

    /* Manual shutter HALF_DOWN overrides auto capture immediately */
    pr_harness_shutter_event(0x1022aa83u);
    ASSERT_EQ(pr_harness_half_hold(), 0u);
    g_shutter_half = 1;
    g_tick_ms += 50;
    setup_fake_job(seq++, 1);
    ac_harness_observe((z72_u32)(uintptr_t)g_fake_job);
    ASSERT_EQ(ac_harness_paused(), 1u);
    ASSERT_EQ(ac_harness_last_pause(), (z72_u32)AC_PAUSE_HOLD);

    /* Release manual shutter; wait AC_RESUME_MS -> resumes */
    g_shutter_half = 0;
    for (int i = 0; i < 5; ++i) {
        g_tick_ms += 300;
        setup_fake_job(seq++, 0);
        ac_harness_observe((z72_u32)(uintptr_t)g_fake_job);
    }
    ASSERT_EQ(ac_harness_paused(), 0u);

    /* Menu abort pauses auto capture without disarming */
    g_menu = 1;
    g_tick_ms += 50;
    setup_fake_job(seq++, 1);
    ac_harness_observe((z72_u32)(uintptr_t)g_fake_job);
    ASSERT_EQ(ac_harness_paused(), 1u);
    ASSERT_EQ(ac_harness_last_pause(), (z72_u32)AC_PAUSE_VIEW);
    ASSERT_EQ(auto_armed(), 1);
    pr_harness_maintain_input();
    ASSERT_EQ(pr_harness_half_hold(), 0u);

    /* Disarm auto capture -> trap focus resumes */
    g_menu = 0;
    auto_disarm(AUTO_DISARM_MENU);
    ASSERT_EQ(pr_harness_detection_enabled(trap_opts), 1);
    return 0;
}

static int g_local_detect_calls[8];
static int mock_bird_detect(const unsigned char *f, const struct z72_subject_af_roi *r,
                            z72_u32 ep, struct z72_subject_af_hit *h)
{ (void)f; (void)r; (void)ep; (void)h; ++g_local_detect_calls[Z72_SUBJECT_AF_BIRD]; return 1; }
static int mock_aircraft_detect(const unsigned char *f, const struct z72_subject_af_roi *r,
                                z72_u32 ep, struct z72_subject_af_hit *h)
{ (void)f; (void)r; (void)ep; (void)h; ++g_local_detect_calls[Z72_SUBJECT_AF_AIRCRAFT]; return 1; }
static int mock_vehicle_detect(const unsigned char *f, const struct z72_subject_af_roi *r,
                               z72_u32 ep, struct z72_subject_af_hit *h)
{ (void)f; (void)r; (void)ep; (void)h; ++g_local_detect_calls[Z72_SUBJECT_AF_VEHICLE]; return 1; }
static int mock_people_detect(const unsigned char *f, const struct z72_subject_af_roi *r,
                              z72_u32 ep, struct z72_subject_af_hit *h)
{ (void)f; (void)r; (void)ep; (void)h; ++g_local_detect_calls[Z72_SUBJECT_AF_PEOPLE]; return 1; }

static int test_hplus_and_subject_af(void)
{
    reset_suite2();
    memset(g_local_detect_calls, 0, sizeof(g_local_detect_calls));

    /* When pre_capture owns capture, hplus does NOT arm */
    pc_harness_set_enabled(1);
    g_shutter_full = 1;
    hp_harness_shutter(0x1022aa5du);
    ASSERT_EQ(hp_harness_fresh(), 0u);
    ASSERT_EQ(hp_harness_held(), 0u);
    pc_harness_set_enabled(0);

    /* Ordinary H+ arms fresh + held */
    hp_harness_shutter(0x1022aa5du);
    ASSERT_EQ(hp_harness_fresh(), 1u);
    ASSERT_EQ(hp_harness_held(), 1u);

    /* Reserve peer for boosted H+ burst */
    static struct z72_subject_af_mailbox mb;
    memset(&mb, 0, sizeof(mb));
    saf_harness_set_mailbox(&mb, Z72_SUBJECT_AF_PEER_VERSION);
    ASSERT_EQ(saf_harness_reserve_for_burst(), 1);
    ASSERT_EQ(saf_harness_burst_active(), 1);

    const struct z72_subject_af_roi roi = { 0, 0, 384, 256 };
    struct z72_subject_af_hit hit;
    const struct z72_subject_af_detector d_bird = { .detect = mock_bird_detect, .peer_model = Z72_SUBJECT_AF_BIRD };
    const struct z72_subject_af_detector d_air  = { .detect = mock_aircraft_detect, .peer_model = Z72_SUBJECT_AF_AIRCRAFT };
    const struct z72_subject_af_detector d_veh  = { .detect = mock_vehicle_detect, .peer_model = Z72_SUBJECT_AF_VEHICLE };
    const struct z72_subject_af_detector d_ppl  = { .detect = mock_people_detect, .peer_model = Z72_SUBJECT_AF_PEOPLE };

    /* People full-frame & pet are PAUSED (PEER_CANCELLED, 0 local calls) */
    ASSERT_EQ(saf_harness_run_detector(&d_ppl, g_fake_img, &roi, 1, g_tick_ms, &hit), 0);
    ASSERT_EQ(g_local_detect_calls[Z72_SUBJECT_AF_PEOPLE], 0);
    ASSERT_EQ(saf_harness_pet_peer_infer(g_fake_img, &roi, 1, 1, z72_subject_af_current, &hit), -1);

    /* Supplementary eye, bird, aircraft, vehicle stay active on Main E6 */
    struct z72_people_eye_input eye_in;
    struct z72_subject_af_work eye_out;
    memset(&eye_in, 0, sizeof(eye_in));
    memset(&eye_out, 0, sizeof(eye_out));
    ASSERT_EQ((int)saf_harness_people_eye_try(&eye_in, &roi, 1, z72_subject_af_current, &eye_out),
              (int)Z72_EYE_LOCAL);
    ASSERT_EQ(saf_harness_run_detector(&d_bird, g_fake_img, &roi, 1, g_tick_ms, &hit), 1);
    ASSERT_EQ(saf_harness_run_detector(&d_air, g_fake_img, &roi, 1, g_tick_ms, &hit), 1);
    ASSERT_EQ(saf_harness_run_detector(&d_veh, g_fake_img, &roi, 1, g_tick_ms, &hit), 1);
    ASSERT_EQ(g_local_detect_calls[Z72_SUBJECT_AF_BIRD], 1);
    ASSERT_EQ(g_local_detect_calls[Z72_SUBJECT_AF_AIRCRAFT], 1);
    ASSERT_EQ(g_local_detect_calls[Z72_SUBJECT_AF_VEHICLE], 1);
    ASSERT_EQ(mb.request.sequence, 0u); /* Slave NEVER touched during burst */

    /* If peer is already busy with a job, reserve_for_burst returns 0 while marking burst active */
    saf_harness_set_peer_busy(1 /* PEER_JOB */);
    ASSERT_EQ(saf_harness_reserve_for_burst(), 0);
    saf_harness_set_peer_busy(0);

    /* After 600 ms with no new reserve, burst window expires */
    g_tick_ms += 600u;
    ASSERT_EQ(saf_harness_burst_active(), 0);
    return 0;
}

static int test_bug_auto_capture_ignores_photo_capture_owner(void)
{
    /* Verify auto_capture/capture.c blocker() and sdk/core/photo_release.c
     * trap_auto_can_start() both respect z72_photo_capture_owned(...). */
    reset_suite2();
    ASSERT_EQ(auto_arm(), 1);
    pc_harness_set_enabled(1); /* pre_capture owns photo capture! */
    ASSERT_EQ(z72_photo_capture_owned(&z72_auto_capture), 1);

    z72_u32 seq = 1;
    for (int i = 0; i < 6; ++i) {
        g_tick_ms += 300;
        setup_fake_job(seq++, 1);
        ac_harness_observe((z72_u32)(uintptr_t)g_fake_job);
    }
    ASSERT_EQ(ac_harness_paused(), 1u);
    ASSERT_EQ(ac_harness_focus_waits(), 0u);
    ASSERT_EQ(pr_harness_half_hold(), 0u);

    /* Direct trap_hold_half / trap_request_burst while pre_capture owns capture
     * must also be rejected by trap_auto_can_start(). */
    trap_hold_half(1, trap_manual_epoch());
    ASSERT_EQ(pr_harness_half_hold(), 0u);
    trap_request_burst(1, trap_manual_epoch());
    ASSERT_EQ(pr_harness_auto_batch(), 0u);
    ASSERT_EQ(pr_harness_remaining(), 0u);

    /* When unpaused and pre_capture then takes ownership, blocker transitions to AC_PAUSE_CAPTURE. */
    pc_harness_set_enabled(0);
    for (int i = 0; i < 6; ++i) {
        g_tick_ms += 300;
        setup_fake_job(seq++, 0);
        ac_harness_observe((z72_u32)(uintptr_t)g_fake_job);
    }
    ASSERT_EQ(ac_harness_paused(), 0u);
    pc_harness_set_enabled(1);
    g_tick_ms += 100;
    setup_fake_job(seq++, 1);
    ac_harness_observe((z72_u32)(uintptr_t)g_fake_job);
    ASSERT_EQ(ac_harness_paused(), 1u);
    ASSERT_EQ(ac_harness_last_pause(), (z72_u32)AC_PAUSE_CAPTURE);
    ASSERT_EQ(ac_harness_focus_waits(), 0u);
    ASSERT_EQ(pr_harness_half_hold(), 0u);
    return 0;
}

static int test_bug_pixel_apply_profile_ignores_owner(void)
{
    /* Real gap: pixel_shift/capture.c:107-118 (pixel_apply_profile) does NOT
     * check z72_photo_capture_owned(&z72_pixel_shift), unlike menu.c:167. */
    reset_suite2();
    pc_harness_set_enabled(1); /* pre_capture owns photo capture! */
    ASSERT_EQ(z72_photo_capture_owned(&z72_pixel_shift), 1);
    int applied = ps_harness_apply_profile(0, PIXEL_ONE);
    /* Desired contract: profile restore must NOT activate pixel shift while pre_capture owns capture */
    ASSERT_EQ(applied, 0);
    ASSERT_EQ(ps_harness_owns_photo(), 0);
    return 0;
}

int main(int argc, char **argv)
{
    const char *only = (argc > 1) ? argv[1] : 0;
    if (only) {
        if (strcmp(only, "pre_capture_vs_pixel_shift") == 0) return test_pre_capture_vs_pixel_shift();
        if (strcmp(only, "c_series_arbitration") == 0) return test_c_series_arbitration();
        if (strcmp(only, "trap_focus_and_auto_capture") == 0) return test_trap_focus_and_auto_capture();
        if (strcmp(only, "hplus_and_subject_af") == 0) return test_hplus_and_subject_af();
        if (strcmp(only, "bug_auto_capture_ignores_photo_capture_owner") == 0) return test_bug_auto_capture_ignores_photo_capture_owner();
        if (strcmp(only, "bug_pixel_apply_profile_ignores_owner") == 0) return test_bug_pixel_apply_profile_ignores_owner();
        fprintf(stderr, "Unknown suite2 test: %s\n", only);
        return 2;
    }
    if (test_pre_capture_vs_pixel_shift()) return 1;
    if (test_c_series_arbitration()) return 1;
    if (test_trap_focus_and_auto_capture()) return 1;
    if (test_hplus_and_subject_af()) return 1;
    printf("PASS suite2 (4/4)\n");
    return 0;
}

#else
#error "Define COMBO_SUITE=1 or COMBO_SUITE=2"
#endif
