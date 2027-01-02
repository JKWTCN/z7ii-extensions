/* SPDX-License-Identifier: MIT */
/* Host C test harness executing real extensions/plugins/movie_open_gate + sdk/movie/movie_capture.c. */
#include "z72.h"
#include "z72_test.h"

typedef z72_u32 u32;
typedef unsigned char u8;

static void *harness_call(u32 address);
static void *harness_mem(u32 address);
static void *harness_mem_raw(u32 address);
static void mock_after_og_full_process(void);
static volatile int worker_stop;

/* ---- Pre-include mocks for SDK headers ---- */
#define Z72_INLINE_CALL_H
enum z72_inline_result { Z72_INLINE_BUSY = 0, Z72_INLINE_READY = 1, Z72_INLINE_MISMATCH = 2 };
struct z72_inline_site { z72_u32 site, original, continuation, island; };
static enum z72_inline_result z72_inline_call_install(const struct z72_inline_site *s, z72_u32 target)
{ (void)s; (void)target; return Z72_INLINE_READY; }
static enum z72_inline_result z72_inline_entry_install(const struct z72_inline_site *s, z72_u32 target)
{ (void)s; (void)target; return Z72_INLINE_READY; }
static enum z72_inline_result z72_inline_call_restore(const struct z72_inline_site *s, z72_u32 target)
{ (void)s; (void)target; return Z72_INLINE_READY; }

#define Z72_CODE_COPY_H
static int copy_code(void *dst, z72_u32 src, z72_u32 len, z72_u32 crc)
{ (void)dst; (void)src; (void)len; (void)crc; return 0; }
static void write_call(z72_u32 site, z72_u32 stub, z72_u32 target)
{ (void)site; (void)stub; (void)target; }
static void write_stub(z72_u32 stub, z72_u32 target)
{ (void)stub; (void)target; }
static void clean_code(const void *p, z72_u32 n) { (void)p; (void)n; }
static void sync_code(void) {}

#define Z72_EXTENSION_SETTINGS_H
struct extension_settings_file { const char *name; z72_u32 magic; int (*valid)(z72_u32); };
struct extension_settings_profile {
    struct extension_settings_file *file;
    const z72_u32 *defaults;
    z72_u32 count;
    int (*restore)(const z72_u32 *, z72_u32);
};
#define Z72_EXTENSION_SETTINGS(n, m, v) { n, m, v }
static int extension_settings_save(struct extension_settings_file *f, z72_u32 v) { (void)f; (void)v; return 1; }

#define Z72_I_MENU_H
struct z72_i_menu_client { z72_u32 (*input)(z72_u32); z72_u32 (*event)(z72_u32); };
#define Z72_I_NATIVE_EVENT(e) ((void)(e), 0u)
#define Z72_I_NATIVE_INPUT(k) ((void)(k), 0u)
static void z72_movie_i_refresh_root(void) {}

#define Z72_C_SERIES_H
static void z72_c_series_offer(z72_u32 y, z72_u32 uv, z72_u32 pitch, z72_u32 meta, z72_u32 gen)
{ (void)y; (void)uv; (void)pitch; (void)meta; (void)gen; }
int z72_c_photo_settings(void) { return 0; }

#define Z72_MOVIE_NLOG_COMPLETION_H
typedef void (*nlog_wait_result)(z72_u32 work, z72_u32 observed, z72_u32 expected, z72_u32 result);
enum { NLOG_DONE_SLOT = 0xb2bd0f98u, NLOG_DONE_NATIVE = 0x10269d37u };
static nlog_wait_result mock_nlog_sink;
static z72_u32 nlog_done_dispatch(z72_u32 context) { return context; }
static int nlog_completion_prepare(nlog_wait_result sink) { mock_nlog_sink = sink; return 1; }

#define Z72_WORK_BUFFER_H
#define Z72_MOVIE_FRAME_BUFFER_H
struct z72_buffer { void *data; z72_u32 bytes; z72_u32 pool; };
static u32 mock_og_allocs;
static u32 mock_og_live_allocs;
static u32 mock_og_frame_dummy[20][16];
static int z72_buffer_acquire_local(struct z72_buffer *b, z72_u32 bytes, z72_u32 align, z72_u32 flags)
{
    (void)align; (void)flags;
    u32 idx = mock_og_allocs % 20u;
    /* Virtual address outside host BSS so og_record_neutral's 4 MB fill hits harness dummy_ram cleanly. */
    b->data = (void *)(uintptr_t)(0x90000000u + idx * 0x00400000u);
    b->bytes = bytes;
    b->pool = 1;
    ++mock_og_allocs;
    ++mock_og_live_allocs;
    return 1;
}
static int z72_movie_frame_acquire(struct z72_buffer *b, z72_u32 bytes, z72_u32 reserve)
{
    (void)reserve;
    return z72_buffer_acquire_local(b, bytes, 512, 0);
}
static void z72_buffer_release(struct z72_buffer *b)
{
    if (!b || !b->data) return;
    b->data = 0;
    b->bytes = 0;
    if (mock_og_live_allocs) --mock_og_live_allocs;
}

#include "diagnostics.h"
void z72_diagnostics_u32(struct z72_diagnostic_log *l, const char *k, z72_u32 v) { (void)l; (void)k; (void)v; }
void z72_diagnostics_hex(struct z72_diagnostic_log *l, const char *k, z72_u32 v) { (void)l; (void)k; (void)v; }
void z72_diagnostics_text(struct z72_diagnostic_log *l, const char *k, const char *v) { (void)l; (void)k; (void)v; }

/* Provide movie_mux_ensure & frame_target_slot for real movie_capture.c */
int z72_movie_mux_ensure(void) { return 1; }

struct hook_slot_entry { u32 addr; u32 value; };
static struct hook_slot_entry mock_hook_slots[24];
static u32 mock_hook_slot_count;

static void mock_register_hook_slot(u32 addr, u32 native_val)
{
    for (u32 i = 0; i < mock_hook_slot_count; ++i) {
        if (mock_hook_slots[i].addr == addr) {
            mock_hook_slots[i].value = native_val;
            return;
        }
    }
    mock_hook_slots[mock_hook_slot_count].addr = addr;
    mock_hook_slots[mock_hook_slot_count].value = native_val;
    ++mock_hook_slot_count;
}

#define Z72_FRAME_PRODUCERS_H
volatile z72_u32 *z72_frame_target_slot(z72_u32 slot, z72_u32 expected)
{
    (void)expected;
    for (u32 i = 0; i < mock_hook_slot_count; ++i)
        if (mock_hook_slots[i].addr == slot) return &mock_hook_slots[i].value;
    return 0;
}

/* Mock movie_raw_source.h identity span with programmable page table */
static u32 mock_page_table_attr = 0x14426u; /* WB-WA cached by default! */
static int mock_z72_raw_identity_span(u32 addr, u32 bytes)
{
    (void)addr; (void)bytes;
    return mock_page_table_attr == 0x14422u || mock_page_table_attr == 0x14426u;
}

/* Include preprocessed real movie_open_gate.c */
#include "open_gate_under_test.c"

/* ---- Simulated hardware registers, DMA rings, cached RAM & RTOS ---- */
static u32 mock_shooting_mode = 1;
static u32 mock_pending_stop = 0;
static u32 mock_submitted = 0;
static u8 mock_movie_phase = 0;
static u8 mock_encoder_phase = 0;
static u8 mock_live_codec_state_byte = 0;
static u32 mock_native_a8_handle = 0;
static u32 mock_sensor_mode_words[64];
static u32 mock_sensor_period = 40000u;
static u32 mock_raw_arena_handle = 0x100000u;
static u32 mock_raw_arena_desc[5];
static u32 mock_raw_arena_entry;
static u32 mock_front_width = RECEIVE_WIDTH << 16;
static u32 mock_front_height = STOCK_HEIGHT << 16;
static u32 mock_scaler_width = CFB_WIDTH << 16;
static u32 mock_scaler_height = STOCK_HEIGHT << 16;
static u32 mock_scaler_output = CFB_STOCK;
static u32 mock_dma_format = 6u;
static u32 mock_dma_width = CFB_WIDTH << 16;
static u32 mock_dma_height = CFB_STOCK << 16;
static u32 mock_preview_words[32];
static u32 mock_config_words[32];
static u32 mock_resource_base;
static u8 mock_mode_table[64];
static u32 mock_live_output_ring[4];
static u32 mock_live_output_bundle[256];
static u32 mock_live_output_rejected = 0;
static u32 mock_live_mux_work[2];
static u8 mock_mux_buf[0x2000] __attribute__((aligned(64)));

/* Simulated cached vs DRAM backing for Item 3 (LIVE_OUTPUT_RING SPS test) */
static u8 mock_sps_ring_dram[4096] __attribute__((aligned(64)));
static u8 mock_sps_ring_cache[4096] __attribute__((aligned(64)));
static u8 mock_sps_line_valid[64]; /* 1 = CPU cache holds stale copy until invalidated! */

/* Simulated sensor resource block for Item 4 (send_window partial transfer) */
static u8 mock_sensor_resource[0xc2000u] __attribute__((aligned(64)));
static u32 mock_sensor_packet_ptr;

/* Simulated body slot + LCD preview buffers for Item 10 */
static u8 mock_body_arena_mem[2 * OG_FULL_SLOT + 4096] __attribute__((aligned(4096)));
static u32 mock_body_handle = (OG_FULL_REGION << 16) | 0u;
static u32 mock_body_arena_desc[5];
static u32 mock_body_table_entry;
static u32 mock_full_work_struct[96];
static u32 mock_full_body_desc[16];
static u32 mock_full_capture_desc[64];
static u32 mock_lcd_output_bits = 1u;
static u8 mock_lcd_byte = 0u;
static u32 mock_lcd_reg0 = 0u, mock_lcd_reg4 = 0x101u, mock_lcd_reg8 = 0x101u;
static u8 mock_capture_type_byte = RAW_TYPE;
static u32 mock_geometry_ctrl = 2u;

/* Raster / lock state for Item 7B */
static u32 mock_raster_queue_id = 1, mock_raster_mode_ok = 1, mock_raster_uv_ok = 1;
static u32 mock_raster_lock_id = 1, mock_raster_uv_lock_id = 1, mock_raster_uv_queue_id = 1;
static int mock_raster_lock_held = 0;
static int mock_raster_uv_lock_held = 0;
static int mock_raster_lock_acquires = 0;
static int mock_raster_uv_lock_acquires = 0;
static int mock_raster_timeout_y = 0;
static int mock_raster_timeout_uv = 0;
static u32 mock_raster_primary_submits = 0;
static u32 mock_raster_uv_submits = 0;
static u32 mock_isp_writer_readback = 0;

/* Packet / clock / RTOS counters */
static u32 mock_clock_us_val = 1000000u;
static int mock_fail_spi_packet = -1;
static u32 mock_spi_packets_sent = 0;
static int mock_shadow_result = 0;
static int mock_shadow_calls_send_window = 1;
static u32 mock_sleep_calls = 0;
static u32 mock_wait_forever_calls = 0;
static u32 mock_wait_timed_calls = 0;
static u32 mock_memcpy_calls = 0;
static u32 mock_dcache_inv_calls = 0;
static u32 mock_dcache_clean_calls = 0;
static u32 mock_task_template[7] = { 1, 20, 4096, 0, 0, 0, 0 };

/* Direct-access memory router */
static void *harness_mem(u32 address)
{
    /* Special cached-ring simulation for Item 3:
     * When CPU reads from mock_sps_ring_dram, return stale mock_sps_ring_cache if cache line not invalidated! */
    u32 ring_base = (u32)(uintptr_t)mock_sps_ring_dram;
    if (address >= ring_base && address < ring_base + sizeof(mock_sps_ring_dram)) {
        u32 off = address - ring_base;
        if (mock_sps_line_valid[off >> 6])
            return mock_sps_ring_cache + off;
        return mock_sps_ring_dram + off;
    }
    return harness_mem_raw(address);
}

static u32 mock_ui_screen = 0xb1821b1cu;
static u8 mock_menu_raster = 0u;
static void *harness_mem_raw(u32 address)
{
    if (address == OG_SHOOTING_MODE) return &mock_shooting_mode;
    if (address == PENDING_STOP) return &mock_pending_stop;
    if (address == 0xb202f728u) return &mock_ui_screen;
    if (address == MENU_RASTER) return &mock_menu_raster;
    if (address == SUBMITTED) return &mock_submitted;
    if (address == RAW_MOVIE_PHASE) return &mock_movie_phase;
    if (address == RAW_ENCODER_PHASE) return &mock_encoder_phase;
    if (address == LIVE_CODEC_STATE) return &mock_live_codec_state_byte;
    if (address == NATIVE_A8_HANDLE) return &mock_native_a8_handle;
    if (address == CAPTURE_TYPE) return &mock_capture_type_byte;
    if (address == GEOMETRY + 0x2cu) return &mock_geometry_ctrl;
    if (address == FRONT_WIDTH) return &mock_front_width;
    if (address == FRONT_HEIGHT) return &mock_front_height;
    if (address == SCALER_WIDTH) return &mock_scaler_width;
    if (address == SCALER_HEIGHT) return &mock_scaler_height;
    if (address == SCALER_OUTPUT) return &mock_scaler_output;
    if (address == DMA_FORMAT) return &mock_dma_format;
    if (address == DMA_WIDTH) return &mock_dma_width;
    if (address == DMA_HEIGHT) return &mock_dma_height;
    if (address == RESOURCE_BASE) return &mock_resource_base;
    if (address == SENSOR_PERIOD) return &mock_sensor_period;
    if (address == 0xb26b4ca8u) return &mock_raw_arena_handle;
    if (address == 0xb1e93ffcu + 0x38u * 0x10u + 4u) return &mock_raw_arena_entry;
    if (address == LIVE_OUTPUT_REJECTED) return &mock_live_output_rejected;
    if (address == OG_ISP_WRITER_READBACK) return &mock_isp_writer_readback;
    if (address == 0xb26b4cd4u) return &mock_body_handle;
    if (address == 0xb1e93ffcu + 0x38u * OG_FULL_REGION + 4u) return &mock_body_table_entry;
    if (address == 0xb181d3a4u) return &mock_lcd_output_bits;
    if (address == 0xb180854cu) return &mock_lcd_byte;
    if (address == 0x20144400u) return &mock_lcd_reg0;
    if (address == 0x20144404u) return &mock_lcd_reg4;
    if (address == 0x20144408u) return &mock_lcd_reg8;
    if (address == RASTER_QUEUE + 0x20u) return &mock_raster_queue_id;
    if (address == RASTER_MODE + 0x0cu) return &mock_raster_mode_ok;
    if (address == RASTER_MODE + 8u) return &mock_raster_uv_ok;
    if (address == RASTER_LOCK) return &mock_raster_lock_id;
    if (address == OG_RASTER_UV_QUEUE + 0x20u) return &mock_raster_uv_queue_id;
    if (address == OG_RASTER_UV_LOCK) return &mock_raster_uv_lock_id;
    if (address >= SENSOR_MODE && address < SENSOR_MODE + sizeof(mock_sensor_mode_words))
        return (u8 *)mock_sensor_mode_words + (address - SENSOR_MODE);
    if (address >= PREVIEW && address < PREVIEW + sizeof(mock_preview_words))
        return (u8 *)mock_preview_words + (address - PREVIEW);
    if (address >= CONFIG && address < CONFIG + sizeof(mock_config_words))
        return (u8 *)mock_config_words + (address - CONFIG);
    if (address >= MODE_TABLE && address < MODE_TABLE + sizeof(mock_mode_table))
        return mock_mode_table + (address - MODE_TABLE);
    if (address >= LIVE_OUTPUT_RING && address < LIVE_OUTPUT_RING + sizeof(mock_live_output_ring))
        return (u8 *)mock_live_output_ring + (address - LIVE_OUTPUT_RING);
    if (address >= LIVE_OUTPUT_BUNDLE && address < LIVE_OUTPUT_BUNDLE + sizeof(mock_live_output_bundle))
        return (u8 *)mock_live_output_bundle + (address - LIVE_OUTPUT_BUNDLE);
    if (address >= LIVE_MUX_WORK && address < LIVE_MUX_WORK + sizeof(mock_live_mux_work))
        return (u8 *)mock_live_mux_work + (address - LIVE_MUX_WORK);

    /* Host pointers in our own static buffers */
    if (address >= (u32)(uintptr_t)mock_sensor_resource &&
        address < (u32)(uintptr_t)mock_sensor_resource + sizeof(mock_sensor_resource))
        return (void *)(uintptr_t)address;
    if (address >= (u32)(uintptr_t)mock_mux_buf &&
        address < (u32)(uintptr_t)mock_mux_buf + sizeof(mock_mux_buf))
        return (void *)(uintptr_t)address;
    if (address >= (u32)(uintptr_t)mock_body_arena_mem &&
        address < (u32)(uintptr_t)mock_body_arena_mem + sizeof(mock_body_arena_mem))
        return (void *)(uintptr_t)address;
    if (address >= (u32)(uintptr_t)mock_body_arena_desc &&
        address < (u32)(uintptr_t)mock_body_arena_desc + sizeof(mock_body_arena_desc))
        return (void *)(uintptr_t)address;
    if (address >= (u32)(uintptr_t)mock_raw_arena_desc &&
        address < (u32)(uintptr_t)mock_raw_arena_desc + sizeof(mock_raw_arena_desc))
        return (void *)(uintptr_t)address;
    if (address >= (u32)(uintptr_t)mock_full_work_struct &&
        address < (u32)(uintptr_t)mock_full_work_struct + sizeof(mock_full_work_struct))
        return (void *)(uintptr_t)address;
    if (address >= (u32)(uintptr_t)mock_full_body_desc &&
        address < (u32)(uintptr_t)mock_full_body_desc + sizeof(mock_full_body_desc))
        return (void *)(uintptr_t)address;
    if (address >= (u32)(uintptr_t)mock_full_capture_desc &&
        address < (u32)(uintptr_t)mock_full_capture_desc + sizeof(mock_full_capture_desc))
        return (void *)(uintptr_t)address;
    if (address >= (u32)(uintptr_t)mock_og_frame_dummy &&
        address < (u32)(uintptr_t)mock_og_frame_dummy + sizeof(mock_og_frame_dummy))
        return (void *)(uintptr_t)address;

    /* Hook slot table */
    for (u32 i = 0; i < mock_hook_slot_count; ++i)
        if (mock_hook_slots[i].addr == address) return &mock_hook_slots[i].value;

    static u32 dummy_ram[256];
    return &dummy_ram[(address >> 2) & 255u];
}

/* ---- Native function mocks ---- */
static void fn_clock_us(unsigned long long *out) { *out = mock_clock_us_val; }
static void fn_sleep(u32 ms)
{
    ++mock_sleep_calls;
    mock_clock_us_val += ms * 1000u;
    if (mock_sleep_calls >= 10u) worker_stop = 1;
}
static void fn_event_create(u32 *ev) { *ev = (u32)z72_mock_event_create(0); }
static void fn_event_set(u32 *ev, u32 bits) { z72_mock_event_set((int)*ev, bits); }
static void fn_event_clear(u32 *ev, u32 bits) { z72_mock_event_clear_bits((int)*ev, bits); }
static void fn_event_wait_forever(u32 *ev, u32 bits, u32 *out)
{
    ++mock_wait_forever_calls;
    u32 got = 0;
    int rc = z72_mock_event_wait((int)*ev, bits, 1, 0, &got);
    if (out) *out = got;
    if (rc != Z72_MOCK_RTOS_E_OK) worker_stop = 1;
}
static int fn_event_wait_timed(u32 *ev, u32 bits, u32 *out, u32 timeout_ms)
{
    ++mock_wait_timed_calls;
    int id = (int)*ev;
    if (id > 0 && id <= Z72_MOCK_RTOS_MAX_EVENTS && z72_mock_rtos.events[id - 1].active) {
        u32 cur = z72_mock_rtos.events[id - 1].bits;
        if (cur & bits) {
            if (out) *out = cur;
            return 1;
        }
    }
    mock_clock_us_val += timeout_ms * 1000u;
    if (out) *out = 0;
    return 0;
}
static int fn_try_lock(u32 lock, u32 tmout)
{
    (void)tmout;
    if (lock == RASTER_LOCK) {
        if (mock_raster_lock_held) return 0;
        mock_raster_lock_held = 1;
        ++mock_raster_lock_acquires;
        return 1;
    }
    if (lock == OG_RASTER_UV_LOCK) {
        if (mock_raster_uv_lock_held) return 0;
        mock_raster_uv_lock_held = 1;
        ++mock_raster_uv_lock_acquires;
        return 1;
    }
    return 1;
}
static void fn_unlock(u32 lock)
{
    if (lock == RASTER_LOCK) mock_raster_lock_held = 0;
    else if (lock == OG_RASTER_UV_LOCK) mock_raster_uv_lock_held = 0;
}
static u32 mock_clean_min = 0xffffffffu, mock_clean_max = 0u, mock_clean_total = 0u;
static void fn_dcache_inv(u32 addr, u32 bytes)
{
    ++mock_dcache_inv_calls;
    for (u32 off = 0; off < bytes; off += 32u)
        z72_mock_cache_record(Z72_CACHE_OP_INVALIDATE, (uintptr_t)(addr + off));
    u32 ring_base = (u32)(uintptr_t)mock_sps_ring_dram;
    if (addr + bytes > ring_base && addr < ring_base + sizeof(mock_sps_ring_dram)) {
        u32 lo = addr > ring_base ? addr - ring_base : 0u;
        u32 hi = (addr + bytes) < ring_base + sizeof(mock_sps_ring_dram)
                     ? (addr + bytes - ring_base)
                     : (u32)sizeof(mock_sps_ring_dram);
        for (u32 line = lo >> 6; line <= ((hi - 1u) >> 6); ++line)
            mock_sps_line_valid[line] = 0;
    }
}
static void fn_dcache_clean(u32 addr, u32 bytes)
{
    ++mock_dcache_clean_calls;
    if (bytes) {
        if (addr < mock_clean_min) mock_clean_min = addr;
        if (addr + bytes > mock_clean_max) mock_clean_max = addr + bytes;
        mock_clean_total += bytes;
    }
}
static void fn_dcache_clean_inv(u32 addr, u32 bytes) { (void)addr; (void)bytes; }
static void fn_memcpy(u32 dst, const void *src, u32 bytes)
{
    ++mock_memcpy_calls;
    memcpy((void *)(uintptr_t)dst, src, bytes);
}
static const u32 *fn_task_template(u32 id) { (void)id; return mock_task_template; }
static int fn_task_create(void *ctrl, void (*entry)(void *), void *desc)
{ (void)entry; (void)desc; ((u32 *)ctrl)[0] = 1u; return 0; }
static int fn_task_start(void *ctrl) { (void)ctrl; return 0; }
static void fn_geometry_commit(u32 flags) { (void)flags; }
static u32 fn_sensor_check_mode(u32 sel, u32 ctx) { (void)sel; (void)ctx; return 6u; }
static u32 fn_spi_send(const u8 *data, u32 bytes)
{
    (void)data; (void)bytes;
    u32 idx = mock_spi_packets_sent++;
    if ((int)idx == mock_fail_spi_packet) return 1u;
    return 0u;
}
static u32 fn_send_window_native(u32 sel, u32 ctx) { (void)sel; (void)ctx; return 0u; }
static u32 fn_shadow_restart(u32 mode)
{
    (void)mode;
    if (mock_shadow_calls_send_window) {
        u32 r = send_window(2u, SENSOR_MODE);
        if (r) return r;
    }
    return (u32)mock_shadow_result;
}
static u32 fn_native_restart(u32 mode) { (void)mode; return 0u; }
static void fn_live_codec_cb_native(u32 ev, u32 b) { (void)ev; (void)b; }
static void fn_submit_raster_primary(void *msg)
{
    (void)msg;
    ++mock_raster_primary_submits;
    if (!mock_raster_timeout_y) raster_complete(RASTER_SUCCESS, 0);
}
static void fn_submit_raster_uv(void *msg)
{
    (void)msg;
    ++mock_raster_uv_submits;
    if (!mock_raster_timeout_uv) og_raster_uv_complete(OG_RASTER_UV_SUCCESS, 0);
}
static void fn_nop_void(void) {}

static u32 fn_og_setting(u32 id) { (void)id; return 0u; }
static void *harness_call(u32 address)
{
    /* Shadow code calls in start_sensor */
    if (address == (((u32)(uintptr_t)restart_normal) | 1u) ||
        address == (((u32)(uintptr_t)restart_alternate) | 1u))
        return (void *)fn_shadow_restart;
    switch (address) {
    case 0x103a30f1u: return (void *)fn_clock_us;
    case 0x103dc539u: return (void *)fn_sleep;
    case 0x10361083u: return (void *)fn_event_create;
    case 0x103610cdu: return (void *)fn_event_set;
    case 0x103610d3u: return (void *)fn_event_clear;
    case 0x103610dbu: return (void *)fn_event_wait_forever;
    case 0x10361117u: return (void *)fn_event_wait_timed;
    case 0x10360f2fu: return (void *)fn_try_lock;
    case 0x10360f13u: return (void *)fn_unlock;
    case 0x1034fa29u: return (void *)fn_dcache_inv;
    case 0x1034f9edu: return (void *)fn_dcache_clean;
    case 0x1034fa5du: return (void *)fn_dcache_clean_inv;
    case 0x10360facu: return (void *)fn_memcpy;
    case 0x103d3dffu: return (void *)fn_task_template;
    case 0x103dc46bu: return (void *)fn_task_create;
    case 0x103606dfu: return (void *)fn_task_start;
    case 0x1020bfabu: return (void *)fn_geometry_commit;
    case 0x102fe127u: return (void *)fn_sensor_check_mode;
    case 0x10367fe1u: return (void *)fn_spi_send;
    case 0x102fe1ebu: return (void *)fn_send_window_native;
    case 0x102d9781u:
    case 0x102d9929u: return (void *)fn_native_restart;
    case LIVE_CODEC_CB_NATIVE: return (void *)fn_live_codec_cb_native;
    case 0x10389f7du: return (void *)fn_submit_raster_primary;
    case 0x10389f75u: return (void *)fn_submit_raster_uv;
    case 0x1063c7d5u: return (void *)fn_og_setting;
    default:
        fprintf(stderr, "Unexpected open_gate native call 0x%08x\n", address);
        abort();
    }
}

static void reset_og(void)
{
    z72_mock_rtos_reset();
    z72_mock_cache_reset();
    z72_movie_mode_release(Z72_MOVIE_RAW);
    z72_movie_mode_release(Z72_MOVIE_SLOW);
    z72_movie_mode_release(Z72_MOVIE_OPEN_GATE);
    z72_movie_mode_release(Z72_MOVIE_NLOG);

    mock_hook_slot_count = 0;
    for (u32 i = 0; i < sizeof(hooks) / sizeof(hooks[0]); ++i)
        mock_register_hook_slot(hooks[i].slot, hooks[i].native);

    mock_shooting_mode = 1;
    mock_pending_stop = 0;
    mock_submitted = 0;
    mock_movie_phase = 0;
    mock_encoder_phase = 0;
    mock_live_codec_state_byte = 0;
    mock_native_a8_handle = 0;
    memset(mock_sensor_mode_words, 0, sizeof(mock_sensor_mode_words));
    mock_front_width = RECEIVE_WIDTH << 16;
    mock_front_height = STOCK_HEIGHT << 16;
    mock_scaler_width = CFB_WIDTH << 16;
    mock_scaler_height = STOCK_HEIGHT << 16;
    mock_scaler_output = CFB_STOCK;
    mock_dma_format = 6u;
    mock_dma_width = CFB_WIDTH << 16;
    mock_dma_height = CFB_STOCK << 16;
    mock_clock_us_val = 1000000u;
    mock_fail_spi_packet = -1;
    mock_spi_packets_sent = 0;
    mock_shadow_result = 0;
    mock_shadow_calls_send_window = 1;
    mock_sleep_calls = 0;
    mock_wait_forever_calls = 0;
    mock_wait_timed_calls = 0;
    mock_memcpy_calls = 0;
    mock_dcache_inv_calls = 0;
    mock_dcache_clean_calls = 0;
    mock_og_allocs = 0;
    mock_og_live_allocs = 0;
    mock_raster_lock_held = 0;
    mock_raster_uv_lock_held = 0;
    mock_raster_lock_acquires = 0;
    mock_raster_uv_lock_acquires = 0;
    mock_raster_timeout_y = 0;
    mock_raster_timeout_uv = 0;
    mock_raster_primary_submits = 0;
    mock_raster_uv_submits = 0;
    mock_page_table_attr = 0x14426u;
    worker_stop = 0;

    /* Reset open_gate globals */
    state = IDLE;
    wide_input = 0;
    wait_ok = 0;
    start_window_sent = 0;
    wide_resource = 0;
    sync_override = 0;
    raw_kept = 0;
    return_attempt = 0;
    recording_buffers_ready = 0;
    og_active_choice = OG_25;
    og_stock_requested = 0;
    og_i_refresh_pending = 0;
    og_i_retry_at = 0;
    deadline = 0;
    worker_running = 0;
    og_worker_wake.event = 0;
    memset(task_control, 0, sizeof(task_control));
    live_codec_active = 0;
    live_codec_configured = 0;
    live_sps_size = 0;
    og_record_count = 0;
    og_record_timeout = 0;
    og_record_retired_slot = 0;
    og_record_busy = 0;
    og_record_pool_retiring = 0;
    og_record_pool_first = OG_RECORD_SLOTS;
    og_raster_pair_pending = 0;
    raster_event = 0;
    og_full_work = 0;
    og_full_request = 0;
    og_full_job = OG_FULL_IDLE;
    og_full_disabled = 0;
    og_full_front = 0;
    og_full_showing = 0;
    og_full_pin = 0;
}

static void setup_sensor_profile_and_resource(void)
{
    /* Match FX_HD_SENSOR_MODE (9) + OG_25 sensor & period */
    ((u8 *)mock_sensor_mode_words)[0] = FX_HD_SENSOR_MODE;
    ((u8 *)mock_sensor_mode_words)[0x5a] = (u8)og_rates[OG_25].sensor;
    mock_sensor_period = og_rates[OG_25].period;
    mock_sensor_mode_words[0x94u / 4u] = og_rates[OG_25].lines;
    *(unsigned short *)((u8 *)mock_sensor_mode_words + 0x9cu) = 499u;

    /* Valid 4 RAW slots arena for four_slots() */
    mock_raw_arena_handle = 0x100000u;
    mock_raw_arena_desc[0] = mock_raw_arena_handle;
    mock_raw_arena_desc[1] = RAW_FIRST_SLOT;
    mock_raw_arena_desc[2] = RAW_SLOT_COUNT * RAW_SLOT_STRIDE;
    mock_raw_arena_desc[3] = RAW_SLOT_STRIDE;
    mock_raw_arena_desc[4] = RAW_SLOT_COUNT;
    mock_raw_arena_entry = (u32)(uintptr_t)mock_raw_arena_desc;

    /* Valid 4 RAW slots in PREVIEW+0x50 and CONFIG+0x24 */
    for (u32 i = 0; i < 2u * RAW_SLOT_COUNT; ++i) {
        u32 expected = z72_raw_slot_address(i % RAW_SLOT_COUNT);
        mock_preview_words[(0x50u / 4u) + i] = expected;
        mock_config_words[(0x24u / 4u) + i] = expected;
    }

    /* Setup sensor resource block with 92 valid packets, readout row & sync row */
    memset(mock_sensor_resource, 0, sizeof(mock_sensor_resource));
    mock_resource_base = (u32)(uintptr_t)mock_sensor_resource;
    mock_mode_table[36] = 6u;

    unsigned short *lens = (unsigned short *)(mock_sensor_resource + WINDOW_LENGTHS);
    lens[0] = WINDOW_OFFSET;       /* 8 */
    lens[1] = WINDOW_PACKET_BYTES; /* 17 */
    for (u32 i = 2; i < PACKET_COUNT; ++i) lens[i] = 4u;
    lens[PACKET_COUNT] = 0u;

    u8 *pkt = mock_sensor_resource + WINDOW_LIST + WINDOW_OFFSET + START_OFFSET;
    *(unsigned short *)(pkt) = STOCK_START;
    *(unsigned short *)(pkt + 2) = STOCK_HEIGHT;
    mock_sensor_packet_ptr = (u32)(uintptr_t)pkt;

    /* Readout row */
    u8 *row = mock_sensor_resource + READOUT_ROW;
    *(u32 *)(row) = 0x00100014u;
    *(unsigned short *)(row + 4) = RECEIVE_WIDTH;
    *(unsigned short *)(row + 6) = STOCK_HEIGHT;

    /* Sync row */
    u8 *srow = mock_sensor_resource + SYNC_ROW;
    *(unsigned short *)(srow + 0x12) = 2780u;
    *(unsigned short *)(srow + 0x14) = RECEIVE_WIDTH;
    *(unsigned short *)(srow + 0x16) = 20u;
    *(unsigned short *)(srow + SYNC_OFFSET) = STOCK_ORIGIN;
    *(unsigned short *)(srow + SYNC_HEIGHT_OFFSET) = STOCK_HEIGHT;
}

/* ==== TEST 1 (Item 3): live_output MUST D-Cache invalidate DMA-written SPS in 0x14426 ring ==== */
Z72_TEST(test_03_live_output_sps_dcache_invalidate)
{
    reset_og();
    mock_page_table_attr = 0x14426u; /* WB-WA cached DMA ring */
    live_codec_active = 1u;
    live_codec_configured = 1u;
    live_sps_size = 0u;

    /* Two ring banks inside mock_sps_ring_dram */
    u32 bank0 = (u32)(uintptr_t)mock_sps_ring_dram;
    u32 bank1 = bank0 + 2048u;
    mock_live_output_ring[0] = bank0;
    mock_live_output_ring[1] = 2048u;
    mock_live_output_ring[2] = bank1;
    mock_live_output_ring[3] = 2048u;

    /* Unaligned wrapped SPS: 12 bytes at bank0+60 (crosses 64B line!), 10 bytes at bank1+2 */
    const u8 clip1_sps[22] = {
        0x00,0x00,0x00,0x01, 0x67,0x64,0x00,0x32, 0xaa,0x11,0x22,0x33,
        0x44,0x55,0x66,0x77, 0x88,0x99,0xaa,0xbb, 0xcc,0xdd
    };
    const u8 clip2_sps[22] = {
        0x00,0x00,0x00,0x01, 0x67,0x64,0x00,0x33, 0xde,0xad,0xbe,0xef,
        0x10,0x20,0x30,0x40, 0x50,0x60,0x70,0x80, 0x90,0xa0
    };
    /* Stale CPU cache holds Clip #1; backing DRAM holds fresh Clip #2 written by encoder DMA */
    memcpy(mock_sps_ring_cache + 60u, clip1_sps, 12u);
    memcpy(mock_sps_ring_cache + 2048u + 2u, clip1_sps + 12u, 10u);
    memcpy(mock_sps_ring_dram + 60u, clip2_sps, 12u);
    memcpy(mock_sps_ring_dram + 2048u + 2u, clip2_sps + 12u, 10u);
    memset(mock_sps_line_valid, 1, sizeof(mock_sps_line_valid));

    memset(mock_live_output_bundle, 0, sizeof(mock_live_output_bundle));
    mock_live_output_bundle[0x3ccu / 4u] = 1u;
    mock_live_output_bundle[0x3d0u / 4u] = bank0 + 60u;
    mock_live_output_bundle[0x3d4u / 4u] = 12u;
    mock_live_output_bundle[0x3d8u / 4u] = bank1 + 2u;
    mock_live_output_bundle[0x3dcu / 4u] = 10u;

    live_output(0x420c0003u, LIVE_OUTPUT_BUNDLE);

    /* Must have invalidated EVERY byte of both (first,12) and (second,10) spans */
    Z72_ASSERT_CACHE_COVERED(Z72_CACHE_OP_INVALIDATE, bank0 + 60u, 12u, 32u);
    Z72_ASSERT_CACHE_COVERED(Z72_CACHE_OP_INVALIDATE, bank1 + 2u, 10u, 32u);
    Z72_ASSERT_EQ(live_sps_size, 22u);
    Z72_ASSERT_MEM_EQ(live_sps, clip2_sps, 22u);

    /* Verify og_mux_header matches Clip #2 SPS and writes 2058x1372 into tkhd & avc1! */
    memset(mock_mux_buf, 0, sizeof(mock_mux_buf));
    u32 work = (u32)(uintptr_t)mock_mux_buf;
    u32 ctx = work + LIVE_MUX_OFFSET;
    u32 entry = ctx + 0x500u;
    mock_live_mux_work[0] = work;
    mock_live_mux_work[1] = sizeof(mock_mux_buf);
    *(u32 *)(mock_mux_buf + LIVE_MUX_OFFSET + 0x1f0u) = entry;
    *(u32 *)(mock_mux_buf + LIVE_MUX_OFFSET + 0x464u) = 1u;
    *(u32 *)(mock_mux_buf + LIVE_MUX_OFFSET + 0x430u) = ENC_WIDTH;
    *(u32 *)(mock_mux_buf + LIVE_MUX_OFFSET + 0x434u) = ENC_HEIGHT;

    /* Build minimal avc1 + avcC containing Clip #2 SPS (18 bytes after 4-byte start code) */
    u8 *avc1 = mock_mux_buf + LIVE_MUX_OFFSET + 0x500u;
    u32 avcc_len = 16u + 18u;
    u32 total_len = 0x56u + avcc_len;
    avc1[0] = (u8)(total_len >> 24); avc1[1] = (u8)(total_len >> 16);
    avc1[2] = (u8)(total_len >> 8);  avc1[3] = (u8)total_len;
    avc1[4] = 'a'; avc1[5] = 'v'; avc1[6] = 'c'; avc1[7] = '1';
    avc1[0x20] = (u8)(ENC_WIDTH >> 8);  avc1[0x21] = (u8)ENC_WIDTH;
    avc1[0x22] = (u8)(ENC_HEIGHT >> 8); avc1[0x23] = (u8)ENC_HEIGHT;
    u8 *avcc = avc1 + 0x56u;
    avcc[0] = (u8)(avcc_len >> 24); avcc[1] = (u8)(avcc_len >> 16);
    avcc[2] = (u8)(avcc_len >> 8);  avcc[3] = (u8)avcc_len;
    avcc[4] = 'a'; avcc[5] = 'v'; avcc[6] = 'c'; avcc[7] = 'C';
    avcc[8] = 1u; avcc[13] = 0xe1u;
    avcc[14] = 0u; avcc[15] = 18u;
    memcpy(avcc + 16u, clip2_sps + 4u, 18u);

    og_mux_header(ctx);
    Z72_ASSERT_EQ(*(u32 *)(mock_mux_buf + LIVE_MUX_OFFSET + 0x430u), (u32)LIVE_W);
    Z72_ASSERT_EQ(*(u32 *)(mock_mux_buf + LIVE_MUX_OFFSET + 0x434u), (u32)LIVE_H);
    Z72_ASSERT_EQ(live_be16(entry + 0x20u), (u32)LIVE_W);
    Z72_ASSERT_EQ(live_be16(entry + 0x22u), (u32)LIVE_H);
}

/* ==== TEST 2 (Item 4): Partial sensor transfer failure must clear wide_input & unwind to IDLE ==== */
Z72_TEST(test_04_send_window_partial_transfer_unwinds)
{
    reset_og();
    setup_sensor_profile_and_resource();

    /* Arm Open Gate (claims Z72_MOVIE_OPEN_GATE, installs 16 hooks, allocates buffers) */
    Z72_ASSERT_EQ(arm_expand(OG_25), 1);
    Z72_ASSERT_EQ(z72_movie_mode_claimed(Z72_MOVIE_OPEN_GATE), 1);
    Z72_ASSERT_GT(mock_og_live_allocs, 0u);
    for (u32 i = 0; i < sizeof(hooks) / sizeof(hooks[0]); ++i)
        Z72_ASSERT_EQ(mock_hook_slots[i].value, hooks[i].hook);

    /* Enter STARTING and simulate SPI packet #5 failure inside send_window() */
    state = STARTING;
    wait_ok = 1;
    mock_fail_spi_packet = 5;
    Z72_ASSERT_EQ(profile(), 1);
    Z72_ASSERT_EQ(four_slots(), 1);
    Z72_ASSERT_EQ(geometry(), (u32)STOCK_VIEW);
    Z72_ASSERT_EQ(packet_address(), mock_resource_base + WINDOW_LIST + WINDOW_OFFSET + START_OFFSET);
    Z72_ASSERT_EQ(stock_readout_row(mock_resource_base + READOUT_ROW), 1);
    Z72_ASSERT_EQ(stock_sync_row(mock_resource_base + SYNC_ROW), 1);
    u32 rc = normal_start(0u);
    Z72_ASSERT_GT(mock_spi_packets_sent, 0u);
    Z72_ASSERT_NE(rc, 0u);
    Z72_ASSERT_EQ(state, (u32)DECLINED);
    Z72_ASSERT_EQ(wide_input, 0u);
    Z72_ASSERT_EQ(geometry(), (u32)STOCK_VIEW);

    /* Now worker() MUST unwind DECLINED -> IDLE, uninstall all 16 hooks, free buffers & release mode! */
    worker_stop = 0;
    mock_sleep_calls = 0;
    worker(0);
    Z72_ASSERT_EQ(state, (u32)IDLE);
    Z72_ASSERT_EQ(mock_og_live_allocs, 0u);
    Z72_ASSERT_EQ(z72_movie_mode_claimed(Z72_MOVIE_OPEN_GATE), 0);
    for (u32 i = 0; i < sizeof(hooks) / sizeof(hooks[0]); ++i)
        Z72_ASSERT_EQ(mock_hook_slots[i].value, hooks[i].native);
}

/* ==== TEST 3 (Item 7B NOT-A-BUG proof): Raster lock release prevents deadlock while timeout quarantines slot ==== */
Z72_TEST(test_07b_raster_timeout_lock_release_and_quarantine)
{
    reset_og();
    /* Prepare 3 recording slots and set up active ISP ring & recording state */
    Z72_ASSERT_EQ(og_record_prepare(OG_50), 1);
    Z72_ASSERT_GE(og_record_count, 2u);
    og_active_choice = OG_50;
    raw_kept = 1;
    mock_movie_phase = 1;
    mock_encoder_phase = 1;
    mock_capture_type_byte = RAW_TYPE;
    mock_geometry_ctrl = 2u;
    mock_front_height = TEST_HEIGHT << 16;
    mock_scaler_height = TEST_HEIGHT << 16;
    mock_scaler_width = RAW_WIDTH << 16;
    mock_scaler_output = RAW_TEST;
    mock_dma_format = RAW_FORMAT;
    mock_dma_width = RAW_WIDTH << 16;
    mock_dma_height = RAW_TEST << 16;
    mock_preview_words[8u / 4u] = RAW_STRIDE;
    ((u8 *)mock_sensor_mode_words)[0] = FX_HD_SENSOR_MODE;
    ((u8 *)mock_sensor_mode_words)[0x5a] = (u8)og_rates[OG_50].sensor;
    mock_sensor_period = og_rates[OG_50].period;
    mock_sensor_mode_words[0x94u / 4u] = og_rates[OG_50].lines;
    *(unsigned short *)((u8 *)mock_sensor_mode_words + 0x9cu) = 499u;

    /* Activate ISP ring so paired Y+UV path runs */
    u32 src = MIPU_RING_BASE;
    og_isp_ring_armed = 1u;
    mipu_active = 1u;
    mipu_slot_count = RAW_SLOT_COUNT;
    mipu_slot_stride = MIPU_RING_STRIDE;
    og_isp_ordered_writes = RAW_SLOT_COUNT;
    og_isp_slot_started[0] = mock_clock_us_val - 2000u;
    og_isp_written[0] = 1u;
    mock_isp_writer_readback = MIPU_RING_BASE + MIPU_RING_STRIDE;

    /* Inject UV plane timeout while Y plane completes */
    mock_raster_timeout_y = 0;
    mock_raster_timeout_uv = 1;
    u32 deadline_us = mock_clock_us_val + 5000u;
    Z72_ASSERT_EQ(og_record_copy(0, src, deadline_us), 0);

    /* Proof 1: Both RASTER_LOCK & OG_RASTER_UV_LOCK are released (zero deadlock for other FIFO clients!) */
    Z72_ASSERT_EQ(mock_raster_lock_held, 0);
    Z72_ASSERT_EQ(mock_raster_uv_lock_held, 0);
    Z72_ASSERT_EQ(fn_try_lock(RASTER_LOCK, 0), 1);
    fn_unlock(RASTER_LOCK);
    Z72_ASSERT_EQ(fn_try_lock(OG_RASTER_UV_LOCK, 0), 1);
    fn_unlock(OG_RASTER_UV_LOCK);

    /* Proof 2: Open Gate quarantines its own descriptors & slot until late callback arrives */
    Z72_ASSERT_EQ(og_record_timeout, 1u);
    Z72_ASSERT_EQ(og_raster_pair_pending, (u32)OG_RASTER_UV_BITS);
    u32 submits_before = mock_raster_primary_submits + mock_raster_uv_submits;
    Z72_ASSERT_EQ(og_record_copy(1, src, mock_clock_us_val + 5000u), 0);
    Z72_ASSERT_EQ(mock_raster_primary_submits + mock_raster_uv_submits, submits_before);

    /* Proof 3: og_record_discard retains slot 0 in og_record_retired_slot & arm_expand rejects re-arm */
    og_record_discard();
    Z72_ASSERT_EQ(og_record_retired_slot, 1u);
    Z72_ASSERT_EQ(mock_og_live_allocs, 1u);
    Z72_ASSERT_EQ(arm_expand(OG_50), 0);

    /* Proof 4: Late UV callback arrives -> og_record_reap_copy frees slot 0 & clears timeout */
    og_raster_uv_complete(OG_RASTER_UV_SUCCESS, 0);
    Z72_ASSERT_EQ(og_record_reap_copy(), 1);
    Z72_ASSERT_EQ(og_record_timeout, 0u);
    Z72_ASSERT_EQ(og_record_retired_slot, 0u);
    Z72_ASSERT_EQ(mock_og_live_allocs, 0u);
}

/* ==== TEST 4 (Item 9): Open Gate worker 0 Hz in IDLE and during C-series bursts ==== */
Z72_TEST(test_09_open_gate_worker_0hz_idle_and_burst)
{
    reset_og();
    /* Initialize worker wake via start_worker() */
    Z72_ASSERT_EQ(start_worker(), 1);

    /* 1) IDLE / Photo mode: must block with Z72_WAKE_FOREVER (0 polling sleeps!) */
    state = IDLE;
    mock_shooting_mode = 0;
    worker_stop = 0;
    mock_sleep_calls = 0;
    mock_wait_forever_calls = 0;
    worker(0);
    Z72_ASSERT_EQ(mock_sleep_calls, 0u);
    Z72_ASSERT_GT(mock_wait_forever_calls, 0u);

    /* 2) C-series burst (OG_C60, WIDE + live_codec_active=1): og_full_offer never called -> 0 Hz! */
    state = WIDE;
    og_active_choice = OG_C60;
    live_codec_active = 1u;
    og_full_disabled = 0u;
    og_full_job = OG_FULL_IDLE;
    worker_stop = 0;
    mock_sleep_calls = 0;
    mock_wait_forever_calls = 0;
    worker(0);
    Z72_ASSERT_EQ(mock_sleep_calls, 0u);
    Z72_ASSERT_GT(mock_wait_forever_calls, 0u);
}

/* ==== TEST 5 (Item 10): Direct og_full_publish (0 memcpy, 0 pre-invalidate, bit-exact) + !updated safety ==== */
Z72_TEST(test_10_open_gate_full_preview_direct_and_not_updated_safety)
{
    reset_og();
    /* Fill tile 0 with deterministic pattern */
    for (u32 i = 0; i < OG_FULL_TILE_WORDS * OG_FULL_TILE_Y; ++i)
        og_full_tiles[0].y[i] = 0x11223344u ^ (i * 0x01030507u);
    for (u32 i = 0; i < OG_FULL_TILE_WORDS * OG_FULL_TILE_UV; ++i)
        og_full_tiles[0].uv[i] = 0x55667788u ^ (i * 0x02040608u);

    u8 *slot0 = mock_body_arena_mem;
    u32 dst_y = (u32)(uintptr_t)slot0;
    u32 dst_uv = dst_y + OG_FULL_UV;

    /* Run og_full_publish for Y (682 rows) and UV (341 rows) */
    mock_memcpy_calls = 0;
    mock_dcache_inv_calls = 0;
    mock_dcache_clean_calls = 0;
    mock_clean_min = 0xffffffffu; mock_clean_max = 0u; mock_clean_total = 0u;
    z72_mock_cache_reset();

    og_full_publish(dst_y, og_full_tiles[0].y, OG_FULL_H, 0);
    og_full_publish(dst_uv, og_full_tiles[0].uv, OG_FULL_H / 2u, 1);

    /* Must execute ZERO memcpy calls and ZERO pre-overwrite dcache invalidate calls! */
    Z72_ASSERT_EQ(mock_memcpy_calls, 0u);
    Z72_ASSERT_EQ(mock_dcache_inv_calls, 0u);
    Z72_ASSERT_GT(mock_dcache_clean_calls, 0u);
    Z72_ASSERT_EQ(mock_clean_total, OG_FULL_W * OG_FULL_H + OG_FULL_W * (OG_FULL_H / 2u));

    /* Verify bit-exact Y expansion across all 682 rows (including first & last row pairs) */
    for (u32 row = 0; row < OG_FULL_H; row += 2u) {
        const u32 *in = og_full_tiles[0].y + (row / 2u) * OG_FULL_TILE_WORDS;
        const u32 *r0 = (const u32 *)(slot0 + row * OG_FULL_W);
        const u32 *r1 = (const u32 *)(slot0 + (row + 1u) * OG_FULL_W);
        for (u32 x = 0; x < OG_FULL_TILE_WORDS; ++x) {
            u32 y = in[x];
            u32 low = (y & 0xffu) | ((y & 0xff00u) << 8);
            u32 high = ((y >> 16) & 0xffu) | ((y >> 8) & 0xff0000u);
            u32 e0 = low | (low << 8), e1 = high | (high << 8);
            Z72_ASSERT_EQ(r0[2u * x], e0);
            Z72_ASSERT_EQ(r0[2u * x + 1u], e1);
            Z72_ASSERT_EQ(r1[2u * x], e0);
            Z72_ASSERT_EQ(r1[2u * x + 1u], e1);
        }
    }
    /* Verify bit-exact UV expansion across all 341 rows (including final odd row 340!) */
    for (u32 row = 0; row < OG_FULL_H / 2u; row += 2u) {
        const u32 *in = og_full_tiles[0].uv + (row / 2u) * OG_FULL_TILE_WORDS;
        const u32 *r0 = (const u32 *)(slot0 + OG_FULL_UV + row * OG_FULL_W);
        for (u32 x = 0; x < OG_FULL_TILE_WORDS; ++x) {
            u32 uv = in[x];
            u32 e0 = (uv & 0xffffu) | (uv << 16);
            u32 e1 = (uv >> 16) | (uv & 0xffff0000u);
            Z72_ASSERT_EQ(r0[2u * x], e0);
            Z72_ASSERT_EQ(r0[2u * x + 1u], e1);
            if (row + 1u < OG_FULL_H / 2u) {
                const u32 *r1 = (const u32 *)(slot0 + OG_FULL_UV + (row + 1u) * OG_FULL_W);
                Z72_ASSERT_EQ(r1[2u * x], e0);
                Z72_ASSERT_EQ(r1[2u * x + 1u], e1);
            }
        }
    }

    /* Verify !updated safety: Graph 9 rotates to slot 1 and overwrites it with 16:9 cropped data (0xee).
     * og_full_display_ready MUST still publish front tile into slot 1 so LCD doesn't show torn 16:9/3:2! */
    u8 *slot1 = mock_body_arena_mem + OG_FULL_SLOT;
    memset(slot1, 0xee, OG_FULL_W * 576u);

    mock_body_arena_desc[0] = mock_body_handle;
    mock_body_arena_desc[1] = (u32)(uintptr_t)mock_body_arena_mem;
    mock_body_arena_desc[2] = 2u * OG_FULL_SLOT;
    mock_body_arena_desc[3] = OG_FULL_SLOT;
    mock_body_arena_desc[4] = 2u;
    mock_body_table_entry = (u32)(uintptr_t)mock_body_arena_desc;

    raw_kept = 1;
    mock_movie_phase = 1;
    mock_encoder_phase = 1;
    mock_capture_type_byte = RAW_TYPE;
    mock_geometry_ctrl = 2u;
    mock_front_height = TEST_HEIGHT << 16;
    mock_scaler_height = TEST_HEIGHT << 16;
    mock_scaler_width = RAW_WIDTH << 16;
    mock_scaler_output = RAW_TEST;
    mock_dma_format = RAW_FORMAT;
    mock_dma_width = RAW_WIDTH << 16;
    mock_dma_height = RAW_TEST << 16;
    mock_preview_words[8u / 4u] = RAW_STRIDE;
    ((u8 *)mock_sensor_mode_words)[0] = FX_HD_SENSOR_MODE;
    ((u8 *)mock_sensor_mode_words)[0x5a] = (u8)og_rates[OG_25].sensor;
    mock_sensor_period = og_rates[OG_25].period;
    mock_sensor_mode_words[0x94u / 4u] = og_rates[OG_25].lines;
    *(unsigned short *)((u8 *)mock_sensor_mode_words + 0x9cu) = 499u;

    memset(mock_full_work_struct, 0, sizeof(mock_full_work_struct));
    memset(mock_full_body_desc, 0, sizeof(mock_full_body_desc));
    mock_full_work_struct[8u / 4u] = 42u;
    mock_full_work_struct[0x9cu / 4u] = (u32)(uintptr_t)mock_full_body_desc;
    mock_full_work_struct[0x144u / 4u] = (u32)(uintptr_t)mock_full_capture_desc;
    *(unsigned short *)((u8 *)mock_full_body_desc + 0x18u) = 2u;
    *(unsigned short *)((u8 *)mock_full_body_desc + 0x1au) = OG_FULL_W;
    *(unsigned short *)((u8 *)mock_full_body_desc + 0x1cu) = OG_FULL_W;
    *(unsigned short *)((u8 *)mock_full_body_desc + 0x1eu) = OG_FULL_W;
    *(unsigned short *)((u8 *)mock_full_body_desc + 0x22u) = OG_FULL_W;
    *(unsigned short *)((u8 *)mock_full_body_desc + 0x24u) = 576u;
    mock_full_body_desc[0x2cu / 4u] = (u32)(uintptr_t)slot1;
    mock_full_body_desc[0x30u / 4u] = (u32)(uintptr_t)slot1 + OG_FULL_UV;

    og_full_front = 1u;
    og_full_job = OG_FULL_IDLE; /* !updated! */
    og_full_work = (u32)(uintptr_t)mock_full_work_struct;
    og_full_request = 42u;
    Z72_ASSERT_EQ(og_full_display_ready((u32)(uintptr_t)mock_full_work_struct), 1);
    /* Slot 1 MUST now contain expanded front tile (NOT 0xeeeeeeee cropped 16:9 garbage!) */
    Z72_ASSERT_NE(*(u32 *)slot1, 0xeeeeeeeeu);
    Z72_ASSERT_EQ(*(u32 *)slot1, *(u32 *)slot0);
}

Z72_TEST(test_og_after_live_mode_icons_wakes)
{
    reset_og();
    mock_ui_screen = 0xb1821b1cu;
    mock_menu_raster = 0u;
    deadline = 0u;
    state = PRIME;
    og_after_live();
    Z72_ASSERT_NE(deadline, 0u);

    deadline = 0u;
    state = SUSPENDED;
    og_stock_requested = 0u;
    og_active_choice = 0u;
    og_after_live();
    Z72_ASSERT_EQ(og_stock_requested, 1u);

    deadline = 0u;
    og_stock_requested = 0u;
    state = IDLE;
}

static int mock_og_reoffer_enabled;
static u32 mock_og_reoffer_iters;
static u32 mock_og_reoffer_limit;
static void mock_after_og_full_process(void)
{
    if (!mock_og_reoffer_enabled) return;
    ++mock_og_reoffer_iters;
    mock_clock_us_val += OG_FULL_SCALE_US;
    if (mock_og_reoffer_iters >= mock_og_reoffer_limit) {
        worker_stop = 1;
    }
    og_full_pin = 1u;
    og_full_job = OG_FULL_OFFERED;
}

Z72_TEST(test_og_50p_worker_priority_and_yield)
{
    reset_og();
    /* Part A: Verify start_worker() drops inherited 0x10005 (AUTOOP) prio 12 to 30 on Core 2. */
    mock_task_template[0] = 1u;
    mock_task_template[1] = 12u;
    worker_running = 0u;
    task_control[0] = 0u;
    Z72_ASSERT_EQ(start_worker(), 1);
    Z72_ASSERT_EQ(task_descriptor[0], 2u);
    Z72_ASSERT_EQ(task_descriptor[1], 30u);

    /* Part B: Simulate saturated 50p preview scaling with back-to-back OG_FULL_OFFERED frames. */
    u32 choice_50p = 0u;
    for (u32 c = 0; c < 16u; ++c) {
        if (og_high_rate(c)) { choice_50p = c; break; }
    }
    Z72_ASSERT_EQ(og_high_rate(choice_50p), 1);
    state = WIDE;
    og_active_choice = choice_50p;
    og_record_count = 2u;
    og_record_pool_first = 2u;
    mock_movie_phase = 1u;
    mock_encoder_phase = 1u;
    og_full_disabled = 0u;
    og_full_pin = 1u;
    og_full_job = OG_FULL_OFFERED;
    mock_sleep_calls = 0u;
    mock_wait_forever_calls = 0u;
    mock_wait_timed_calls = 0u;
    mock_og_reoffer_iters = 0u;
    mock_og_reoffer_limit = 5u;
    mock_og_reoffer_enabled = 1;
    worker_stop = 0;

    worker(0);

    mock_og_reoffer_enabled = 0;
    Z72_ASSERT_EQ(mock_og_reoffer_iters, 5u);
    Z72_ASSERT_GE(mock_sleep_calls, 4u);
    Z72_ASSERT_EQ(og_full_disabled, 0u);
    reset_og();
}

int main(void)
{
    Z72_RUN(test_03_live_output_sps_dcache_invalidate);
    Z72_RUN(test_04_send_window_partial_transfer_unwinds);
    Z72_RUN(test_07b_raster_timeout_lock_release_and_quarantine);
    Z72_RUN(test_09_open_gate_worker_0hz_idle_and_burst);
    Z72_RUN(test_10_open_gate_full_preview_direct_and_not_updated_safety);
    Z72_RUN(test_og_after_live_mode_icons_wakes);
    Z72_RUN(test_og_50p_worker_priority_and_yield);
    return z72_test_summary();
}
