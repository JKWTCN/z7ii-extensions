/* SPDX-License-Identifier: MIT */
/* Host C test harness executing real extensions/plugins/movie_nlog + sdk/movie/movie_capture.c. */
#include "z72.h"
#include "z72_test.h"

typedef z72_u32 u32;
typedef unsigned char u8;

static void *harness_call(u32 address);
static void *harness_mem(u32 address);
static volatile int worker_stop;

/* ---- Pre-include mocks for SDK headers ---- */
#define Z72_PHOTO_CAPTURE_STATE_H
static int mock_powering_off;
static int z72_photo_powering_off(void) { return mock_powering_off; }

#define Z72_RAW_INPUT_H
#define Z72_INLINE_CALL_H
enum z72_inline_result { Z72_INLINE_BUSY = 0, Z72_INLINE_READY = 1, Z72_INLINE_MISMATCH = 2 };
struct z72_inline_site { z72_u32 site, original, continuation, island; };

static int mock_inline_installed[32];
static int mock_fail_restore_index = -1;
static int mock_fail_install_index = -1;
static int mock_raw_input_ok = 1;

static enum z72_inline_result z72_raw_input_install(void)
{
    return mock_raw_input_ok ? Z72_INLINE_READY : Z72_INLINE_BUSY;
}

static int site_index(u32 site_addr)
{
    static const u32 sites[11] = {
        0x10274550u, 0x1026916au, 0x102e4cb0u, 0x102c0b3au, 0x1026506eu,
        0x102bc24cu, 0x10268d1cu, 0x10265768u, 0x1026592cu, 0x105534eau, 0x105534feu
    };
    for (int i = 0; i < 11; ++i)
        if (sites[i] == site_addr) return i;
    return -1;
}

static enum z72_inline_result z72_inline_call_install(const struct z72_inline_site *s, z72_u32 target)
{
    (void)target;
    int idx = site_index(s->site);
    if (idx >= 0 && idx == mock_fail_install_index) return Z72_INLINE_BUSY;
    if (idx >= 0) mock_inline_installed[idx] = 1;
    return Z72_INLINE_READY;
}

static enum z72_inline_result z72_inline_call_restore(const struct z72_inline_site *s, z72_u32 target)
{
    (void)target;
    int idx = site_index(s->site);
    if (idx >= 0 && idx == mock_fail_restore_index) return Z72_INLINE_BUSY;
    if (idx >= 0) mock_inline_installed[idx] = 0;
    return Z72_INLINE_READY;
}

#define Z72_NATIVE_TASK_H
static unsigned char mock_task_template[28] = {1};
static const unsigned char *z72_native_task_template(void) { return mock_task_template; }

#define Z72_WORK_BUFFER_H
struct z72_buffer { void *data; z72_u32 bytes; z72_u32 pool; };
static u32 mock_alloc_count;
static u32 mock_release_count;
static u32 mock_live_allocs;
static unsigned char mock_frame_pool[128 * 1024]; /* small host backing for PCM_OFFSET/frame */
static unsigned char mock_pkt_pool[4][4096];
static u32 mock_pkt_next;

static int z72_buffer_acquire_local(struct z72_buffer *b, z72_u32 bytes, z72_u32 align, z72_u32 flags)
{
    (void)align; (void)flags;
    if (b->data) return 1;
    /* Give frame buffer an offset-safe host pointer, packets distinct slots. */
    if (bytes > 6u * 1024u * 1024u) {
        /* Frame or packet buffer: allocate small host proxy when needed */
        b->data = mock_frame_pool;
    } else {
        b->data = mock_pkt_pool[mock_pkt_next++ & 3u];
    }
    b->bytes = bytes;
    b->pool = 1;
    ++mock_alloc_count;
    ++mock_live_allocs;
    return 1;
}
static int z72_buffer_acquire_native(struct z72_buffer *b, z72_u32 bytes, z72_u32 align, z72_u32 pool, z72_u32 reserve)
{
    (void)pool; (void)reserve;
    return z72_buffer_acquire_local(b, bytes, align, 0);
}
static void z72_buffer_release(struct z72_buffer *b)
{
    if (!b || !b->data) return;
    b->data = 0;
    b->bytes = 0;
    ++mock_release_count;
    if (mock_live_allocs) --mock_live_allocs;
}

#define Z72_EXTENSION_SETTINGS_H
struct extension_settings_file { const char *name; z72_u32 magic; int (*valid)(z72_u32); };
#define Z72_EXTENSION_SETTINGS(n, m, v) { n, m, v }
static int mock_settings_save_ok = 1;
static u32 mock_saved_value;
static int extension_settings_select(struct extension_settings_file *f) { (void)f; return -1; }
static int extension_settings_save(struct extension_settings_file *f, z72_u32 val)
{
    (void)f;
    if (!mock_settings_save_ok) return 0;
    mock_saved_value = val;
    return 1;
}

#define Z72_FRAME_PRODUCERS_H
/* Provide frame_target_slot for real movie_capture.c! */
static u32 mock_done_slot_nlog = 0x10269d37u;
static u32 mock_done_slot_hd = 0x10269d37u;
volatile z72_u32 *z72_frame_target_slot(z72_u32 slot, z72_u32 expected)
{
    (void)expected;
    if (slot == 0xb2bd0f98u) return &mock_done_slot_nlog;
    if (slot == 0xb2bcf490u) return &mock_done_slot_hd;
    return 0;
}

#define Z72_MOVIE_NLOG_COMPLETION_H
typedef void (*nlog_wait_result)(z72_u32 work, z72_u32 observed, z72_u32 expected, z72_u32 result);
enum { NLOG_DONE_SLOT = 0xb2bd0f98u, NLOG_DONE_NATIVE = 0x10269d37u };
static nlog_wait_result nlog_done_wait_sink;
static z72_u32 nlog_done_enabled;
static z72_u32 nlog_done_dispatch(z72_u32 context) { return context; }
static inline z72_u32 nlog_completion_watch_prepare(nlog_wait_result sink)
{
    nlog_done_wait_sink = sink;
    return 1;
}

#define Z72_MOVIE_OPTIONS_H
struct z72_movie_option { z72_u32 label, count, values[6]; };
struct z72_movie_options {
    const struct z72_movie_option *fields;
    z72_u32 count;
    z72_u32 (*selection)(z72_u32);
    z72_u32 (*status)(z72_u32);
    int (*save)(z72_u32, z72_u32);
};
static z72_u32 z72_movie_options_open(const struct z72_movie_options *o) { (void)o; return 0; }

#include "diagnostics.h"
void z72_diagnostics_u32(struct z72_diagnostic_log *l, const char *k, z72_u32 v) { (void)l; (void)k; (void)v; }

#define Z72_VALUE_IMAGES_H
enum { Z72_VALUE_ON = 1, Z72_VALUE_OFF = 2, Z72_VALUE_16 = 3, Z72_VALUE_NONE = 4 };
static z72_u32 z72_value_digit(z72_u32 v) { return v; }
#define Z72_VALUE_PICTURES_H
enum { Z72_PICTURE_32 = 1 };
static z72_u32 z72_value_picture_id(z72_u32 v) { return v; }

#define Z72_F2_MENU_H
static int mock_rec_down, mock_rec_edge, mock_rec_cleared;
static int z72_f2_held(z72_u32 p, z72_u32 k) { (void)p; return k == 4u ? mock_rec_down : 0; }
static int z72_f2_pressed(z72_u32 p, z72_u32 k) { (void)p; return k == 4u ? mock_rec_edge : 0; }
static void z72_f2_clear_key(z72_u32 *p, z72_u32 k) { (void)p; if (k == 4u) mock_rec_cleared = 1; }

#define Z72_CARD_SLOTS_H
#define Z72_STORAGE_OK 0x043a0080u
enum { Z72_CARD_CFB, Z72_CARD_SD };
static char mock_drive_char = 'A';
static char z72_ready_drive(z72_u32 index) { return index == (u32)(mock_drive_char == 'B') ? mock_drive_char : 0; }

/* Include real movie_nlog/capture.c (preprocessed to redirect CALL/WORD/HALF/BYTE) */
#include "nlog_capture_under_test.c"

/* ---- Simulated hardware RAM & RTOS / FS / DMA mocks ---- */
static u32 mock_graph_state;
static u32 mock_shoot_mode = 1u;
static u32 mock_top_view = 0xb1821b1cu;
static u8 mock_menu_state = 0u;
static u8 mock_playback_state = 0u;
static u8 mock_movie_phase, mock_rec_phase;
static u8 mock_primary_card;
static u8 mock_fs_type[2] = { 4, 4 }; /* 4 = exFAT, 3 = FAT32 */
static u32 mock_raster_queue_id = 1, mock_raster_mode_ok = 1, mock_raster_lock = 1;
static u32 mock_second_queue_id = 1, mock_second_mode_ok = 1, mock_second_lock = 1;
static u32 mock_nef_queue_id = 1, mock_nef_lock = 1, mock_nef_ready = 1;
static u32 mock_pcm_mutex = 1;
static u32 mock_pcm_ring[32];
static u32 mock_pcm_pool_table[4];
static unsigned char mock_pcm_pool_mem[5 * PCM_MAX] __attribute__((aligned(64)));
static u32 mock_zero_word = 0;

/* Track written PCM samples per part fd */
struct written_part {
    int fd;
    u32 bytes;
    u32 nla_packets;
    u32 pcm_pairs_written;
    u32 samples[65536];
};
static struct written_part mock_parts[8];
static int mock_next_fd = 1;
static u32 mock_pcm_mode_val = 1;
static u32 mock_tick_ms = 1000;
static int mock_nef_timeout_mode = 0;
static int mock_raster_timeout_mode = 0;
static int mock_nef_auto_complete_after_ms = -1;
static u32 mock_nef_submitted_at;
static int mock_nef_in_flight;
static u32 mock_nef_submit_count;
static u32 mock_sleep_calls;
static u32 mock_wait_forever_calls;
static u32 mock_wait_timed_calls;
static u32 mock_event_create_calls;
static u32 mock_event_set_calls;
static u32 mock_event_clear_calls;

/* Map hardware addresses to mock storage */
static void *harness_mem(u32 address)
{
    if (address == GRAPH + 4u) return &mock_graph_state;
    if (address == 0xb25519b8u) return &mock_shoot_mode;
    if (address == 0xb202f728u) return &mock_top_view;
    if (address == 0xb1824f0cu) return &mock_menu_state;
    if (address == 0xb1828174u) return &mock_playback_state;
    if (address == 0xb1811788u) return &mock_movie_phase;
    if (address == 0xb181176cu) return &mock_rec_phase;
    if (address == 0xb189dab8u) return &mock_primary_card;
    if (address == 0xb2b464c0u + 0x3au) return &mock_fs_type[0];
    if (address == 0xb2b464c0u + 136u + 0x3au) return &mock_fs_type[1];
    if (address == RASTER_QUEUE + 0x20u) return &mock_raster_queue_id;
    if (address == RASTER_MODE + 0x0cu) return &mock_raster_mode_ok;
    if (address == RASTER_MODE + 8u) return &mock_second_mode_ok;
    if (address == RASTER_LOCK) return &mock_raster_lock;
    if (address == SECOND_QUEUE + 0x20u) return &mock_second_queue_id;
    if (address == SECOND_LOCK) return &mock_second_lock;
    if (address == NEF_QUEUE + 0x20u) return &mock_nef_queue_id;
    if (address == NEF_LOCK) return &mock_nef_lock;
    if (address == 0xb1809638u) return &mock_nef_ready;
    if (address == PCM_MUTEX) return &mock_pcm_mutex;
    if (address >= PCM_RING && address < PCM_RING + sizeof(mock_pcm_ring))
        return (unsigned char *)mock_pcm_ring + (address - PCM_RING);
    if (address >= PCM_POOL && address < PCM_POOL + sizeof(mock_pcm_pool_table))
        return (unsigned char *)mock_pcm_pool_table + (address - PCM_POOL);
    /* Direct host pointers (like guard words at dst+LIMIT) */
    if (address >= (u32)(uintptr_t)mock_pkt_pool &&
        address < (u32)(uintptr_t)mock_pkt_pool + sizeof(mock_pkt_pool))
        return (void *)(uintptr_t)address;
    if (address >= (u32)(uintptr_t)mock_frame_pool &&
        address < (u32)(uintptr_t)mock_frame_pool + sizeof(mock_frame_pool))
        return (void *)(uintptr_t)address;
    if (address >= (u32)(uintptr_t)mock_pcm_pool_mem &&
        address < (u32)(uintptr_t)mock_pcm_pool_mem + sizeof(mock_pcm_pool_mem))
        return (void *)(uintptr_t)address;
    /* Guard memory for encode_plane */
    static u32 dummy_guard[1024];
    return &dummy_guard[(address >> 2) & 1023u];
}

/* Mock native calls */
static u32 fn_tick(void) { return mock_tick_ms; }

static void fn_sleep(u32 ms)
{
    ++mock_sleep_calls;
    mock_tick_ms += ms;
    if (mock_nef_in_flight && mock_nef_auto_complete_after_ms >= 0 &&
        (int)(mock_tick_ms - mock_nef_submitted_at) >= mock_nef_auto_complete_after_ms) {
        mock_nef_in_flight = 0;
        nef_desc[23] = 0;
        nef_desc[25] = PIXELS / 2u;
        nef_desc[26] = PIXELS;
        encoded(NEF_DONE, 0);
    }
    if (mock_sleep_calls >= 20u) worker_stop = 1;
}

static void fn_event_create(u32 *ev)
{
    ++mock_event_create_calls;
    *ev = (u32)z72_mock_event_create(0);
}

static void fn_event_set(u32 *ev, u32 bits)
{
    ++mock_event_set_calls;
    z72_mock_event_set((int)*ev, bits);
}

static void fn_event_clear(u32 *ev, u32 bits)
{
    ++mock_event_clear_calls;
    z72_mock_event_clear_bits((int)*ev, bits);
}

static void fn_event_wait_forever(u32 *ev, u32 bits, u32 *out)
{
    ++mock_wait_forever_calls;
    u32 got = 0;
    int rc = z72_mock_event_wait((int)*ev, bits, 1, 0, &got);
    if (out) *out = got;
    if (rc != Z72_MOCK_RTOS_E_OK) {
        /* Would block forever in idle -> exit worker loop cleanly for test! */
        worker_stop = 1;
    }
}

static int fn_event_wait_timed(u32 *ev, u32 bits, u32 *out, u32 timeout_ms)
{
    ++mock_wait_timed_calls;
    u32 got = 0;
    if (z72_mock_event_wait((int)*ev, bits, 0, 0, &got) == Z72_MOCK_RTOS_E_OK && (got & bits)) {
        if (out) *out = got;
        return 1;
    }
    if (mock_nef_in_flight && mock_nef_auto_complete_after_ms >= 0 &&
        (u32)mock_nef_auto_complete_after_ms <= timeout_ms) {
        mock_tick_ms += (u32)mock_nef_auto_complete_after_ms;
        mock_nef_in_flight = 0;
        nef_desc[23] = 0;
        nef_desc[25] = PIXELS / 2u;
        nef_desc[26] = PIXELS;
        encoded(NEF_DONE, 0);
        if (z72_mock_event_wait((int)*ev, bits, 0, 0, &got) == Z72_MOCK_RTOS_E_OK && (got & bits)) {
            if (out) *out = got;
            return 1;
        }
    }
    mock_tick_ms += timeout_ms;
    if (!mock_nef_in_flight && mock_wait_timed_calls >= 2u) worker_stop = 1;
    if (out) *out = 0;
    return 0;
}

static int fn_try_lock(u32 lock, u32 tmout) { (void)lock; (void)tmout; return 1; }
static void fn_unlock(u32 lock) { (void)lock; }
static void fn_cache(u32 a, u32 s) { (void)a; (void)s; }
static void fn_memcpy(void *d, const void *s, u32 n) { memcpy(d, s, n); }
static void fn_memclr(void *d, u32 n) { memset(d, 0, n); }
static u32 fn_get_prop(u32 id) { return id == 0x1668u ? mock_pcm_mode_val : 0; }
static int fn_task_create(void *ctrl, void (*entry)(void *), void *desc)
{
    (void)entry; (void)desc;
    ((u32 *)ctrl)[0] = 1u;
    return 0;
}
static int fn_task_start(void *ctrl) { (void)ctrl; return 0; }
static u32 fn_dir_exists(const char *p) { (void)p; return 1; }
static void fn_file_init(u32 *f, const char *p) { (void)f; (void)p; }
static u32 fn_file_open(u32 *f, u32 a, u32 b) { (void)f; (void)a; (void)b; return FILE_MISSING; }
static u32 fn_file_close(u32 *f) { (void)f; return Z72_STORAGE_OK; }

static int fn_create_file(const char *p, u32 flags)
{
    (void)p; (void)flags;
    int fd = mock_next_fd++;
    if (fd < 8) {
        memset(&mock_parts[fd], 0, sizeof(mock_parts[fd]));
        mock_parts[fd].fd = fd;
    }
    return fd;
}
static u32 fn_truncate_file(int fd, u32 a, u32 lo, u32 hi) { (void)fd; (void)a; (void)lo; (void)hi; return 0; }
static u32 fn_close_fd(int fd) { (void)fd; return 0; }
static u32 fn_write_fd(int fd, const void *data, u32 span, u32 *actual)
{
    *actual = span;
    if (fd >= 1 && fd < 8) {
        struct written_part *wp = &mock_parts[fd];
        wp->bytes += span;
        const u32 *hdr = (const u32 *)data;
        if (span >= 64 && hdr[0] == 0x31414c4eu) { /* NLA1 */
            u32 count = hdr[3];
            ++wp->nla_packets;
            for (u32 i = 0; i < count && wp->pcm_pairs_written < 65536u; ++i)
                wp->samples[wp->pcm_pairs_written++] = hdr[16u + i];
        }
    }
    return 0;
}

static void fn_submit_raster_primary(void *msg)
{
    (void)msg;
    if (!mock_raster_timeout_mode)
        raster_message.callback(RASTER_SUCCESS, 0);
}
static void fn_submit_raster_alt(void *msg)
{
    (void)msg;
    if (!mock_raster_timeout_mode)
        second_message.callback(0x42190c01u, 0);
}
static void fn_submit_nef(void *msg)
{
    (void)msg;
    ++mock_nef_submit_count;
    mock_nef_submitted_at = mock_tick_ms;
    if (mock_nef_timeout_mode) {
        mock_nef_in_flight = 1;
        return;
    }
    if (mock_nef_auto_complete_after_ms >= 0) {
        mock_nef_in_flight = 1;
        return;
    }
    nef_desc[23] = 0;
    nef_desc[25] = PIXELS / 2u;
    nef_desc[26] = PIXELS;
    encoded(NEF_DONE, 0);
}
static void fn_nop_u32(u32 a) { (void)a; }
static void fn_nop_void(void) {}
static void fn_nop_u32_ptr(u32 a, const u32 *b) { (void)a; (void)b; }
static void fn_nop_ptr(u32 *a) { if (a) *a = 0; }

static void *harness_call(u32 address)
{
    switch (address) {
    case 0x1062e59du: return (void *)fn_tick;
    case 0x103dc539u: return (void *)fn_sleep;
    case 0x10361083u: return (void *)fn_event_create;
    case 0x103610cdu: return (void *)fn_event_set;
    case 0x103610d3u: return (void *)fn_event_clear;
    case 0x103610dbu: return (void *)fn_event_wait_forever;
    case 0x10361117u: return (void *)fn_event_wait_timed;
    case 0x10360f2fu: return (void *)fn_try_lock;
    case 0x10360f13u: return (void *)fn_unlock;
    case 0x1034f9edu:
    case 0x1034fa29u: return (void *)fn_cache;
    case 0x10360facu: return (void *)fn_memcpy;
    case 0x10361035u: return (void *)fn_memclr;
    case 0x10100491u: return (void *)fn_get_prop;
    case 0x103dc46bu: return (void *)fn_task_create;
    case 0x103606dfu: return (void *)fn_task_start;
    case 0x104d3ef1u: return (void *)fn_dir_exists;
    case 0x104d3ea5u: return (void *)fn_dir_exists;
    case 0x104d3c01u: return (void *)fn_file_init;
    case 0x104d3c05u: return (void *)fn_file_open;
    case 0x104d3c91u: return (void *)fn_file_close;
    case 0x105beb2bu: return (void *)fn_create_file;
    case 0x1047102fu: return (void *)fn_truncate_file;
    case 0x105be9ddu: return (void *)fn_close_fd;
    case 0x1047109du: return (void *)fn_write_fd;
    case 0x10389f7du: return (void *)fn_submit_raster_primary;
    case 0x10389f75u: return (void *)fn_submit_raster_alt;
    case 0x103b57bdu: return (void *)fn_submit_nef;
    case 0x106533d5u: return (void *)fn_nop_u32;
    case 0x103db2c1u: return (void *)fn_nop_void;
    case 0x106cfc45u: return (void *)fn_nop_u32_ptr;
    case 0x1065fa07u: return (void *)fn_nop_ptr;
    default:
        fprintf(stderr, "Unexpected native call 0x%08x\n", address);
        abort();
    }
}

static void reset_all(void)
{
    z72_mock_rtos_reset();
    z72_movie_mode_release(Z72_MOVIE_RAW);
    z72_movie_mode_release(Z72_MOVIE_SLOW);
    z72_movie_mode_release(Z72_MOVIE_OPEN_GATE);
    z72_movie_mode_release(Z72_MOVIE_NLOG);
    memset(mock_inline_installed, 0, sizeof(mock_inline_installed));
    mock_fail_restore_index = -1;
    mock_fail_install_index = -1;
    mock_raw_input_ok = 1;
    mock_settings_save_ok = 1;
    mock_done_slot_nlog = NLOG_DONE_NATIVE;
    mock_done_slot_hd = NLOG_DONE_NATIVE;
    mock_graph_state = 0;
    mock_movie_phase = 0;
    mock_rec_phase = 0;
    mock_shoot_mode = 1u;
    mock_top_view = 0xb1821b1cu;
    mock_menu_state = 0u;
    mock_playback_state = 0u;
    mock_rec_down = 0;
    mock_rec_edge = 0;
    mock_rec_cleared = 0;
    claimed_key = 0;
    mock_primary_card = Z72_CARD_CFB;
    mock_drive_char = 'A';
    mock_fs_type[0] = 4;
    mock_fs_type[1] = 4;
    mock_next_fd = 1;
    mock_tick_ms = 1000;
    mock_nef_timeout_mode = 0;
    mock_raster_timeout_mode = 0;
    mock_nef_auto_complete_after_ms = -1;
    mock_nef_in_flight = 0;
    mock_nef_submit_count = 0;
    mock_sleep_calls = 0;
    mock_wait_forever_calls = 0;
    mock_wait_timed_calls = 0;
    mock_event_create_calls = 0;
    mock_event_set_calls = 0;
    mock_event_clear_calls = 0;
    mock_alloc_count = 0;
    mock_release_count = 0;
    mock_live_allocs = 0;
    mock_pkt_next = 0;
    worker_stop = 0;

    /* Reset module state */
    nlog_done_enabled = 0;
    active = 0;
    source_pitch = 0;
    range_active = 0;
    stage = IDLE;
    session = OFF;
    stop_reason = 0;
    encoder_pending = 0;
    terminal = 0;
    raster_event = 0;
    nef_event = 0;
    capture_wake.event = 0;
    card_wake.event = 0;
    inline_hooks_mask = 0;
    done_hooks_mask = 0;
    mode_claimed = 0;
    current = (struct part){-1, 0, 0};
    tail = (struct part){-1, 0, 0};
    file_cap = 0;
    split_choice = 0;
    memset(&producer, 0, sizeof(producer));
    memset(&writer, 0, sizeof(writer));
    memset(&frame, 0, sizeof(frame));
    memset(packets, 0, sizeof(packets));
    memset(&clip, 0, sizeof(clip));
    memset(&pcm, 0, sizeof(pcm));
}

/* ==== TEST 1 (Item 2): Partial uninstall must not deadlock N-Log, RAW & Open Gate ==== */
Z72_TEST(test_02_partial_uninstall_no_deadlock)
{
    reset_all();
    /* Enable N-Log cleanly via save_choice(NLOG_ENABLE, 0 -> ON) */
    Z72_ASSERT_EQ(save_choice(NLOG_ENABLE, 0), 1);
    Z72_ASSERT_EQ(z72_movie_mode_claimed(Z72_MOVIE_NLOG), 1);
    Z72_ASSERT_EQ(z72_movie_mode_available(Z72_MOVIE_RAW), 0);
    Z72_ASSERT_EQ(z72_movie_mode_available(Z72_MOVIE_OPEN_GATE), 0);

    /* Inject transient restore failure on inline hook #5 */
    mock_fail_restore_index = 5;
    Z72_ASSERT_EQ(save_choice(NLOG_ENABLE, 1), 0);
    /* Hook #5 is still patched, so mode MUST still be claimed */
    Z72_ASSERT_EQ(mock_inline_installed[5], 1);
    Z72_ASSERT_EQ(z72_movie_mode_claimed(Z72_MOVIE_NLOG), 1);

    /* Clear transient failure and retry turning N-Log OFF */
    mock_fail_restore_index = -1;
    Z72_ASSERT_EQ(save_choice(NLOG_ENABLE, 1), 1);

    /* All 11 inline hooks and both done-slots must be restored, and all 3 modes unlocked! */
    for (int i = 0; i < 11; ++i)
        Z72_ASSERT_EQ(mock_inline_installed[i], 0);
    Z72_ASSERT_EQ(mock_done_slot_nlog, NLOG_DONE_NATIVE);
    Z72_ASSERT_EQ(mock_done_slot_hd, NLOG_DONE_NATIVE);
    Z72_ASSERT_EQ(z72_movie_mode_claimed(Z72_MOVIE_NLOG), 0);
    Z72_ASSERT_EQ(z72_movie_mode_available(Z72_MOVIE_NLOG), 1);
    Z72_ASSERT_EQ(z72_movie_mode_available(Z72_MOVIE_RAW), 1);
    Z72_ASSERT_EQ(z72_movie_mode_available(Z72_MOVIE_OPEN_GATE), 1);
}

/* ==== TEST 2 (Item 5A): FAT32 auto-detect caps file_cap <= 0xFFFFF000 ==== */
Z72_TEST(test_05a_nlog_fat32_4gib_cap)
{
    /* FAT32 on SD card (drive 'B', index 1) with split=0 (No splitting), 1 (4GiB), 2 (8GiB) */
    for (u32 split = 0; split <= 2u; ++split) {
        reset_all();
        mock_primary_card = Z72_CARD_SD;
        mock_drive_char = 'B';
        mock_fs_type[1] = 3; /* FAT32 (!= 4) */
        split_choice = split;
        begin_recording();
        Z72_ASSERT_GT(file_cap, 0ull);
        Z72_ASSERT_LE(file_cap, 0xfffff000ull);
        close_part(&current);
        release_buffers();
    }

    /* exFAT on CFB (drive 'A', index 0) preserves unlimited and 8 GiB */
    reset_all();
    mock_primary_card = Z72_CARD_CFB;
    mock_drive_char = 'A';
    mock_fs_type[0] = 4; /* exFAT */
    split_choice = 0;
    begin_recording();
    Z72_ASSERT_EQ(file_cap, 0ull);
    close_part(&current);
    release_buffers();

    reset_all();
    mock_fs_type[0] = 4;
    split_choice = 2;
    begin_recording();
    Z72_ASSERT_EQ(file_cap, 8ull << 30);
    close_part(&current);
    release_buffers();
}

/* ==== TEST 3 (Item 5B): N-Log segment boundary never drops PCM audio ==== */
Z72_TEST(test_05b_nlog_pcm_boundary_no_audio_drop)
{
    reset_all();
    /* Point frame.data to mock_frame_pool minus PCM_OFFSET so frame.data+PCM_OFFSET == mock_frame_pool */
    frame.data = (void *)((uintptr_t)mock_frame_pool - PCM_OFFSET);

    /* Configure mock PCM pool (5 slots of PCM_MAX = 0x17760 = 96096 bytes = 24024 pairs) */
    /* Note: pcm_span requires base in [0xb7d00000, 0xbaa00000-size], so we test via
     * host-mapped pool if needed; wait: pcm_span checks address range! Let's check pcm_span in pcm.h! */
    /* Fill PCM block 0 with 4000 unique stereo pairs (16000 bytes -> NLA1 span = 16384 bytes) */
    u32 *slot0 = (u32 *)mock_pcm_pool_mem;
    for (u32 i = 0; i < 4000u; ++i) slot0[i] = 0xa5000000u + i;
    mock_pcm_pool_table[0] = (u32)(uintptr_t)mock_pcm_pool_mem;
    mock_pcm_pool_table[1] = 5u * PCM_MAX;
    mock_pcm_pool_table[2] = PCM_MAX;
    mock_pcm_pool_table[3] = 5u;

    /* Ring: head=1, valid=2 -> back=1 reads slot 0 */
    mock_pcm_ring[0] = (u32)(uintptr_t)mock_pcm_pool_mem; /* addr */
    mock_pcm_ring[1] = 4000u * 4u;                        /* bytes = 16000 */
    mock_pcm_ring[4] = 1000u;                             /* stamp == clip.first_tick */
    mock_pcm_ring[0x60u / 4u] = 1u;                       /* head */
    mock_pcm_ring[0x64u / 4u] = 2u;                       /* valid */

    clip.first_tick = 1000u;
    clip.frames = 10u; /* 10 * 1920 = 19200 pairs limit */
    mock_tick_ms = 1050u;
    pcm.mode = 1u;

    /* Set tight file_cap = 16384, tail already at 8192 bytes (only 8192 bytes free, < 16384 span!) */
    file_cap = 16384ull;
    tail.fd = fn_create_file("part0", 0);
    tail.first = 0;
    tail.bytes = 8192ull;
    current.fd = fn_create_file("part1", 0);
    current.first = 5u; /* end of tail = 5 * 1920 = 9600 pairs (> 4000 pairs) */
    current.bytes = 0ull;

    Z72_ASSERT_EQ(service_pcm(1), 1);
    /* Run one more pass if spill deferred to next call */
    if (pcm.next < 4000) Z72_ASSERT_EQ(service_pcm(1), 1);

    /* Neither part may exceed file_cap! */
    Z72_ASSERT_LE(tail.bytes, file_cap);
    Z72_ASSERT_LE(current.bytes, file_cap);

    /* Collect ALL samples written across tail (fd 1) and current (fd 2): MUST equal all 4000 pairs! */
    u32 total_pairs = mock_parts[1].pcm_pairs_written + mock_parts[2].pcm_pairs_written;
    Z72_ASSERT_EQ(total_pairs, 4000u);

    u32 idx = 0;
    for (u32 i = 0; i < mock_parts[1].pcm_pairs_written; ++i, ++idx)
        Z72_ASSERT_EQ(mock_parts[1].samples[i], 0xa5000000u + idx);
    for (u32 i = 0; i < mock_parts[2].pcm_pairs_written; ++i, ++idx)
        Z72_ASSERT_EQ(mock_parts[2].samples[i], 0xa5000000u + idx);
}

/* ==== TEST 4 (Item 7A): Late completion reaper clears encoder_pending & frees buffers ==== */
Z72_TEST(test_07a_nlog_encoder_pending_late_reaper)
{
    reset_all();
    Z72_ASSERT_EQ(save_choice(NLOG_ENABLE, 0), 1);
    Z72_ASSERT_EQ(allocate_buffers(), (u32)BUFFERS);
    Z72_ASSERT_GT(mock_live_allocs, 0u);

    /* Simulate NEF encode timeout */
    mock_nef_timeout_mode = 1;
    u32 out_bytes = 0, out_ms = 0;
    u32 rc = encode_plane(0, (u32)(uintptr_t)mock_pkt_pool[0], &out_bytes, &out_ms);
    Z72_ASSERT_EQ(rc, (u32)TIMEOUT);
    Z72_ASSERT_NE(encoder_pending, 0u);

    /* While NEF is still in flight, buffers must NOT be released and disable must be rejected */
    release_buffers();
    Z72_ASSERT_GT(mock_live_allocs, 0u);
    Z72_ASSERT_EQ(disable_capture(), 0);

    /* Now late hardware NEF callback completes! */
    mock_nef_in_flight = 0;
    encoded(NEF_DONE, 0);

    /* Trigger reap (via card_worker or disable_capture) */
    Z72_ASSERT_EQ(disable_capture(), 1);
    Z72_ASSERT_EQ(encoder_pending, 0u);
    Z72_ASSERT_EQ(mock_live_allocs, 0u);
    Z72_ASSERT_EQ(z72_movie_mode_claimed(Z72_MOVIE_NLOG), 0);
}

/* ==== TEST 5 (Item 9): 0 Hz idle workers + event-driven encode_plane ==== */
Z72_TEST(test_09_nlog_0hz_idle_and_event_encode)
{
    reset_all();
    Z72_ASSERT_EQ(save_choice(NLOG_ENABLE, 0), 1);

    /* 1) capture_worker in session == OFF must block with Z72_WAKE_FOREVER (0 polling sleeps!) */
    session = OFF;
    worker_stop = 0;
    mock_sleep_calls = 0;
    mock_wait_forever_calls = 0;
    capture_worker(0);
    Z72_ASSERT_EQ(mock_sleep_calls, 0u);
    Z72_ASSERT_GT(mock_wait_forever_calls, 0u);

    /* 2) card_worker in session == OFF must block with Z72_WAKE_FOREVER (0 polling sleeps!) */
    worker_stop = 0;
    mock_sleep_calls = 0;
    mock_wait_forever_calls = 0;
    card_worker(0);
    Z72_ASSERT_EQ(mock_sleep_calls, 0u);
    Z72_ASSERT_GT(mock_wait_forever_calls, 0u);

    /* 3) encode_plane with 20ms encode latency must use event wait (0 sleep_ms(1) polls!) */
    Z72_ASSERT_EQ(allocate_buffers(), (u32)BUFFERS);
    mock_sleep_calls = 0;
    mock_wait_timed_calls = 0;
    mock_nef_auto_complete_after_ms = 20;
    u32 out_bytes = 0, out_ms = 0;
    u32 rc = encode_plane(0, (u32)(uintptr_t)mock_pkt_pool[0], &out_bytes, &out_ms);
    Z72_ASSERT_EQ(rc, 0u);
    Z72_ASSERT_EQ(mock_sleep_calls, 0u);
    Z72_ASSERT_GT(mock_wait_timed_calls, 0u);
    release_buffers();

    /* 4) Cover capture_worker RUNNING / FLUSH and card_worker RUNNING branches */
    session = RUNNING;
    stop_reason = 0u;
    taken = 0u; issued = 0u; produced = 0u; consumed = 0u;
    clip.capacity = 2u;
    worker_stop = 0;
    capture_worker(0);
    session = FLUSH;
    worker_stop = 0;
    capture_worker(0);
    session = RUNNING;
    worker_stop = 0;
    card_worker(0);
    session = OFF;
}

Z72_TEST(test_nlog_rec_stop_during_ui_transitions)
{
    static const struct { u32 view; u8 menu; u8 pb; } cases[] = {
        { 0xb1821b1cu, 0u, 0u }, /* normal live view */
        { 0xb1821b20u, 0u, 0u }, /* non-LV top window */
        { 0xb1821b1cu, 1u, 0u }, /* menu open */
        { 0xb1821b1cu, 0u, 1u }, /* playback open */
    };
    static const u32 active_sessions[] = { OPENING, RUNNING };
    u32 pkt[4] = { 0 };

    /* While recording (OPENING or RUNNING), REC edge MUST stop and consume key in ALL UI states. */
    for (u32 s = 0; s < 2u; ++s) {
        for (u32 i = 0; i < 4u; ++i) {
            reset_all();
            nlog_done_enabled = 1u;
            session = active_sessions[s];
            mock_top_view = cases[i].view;
            mock_menu_state = cases[i].menu;
            mock_playback_state = cases[i].pb;
            mock_rec_down = 1;
            mock_rec_edge = 1;
            mock_rec_cleared = 0;
            input((u32)(uintptr_t)pkt);
            Z72_ASSERT_EQ(stop_reason, (u32)USER);
            Z72_ASSERT_EQ(claimed_key, 1);
            Z72_ASSERT_EQ(mock_rec_cleared, 1);
        }
    }

    /* While idle (OFF), non-live-view UI states must NOT start N-Log or steal REC. */
    for (u32 i = 1u; i < 4u; ++i) {
        reset_all();
        nlog_done_enabled = 1u;
        session = OFF;
        stage = WARM;
        range_active = 1u;
        mock_top_view = cases[i].view;
        mock_menu_state = cases[i].menu;
        mock_playback_state = cases[i].pb;
        mock_rec_down = 1;
        mock_rec_edge = 1;
        mock_rec_cleared = 0;
        input((u32)(uintptr_t)pkt);
        Z72_ASSERT_EQ(session, (u32)OFF);
        Z72_ASSERT_EQ(claimed_key, 0);
        Z72_ASSERT_EQ(mock_rec_cleared, 0);
    }
}

int main(void)
{
    Z72_RUN(test_02_partial_uninstall_no_deadlock);
    Z72_RUN(test_05a_nlog_fat32_4gib_cap);
    Z72_RUN(test_05b_nlog_pcm_boundary_no_audio_drop);
    Z72_RUN(test_07a_nlog_encoder_pending_late_reaper);
    Z72_RUN(test_09_nlog_0hz_idle_and_event_encode);
    Z72_RUN(test_nlog_rec_stop_during_ui_transitions);
    return z72_test_summary();
}
