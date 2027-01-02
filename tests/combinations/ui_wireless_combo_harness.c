/* SPDX-License-Identifier: MIT */
/* Host C (i686) combination test harness for Z 7II C 1.70 UI, Display/OSD,
 * Playback, and Wireless plugins.
 *
 * Compiled three times by test_ui_wireless_combinations.py:
 *   -DCOMBO_SECTION=1 : Input & key-claim combinations
 *   -DCOMBO_SECTION=2 : Display/OSD stacking combinations
 *   -DCOMBO_SECTION=3 : Playback & wireless concurrency combinations
 *
 * Real repository source files are wrapped by z72_host_harness and included
 * inside this translation unit so every test executes genuine plugin code
 * with sparse virtual memory (vmem) and interceptable ROM call dispatch.
 */
#include "vmem_harness.h"

#ifndef COMBO_SECTION
#error "Define COMBO_SECTION=1, 2, or 3"
#endif

/* Common stub/mock state shared across sections. */
static uint32_t g_now_ms;
static uint32_t g_prop_values[0x5000];
static int g_prop_set_fail;
static uint32_t g_prop_set_calls;
static uint32_t g_native_calls[64];
static uint32_t g_native_call_count;
static uint32_t g_work_pending;
static uint32_t g_render_busy;
static uint32_t g_output_layout;
static uint32_t g_orientation_sensed;
static uint32_t g_page_prop_current;
static uint32_t g_osd_clears;
static uint32_t g_native_redraws;
static uint32_t g_native_presents;
static uint32_t g_native_focus_calls;
static uint32_t g_native_hist_rect_calls;
static uint32_t g_native_text_submits;
static char g_last_submitted_text[64];
static uint32_t g_last_submitted_widget;
static uint32_t g_last_submitted_style;
static uint32_t g_widget_excluded[64];
static uint32_t g_lens_props[0x2030];
static uint32_t g_focus_dist_raw;
static uint32_t g_battery_pct_mock = 73;
static uint32_t g_battery_dual_flag;
static uint32_t g_battery_slot_active;
static uint32_t g_monitor_mode_native;
static uint32_t g_monitor_cfg_native;
static uint32_t g_monitor_out_native;
static uint32_t g_playback_source_native;
static uint32_t g_eye_sensor_raw;
static uint32_t g_save_page_calls;
static uint32_t g_save_page_ok = 1;
static uint32_t g_last_saved_target;
static uint32_t g_last_saved_page;
static uint32_t g_last_input_packet[0x174 / 4];
static uint32_t g_native_input_calls;
static uint32_t g_native_raw_input_calls;
static uint32_t g_native_dial_calls;
static uint32_t g_native_dial_refresh_calls;
static uint32_t g_native_my_menu_ret;
static uint32_t g_native_my_menu_opened;
static uint32_t g_native_real_prop_val;
static uint32_t g_native_af_select_calls;
static uint32_t g_last_af_selected;
static uint32_t g_native_disp_info_key_calls;
static uint32_t g_native_disp_info_enter_calls;
static uint32_t g_native_disp_info_exit_calls;
static uint32_t g_native_hist_draw_calls;
static uint32_t g_native_widget_draw_ok = 1;
static uint32_t g_native_idle_postponed;
static uint32_t g_native_idle_forwarded;
static uint32_t g_last_idle_forwarded_events;
static uint32_t g_native_pc_idle_postponed;
static uint32_t g_native_pc_idle_forwarded;
static uint32_t g_native_alloc_pool_bytes = 8u * 1024u * 1024u;
static uint32_t g_native_alloc_used_bytes;
static uint32_t g_native_alloc_calls;
static uint32_t g_native_free_calls;
static uint32_t g_native_task_id_next = 1;

static void reset_common(void)
{
    vmem_reset();
    g_now_ms = 1000u;
    memset(g_prop_values, 0, sizeof(g_prop_values));
    g_prop_set_fail = 0;
    g_prop_set_calls = 0;
    memset(g_native_calls, 0, sizeof(g_native_calls));
    g_native_call_count = 0;
    g_work_pending = 0;
    g_render_busy = 0;
    g_output_layout = 0;
    g_orientation_sensed = 0;
    g_page_prop_current = 0x3b15u;
    g_osd_clears = 0;
    g_native_redraws = 0;
    g_native_presents = 0;
    g_native_focus_calls = 0;
    g_native_hist_rect_calls = 0;
    g_native_text_submits = 0;
    memset(g_last_submitted_text, 0, sizeof(g_last_submitted_text));
    g_last_submitted_widget = 0;
    g_last_submitted_style = 0;
    memset(g_widget_excluded, 0, sizeof(g_widget_excluded));
    memset(g_lens_props, 0, sizeof(g_lens_props));
    g_focus_dist_raw = 0;
    g_battery_pct_mock = 73u;
    g_battery_dual_flag = 0;
    g_battery_slot_active = 0;
    g_monitor_mode_native = 0;
    g_monitor_cfg_native = 0;
    g_monitor_out_native = 1u;
    g_playback_source_native = 0;
    g_eye_sensor_raw = 0;
    g_save_page_calls = 0;
    g_save_page_ok = 1;
    g_last_saved_target = 0;
    g_last_saved_page = 0;
    memset(g_last_input_packet, 0, sizeof(g_last_input_packet));
    g_native_input_calls = 0;
    g_native_raw_input_calls = 0;
    g_native_dial_calls = 0;
    g_native_dial_refresh_calls = 0;
    g_native_my_menu_ret = 0;
    g_native_my_menu_opened = 0;
    g_native_real_prop_val = 0x99u;
    g_native_af_select_calls = 0;
    g_last_af_selected = 0;
    g_native_disp_info_key_calls = 0;
    g_native_disp_info_enter_calls = 0;
    g_native_disp_info_exit_calls = 0;
    g_native_hist_draw_calls = 0;
    g_native_widget_draw_ok = 1;
    g_native_idle_postponed = 0;
    g_native_idle_forwarded = 0;
    g_last_idle_forwarded_events = 0;
    g_native_pc_idle_postponed = 0;
    g_native_pc_idle_forwarded = 0;
    g_native_alloc_pool_bytes = 8u * 1024u * 1024u;
    g_native_alloc_used_bytes = 0;
    g_native_alloc_calls = 0;
    g_native_free_calls = 0;
    g_native_task_id_next = 1;
}

static void record_call(uint32_t addr)
{
    if (g_native_call_count < 64u) g_native_calls[g_native_call_count++] = addr;
}

static uint32_t stub_now_ms(void) { return g_now_ms; }
static uint32_t stub_prop_get(uint32_t id) { return id < 0x5000u ? g_prop_values[id] : 0u; }
static uint32_t stub_prop_set(uint32_t id, uint32_t val)
{
    ++g_prop_set_calls;
    if (g_prop_set_fail) return 0u;
    if (id < 0x5000u) g_prop_values[id] = val;
    return 1u;
}
static uint32_t stub_zero(void) { return 0u; }
static uint32_t stub_one(void) { return 1u; }
static uint32_t stub_zero_u32(uint32_t a) { (void)a; return 0u; }
static uint32_t stub_zero_u32_2(uint32_t a, uint32_t b) { (void)a; (void)b; return 0u; }
static void stub_nop(void) {}
static void stub_nop_u32(uint32_t a) { (void)a; }
static void stub_nop_u32_2(uint32_t a, uint32_t b) { (void)a; (void)b; }
static void stub_nop_u32_3(uint32_t a, uint32_t b, uint32_t c) { (void)a; (void)b; (void)c; }
static void stub_nop_ptr(const void *p) { (void)p; }
static void stub_nop_ptr_u32(const void *p, uint32_t n) { (void)p; (void)n; }
static void stub_nop_ptr_u32_2(const void *p, uint32_t a, uint32_t b) { (void)p; (void)a; (void)b; }
static void stub_clear_osd(const uint32_t *args) { (void)args; ++g_osd_clears; }
static void stub_full_redraw(void) { ++g_native_redraws; }
static void stub_present(void) { ++g_native_presents; }
static uint32_t stub_work_pending(void) { return g_work_pending; }
static uint32_t stub_render_busy(void) { return g_render_busy; }
static uint32_t stub_draw_widgets(void) { return g_native_widget_draw_ok; }
static uint32_t stub_output_layout(void) { return g_output_layout; }
static uint32_t stub_orientation_get(void) { return g_orientation_sensed; }
static uint32_t stub_page_prop_current(void) { return g_page_prop_current; }
static uint32_t stub_set_page_osd(uint32_t page)
{
    if (g_prop_set_fail) return 0u;
    VMEM_BYTE(0xb202be70u + 0x19eu) = (uint8_t)page;
    return stub_prop_set(g_page_prop_current, page);
}
static uint32_t stub_widget_excluded(uint32_t w) { return w < 64u ? g_widget_excluded[w] : 1u; }
static uint32_t stub_lens_prop(uint32_t id) { return id < 0x2030u ? g_lens_props[id] : 0u; }
static uint32_t stub_focus_dist_read(uint32_t count, const uint32_t *ids, uint32_t *out)
{
    (void)count; (void)ids;
    if (!g_focus_dist_raw) return 0u;
    out[0] = g_focus_dist_raw;
    return 1u;
}
static uint32_t stub_focus_dist_conv(uint32_t raw) { return raw; }
static void stub_battery_read(uint32_t *info)
{
    memset(info, 0, 80);
    unsigned char *f = (unsigned char *)info;
    f[0x05] = (unsigned char)g_battery_dual_flag;
    f[0x07] = (unsigned char)g_battery_slot_active;
    if (!g_battery_dual_flag) info[0x18 / 4] = g_battery_pct_mock;
    else {
        f[0x22] = 1u;
        info[0x30 / 4] = g_battery_pct_mock;
        f[0x3a] = 1u;
        info[0x48 / 4] = g_battery_pct_mock;
    }
}
static int stub_snprintf(char *buf, const char *fmt, uint32_t a, uint32_t b)
{
    if (strcmp(fmt, "%d%%") == 0) return sprintf(buf, "%u%%", a);
    if (strcmp(fmt, "%d.%dmm") == 0) return sprintf(buf, "%u.%umm", a, b);
    if (strcmp(fmt, "%dmm") == 0) return sprintf(buf, "%umm", a);
    return sprintf(buf, fmt, a, b);
}
static void stub_submit_text(uint32_t kind, uint32_t widget, uint32_t item, const char *text, uint32_t style)
{
    (void)kind; (void)item;
    ++g_native_text_submits;
    g_last_submitted_widget = widget;
    g_last_submitted_style = style;
    strncpy(g_last_submitted_text, text ? text : "", sizeof(g_last_submitted_text) - 1u);
    g_last_submitted_text[sizeof(g_last_submitted_text) - 1u] = 0;
}
static void stub_hist_rect(const short *r, uint32_t color, uint32_t flags)
{
    (void)r; (void)color; (void)flags;
    ++g_native_hist_rect_calls;
}
static uint32_t stub_hist_draw(uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    (void)a; (void)b; (void)c; (void)d;
    ++g_native_hist_draw_calls;
    return 1u;
}
static uint32_t stub_monitor_mode(void) { return g_monitor_mode_native; }
static uint32_t stub_monitor_cfg(void) { return g_monitor_cfg_native; }
static uint32_t stub_monitor_out(void) { return g_monitor_out_native; }
static uint32_t stub_playback_source(void) { return g_playback_source_native; }
static uint32_t stub_eye_sample(void) { return g_eye_sensor_raw; }
static void stub_disp_info_enter(uint32_t app) { (void)app; ++g_native_disp_info_enter_calls; VMEM_BYTE(0xb1821b18u) = 15u; VMEM_WORD(0xb202f764u) = 0xb1823598u; }
static void stub_disp_info_exit(uint32_t a, uint32_t b, uint32_t c) { (void)a; (void)b; (void)c; ++g_native_disp_info_exit_calls; VMEM_BYTE(0xb1821b18u) = 0u; VMEM_WORD(0xb202f728u) = 0xb1821b1cu; }
static uint32_t stub_disp_info_key(uint32_t key, uint32_t a, uint32_t b, uint32_t c)
{
    (void)key; (void)a; (void)b; (void)c;
    ++g_native_disp_info_key_calls;
    return 0x202u;
}
static uint32_t stub_disp_info_update(void) { return 0u; }
static uint32_t stub_input_native(uint32_t packet, uint32_t a, uint32_t b, uint32_t c)
{
    (void)a; (void)b; (void)c;
    ++g_native_input_calls;
    if (packet) memcpy(g_last_input_packet, vmem_ptr(packet), sizeof(g_last_input_packet));
    return 0u;
}
static void stub_raw_input_native(void) { ++g_native_raw_input_calls; }
static void stub_dial_native(uint32_t packet) { (void)packet; ++g_native_dial_calls; }
static void stub_dial_refresh(uint32_t row, uint32_t a, uint32_t b)
{
    (void)row; (void)a; (void)b;
    ++g_native_dial_refresh_calls;
}
static uint32_t stub_my_menu_open(uint32_t action) { (void)action; ++g_native_my_menu_opened; return 1u; }
static const unsigned short *stub_lcd_size(uint32_t which)
{
    static const unsigned short lcd[2] = {720u, 480u};
    (void)which;
    return lcd;
}
static void stub_set_visible(uint32_t obj, uint32_t visible)
{
    if (obj) VMEM_WORD(obj + 0x28u) = visible;
}
static void stub_set_dirty(uint32_t obj, uint32_t dirty)
{
    if (obj) VMEM_WORD(obj + 0x44u) = dirty;
}
static void stub_set_painter(uint32_t obj, uint32_t fn)
{
    if (obj) VMEM_WORD(obj + 0x4cu) = fn;
}
static uint32_t stub_set_text_slot(uint32_t obj, uint32_t slot, uint32_t kind)
{
    if (obj) { VMEM_WORD(obj + 8u) = slot; VMEM_WORD(obj + 0xcu) = kind; }
    return 1u;
}
static void stub_idle_postpone(uint32_t timer, uint32_t delay)
{
    (void)timer; (void)delay;
    ++g_native_idle_postponed;
}
static void stub_idle_native(uint32_t ctx, uint32_t events)
{
    (void)ctx;
    ++g_native_idle_forwarded;
    g_last_idle_forwarded_events = events;
}
static void stub_pc_idle_postpone(uint32_t delay) { (void)delay; ++g_native_pc_idle_postponed; }
static void stub_pc_idle_native(void) { ++g_native_pc_idle_forwarded; }
static uint32_t stub_pc_init_native(void) { return 7u; }
static uint32_t stub_memcpy_rom(void *dst, const void *src, uint32_t n) { memcpy(dst, src, n); return (uint32_t)(uintptr_t)dst; }
static void stub_memset_rom(void *dst, uint32_t n) { memset(dst, 0, n); }
static uint32_t stub_strlen_rom(const char *s) { return (uint32_t)strlen(s); }
static uint32_t stub_valid_path_dummy(void) { return 1u; }
static void *harness_call(uint32_t addr)
{
    record_call(addr);
    switch (addr) {
    case 0x1062e59du: return (void *)stub_now_ms;
    case 0x1063c7d5u: return (void *)stub_prop_get;
    case 0x1063c7e1u: return (void *)stub_prop_set;
    case 0x106355a1u: return (void *)stub_work_pending;
    case 0x10632495u: return (void *)stub_render_busy;
    case 0x10620b9du: return (void *)stub_output_layout;
    case 0x1055213bu: return (void *)stub_page_prop_current;
    case 0x105543bbu: return (void *)stub_set_page_osd;
    case 0x10554cf9u: return (void *)stub_full_redraw;
    case 0x10555007u: return (void *)stub_nop_u32;
    case 0x1055503bu: return (void *)stub_zero_u32;
    case 0x10522ec9u: return (void *)stub_nop_u32;
    case 0x10522db1u: return (void *)stub_widget_excluded;
    case 0x1052273fu: return (void *)stub_draw_widgets;
    case 0x105218bbu: return (void *)stub_present;
    case 0x1052336bu: return (void *)stub_one;
    case 0x10523373u: return (void *)stub_nop_u32_2;
    case 0x10523b8du: return (void *)stub_submit_text;
    case 0x10528f2du: return (void *)stub_hist_rect;
    case 0x10521c39u: return (void *)stub_hist_draw;
    case 0x10526171u: return (void *)stub_nop;
    case 0x1052928du: return (void *)stub_nop;
    case 0x106361b7u: return (void *)stub_set_visible;
    case 0x1063618bu: return (void *)stub_set_dirty;
    case 0x106361c9u: return (void *)stub_set_text_slot;
    case 0x10636a07u: return (void *)stub_nop_ptr_u32_2;
    case 0x10635cebu: return (void *)stub_nop_u32_2;
    case 0x10637aa9u: return (void *)stub_nop_u32;
    case 0x10635147u: return (void *)stub_lcd_size;
    case 0x10739a7du: return (void *)stub_set_painter;
    case 0x1065101bu: return (void *)stub_nop_u32;
    case 0x1065109bu: return (void *)stub_zero_u32_2;
    case 0x106ef00bu: return (void *)stub_nop_u32_2;
    case 0x106eefb3u: return (void *)stub_nop_ptr;
    case 0x10650bd1u: return (void *)stub_one;
    case 0x103fa101u: return (void *)stub_snprintf;
    case 0x103f9a2bu: return (void *)stub_battery_read;
    case 0x10634177u: return (void *)stub_lens_prop;
    case 0x103466b7u: return (void *)stub_focus_dist_read;
    case 0x103a78a5u: return (void *)stub_focus_dist_conv;
    case 0x1034f9edu: return (void *)stub_nop_ptr_u32;
    case 0x1034fa29u: return (void *)stub_nop_ptr_u32;
    case 0x105a9669u: return (void *)stub_clear_osd;
    case 0x105a95f3u: return (void *)stub_clear_osd;
    case 0x10630d23u: return (void *)stub_zero;
    case 0x10631501u: return (void *)stub_monitor_mode;
    case 0x10631927u: return (void *)stub_monitor_cfg;
    case 0x10631947u: return (void *)stub_monitor_out;
    case 0x1063192du: return (void *)stub_zero;
    case 0x10615d17u: return (void *)stub_playback_source;
    case 0x103c4917u: return (void *)stub_eye_sample;
    case 0x1069577du: return (void *)stub_one;
    case 0x1061dd6du: return (void *)stub_zero_u32;
    case 0x10631f23u: return (void *)stub_one;
    case 0x10633d5du: return (void *)stub_zero;
    case 0x10633d45u: return (void *)stub_zero;
    case 0x1061ff63u: return (void *)stub_disp_info_enter;
    case 0x105af219u: return (void *)stub_disp_info_exit;
    case 0x104ea4cfu: return (void *)stub_disp_info_key;
    case 0x104ea8e9u: return (void *)stub_disp_info_update;
    case 0x10580591u: return (void *)stub_zero_u32_2;
    case 0x1053d50fu: return (void *)stub_input_native;
    case 0x1038b47fu: return (void *)stub_raw_input_native;
    case 0x1029e825u: return (void *)stub_dial_native;
    case 0x1029ec47u: return (void *)stub_dial_refresh;
    case 0x10698197u: return (void *)stub_one;
    case 0x10620aebu: return (void *)stub_one;
    case 0x1062e601u: return (void *)stub_my_menu_open;
    case 0x1061e41du: return (void *)stub_zero;
    case 0x104a9825u: return (void *)stub_zero;
    case 0x105b0505u: return (void *)stub_zero;
    case 0x1062031du: return (void *)stub_zero;
    case 0x103bf215u: return (void *)stub_idle_postpone;
    case 0x1045680du: return (void *)stub_idle_native;
    case 0x1045659fu: return (void *)stub_idle_native;
    case 0x10476a93u: return (void *)stub_pc_idle_postpone;
    case 0x1045d081u: return (void *)stub_pc_idle_native;
    case 0x10476fcdu: return (void *)stub_pc_init_native;
    case 0x10360facu: return (void *)stub_memcpy_rom;
    case 0x10361035u: return (void *)stub_memset_rom;
    case 0x10509831u: return (void *)stub_strlen_rom;
    case 0x1063d397u: return (void *)stub_one;
    case 0x106b8dcfu: return (void *)stub_nop_ptr;
    default:
        fprintf(stderr, "FATAL: unexpected harness_call(0x%08x)\n", addr);
        abort();
        return 0;
    }
}

/* ========================================================================= */
/* SECTION 1: Input & Key-Claim Combinations                                 */
/* ========================================================================= */
#if COMBO_SECTION == 1

#include "inline_call.h"
#include "raw_input.h"
#include "f2_menu.h"
#include "native.h"
#include "host_version.h"
#include "display_state.h"
#include "photo_status.h"
#include "photo_crop.h"
#include "photo_af.h"
#include "disp.h"
#include "teleconverter.h"
#include "iso.h"
#include "trap.h"
#include "extension_settings.h"
#include "task_wake.h"
#include "services.h"
#include "diagnostics.h"

/* Real-code harness state for stubbed SDK services called by input plugins. */
static uint32_t s_f2_fn_target[Z72_F2_BUTTONS];
static uint32_t s_f2_af_target[Z72_F2_BUTTONS];
static uint32_t s_f2_af_cycle[Z72_F2_BUTTONS];
static uint32_t s_f2_tele_target[Z72_F2_BUTTONS];
static uint32_t s_f2_tele_role_buttons[3];
static uint32_t s_f2_native_assign[5];
static uint32_t s_has_other_assign[Z72_F2_BUTTONS];
static uint32_t s_disp_cfg[4];
static uint32_t s_disp_comps[4][4];
static uint32_t s_tele_applied_area;
static uint32_t s_tele_last_pressed;
static uint32_t s_nlog_enabled = 1;
static uint32_t s_nlog_session;
static uint32_t s_nlog_stage;
static uint32_t s_nlog_range_active;
static uint32_t s_nlog_bound;
static uint32_t s_nlog_encoder_pending;
static uint32_t s_nlog_stop_reason;
static uint32_t s_trap_auto_armed;
static uint32_t s_trap_opts;
static uint32_t s_trap_avail = 1;
static uint32_t s_hook_install_calls;
static uint32_t s_raw_input_pkt[0x174 / 4];

/* Provide host-side definitions of the shared z72_f2_* helpers matching
 * extensions/sdk/menu/f2_menu.c offsets exactly. */
static const unsigned char s_held_offsets[Z72_F2_BUTTONS] = {
    0x04,0x2c,0x04,0x2c,0x18,0x18,0x18,0x18,0x04,0x04,0x04,0x04,0x18
};
static const uint32_t s_button_masks[Z72_F2_BUTTONS] = {
    0x4000,0x4000,0x200000,0x8000,0x2000,2,0x08000000,0x4000,0x20,0x10,0x40,0x80,1
};

static void set_pkt_btn(uint32_t *pkt, uint32_t btn, int now, int before)
{
    uint32_t *g = pkt + s_held_offsets[btn] / 4;
    uint32_t m = s_button_masks[btn];
    g[0] &= ~m; g[1] &= ~m; g[2] &= ~m; g[3] &= ~m; g[4] &= ~m;
    if (now) g[0] |= m;
    if (before) g[1] |= m;
    if (now != before) {
        g[2] |= m;
        g[now ? 3 : 4] |= m;
    }
}

int z72_f2_photo_view(void)
{
    uint32_t menu = VMEM_BYTE(0xb1824f0cu), playback = VMEM_BYTE(0xb1828174u);
    return !VMEM_BYTE(0xb1821b18u) && VMEM_WORD(0xb202f728u) == 0xb1821b1cu &&
        !VMEM_BYTE(0xb202be70u) && !VMEM_WORD(0xb25519b8u) && !VMEM_WORD(0xb181dabcu) &&
        !VMEM_BYTE(0xb202c016u) && !VMEM_BYTE(0xb202c017u) &&
        !(menu >= 1 && menu <= 3) && !(playback >= 1 && playback <= 3);
}
int z72_f2_photo_context(void)
{
    uint32_t output = VMEM_WORD(Z72_ACTIVE_OUTPUT_BITS) & 7u, scene = VMEM_BYTE(0xb181da91u);
    return ((output == Z72_LCD_OUTPUT && scene == 0u) || (output == Z72_EVF_OUTPUT && scene == 2u)) &&
        z72_f2_photo_view();
}
int z72_f2_pressed(uint32_t packet, uint32_t button)
{
    return packet && button < Z72_F2_BUTTONS && (VMEM_WORD(packet + s_held_offsets[button] + 0x0cu) & s_button_masks[button]);
}
int z72_f2_held(uint32_t packet, uint32_t button)
{
    return packet && button < Z72_F2_BUTTONS && (VMEM_WORD(packet + s_held_offsets[button]) & s_button_masks[button]);
}
int z72_f2_was_held(uint32_t packet, uint32_t button)
{
    return packet && button < Z72_F2_BUTTONS && (VMEM_WORD(packet + s_held_offsets[button] + 4u) & s_button_masks[button]);
}
void z72_f2_clear_key(uint32_t *packet, uint32_t button)
{
    if (!packet) {
        fprintf(stderr, "FATAL: z72_f2_clear_key called with NULL packet!\n");
        abort();
    }
    uint32_t *g = packet + s_held_offsets[button] / 4;
    for (uint32_t i = 0; i < 5; ++i) g[i] &= ~s_button_masks[button];
}
void z72_f2_project_directions(uint32_t *packet, const struct z72_f2_directions *d)
{
    (void)packet; (void)d;
}
int z72_f2_has_assignment(uint32_t button) { return button < Z72_F2_BUTTONS && s_has_other_assign[button] != 0; }
int z72_release_page(void) { return 0; }

/* Forward declarations for action descriptors used by z72_f2_active_target */
static uint32_t s_fn_target_cb(uint32_t b) { return b < Z72_F2_BUTTONS ? s_f2_fn_target[b] : 0; }
static uint32_t s_af_target_cb(uint32_t b) { return b < Z72_F2_BUTTONS ? s_f2_af_target[b] : 0; }
static uint32_t s_af_cycle_cb(uint32_t b) { return b < Z72_F2_BUTTONS ? s_f2_af_cycle[b] : 0; }
static uint32_t s_tele_target_cb(uint32_t b) { return b < Z72_F2_BUTTONS ? s_f2_tele_target[b] : 0; }

const struct z72_f2_action z72_fn_action = { .target = s_fn_target_cb };
static const struct z72_f2_action af_action = { .target = s_af_target_cb };
static const struct z72_f2_action af_cycle_action = { .target = s_af_cycle_cb };
static const struct z72_f2_action af_subject_cycle_action = { .target = 0 };
struct z72_f2_action tele_actions[TELE_ROLES] = {
    { .target = s_tele_target_cb },
    { .target = 0 },
    { .target = 0 },
};

uint32_t z72_f2_active_target(const struct z72_f2_action *action, uint32_t button)
{
    if (!action || !action->target || button >= Z72_F2_BUTTONS) return 0;
    if (button < 5 && s_f2_native_assign[button]) return 0;
    return action->target(button);
}

/* Mock stubs required by wrapped real plugin files */
enum z72_inline_result z72_inline_call_install(const struct z72_inline_site *s, uint32_t t) { (void)s; (void)t; ++s_hook_install_calls; return Z72_INLINE_READY; }
enum z72_inline_result z72_inline_entry_install(const struct z72_inline_site *s, uint32_t t) { (void)s; (void)t; ++s_hook_install_calls; return Z72_INLINE_READY; }
enum z72_inline_result z72_property_reader_hook_install(uint32_t t) { (void)t; ++s_hook_install_calls; return Z72_INLINE_READY; }
static void (*s_raw_input_remap)(uint32_t);
enum z72_inline_result z72_raw_input_install(void) { ++s_hook_install_calls; return Z72_INLINE_READY; }
void z72_raw_input_route(void (*map)(uint32_t)) { s_raw_input_remap = map; }

/* Bring in real f2_controls/native_input.c (host-adapted inline asm replaced) */
static int host_real_property(uint32_t id, uint32_t *val) { (void)id; *val = g_native_real_prop_val; return 1; }
static int host_native_my_menu(uint32_t pkt) { (void)pkt; return (int)g_native_my_menu_ret; }
#include "real_f2_native_input.c"

/* Stubs for teleconverter */
#include "live_zoom.h"
void z72_xpan_set_teleconverter(z72_u32 area) { s_tele_applied_area = area; }
void tele_last_load(void) {}
void tele_last_pressed(uint32_t c) { s_tele_last_pressed = c; }
void tele_last_update(void) {}
void tele_zoom_update(void) {}
void tele_zoom_before(enum z72_display_channel ch, void *msg) { (void)ch; (void)msg; }
void tele_zoom_after(z72_u32 cmd, z72_u32 res) { (void)cmd; (void)res; }
const struct zoom_plan *tele_zoom_boxes(z72_u32 output) { (void)output; return 0; }
z72_u32 tele_zoom_crop(void) { return 0; }
int tele_zoom_cropped(z72_u32 size) { (void)size; return 0; }
int tele_zoom_running(void) { return 0; }
z72_u32 tele_status_icon(z72_u32 output) { (void)output; return 0; }
const struct z72_feature_setup tele_menu = {0};
const struct z72_menu_resources tele_resources = {0};
const struct extension_settings_profile tele_profiles[1] = {{0}};
int extension_settings_save_record(const struct extension_settings_file *f, const uint32_t *w, uint32_t c, extension_record_valid v)
{ (void)f; (void)w; (void)c; (void)v; return 1; }
uint32_t extension_settings_load_record(struct extension_settings_file *f, uint32_t *w, uint32_t c, extension_record_valid v)
{ (void)f; (void)w; (void)c; (void)v; return 0; }
int extension_settings_save(const struct extension_settings_file *f, uint32_t v) { (void)f; (void)v; return 1; }
int extension_settings_select(struct extension_settings_file *f) { (void)f; return -1; }
void z72_photo_menu_refresh_status(const struct z72_feature_setup *m) { (void)m; }
#include "real_tele_control.c"

/* Stubs for af_area_shortcut */
static uint32_t af_shortcut_target(uint32_t b) { return b < Z72_F2_BUTTONS ? s_f2_af_target[b] : 0; }
static uint32_t af_cycle_mask(uint32_t b) { return b < Z72_F2_BUTTONS ? s_f2_af_cycle[b] : 0; }
static uint32_t af_subject_cycle_mask(uint32_t b) { (void)b; return 0; }
static uint32_t af_cycle_bit(uint32_t id) { return 1u << (id & 31u); }
static struct z72_menu_resources af_shortcut_resources;
static void af_shortcut_load(void) {}
uint32_t z72_photo_af_cycle_targets(uint32_t *ids) { ids[0] = 1; ids[1] = 2; ids[2] = 3; return 3; }
uint32_t z72_photo_af_current(void) { return 1; }
int z72_photo_af_select(z72_u32 bank, z72_u32 target) { (void)bank; ++g_native_af_select_calls; g_last_af_selected = target; return 1; }
void z72_photo_af_cycle_subject(uint32_t mask) { (void)mask; }
#include "real_af_input.c"

/* Real iso_double_click/iso.c */
#include "real_iso.c"

/* Real custom_disp/cycle.c */
#include "menu_input.h"
int disp_load(enum disp_target t) { (void)t; return 0; }
void disp_load_defaults(void) {}
uint32_t disp_settings(enum disp_target t) { return s_disp_cfg[t]; }
uint32_t disp_native_options(enum disp_target t) { (void)t; return 0; }
uint32_t disp_components(enum disp_target t, uint32_t p) { return s_disp_comps[t][p & 3u]; }
int disp_save_page(enum disp_target t, uint32_t p) { ++g_save_page_calls; g_last_saved_target = t; g_last_saved_page = p; return (int)g_save_page_ok; }
const struct z72_feature_setup disp_menu = {0};
const struct z72_menu_input_client disp_input = {0};
void z72_lcd_presets_bind(int (*o)(void), unsigned (*opt)(void)) { (void)o; (void)opt; }
void z72_lcd_bind_photo_grid(int (*s)(void)) { (void)s; }
void z72_lcd_first_frame_collect(struct z72_diagnostic_log *l) { (void)l; }
void z72_live_draw_collect(struct z72_diagnostic_log *l) { (void)l; }
void z72_live_frame_install(void) {}
int z72_live_photo_ready(void) { return !VMEM_WORD(0xb25519b8u); }
void z72_photo_status_invalidate(void) {}
void z72_diagnostics_u32(struct z72_diagnostic_log *l, const char *k, uint32_t v) { (void)l; (void)k; (void)v; }
#include "real_custom_disp_cycle.c"

/* Minimal feature registry for raw_input.c and features.c */
static uint32_t s_movie_nlog_rec_calls;
static struct z72_task_wake capture_wake, card_wake;
static void nlog_stop_stream(uint32_t reason) { if (!s_nlog_stop_reason) s_nlog_stop_reason = reason; }
static uint32_t nlog_load(const uint32_t *p) { return *p; }
static void nlog_publish(uint32_t *p, uint32_t v) { *p = v; }

/* Mirror of extensions/plugins/movie_nlog/controls.h:109-136 input() — wrapped directly
 * from real file in test script as real_nlog_input.h */
#include "real_nlog_input.h"

/* Real trap_focus/capture.c */
uint32_t trap_options(void) { return s_trap_opts; }
int trap_available(void) { return (int)s_trap_avail; }
const struct z72_feature_setup trap_menu = {0};
const struct extension_settings_profile trap_settings_profiles[1] = {{0}};
static const unsigned char status_trap[4] = {0};
static int svc_auto_armed(void) { return (int)s_trap_auto_armed; }
static struct z72_services s_svc = { .auto_armed = svc_auto_armed };
const struct z72_services *const z72_services = &s_svc;
#include "real_trap_capture.c"

/* Helper to set clean Photo LCD live view state in vmem */
static void setup_photo_lv(void)
{
    VMEM_WORD(0xb25519b8u) = 0u; /* photo */
    VMEM_BYTE(0xb1821b18u) = 0u; /* live app */
    VMEM_WORD(0xb202f728u) = 0xb1821b1cu;
    VMEM_BYTE(0xb202be70u) = 0u; /* op=0 */
    VMEM_BYTE(0xb202c016u) = 0u;
    VMEM_BYTE(0xb202c017u) = 0u;
    VMEM_WORD(0xb181dabcu) = 0u; /* not review */
    VMEM_BYTE(0xb1824f0cu) = 0u; /* no menu */
    VMEM_BYTE(0xb1828174u) = 0u; /* no playback */
    VMEM_WORD(Z72_ACTIVE_OUTPUT_BITS) = Z72_LCD_OUTPUT;
    VMEM_WORD(0xb181d3a4u) = Z72_LCD_OUTPUT;
    VMEM_WORD(0xb181b484u) = Z72_LCD_OUTPUT;
    VMEM_BYTE(0xb180854cu) = 0u;
    VMEM_BYTE(0xb181da91u) = 0u; /* LCD scene */
    g_page_prop_current = 0x3b15u;
    VMEM_BYTE(0xb2098509u) = 0u;
    VMEM_BYTE(0xb2098521u) = 0u;
    VMEM_BYTE(0xb20984e8u) = 0u;
}

static void reset_input_section(void)
{
    reset_common();
    memset(s_f2_fn_target, 0, sizeof(s_f2_fn_target));
    memset(s_f2_af_target, 0, sizeof(s_f2_af_target));
    memset(s_f2_af_cycle, 0, sizeof(s_f2_af_cycle));
    memset(s_f2_tele_target, 0, sizeof(s_f2_tele_target));
    memset(s_f2_tele_role_buttons, 0, sizeof(s_f2_tele_role_buttons));
    memset(s_f2_native_assign, 0, sizeof(s_f2_native_assign));
    memset(s_has_other_assign, 0, sizeof(s_has_other_assign));
    memset(s_disp_cfg, 0, sizeof(s_disp_cfg));
    memset(s_disp_comps, 0, sizeof(s_disp_comps));
    s_tele_applied_area = 0;
    s_tele_last_pressed = 0;
    s_nlog_enabled = 1;
    s_nlog_session = 0;
    s_nlog_stage = 1; /* WARM */
    s_nlog_range_active = 1;
    s_nlog_bound = 1;
    s_nlog_encoder_pending = 0;
    s_nlog_stop_reason = 0;
    s_trap_auto_armed = 0;
    s_trap_opts = 0;
    s_trap_avail = 1;
    s_hook_install_calls = 0;
    memset(s_raw_input_pkt, 0, sizeof(s_raw_input_pkt));
    vmem_map_region(0xb1f7a5acu, sizeof(s_raw_input_pkt), s_raw_input_pkt);
    /* Reset f2_controls native_input static state */
    installed = 0; install_failed = 0; property_installed = 0; dial_installed = 0;
    my_menu_installed = 1; my_menu_failed = 0;
    claimed = 0; cancelled = 0; borrowed = 0; dial_slots = 0;
    source_keys[0] = source_keys[1] = 0;
    projections[0] = projections[1] = 0;
    dial_bindings[0] = dial_bindings[1] = 0;
    dial_refresh = 0;
    menu_button = 0; menu_action = 0; menu_switches = 0; menu_pending = 0;
    /* Reset teleconverter / af / iso / nlog statics */
    pending = 0; choice = 0;
    buttons[0] = buttons[1] = buttons[2] = 0;
    memset(af_pending_arr, 0, sizeof(af_pending_arr));
    iso_phase = 0; iso_request = 0; iso_shortcut_enabled = 1;
    nlog_claimed_key = 0;
    s_movie_nlog_rec_calls = 0;
    setup_photo_lv();
}

static void test_f2_projection_stale_on_release_and_menu(void)
{
    reset_input_section();
    /* Bind extra button DELETE (7) to Fn role 0x05 (non-dial, non-image) */
    s_f2_fn_target[Z72_F2_DELETE_BUTTON] = 0x05u + 1u;

    /* 1. Press DELETE in photo LV -> borrows slot 0 (Fn1) */
    set_pkt_btn(s_raw_input_pkt, Z72_F2_DELETE_BUTTON, 1, 0);
    map_packet(0xb1f7a5acu);
    Z72_ASSERT_EQ(z72_fn_borrowed(), 1u);
    Z72_ASSERT_EQ(z72_f2_held(0xb1f7a5acu, Z72_F2_DELETE_BUTTON), 0);
    Z72_ASSERT_EQ(z72_f2_held(0xb1f7a5acu, 0), 1);
    uint32_t val = 0;
    Z72_ASSERT_EQ(read_property(FN1_PROPERTY, &val, 0x1029ed00u), 1);
    Z72_ASSERT_EQ(val, 0x05u);

    /* 2. Open Menu while DELETE is still held -> cancels projection, clears source_keys[0],
     *    emits release edge on Fn1, keeps DELETE cleared through release. */
    VMEM_BYTE(0xb1824f0cu) = 1u; /* Menu active */
    set_pkt_btn(s_raw_input_pkt, Z72_F2_DELETE_BUTTON, 1, 1);
    map_packet(0xb1f7a5acu);
    Z72_ASSERT_EQ(source_keys[0], 0u);
    Z72_ASSERT_EQ(z72_f2_held(0xb1f7a5acu, 0), 0);
    Z72_ASSERT_EQ(z72_f2_was_held(0xb1f7a5acu, 0), 1);
    Z72_ASSERT_EQ(z72_f2_held(0xb1f7a5acu, Z72_F2_DELETE_BUTTON), 0);

    /* 3. Exit Menu before the next input packet arrives: projections[0] is
     *    cleared immediately on release/cancel so read_property falls back. */
    VMEM_BYTE(0xb1824f0cu) = 0u; /* Back to Photo LV */
    Z72_ASSERT_EQ(projections[0], 0u);
    val = 0x77u;
    int served = read_property(FN1_PROPERTY, &val, 0x1029ed00u);
    Z72_ASSERT_EQ(served, 1);
    Z72_ASSERT_EQ(val, 0x99u);

    /* 4. Next input packet clears borrowed state cleanly. */
    set_pkt_btn(s_raw_input_pkt, Z72_F2_DELETE_BUTTON, 0, 1);
    map_packet(0xb1f7a5acu);
    Z72_ASSERT_EQ(z72_fn_borrowed(), 0u);
    Z72_ASSERT_EQ(projections[0], 0u);
    val = 0x77u;
    read_property(FN1_PROPERTY, &val, 0x1029ed00u);
    Z72_ASSERT_EQ(val, 0x99u);

    /* 5. Dial role release clears projections[0] immediately while preserving
     *    z72_fn_dial_borrowed() for the release-edge packet only. */
    s_f2_fn_target[Z72_F2_DELETE_BUTTON] = 0x1au + 1u; /* dial role */
    set_pkt_btn(s_raw_input_pkt, Z72_F2_DELETE_BUTTON, 1, 0);
    map_packet(0xb1f7a5acu);
    Z72_ASSERT_EQ(z72_fn_dial_borrowed(z72_fn_borrowed()), 1u);
    set_pkt_btn(s_raw_input_pkt, Z72_F2_DELETE_BUTTON, 0, 1);
    map_packet(0xb1f7a5acu);
    Z72_ASSERT_EQ(projections[0], 0u);
    Z72_ASSERT_EQ(z72_fn_dial_borrowed(z72_fn_borrowed()), 1u);
    set_pkt_btn(s_raw_input_pkt, Z72_F2_DELETE_BUTTON, 0, 0);
    map_packet(0xb1f7a5acu);
    Z72_ASSERT_EQ(z72_fn_borrowed(), 0u);
    Z72_ASSERT_EQ(z72_fn_dial_borrowed(1u), 0u);
    printf("PASS test_f2_projection_stale_on_release_and_menu\n");
}

static void test_f2_my_menu_across_menu_transition(void)
{
    reset_input_section();
    /* Bind DELETE (7) to Z72_FN_MY_MENU */
    s_f2_fn_target[Z72_F2_DELETE_BUTTON] = Z72_FN_MY_MENU + 1u;

    /* Press in photo LV -> captured by capture_menu_button, pending=1, source cleared */
    set_pkt_btn(s_raw_input_pkt, Z72_F2_DELETE_BUTTON, 1, 0);
    map_packet(0xb1f7a5acu);
    Z72_ASSERT_EQ(z72_fn_menu_switches(0xb1f7a5acu), 1u);
    Z72_ASSERT_EQ(menu_pending, 1u);
    Z72_ASSERT_EQ(z72_f2_held(0xb1f7a5acu, Z72_F2_DELETE_BUTTON), 0);

    /* Transition into Menu while held -> clears menu_pending, keeps source key cleared */
    VMEM_BYTE(0xb1824f0cu) = 1u;
    set_pkt_btn(s_raw_input_pkt, Z72_F2_DELETE_BUTTON, 1, 1);
    map_packet(0xb1f7a5acu);
    Z72_ASSERT_EQ(menu_pending, 0u);
    Z72_ASSERT_EQ(z72_f2_held(0xb1f7a5acu, Z72_F2_DELETE_BUTTON), 0);
    Z72_ASSERT_EQ(menu_button, Z72_F2_DELETE_BUTTON);

    /* Release -> clears menu_button cleanly */
    set_pkt_btn(s_raw_input_pkt, Z72_F2_DELETE_BUTTON, 0, 1);
    map_packet(0xb1f7a5acu);
    Z72_ASSERT_EQ(menu_button, 0u);
    printf("PASS test_f2_my_menu_across_menu_transition\n");
}

static void test_nlog_rec_key_claims_and_swallows(void)
{
    reset_input_section();
    /* Movie LV, armed and warm -> REC press starts N-Log and clears REC key */
    VMEM_WORD(0xb25519b8u) = 1u; /* Movie */
    s_nlog_enabled = 1u;
    s_nlog_session = 0u; /* OFF */
    s_nlog_stage = 1u;   /* WARM */
    s_nlog_range_active = 1u;
    s_nlog_bound = 1u;
    VMEM_WORD(0xb26b38c8u) = 0u;

    set_pkt_btn(s_raw_input_pkt, 4u, 1, 0);
    nlog_input(0xb1f7a5acu);
    Z72_ASSERT_EQ(s_nlog_session, 1u); /* OPENING */
    Z72_ASSERT_EQ(nlog_claimed_key, 1u);
    Z72_ASSERT_EQ(z72_f2_held(0xb1f7a5acu, 4u), 0);
    Z72_ASSERT_EQ(z72_f2_pressed(0xb1f7a5acu, 4u), 0);

    /* Release REC */
    set_pkt_btn(s_raw_input_pkt, 4u, 0, 1);
    nlog_input(0xb1f7a5acu);
    Z72_ASSERT_EQ(nlog_claimed_key, 0u);
    Z72_ASSERT_EQ(z72_f2_was_held(0xb1f7a5acu, 4u), 0);

    /* While RUNNING, enter Menu and press REC -> stops stream AND swallows REC */
    s_nlog_session = 2u; /* RUNNING */
    s_nlog_stop_reason = 0u;
    VMEM_BYTE(0xb1824f0cu) = 1u; /* Menu */
    set_pkt_btn(s_raw_input_pkt, 4u, 1, 0);
    nlog_input(0xb1f7a5acu);
    Z72_ASSERT_EQ(s_nlog_stop_reason, 1u); /* USER */
    Z72_ASSERT_EQ(z72_f2_held(0xb1f7a5acu, 4u), 0);
    set_pkt_btn(s_raw_input_pkt, 4u, 0, 1);
    nlog_input(0xb1f7a5acu);
    Z72_ASSERT_EQ(nlog_claimed_key, 0u);

    /* Unready swallow: Movie LV, enabled, session=OFF, stage!=WARM -> silently swallows REC */
    VMEM_BYTE(0xb1824f0cu) = 0u;
    s_nlog_session = 0u;
    s_nlog_stage = 0u; /* IDLE */
    set_pkt_btn(s_raw_input_pkt, 4u, 1, 0);
    nlog_input(0xb1f7a5acu);
    Z72_ASSERT_EQ(s_nlog_session, 0u); /* did not start */
    Z72_ASSERT_EQ(nlog_claimed_key, 1u); /* claimed & swallowed! */
    Z72_ASSERT_EQ(z72_f2_held(0xb1f7a5acu, 4u), 0);

    /* Release across Photo mode switch: clears claimed_key, swallows release edge */
    VMEM_WORD(0xb25519b8u) = 0u; /* Photo */
    set_pkt_btn(s_raw_input_pkt, 4u, 0, 1);
    nlog_input(0xb1f7a5acu);
    Z72_ASSERT_EQ(nlog_claimed_key, 0u);
    Z72_ASSERT_EQ(z72_f2_was_held(0xb1f7a5acu, 4u), 0);

    /* Fresh press in Photo mode: NOT claimed, leaks through to native */
    set_pkt_btn(s_raw_input_pkt, 4u, 1, 0);
    nlog_input(0xb1f7a5acu);
    Z72_ASSERT_EQ(nlog_claimed_key, 0u);
    Z72_ASSERT_EQ(z72_f2_held(0xb1f7a5acu, 4u), 1);
    printf("PASS test_nlog_rec_key_claims_and_swallows\n");
}

static void test_iso_double_click_drops_tele_and_af_queues(void)
{
    reset_input_section();
    /* Bind Fn1 (0) to teleconverter toggle 1.4x and Fn2 (1) to AF-area shortcut */
    buttons[TELE_TOGGLE_1_4] = 1u << 0;
    s_f2_tele_target[0] = 1u;
    s_f2_af_target[1] = 2u;

    /* Press Fn1 (tele) and Fn2 (af) in clean Photo LV */
    set_pkt_btn(s_raw_input_pkt, 0u, 1, 0);
    set_pkt_btn(s_raw_input_pkt, 1u, 1, 0);
    tele_input(0xb1f7a5acu);
    af_shortcut_input(0xb1f7a5acu);
    Z72_ASSERT_NE(pending, 0u);
    Z72_ASSERT_EQ(af_pending_arr[1], 1u);

    /* Now ISO double-click opens stock ISO overlay (0xb202be70 == 5): queued
     * tele/AF presses are preserved and deferred rather than dropped. */
    VMEM_BYTE(0xb202be70u) = 5u;
    memset(s_raw_input_pkt, 0, sizeof(s_raw_input_pkt));
    tele_input(0xb1f7a5acu);
    af_shortcut_input(0xb1f7a5acu);
    Z72_ASSERT_NE(pending, 0u);
    Z72_ASSERT_EQ(af_pending_arr[1], 1u);
    tele_update();
    af_shortcut_update();
    Z72_ASSERT_NE(pending, 0u);
    Z72_ASSERT_EQ(af_pending_arr[1], 1u);
    Z72_ASSERT_EQ(s_tele_applied_area, 0u);
    Z72_ASSERT_EQ(g_native_af_select_calls, 0u);

    /* Leaving photo LV (Menu open) still drops queued presses even with 0xb202be70 == 5. */
    VMEM_BYTE(0xb1824f0cu) = 1u;
    tele_input(0xb1f7a5acu);
    af_shortcut_input(0xb1f7a5acu);
    Z72_ASSERT_EQ(pending, 0u);
    Z72_ASSERT_EQ(af_pending_arr[1], 0u);
    VMEM_BYTE(0xb1824f0cu) = 0u;

    /* Meanwhile iso_double_click explicitly accepts adjustment == 5 */
    g_prop_values[0x508u] = 0u; /* Auto ISO OFF */
    g_now_ms = 2000u;
    VMEM_WORD(0xb1f7a5acu + 0x24u) = 0x20000000u;
    iso_double_click_input(0xb1f7a5acu);
    g_now_ms = 2050u;
    VMEM_WORD(0xb1f7a5acu + 0x24u) = 0u;
    VMEM_WORD(0xb1f7a5acu + 0x28u) = 0x20000000u;
    iso_double_click_input(0xb1f7a5acu);
    g_now_ms = 2120u;
    VMEM_WORD(0xb1f7a5acu + 0x24u) = 0x20000000u;
    VMEM_WORD(0xb1f7a5acu + 0x28u) = 0u;
    iso_double_click_input(0xb1f7a5acu);
    g_now_ms = 2180u;
    VMEM_WORD(0xb1f7a5acu + 0x24u) = 0u;
    VMEM_WORD(0xb1f7a5acu + 0x28u) = 0x20000000u;
    iso_double_click_input(0xb1f7a5acu);
    iso_double_click_update();
    Z72_ASSERT_EQ(g_prop_values[0x508u], 1u); /* Auto ISO toggled ON */

    /* Stale ISO request dropped if Info screen (0xb1821b18 == 15) opens */
    g_now_ms = 3000u;
    VMEM_WORD(0xb1f7a5acu + 0x24u) = 0x20000000u;
    VMEM_WORD(0xb1f7a5acu + 0x28u) = 0u;
    iso_double_click_input(0xb1f7a5acu);
    g_now_ms = 3040u;
    VMEM_WORD(0xb1f7a5acu + 0x24u) = 0u;
    VMEM_WORD(0xb1f7a5acu + 0x28u) = 0x20000000u;
    iso_double_click_input(0xb1f7a5acu);
    g_now_ms = 3080u;
    VMEM_WORD(0xb1f7a5acu + 0x24u) = 0x20000000u;
    VMEM_WORD(0xb1f7a5acu + 0x28u) = 0u;
    iso_double_click_input(0xb1f7a5acu);
    g_now_ms = 3120u;
    VMEM_WORD(0xb1f7a5acu + 0x24u) = 0u;
    VMEM_WORD(0xb1f7a5acu + 0x28u) = 0x20000000u;
    iso_double_click_input(0xb1f7a5acu);
    VMEM_BYTE(0xb1821b18u) = 15u; /* Info page */
    iso_double_click_update();
    Z72_ASSERT_EQ(g_prop_values[0x508u], 1u); /* unchanged */
    printf("PASS test_iso_double_click_drops_tele_and_af_queues\n");
}

static void test_teleconverter_shadowed_button_fills_queue(void)
{
    reset_input_section();
    /* Button 0 has saved tele binding AND a native assignment (shadowed).
     * Button 1 has saved tele binding and is active. */
    buttons[TELE_TOGGLE_1_4] = (1u << 0) | (1u << 1);
    s_f2_native_assign[0] = 5u; /* native overrides button 0 */
    s_f2_tele_target[0] = 1u;
    s_f2_tele_target[1] = 1u;
    g_work_pending = 1u; /* screen busy so queue fills */

    for (int i = 0; i < 8; ++i) {
        memset(s_raw_input_pkt, 0, sizeof(s_raw_input_pkt));
        set_pkt_btn(s_raw_input_pkt, 0u, 1, 0);
        tele_input(0xb1f7a5acu);
    }
    /* Now press the valid active button 1 -> queue holds only button 1 (2u). */
    memset(s_raw_input_pkt, 0, sizeof(s_raw_input_pkt));
    set_pkt_btn(s_raw_input_pkt, 1u, 1, 0);
    tele_input(0xb1f7a5acu);
    Z72_ASSERT_EQ(pending, 2u);

    g_work_pending = 0u;
    tele_update();
    Z72_ASSERT_EQ(tele_choice(), TELE_1_4);
    Z72_ASSERT_EQ(s_tele_applied_area, Z72_VIEW_TELE_1_4);
    printf("PASS test_teleconverter_shadowed_button_fills_queue\n");
}

static void test_custom_disp_and_trap_focus_transitions(void)
{
    reset_input_section();
    /* Enable custom_disp on LCD with pages 0 and 1 */
    s_disp_cfg[DISP_LCD] = DISP_MASTER | 3u;
    s_disp_comps[DISP_LCD][0] = DISP_SHUTTER | DISP_APERTURE;
    s_disp_comps[DISP_LCD][1] = DISP_SHUTTER | DISP_FOCAL | DISP_HORIZON;
    for (uint32_t w = 0; w < 64u; ++w) {
        uint32_t desc = 0xb1820000u + w * 0x10u;
        VMEM_WORD(0x1094aa24u + 4u * w) = desc;
        VMEM_WORD(desc + 4u) = 0x01u;
        VMEM_WORD(desc + 16u) = 0x01u;
    }
    selections[DISP_LCD].preset = 0u;
    selections[DISP_LCD].stored = 0;

    uint32_t key_res = 0;
    Z72_ASSERT_EQ(disp_key(0x28u, &key_res), 1);
    Z72_ASSERT_EQ(key_res, 0x101u);
    Z72_ASSERT_EQ(selections[DISP_LCD].preset, 1u);

    /* i-menu transition (app 3): custom_disp, tele, af_area, iso all step aside */
    VMEM_BYTE(0xb1821b18u) = 3u;
    key_res = 0;
    Z72_ASSERT_EQ(disp_key(0x28u, &key_res), 0);
    buttons[TELE_TOGGLE_1_4] = 1u << 0;
    s_f2_tele_target[0] = 1u;
    set_pkt_btn(s_raw_input_pkt, 0u, 1, 0);
    tele_input(0xb1f7a5acu);
    af_shortcut_input(0xb1f7a5acu);
    Z72_ASSERT_EQ(pending, 0u);
    Z72_ASSERT_EQ(af_pending_arr[0], 0u);
    Z72_ASSERT_EQ(iso_context(), 0u);
    VMEM_BYTE(0xb1821b18u) = 0u;

    /* Switching LCD -> EVF within 400ms must defer card save */
    g_now_ms += 500u;
    VMEM_WORD(Z72_ACTIVE_OUTPUT_BITS) = Z72_EVF_OUTPUT;
    VMEM_WORD(0xb181b484u) = Z72_EVF_OUTPUT;
    VMEM_BYTE(0xb181da91u) = 2u;
    g_page_prop_current = 0x3b16u;
    disp_after_refresh();
    Z72_ASSERT_EQ(g_save_page_calls, 0u);

    /* Power-off restores native LCD layout and frees state */
    VMEM_BYTE(0xb2098509u) = 1u;
    disp_update();
    Z72_ASSERT_EQ(layouts[DISP_LCD].state, LAYOUT_FREE);

    /* trap_focus status_icon hidden while auto_capture is armed */
    s_trap_opts = TRAP_ENABLED;
    status_icon_id = 42u;
    s_trap_auto_armed = 0u;
    Z72_ASSERT_EQ(status_icon(), 42u);
    s_trap_auto_armed = 1u;
    Z72_ASSERT_EQ(status_icon(), 0u);
    printf("PASS test_custom_disp_and_trap_focus_transitions\n");
}

static void test_f2_image_role_survives_playback_vs_non_image(void)
{
    reset_input_section();
    /* Bind DELETE (7) to Z72_FN_PROTECT (image role): usable in Playback */
    s_f2_fn_target[Z72_F2_DELETE_BUTTON] = Z72_FN_PROTECT + 1u;
    VMEM_BYTE(0xb1828174u) = 1u; /* Playback active */
    set_pkt_btn(s_raw_input_pkt, Z72_F2_DELETE_BUTTON, 1, 0);
    map_packet(0xb1f7a5acu);
    Z72_ASSERT_EQ(z72_fn_borrowed(), 1u);
    uint32_t val = 0;
    Z72_ASSERT_EQ(read_property(FN1_PROPERTY, &val, 0x1029ed00u), 1);
    Z72_ASSERT_EQ(val, Z72_FN_PROTECT);

    /* Release clears claimed/source_keys cleanly */
    set_pkt_btn(s_raw_input_pkt, Z72_F2_DELETE_BUTTON, 0, 1);
    map_packet(0xb1f7a5acu);
    Z72_ASSERT_EQ(source_keys[0], 0u);
    Z72_ASSERT_EQ(claimed, 0u);

    /* Non-image role (0x05) is NOT eligible for fresh press in Playback */
    s_f2_fn_target[Z72_F2_DELETE_BUTTON] = 0x05u + 1u;
    set_pkt_btn(s_raw_input_pkt, Z72_F2_DELETE_BUTTON, 1, 0);
    map_packet(0xb1f7a5acu);
    Z72_ASSERT_EQ(z72_fn_borrowed(), 0u);
    printf("PASS test_f2_image_role_survives_playback_vs_non_image\n");
}

int main(void)
{
    test_f2_projection_stale_on_release_and_menu();
    test_f2_my_menu_across_menu_transition();
    test_f2_image_role_survives_playback_vs_non_image();
    test_nlog_rec_key_claims_and_swallows();
    test_iso_double_click_drops_tele_and_af_queues();
    test_teleconverter_shadowed_button_fills_queue();
    test_custom_disp_and_trap_focus_transitions();
    printf("ALL SECTION 1 TESTS PASSED\n");
    return z72_test_state_.current_failed != 0;
}

/* ========================================================================= */
/* SECTION 2: Display/OSD Stacking Combinations                              */
/* ========================================================================= */
#elif COMBO_SECTION == 2

#include "features.h"
#include "graphics.h"
#include "lcd_orientation.h"
#include "lcd_presets.h"
#include "display_state.h"
#include "photo_status.h"
#include "live_draw.h"
#include "inline_call.h"

/* Stubs for real SDK display sources */
static const struct z72_feature *s_reg_storage[1];
const struct z72_feature *z72_feature_registry[1] = {0};
static int s_live_draw_ran;
int z72_live_draw_ran(void) { return s_live_draw_ran; }
int z72_live_defer_lcd_paint(void (*cb)(void)) { (void)cb; return 0; }
void z72_overlay_present(void) { ++g_native_presents; }
int z72_live_photo_ready(void) { return !VMEM_WORD(0xb25519b8u); }
int z72_lcd_first_frame_pending(void) { return 0; }
enum z72_inline_result z72_inline_call_install(const struct z72_inline_site *s, uint32_t t) { (void)s; (void)t; return Z72_INLINE_READY; }
enum z72_inline_result z72_inline_entry_install(const struct z72_inline_site *s, uint32_t t) { (void)s; (void)t; return Z72_INLINE_READY; }
int z72_photo_powering_off(void) { return VMEM_BYTE(0xb2098509u) != 0; }

#include "real_graphics.c"
#include "real_lcd_orientation.c"
#include "real_lcd_presets.c"

/* Real histogram_horizon/histogram.c + rotation.c */
#include "histogram.h"
static uint32_t s_hist_mode = 0; /* 0=histogram, 1=waveform */
uint32_t histogram_mode(void) { return s_hist_mode; }
int waveform_install(void) { return 1; }
void waveform_observe_frame(uint32_t a, uint32_t b) { (void)a; (void)b; }
int waveform_copy(waveform_plot plot, uint32_t out, uint32_t ori, enum waveform_view view)
{ (void)plot; (void)out; (void)ori; (void)view; return 0; }
#include "real_hist_rotation.c"
#include "real_hist_histogram.c"

/* Real battery_percent/display.c */
#include "battery.h"
static uint32_t s_battery_enabled = 1;
int battery_enabled(void) { return (int)s_battery_enabled; }
#include "real_battery_display.c"

/* Real focal_length/display.c */
#include "focal.h"
static uint32_t s_focal_enabled = 1;
int focal_enabled(void) { return (int)s_focal_enabled; }
#include "real_focal_display.c"

/* Real focus_distance/display.c */
#include "real_focus_distance.c"

/* Real lcd_hold/lcd_hold.h + extracted real gui_eye_sample */
#include "real_lcd_hold.h"
static uint32_t s_lcd_hold_flags;
unsigned lcd_hold_settings(void) { return s_lcd_hold_flags; }
#include "real_lcd_hold_eye.h"

/* Stub live_draw_ran/overlay/etc. helper to set Photo/Movie LCD/EVF */
static void setup_live_display(uint32_t movie, uint32_t output, uint32_t page, uint32_t ori)
{
    VMEM_WORD(0xb25519b8u) = movie;
    VMEM_BYTE(0xb202be70u + 0x40u) = (uint8_t)movie;
    VMEM_BYTE(0xb202be70u + 0x19eu) = (uint8_t)page;
    VMEM_BYTE(0xb202c1f4u + 0x19eu) = (uint8_t)page;
    VMEM_BYTE(0xb202be70u) = 0u;
    VMEM_BYTE(0xb202be70u + 0x1a6u) = 0u;
    VMEM_BYTE(0xb202be70u + 0x1a7u) = 0u;
    VMEM_WORD(0xb181dabcu) = 0u;
    VMEM_BYTE(0xb1821b18u) = 0u;
    VMEM_WORD(0xb202f728u) = 0xb1821b1cu;
    VMEM_BYTE(0xb1824f0cu) = 0u;
    VMEM_BYTE(0xb1828174u) = 0u;
    VMEM_WORD(Z72_ACTIVE_OUTPUT_BITS) = output;
    VMEM_WORD(0xb181d3a4u) = output;
    VMEM_WORD(0xb181b484u) = output;
    VMEM_BYTE(0xb180854cu) = 0u;
    VMEM_BYTE(0xb181da91u) = output == Z72_EVF_OUTPUT ? 2u : 0u;
    VMEM_WORD(0xb181d384u) = 0xb2000000u; /* LCD surface valid */
    VMEM_BYTE(Z72_GRAPHICS_TARGET) = 2u;
    z72_lcd_publish_orientation(ori);
}

static int s_custom_overlays_val = Z72_LCD_NATIVE;
static int mock_overlays(void) { return s_custom_overlays_val; }
static unsigned mock_options(void) { return 0; }

static void reset_display_section(void)
{
    reset_common();
    s_live_draw_ran = 0;
    s_hist_mode = 0;
    s_battery_enabled = 1;
    s_focal_enabled = 1;
    s_custom_overlays_val = Z72_LCD_NATIVE;
    z72_lcd_presets_bind(mock_overlays, mock_options);
    (void)s_reg_storage;
    /* Reset histogram statics */
    hist_gui_depth = 0;
    hist_stock_lcd_hidden = 0;
    hist_last_plot_orientation = 0;
    hist_paint_object = 0;
    hist_paint_orientation = 0;
    hist_last_extra_update_end = 0;
    memset(&hist_sample, 0, sizeof(hist_sample));
    VMEM_WORD(0x1094aaa4u) = 0xb181f8acu;
    VMEM_WORD(0xb181f8acu + 0x2cu) = HISTOGRAM_CONTROL;
    for (uint32_t i = 0; i < 9u; ++i) VMEM_WORD(HISTOGRAM_MASKS + 4u * i) = 0x444u;
    VMEM_WORD(HISTOGRAM_CONTROL + 0x24u) = 0xb2100000u;
    VMEM_WORD(0xb2100000u + 0x4cu) = DEFAULT_DRAW;
    /* Reset battery statics */
    batt_gui_depth = 0;
    battery_painting = 0;
    battery_sampled = 0;
    battery_text_object = 0;
    battery_text_orientation = 0;
    batt_native_bound = 0;
    /* Reset focal statics */
    focal_gui_depth = 0;
    focal_value = 0;
    focal_object = 0;
    focal_output = 0;
    focal_layout = 0;
    sampled_type = 0;
    sampled_focal = 0;
    focal_submit_hook = Z72_INLINE_BUSY;
    focal_visibility_hook = Z72_INLINE_BUSY;
    VMEM_WORD(0x1094aa24u + 4u * 60u) = FOCAL_DESCRIPTOR;
    VMEM_WORD(FOCAL_DESCRIPTOR + 0x2cu) = FOCAL_CONTROL;
    VMEM_BYTE(FOCAL_DESCRIPTOR + 0x28u) = 1u;
    VMEM_WORD(FOCAL_CONTROL + 0x24u) = 0xb2101000u;
    VMEM_BYTE(FOCAL_CONTROL + 0x2cu) = 5u;
    VMEM_WORD(0xb20287b4u + 5u * 12u + 4u) = 0xb2101800u;
    VMEM_WORD(0xb20287b4u + 5u * 12u + 8u) = 3u;
    VMEM_BYTE(0xb181dc1cu + 19u * 2u) = 3u;
    VMEM_WORD(0xb2101000u + 8u) = 5u;
    VMEM_WORD(0xb2101000u + 0xcu) = 2u;
    /* Reset overlay swap state */
    overlay_active = 0;
    overlay_seq = 0;
    /* Reset focus_distance statics */
    fd_gui_depth = 0;
    fd_last_output = 0;
    fd_lcd_orientation = 0;
    fd_lcd_scale_visible = 0;
    memset(fd_hud, 0, sizeof(fd_hud));
    setup_live_display(0u, Z72_LCD_OUTPUT, 3u, Z72_LCD_LEFT);
}

static void test_histogram_portrait_photo_to_movie_stale_clear(void)
{
    reset_display_section();
    /* 1. Photo portrait LCD page 3 with custom_disp Horizon + Histogram */
    s_custom_overlays_val = Z72_LCD_HISTOGRAM;
    VMEM_WORD(HISTOGRAM_STATE + 0x34u) = 100u;
    VMEM_BYTE(HISTOGRAM_STATE + 0x10u) = 1u;
    Z72_ASSERT_EQ(histogram_draw_rotated(Z72_LCD_LEFT), 1u);
    Z72_ASSERT_EQ(hist_last_plot_orientation, Z72_LCD_LEFT);
    uint32_t rects_after_photo = g_native_hist_rect_calls;
    Z72_ASSERT_NE(rects_after_photo, 0u);

    /* 2. Switch to Movie portrait LCD page 3 (portrait_display keeps orientation=LEFT).
     *    histogram_clear_rotated erases the stale rotated plot and clears
     *    hist_last_plot_orientation even though Photo live output is inactive. */
    setup_live_display(1u, Z72_LCD_OUTPUT, 3u, Z72_LCD_LEFT);
    hist_before_live();
    Z72_ASSERT_EQ(hist_last_plot_orientation, 0u);
    Z72_ASSERT_EQ(g_native_hist_rect_calls - rects_after_photo, 1u);

    /* 3. histogram_lcd_orientation() returns 0 in Movie mode (no rotated draw in Movie),
     *    while histogram_waveform_view() still returns WAVEFORM_MOVIE on page 3! */
    s_hist_mode = 1u; /* Waveform */
    Z72_ASSERT_EQ(histogram_waveform_view(), WAVEFORM_MOVIE);
    Z72_ASSERT_EQ(histogram_lcd_orientation(), 0u);
    hist_after_live();
    printf("PASS test_histogram_portrait_photo_to_movie_stale_clear\n");
}

static void test_overlay_swap_nesting_and_battery_evf_handoff(void)
{
    reset_display_section();
    /* Nested z72_graphics_overlay_swap (focus_distance inside histogram passthrough) */
    struct z72_lcd_overlay_layout outer = { 0u, 0, 0, 212, 100, 200, 100 };
    struct z72_lcd_overlay_layout inner = { Z72_LCD_LEFT, -120, 40, 231, 366, 259, 71 };
    struct z72_lcd_overlay_layout prev_outer = {0}, prev_inner = {0}, snap = {0};

    Z72_ASSERT_EQ(z72_graphics_overlay_swap(&outer, &prev_outer), 0);
    Z72_ASSERT_EQ(z72_graphics_overlay_snapshot(&snap), 1);
    Z72_ASSERT_EQ(snap.orientation, 0u);
    Z72_ASSERT_EQ(snap.x, 212);

    Z72_ASSERT_EQ(z72_graphics_overlay_swap(&inner, &prev_inner), 1);
    Z72_ASSERT_EQ(prev_inner.x, 212);
    Z72_ASSERT_EQ(z72_graphics_overlay_snapshot(&snap), 1);
    Z72_ASSERT_EQ(snap.orientation, Z72_LCD_LEFT);
    Z72_ASSERT_EQ(snap.dx, -120);

    z72_graphics_overlay_swap(&prev_inner, 0);
    Z72_ASSERT_EQ(z72_graphics_overlay_snapshot(&snap), 1);
    Z72_ASSERT_EQ(snap.orientation, 0u);
    Z72_ASSERT_EQ(snap.x, 212);

    z72_graphics_overlay_swap(0, 0);
    Z72_ASSERT_EQ(z72_graphics_overlay_snapshot(&snap), 0);

    /* battery_prepare keeps LCD object alive during EVF handoff */
    batt_native_bound = 1u;
    batt_previous_output = Z72_EVF_OUTPUT;
    battery_text_object = 0xb2102000u;
    VMEM_WORD(0xb2102000u + 0x28u) = 1u;
    s_battery_enabled = 0u;
    battery_prepare();
    Z72_ASSERT_EQ(batt_native_bound, 1u); /* Retained across EVF visit! */
    printf("PASS test_overlay_swap_nesting_and_battery_evf_handoff\n");
}

static void test_focal_length_and_custom_disp_mask_interaction(void)
{
    reset_display_section();
    setup_live_display(0u, Z72_LCD_OUTPUT, 0u, 0u);
    g_lens_props[0x2014u] = 1u; /* Z electronic lens */
    g_lens_props[0x2001u] = 245u; /* 24.5mm */

    /* When custom_disp excludes widget 60, focal_length suppresses submission */
    g_widget_excluded[60] = 1u;
    VMEM_WORD(0xb2101000u + 0x28u) = 1u;
    VMEM_BYTE(FOCAL_CONTROL + 1u) = 0u;
    focal_before_live();
    focal_after_live();
    Z72_ASSERT_EQ(g_native_text_submits, 0u);
    Z72_ASSERT_EQ(focal_value, 0u);

    /* When visible and non-PZ, focal_visibility re-enables control+1 and submits 24.5mm */
    g_widget_excluded[60] = 0u;
    VMEM_BYTE(FOCAL_CONTROL) = 1u;
    VMEM_BYTE(FOCAL_CONTROL + 1u) = 0u;
    focal_visibility(60u);
    Z72_ASSERT_EQ(VMEM_BYTE(FOCAL_CONTROL + 1u), 1u);
    submit_native_focal(19u, 60u, 0u, "", 1u);
    Z72_ASSERT_EQ(g_native_text_submits, 1u);
    Z72_ASSERT_EQ(strcmp(g_last_submitted_text, "24.5mm"), 0);
    printf("PASS test_focal_length_and_custom_disp_mask_interaction\n");
}

static void test_lcd_hold_matrix_and_menu_playback_suppression(void)
{
    reset_display_section();
    /* Menu takes precedence over Playback */
    unsigned flags = (1u << LCD_MENUS);
    Z72_ASSERT_EQ(lcd_hold_mode(flags, LCD_AUTOMATIC, LCD_AUTOMATIC, Z72_LCD_OUTPUT, 1u, 1u, 0u), LCD_MONITOR_ONLY);
    /* Playback hold skips Image Review (source == 1) */
    flags = (1u << LCD_PLAYBACK);
    Z72_ASSERT_EQ(lcd_hold_mode(flags, LCD_AUTOMATIC, LCD_AUTOMATIC, Z72_LCD_OUTPUT, 0u, 1u, LCD_IMAGE_REVIEW), LCD_AUTOMATIC);
    Z72_ASSERT_EQ(lcd_hold_mode(flags, LCD_AUTOMATIC, LCD_AUTOMATIC, Z72_LCD_OUTPUT, 0u, 1u, 0u), LCD_MONITOR_ONLY);
    /* EVF output leaves mode Automatic */
    Z72_ASSERT_EQ(lcd_hold_mode(flags | (1u << LCD_MENUS), LCD_AUTOMATIC, LCD_AUTOMATIC, Z72_EVF_OUTPUT, 1u, 0u, 0u), LCD_AUTOMATIC);

    /* While lcd_hold keeps LCD lit in Menu, battery_percent / focal_length / focus_distance hide */
    VMEM_BYTE(0xb1824f0cu) = 1u;
    Z72_ASSERT_EQ(focal_live_context(0u, 0u), 0);
    Z72_ASSERT_EQ(fd_shooting_live(), 0);

    /* EVF_KEEP_ON forces near eye only when configured==VIEWFINDER_ONLY && mode==VIEWFINDER_ONLY */
    g_eye_sensor_raw = 0u;
    s_lcd_hold_flags = EVF_HOLD_MASK;
    g_monitor_cfg_native = LCD_VIEWFINDER_ONLY;
    g_monitor_mode_native = LCD_VIEWFINDER_ONLY;
    Z72_ASSERT_EQ(gui_eye_sample(), 1u);
    g_monitor_cfg_native = LCD_AUTOMATIC;
    Z72_ASSERT_EQ(gui_eye_sample(), 0u);
    s_lcd_hold_flags = 0u;
    g_monitor_cfg_native = LCD_VIEWFINDER_ONLY;
    Z72_ASSERT_EQ(gui_eye_sample(), 0u);

    /* battery_draw ignores packets when not painting and rejects non-battery bounds */
    battery_painting = 0u;
    uint32_t dummy_msg[7] = {0};
    Z72_ASSERT_EQ(battery_draw(dummy_msg), 0u);
    printf("PASS test_lcd_hold_matrix_and_menu_playback_suppression\n");
}

int main(void)
{
    test_histogram_portrait_photo_to_movie_stale_clear();
    test_overlay_swap_nesting_and_battery_evf_handoff();
    test_focal_length_and_custom_disp_mask_interaction();
    test_lcd_hold_matrix_and_menu_playback_suppression();
    printf("ALL SECTION 2 TESTS PASSED\n");
    return z72_test_state_.current_failed != 0;
}

/* ========================================================================= */
/* SECTION 3: Playback & Wireless Concurrency Combinations                   */
/* ========================================================================= */
#elif COMBO_SECTION == 3

#include "features.h"
#include "task_wake.h"
#include "wireless.h"
#include "services.h"
#include "playback_criteria.h"
#include "dcim_index.h"

/* Real wifi_idle.c + wireless wake registration */
static uint32_t s_wake_signals[8];
static struct z72_task_wake *s_wake_ptrs[8];
static uint32_t s_wake_count;
static void mock_wake_signal(struct z72_task_wake *w)
{
    for (uint32_t i = 0; i < s_wake_count; ++i)
        if (s_wake_ptrs[i] == w) { ++s_wake_signals[i]; return; }
    if (s_wake_count < 8u) { s_wake_ptrs[s_wake_count] = w; s_wake_signals[s_wake_count++] = 1u; }
}
static int s_ftp_holds, s_gallery_holds, s_mta_holds;
static int cb_ftp_holds(void) { return s_ftp_holds; }
static int cb_gallery_holds(void) { return s_gallery_holds; }
static int cb_mta_holds(void) { return s_mta_holds; }

static const struct z72_feature s_feat_ftp = { .holds_wifi = cb_ftp_holds };
static const struct z72_feature s_feat_gallery = { .holds_wifi = cb_gallery_holds };
static const struct z72_feature s_feat_mta = { .holds_wifi = cb_mta_holds };

const struct z72_feature *z72_feature_registry[3] = {
    &s_feat_ftp, &s_feat_gallery, &s_feat_mta
};

/* Stubs for wireless.c */
static uint32_t s_wake_slots_used;
static struct z72_task_wake *s_wireless_wakes[4];
static uint32_t s_net_hint, s_pc_init_hooked, s_wakeup_armed;
void z72_wireless_register_wake(struct z72_task_wake *wake)
{
    if (!wake) return;
    for (uint32_t i = 0; i < 4u; ++i) {
        if (s_wireless_wakes[i] == wake) return;
        if (!s_wireless_wakes[i]) { s_wireless_wakes[i] = wake; ++s_wake_slots_used; return; }
    }
}
void z72_wireless_notify_network(void)
{
    ++s_net_hint;
    for (uint32_t i = 0; i < 4u; ++i)
        if (s_wireless_wakes[i]) mock_wake_signal(s_wireless_wakes[i]);
}
void z72_wireless_mark_pc_init_hooked(void) { s_pc_init_hooked = 1u; }
int z72_wireless_pc_init_hooked(void) { return (int)s_pc_init_hooked; }
void z72_wireless_mark_wakeup_armed(void) { s_wakeup_armed = 1u; }
int z72_wireless_network_wakeup_armed(void) { return (int)s_wakeup_armed; }
uint32_t z72_wireless_network_hint(void) { return s_net_hint; }

#include "real_wifi_idle.c"

/* Catalog mutual-exclusion test (burst_playback <-> filtered_playback) */
static uint32_t s_filter_val;
static int s_burst_allow_seen = -1;
static int s_burst_snapshot_ret;
static uint32_t s_filter_cb(void) { return s_filter_val; }
static int s_burst_cb(int allow) { s_burst_allow_seen = allow; return s_burst_snapshot_ret; }
static int s_burst_browsing_cb(uint32_t m) { (void)m; return 1; }
static int s_burst_visible_cb(uint32_t id) { return (id & 32u) == 0u; }
static uint32_t s_burst_next_hidden_cb(uint32_t d, uint32_t *c) { (void)d; (void)c; return 0u; }
static struct z72_services s_cat_svc = {
    .filter_value = s_filter_cb,
    .burst_snapshot = s_burst_cb,
    .burst_browsing = s_burst_browsing_cb,
    .burst_visible = s_burst_visible_cb,
    .burst_next_hidden = s_burst_next_hidden_cb,
};
const struct z72_services *const z72_services = &s_cat_svc;

/* Real z72_catalog_snapshot extracted from extensions/sdk/playback/playback_catalog.c */
static uint32_t playback_settings;
static int grouping;
static uint32_t count_request_gen;
#include "real_catalog_snapshot.h"

static void reset_wireless_section(void)
{
    reset_common();
    memset(s_wake_signals, 0, sizeof(s_wake_signals));
    memset(s_wake_ptrs, 0, sizeof(s_wake_ptrs));
    s_wake_count = 0;
    s_ftp_holds = s_gallery_holds = s_mta_holds = 0;
    s_wake_slots_used = 0;
    memset(s_wireless_wakes, 0, sizeof(s_wireless_wakes));
    s_net_hint = s_pc_init_hooked = s_wakeup_armed = 0;
    s_filter_val = 0;
    s_burst_allow_seen = -1;
    s_burst_snapshot_ret = 0;
    playback_settings = 0;
    grouping = 0;
    count_request_gen = 0;
}

static void test_burst_and_filtered_playback_exclusion(void)
{
    reset_wireless_section();
    /* Filter OFF, bursts present -> grouping=1, playback_settings=0 */
    s_filter_val = 0u;
    s_burst_snapshot_ret = 1;
    z72_catalog_snapshot();
    Z72_ASSERT_EQ(s_burst_allow_seen, 1);
    Z72_ASSERT_EQ(grouping, 1);
    Z72_ASSERT_EQ(playback_settings, 0u);

    /* Filter ON -> burst_snapshot(0), grouping=0, filter settings preserved */
    s_filter_val = Z72_FILTER_ENABLED | (1u << Z72_RATING_SHIFT);
    s_burst_snapshot_ret = 0;
    z72_catalog_snapshot();
    Z72_ASSERT_EQ(s_burst_allow_seen, 0);
    Z72_ASSERT_EQ(grouping, 0);
    Z72_ASSERT_EQ(playback_settings, s_filter_val);

    /* Filter OFF again -> burst grouping resumes */
    s_filter_val = 0u;
    s_burst_snapshot_ret = 1;
    z72_catalog_snapshot();
    Z72_ASSERT_EQ(s_burst_allow_seen, 1);
    Z72_ASSERT_EQ(grouping, 1);
    printf("PASS test_burst_and_filtered_playback_exclusion\n");
}

static void test_dng_extension_gap_in_dcim_media_format(void)
{
    reset_wireless_section();
    /* Stock DCIM formats accepted */
    Z72_ASSERT_EQ(dcim_media_format(".JPG"), DCIM_MEDIA_JPEG);
    Z72_ASSERT_EQ(dcim_media_format(".NEF"), DCIM_MEDIA_NEF);
    Z72_ASSERT_EQ(dcim_media_format(".MOV"), DCIM_MEDIA_MOV);
    Z72_ASSERT_EQ(dcim_media_format(".MP4"), DCIM_MEDIA_MP4);
    /* DNG/TIF remain DCIM_MEDIA_UNKNOWN (dcim_index.h callers only index
     * JPEG/NEF/MOV/MP4); ".NEFX" is rejected by the ext[4] == '\0' guard. */
    Z72_ASSERT_EQ(dcim_media_format(".DNG"), DCIM_MEDIA_UNKNOWN);
    Z72_ASSERT_EQ(dcim_media_format(".TIF"), DCIM_MEDIA_UNKNOWN);
    Z72_ASSERT_EQ(dcim_media_format("NEFX"), DCIM_MEDIA_UNKNOWN);
    Z72_ASSERT_EQ(dcim_media_format(".NEFX"), DCIM_MEDIA_UNKNOWN);
    printf("PASS test_dng_extension_gap_in_dcim_media_format\n");
}

static void test_wifi_idle_and_shutdown_arbitration(void)
{
    reset_wireless_section();
    VMEM_BYTE(LS_WIFI + 0x75u) = 2u; /* AP active */
    VMEM_WORD(LS_WIFI + 0x60u) = 60000u;

    /* No client holds Wi-Fi -> IDLE_EVENT forwarded */
    ap_event(LS_WIFI, IDLE_EVENT);
    Z72_ASSERT_EQ(g_native_idle_forwarded, 1u);
    Z72_ASSERT_EQ(g_last_idle_forwarded_events, IDLE_EVENT);
    Z72_ASSERT_EQ(g_native_idle_postponed, 0u);

    /* FTP alone holds Wi-Fi -> IDLE_EVENT postponed */
    s_ftp_holds = 1;
    ap_event(LS_WIFI, IDLE_EVENT);
    Z72_ASSERT_EQ(g_native_idle_postponed, 1u);
    Z72_ASSERT_EQ(g_native_idle_forwarded, 1u);

    /* Browser Gallery alone holds Wi-Fi -> IDLE_EVENT postponed */
    s_ftp_holds = 0; s_gallery_holds = 1;
    ap_event(LS_WIFI, IDLE_EVENT);
    Z72_ASSERT_EQ(g_native_idle_postponed, 2u);

    /* Android MTA alone holds Wi-Fi -> IDLE_EVENT postponed */
    s_gallery_holds = 0; s_mta_holds = 1;
    ap_event(LS_WIFI, IDLE_EVENT);
    Z72_ASSERT_EQ(g_native_idle_postponed, 3u);

    /* All three hold Wi-Fi + SHUTDOWN_EVENTS (0x242) -> NEVER postponed! */
    s_ftp_holds = s_gallery_holds = s_mta_holds = 1;
    ap_event(LS_WIFI, IDLE_EVENT | 0x002u);
    Z72_ASSERT_EQ(g_native_idle_postponed, 3u);
    Z72_ASSERT_EQ(g_native_idle_forwarded, 2u);
    Z72_ASSERT_EQ(g_last_idle_forwarded_events, IDLE_EVENT | 0x002u);

    /* PC idle timeout 300s postponed when holding, bypassed on different delay */
    VMEM_BYTE(PC_CONNECTION_STATE) = 2u;
    VMEM_WORD(PC_WIFI + 0x4cu) = 300000u;
    pc_idle();
    Z72_ASSERT_EQ(g_native_pc_idle_postponed, 1u);
    VMEM_WORD(PC_WIFI + 0x4cu) = 1000u;
    pc_idle();
    Z72_ASSERT_EQ(g_native_pc_idle_forwarded, 1u);
    printf("PASS test_wifi_idle_and_shutdown_arbitration\n");
}

static void test_wireless_wake_dedup_and_slot_capacity(void)
{
    reset_wireless_section();
    struct z72_task_wake w[5] = {{0}};
    z72_wireless_register_wake(&w[0]);
    z72_wireless_register_wake(&w[0]); /* duplicate ignored */
    z72_wireless_register_wake(&w[1]);
    z72_wireless_register_wake(&w[2]);
    z72_wireless_register_wake(&w[3]);
    z72_wireless_register_wake(&w[4]); /* 5th silently dropped (cap=4) */
    Z72_ASSERT_EQ(s_wake_slots_used, 4u);

    z72_wireless_notify_network();
    Z72_ASSERT_EQ(s_net_hint, 1u);
    Z72_ASSERT_EQ(s_wake_count, 4u);
    for (uint32_t i = 0; i < 4u; ++i) Z72_ASSERT_EQ(s_wake_signals[i], 1u);
    printf("PASS test_wireless_wake_dedup_and_slot_capacity\n");
}

static void test_wireless_wifi_install_slot_behavior(void)
{
    reset_wireless_section();
    VMEM_WORD(AP_HANDLER) = AP_NATIVE;
    VMEM_WORD(CONNECTED_HANDLER) = CONNECTED_NATIVE;
    VMEM_WORD(PC_IDLE_HANDLER) = PC_IDLE_NATIVE;
    VMEM_WORD(PC_INIT_SLOT_0) = PC_INIT_NATIVE;
    VMEM_WORD(PC_INIT_SLOT_1) = PC_INIT_NATIVE;
    z72_wifi_idle_install();
    Z72_ASSERT_EQ(z72_wireless_network_wakeup_armed(), 1);
    Z72_ASSERT_EQ(z72_wireless_pc_init_hooked(), 1);
    Z72_ASSERT_NE(VMEM_WORD(AP_HANDLER), AP_NATIVE);
    Z72_ASSERT_NE(VMEM_WORD(CONNECTED_HANDLER), CONNECTED_NATIVE);
    printf("PASS test_wireless_wifi_install_slot_behavior\n");
}

/* Real ftp_holds_wifi() and gallery_holds_wifi() extracted from service.c */
static uint32_t s_ftp_job_val, s_ftp_pending_val, s_ftp_auto_pending_val, s_ftp_auto_on, s_ftp_has_shot, s_ftp_last_shot;
static int ftp_transferring(uint32_t j) { return j != 0u; }
static uint32_t ftp_current_job(void) { return s_ftp_job_val; }
static uint32_t ftp_pending(void) { return s_ftp_pending_val; }
static uint32_t ftp_auto_pending(void) { return s_ftp_auto_pending_val; }
static int ftp_auto_enabled(void) { return (int)s_ftp_auto_on; }
static uint32_t ftp_load(const uint32_t *p) { return *p; }
static uint32_t ftp_main_tick(void) { return g_now_ms; }
static uint32_t ftp_has_shot_tick, ftp_last_shot_tick;
enum { FTP_AUTO_WIFI_IDLE_MS = 180000u };
#include "real_ftp_holds.h"

struct mock_gallery_state { uint32_t network, stage, last_activity_tick, aux_tick; };
static int s_gallery_on;
static struct mock_gallery_state s_gallery_st;
static struct mock_gallery_state *GALLERY_STATE = &s_gallery_st;
static int gallery_enabled(void) { return s_gallery_on; }
static void mock_invalidate(const void *p, uint32_t n) { (void)p; (void)n; }
enum { GALLERY_SERVE = 3u, GALLERY_LISTEN = 2u, GALLERY_WIFI_IDLE_MS = 180000u };
#include "real_gallery_holds.h"

static void test_wireless_real_holds_wifi_idle_windows(void)
{
    reset_wireless_section();
    /* FTP auto-send holds Wi-Fi for 180s after last shot, then releases */
    ftp_has_shot_tick = 1u;
    ftp_last_shot_tick = 1000u;
    s_ftp_auto_on = 1u;
    g_now_ms = 1000u + 179999u;
    Z72_ASSERT_EQ(ftp_holds_wifi(), 1);
    g_now_ms = 1000u + 180000u;
    Z72_ASSERT_EQ(ftp_holds_wifi(), 0);
    /* Manual pending transfer keeps Wi-Fi held regardless of tick */
    s_ftp_pending_val = 1u;
    Z72_ASSERT_EQ(ftp_holds_wifi(), 1);
    s_ftp_pending_val = 0u;
    s_ftp_auto_on = 0u;
    Z72_ASSERT_EQ(ftp_holds_wifi(), 0);

    /* Browser Gallery: off -> 0; LISTEN with no activity -> 0; SERVE -> 1; LISTEN within 180s -> 1 */
    s_gallery_on = 0;
    Z72_ASSERT_EQ(gallery_holds_wifi(), 0);
    s_gallery_on = 1;
    s_gallery_st.network = 1u;
    s_gallery_st.stage = GALLERY_LISTEN;
    s_gallery_st.last_activity_tick = 0u;
    s_gallery_st.aux_tick = 5000u;
    Z72_ASSERT_EQ(gallery_holds_wifi(), 0);
    s_gallery_st.last_activity_tick = 1000u;
    s_gallery_st.aux_tick = 1000u + 179999u;
    Z72_ASSERT_EQ(gallery_holds_wifi(), 1);
    s_gallery_st.aux_tick = 1000u + 180000u;
    Z72_ASSERT_EQ(gallery_holds_wifi(), 0);
    s_gallery_st.stage = GALLERY_SERVE;
    Z72_ASSERT_EQ(gallery_holds_wifi(), 1);
    (void)s_ftp_has_shot;
    (void)s_ftp_last_shot;
    printf("PASS test_wireless_real_holds_wifi_idle_windows\n");
}

int main(void)
{
    test_burst_and_filtered_playback_exclusion();
    test_dng_extension_gap_in_dcim_media_format();
    test_wifi_idle_and_shutdown_arbitration();
    test_wireless_real_holds_wifi_idle_windows();
    test_wireless_wake_dedup_and_slot_capacity();
    test_wireless_wifi_install_slot_behavior();
    printf("ALL SECTION 3 TESTS PASSED\n");
    return z72_test_state_.current_failed != 0;
}

#else
#error "Unknown COMBO_SECTION"
#endif
