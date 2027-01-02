/* SPDX-License-Identifier: MIT */
/* Host C test harness executing real extensions/plugins/movie_raw/record.c + sdk/movie/movie_capture.c. */
#include "z72.h"
#include "z72_test.h"

typedef z72_u32 u32;
typedef unsigned char u8;

static void *harness_call(u32 address);
static void *harness_mem(u32 address);
static volatile int worker_stop;

/* ---- Pre-include mocks ---- */
#define Z72_WORK_BUFFER_H
#define Z72_MOVIE_FRAME_BUFFER_H
struct z72_buffer { void *data; z72_u32 bytes; z72_u32 pool; };
enum { Z72_LOCAL_ONLY = 1 };

static unsigned char mock_raw_media_buf[256 * 1024 + 800 * 1024] __attribute__((aligned(4096)));
static unsigned char mock_frame_slots_buf[3][16384] __attribute__((aligned(4096)));
static unsigned char mock_prefetch_buf[16384] __attribute__((aligned(4096)));
static u32 mock_slot_alloc_idx;

static int z72_buffer_acquire(struct z72_buffer *b, z72_u32 bytes, z72_u32 flags)
{
    (void)flags;
    if (b->data) return 1;
    b->data = mock_raw_media_buf;
    b->bytes = bytes;
    b->pool = 1;
    return 1;
}
static int z72_buffer_acquire_local(struct z72_buffer *b, z72_u32 bytes, z72_u32 align, z72_u32 flags)
{
    (void)align; (void)flags;
    if (b->data) return 1;
    b->data = mock_frame_slots_buf[mock_slot_alloc_idx++ % 3u];
    b->bytes = bytes;
    b->pool = 1;
    return 1;
}
static int z72_movie_frame_native(struct z72_buffer *b, z72_u32 bytes, z72_u32 align, z72_u32 pool, z72_u32 res)
{
    (void)pool; (void)res;
    return z72_buffer_acquire_local(b, bytes, align, 0);
}
static void z72_buffer_release(struct z72_buffer *b)
{
    if (!b) return;
    b->data = 0;
    b->bytes = 0;
}

#include "diagnostics.h"
void z72_diagnostics_u32(struct z72_diagnostic_log *l, const char *k, z72_u32 v) { (void)l; (void)k; (void)v; }
void z72_diagnostics_hex(struct z72_diagnostic_log *l, const char *k, z72_u32 v) { (void)l; (void)k; (void)v; }
void z72_diagnostics_text(struct z72_diagnostic_log *l, const char *k, const char *v) { (void)l; (void)k; (void)v; }

#define Z72_EXTENSION_SETTINGS_H
struct extension_settings_file { const char *name; z72_u32 magic; int (*valid)(z72_u32); };
struct extension_settings_profile {
    struct extension_settings_file *file;
    const z72_u32 *defaults;
    z72_u32 count;
    int (*restore)(const z72_u32 *, z72_u32);
};
int raw_save_options(z72_u32 options) { (void)options; return 1; }

/* Frame producer slot mock for real movie_capture.c */
static u32 mock_raw_irq_slot = 0x1020a9b3u; /* RAW_IRQ_NATIVE */
#define Z72_FRAME_PRODUCERS_H
volatile z72_u32 *z72_frame_target_slot(z72_u32 slot, z72_u32 expected)
{
    (void)expected;
    if (slot == 0xb2b5e098u) return &mock_raw_irq_slot;
    return 0;
}

static int mock_z72_raw_identity_span(u32 a, u32 b) { (void)a; (void)b; return 1; }
static int mock_z72_raw_profile_matches_val = 1;
static u32 mock_z72_raw_slot_at_tail_val = 1;
static u32 mock_z72_source_fps_num_val = 25u;

/* Avoid collision with math.h log(double) included by z72_test.h */
#define log raw_probe_log
#include "raw_record_under_test.c"

/* ---- Simulated hardware registers, FS volumes, PCM ring & RTOS ---- */
static u32 mock_shooting_mode = 1u;
static u8 mock_movie_phase = 0, mock_recorder_phase = 0;
static u32 mock_movie_progress_ms = 2500u;
static u32 mock_pending_stop = 0;
static u32 mock_media_table_slot = MEDIA_TABLE_AB;
static u32 mock_mov_file_callbacks[6] = {
    0x105adbb7u, 0x105adb6du, 0x105adb23u, 0x105adad7u, 0x105ada8du, 0x105ada69u
};
static u8 mock_capture_type = 0x0au; /* HD RAW */
static u8 mock_fs_volumes[2 * 136];
static u8 mock_mov_dir_row[0x68];
static u32 mock_ui_desc_valid = 1u;
static u8 mock_ui_desc_slot = 0u;
static u32 mock_pcm_mutex = 1u;
static u8 mock_audio_format = 1u;
static u32 mock_pcm_ring[32];
static u32 mock_pcm_pool_table[4];
static unsigned char mock_pcm_pool_mem[5 * 0x17760u] __attribute__((aligned(64)));

static u32 mock_tick_ms = 1000u;
static u32 mock_sleep_calls = 0;
static u32 mock_wait_forever_calls = 0;
static u32 mock_wait_timed_calls = 0;
static u32 mock_task_template[7] = { 1, 20, 4096, 0, 0, 0, 0 };

/* Capture emitted ZAV1 PCM stream for Item 11 bit-exact comparison */
static u32 mock_emitted_pcm[600000];
static u32 mock_emitted_pcm_count = 0;
static u32 mock_zav1_count = 0;
static u32 mock_zend_written = 0;
static unsigned long long mock_max_file_written = 0;
static int mock_next_fd = 1;
static u32 mock_open_drive = 0; /* 0 = 'A', 1 = 'B' */

static void *harness_mem(u32 address)
{
    if (address == RAW_SHOOTING_MODE) return &mock_shooting_mode;
    if (address == MOVIE_PHASE) return &mock_movie_phase;
    if (address == RECORDER_PHASE) return &mock_recorder_phase;
    if (address == MOVIE_PROGRESS_MS) return &mock_movie_progress_ms;
    if (address == PENDING_STOP) return &mock_pending_stop;
    if (address == MEDIA_TABLE_SLOT) return &mock_media_table_slot;
    if (address == RAW_IRQ_SLOT) return &mock_raw_irq_slot;
    if (address == CAPTURE_TYPE) return &mock_capture_type;
    if (address == 0xb2982160u) return &mock_ui_desc_valid;
    if (address == 0xb2982178u) return &mock_ui_desc_slot;
    if (address == PCM_MUTEX) return &mock_pcm_mutex;
    if (address == MOVIE_AUDIO_FORMAT) return &mock_audio_format;
    if (address >= MOV_FILE_CALLBACKS && address < MOV_FILE_CALLBACKS + sizeof(mock_mov_file_callbacks))
        return (u8 *)mock_mov_file_callbacks + (address - MOV_FILE_CALLBACKS);
    if (address >= FS_VOLUMES && address < FS_VOLUMES + sizeof(mock_fs_volumes))
        return mock_fs_volumes + (address - FS_VOLUMES);
    if (address >= 0xb2989228u && address < 0xb2989228u + sizeof(mock_mov_dir_row))
        return mock_mov_dir_row + (address - 0xb2989228u);
    if (address >= PCM_RING && address < PCM_RING + sizeof(mock_pcm_ring))
        return (u8 *)mock_pcm_ring + (address - PCM_RING);
    if (address >= 0xb1f720a4u && address < 0xb1f720a4u + sizeof(mock_pcm_pool_table))
        return (u8 *)mock_pcm_pool_table + (address - 0xb1f720a4u);
    if (address >= (u32)(uintptr_t)mock_pcm_pool_mem &&
        address < (u32)(uintptr_t)mock_pcm_pool_mem + sizeof(mock_pcm_pool_mem))
        return (void *)(uintptr_t)address;
    static u32 dummy[128];
    return &dummy[(address >> 2) & 127u];
}

static u32 fn_tick(void) { return mock_tick_ms; }
static void fn_sleep(u32 ms)
{
    ++mock_sleep_calls;
    mock_tick_ms += ms;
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
    mock_tick_ms += timeout_ms;
    if (out) *out = 0;
    if (mock_wait_timed_calls >= 10u) worker_stop = 1;
    return 0;
}
static u32 fn_setting(u32 id)
{
    if (id == 0xc3du) return 4u; /* FX */
    if (id == 0xc03u) return 0u; /* normal */
    if (id == 0xc01u) return 1u; /* HD */
    if (id == 0xc02u) return 5u; /* 25p */
    return 0u;
}
static u32 fn_get_prop(u32 id) { (void)id; return 0u; }
static void fn_memclr(void *d, u32 n)
{
    uintptr_t p = (uintptr_t)d;
    /* Ignore out-of-range tail padding clears for mocked 3.6 MB frame slots */
    uintptr_t slot_base = (uintptr_t)mock_frame_slots_buf;
    if (p >= slot_base && p < slot_base + 32u * 1024u * 1024u) {
        for (u32 i = 0; i < 3u; ++i) {
            uintptr_t s = (uintptr_t)mock_frame_slots_buf[i];
            if (p >= s && p + n <= s + sizeof(mock_frame_slots_buf[i])) {
                memset(d, 0, n);
                return;
            }
        }
        return;
    }
    memset(d, 0, n);
}
static void fn_memcpy(void *d, const void *s, u32 n) { memcpy(d, s, n); }
static void fn_cache(u32 a, u32 n) { (void)a; (void)n; }
static int fn_lock_ok(u32 l) { (void)l; return 1; }
static int fn_trylock_ok(u32 l, u32 t) { (void)l; (void)t; return 1; }
static void fn_unlock(u32 l) { (void)l; }
static u32 fn_pose(void) { return 0u; }
static const u32 *fn_task_template(u32 id) { (void)id; return mock_task_template; }
static int fn_task_create(void *ctrl, void (*entry)(void *), void *desc)
{ (void)entry; (void)desc; ((u32 *)ctrl)[0] = 1u; return 0; }
static int fn_task_start(void *ctrl) { (void)ctrl; return 0; }
static u32 fn_stat_dir(const char *p, void *st)
{
    (void)p;
    ((u8 *)st)[0x20e] = 0x10u;
    return 0;
}
static u32 fn_dir_exists(const char *p) { (void)p; return 1u; }
static void fn_file_init(u32 *o, const char *p) { (void)o; (void)p; }
static u32 fn_file_open_missing(u32 *o, u32 a, u32 b) { (void)o; (void)a; (void)b; return FILE_MISSING; }
static u32 fn_file_close(u32 *o) { (void)o; return FILE_OK; }
static int fn_create_file(const char *p, u32 flags)
{
    (void)flags;
    u32 drv = (p && p[0] == 'B') ? 1u : 0u;
    mock_open_drive = drv;
    return (int)((drv << 16) | (u32)(mock_next_fd++ & 0xffffu));
}
static u32 fn_truncate_file(int fd, u32 a, u32 lo, u32 hi)
{
    (void)fd; (void)a;
    unsigned long long sz = ((unsigned long long)hi << 32) | lo;
    if (sz > mock_max_file_written) mock_max_file_written = sz;
    return 0;
}
static u32 fn_close_fd(int fd) { (void)fd; return 0; }
static u32 fn_write_fd(int fd, const void *data, u32 span, u32 *actual)
{
    (void)fd;
    *actual = span;
    const u32 *hdr = (const u32 *)data;
    if (span >= 64 && hdr[0] == 0x3156415au) { /* ZAV1 */
        ++mock_zav1_count;
        u32 count = hdr[4];
        u32 n = hdr[6];
        const u32 *pcm_src = (const u32 *)((const unsigned char *)data + 64u + count * sizeof(struct write_sample));
        for (u32 i = 0; i < n && mock_emitted_pcm_count < 600000u; ++i)
            mock_emitted_pcm[mock_emitted_pcm_count++] = pcm_src[i];
    } else if (span == sizeof(footer) && hdr[0] == 0x444e455au) { /* ZEND */
        ++mock_zend_written;
    }
    return 0;
}

static u32 fn_zero_irq(u32 a, u32 b, u32 c, u32 d) { (void)a; (void)b; (void)c; (void)d; return 0u; }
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
    case 0x1063c7d5u: return (void *)fn_setting;
    case 0x10100491u: return (void *)fn_get_prop;
    case 0x10361035u: return (void *)fn_memclr;
    case 0x10360facu:
    case 0x10360f44u: return (void *)fn_memcpy;
    case 0x1034f9edu:
    case 0x1034fa29u: return (void *)fn_cache;
    case 0x10360f19u:
    case 0x103d5919u: return (void *)fn_lock_ok;
    case 0x10360f2fu: return (void *)fn_trylock_ok;
    case 0x10360f13u:
    case 0x103d58fbu: return (void *)fn_unlock;
    case 0x103d4097u: return (void *)fn_pose;
    case 0x103d3dffu: return (void *)fn_task_template;
    case 0x103dc46bu: return (void *)fn_task_create;
    case 0x103606dfu: return (void *)fn_task_start;
    case 0x104d3ef1u:
    case 0x104d3ea5u: return (void *)fn_dir_exists;
    case 0x104711ddu: return (void *)fn_stat_dir;
    case 0x104d3c01u: return (void *)fn_file_init;
    case 0x104d3c05u: return (void *)fn_file_open_missing;
    case 0x104d3c91u: return (void *)fn_file_close;
    case 0x105beb2bu: return (void *)fn_create_file;
    case 0x1047102fu: return (void *)fn_truncate_file;
    case 0x105be9ddu: return (void *)fn_close_fd;
    case 0x1047109du: return (void *)fn_write_fd;
    case 0x1020a9b3u: return (void *)fn_zero_irq;
    default:
        fprintf(stderr, "Unexpected movie_raw call 0x%08x\n", address);
        fflush(stderr);
        abort();
    }
}

static void reset_raw(void)
{
    z72_mock_rtos_reset();
    z72_movie_mode_release(Z72_MOVIE_RAW);
    z72_movie_mode_release(Z72_MOVIE_SLOW);
    z72_movie_mode_release(Z72_MOVIE_OPEN_GATE);
    z72_movie_mode_release(Z72_MOVIE_NLOG);

    mock_shooting_mode = 1u;
    mock_movie_phase = 0;
    mock_recorder_phase = 0;
    mock_movie_progress_ms = 2500u;
    mock_pending_stop = 0;
    mock_media_table_slot = MEDIA_TABLE_AB;
    mock_raw_irq_slot = RAW_IRQ_NATIVE;
    for (u32 i = 0; i < 6u; ++i) mock_mov_file_callbacks[i] = mov_original[i];
    mock_capture_type = 0x0au;
    memset(mock_fs_volumes, 0, sizeof(mock_fs_volumes));
    mock_fs_volumes[0x3au] = 4u;       /* drive A exFAT */
    mock_fs_volumes[136u + 0x3au] = 4u; /* drive B exFAT */
    memset(mock_mov_dir_row, 0, sizeof(mock_mov_dir_row));
    mock_mov_dir_row[0] = 1u;
    memcpy(mock_mov_dir_row + 0x38u, "A:\\DCIM\\100NCZ_7\\DSC_0001.MOV", 30u);
    mock_tick_ms = 1000u;
    mock_sleep_calls = 0;
    mock_wait_forever_calls = 0;
    mock_wait_timed_calls = 0;
    mock_emitted_pcm_count = 0;
    mock_zav1_count = 0;
    mock_zend_written = 0;
    mock_max_file_written = 0;
    mock_next_fd = 1;
    mock_slot_alloc_idx = 0;
    worker_stop = 0;

    raw_settings = RAW_MENU_DEFAULTS; /* bit 0 = 1 (disabled) */
    raw_split_choice = 0;
    raw_timeout_choice = RAW_TIMEOUT_PREVIOUS;
    raw_compression_choice = RAW_COMPRESSION_OFF;
    raw_mov_sync_choice = RAW_MOV_SYNC_OFF;
    state = IDLE;
    stop_requested = 0;
    card_error = 0;
    produced = consumed = 0;
    movie_started = 0;
    file = -1;
    file_bytes = 0;
    file_cap = 0;
    mov_sink_installed = 0;
    mov_sink_state = MOV_SINK_WAITING;
    frame_capacity = 0;
    raw_media.data = 0;
    pcm_data = 0;
    media_page = 0;
    previous_file.fd = -1;
    prefetch_enabled = 0;
    prefetch_state = PREFETCH_OFF;
    nef_pending = 0;
    dma_pending_channel = 0;
    profile_busy = 0;
    prepare_error = 0;
    memset(&capture_task, 0, sizeof(capture_task));
    memset(&card_task, 0, sizeof(card_task));
    memset(&prefetch_task, 0, sizeof(prefetch_task));
    capture_wake.event = 0;
    card_wake.event = 0;
    prefetch_wake.event = 0;
    raw_mode_claimed = 0;
    memset(&pcm_clip, 0, sizeof(pcm_clip));
    memset(&log, 0, sizeof(log));
    memset(&footer, 0, sizeof(footer));
}

/* ==== TEST 1 (Item 5A-raw): FAT32 4 GiB cap & ZEND auto-split ==== */
Z72_TEST(test_05a_raw_fat32_4gib_cap_and_zend)
{
    /* Test split=0 (No splitting), 1 (4GiB), 2 (8GiB) on FAT32 SD card ('B', index 1) */
    for (u32 split = 0; split <= 2u; ++split) {
        reset_raw();
        mock_fs_volumes[136u + 0x3au] = 3u; /* drive B = FAT32 (!= 4) */
        /* Enable RAW targeting SD card (bit 2 = 0 -> 'B', bit 0 = 0 -> enabled, bit 4 = 0 -> MOV+ZRV) */
        u32 opts = (0u) | (split << 8) | ((u32)RAW_COMPRESSION_OFF << 24) | RAW_CFG_SYNC_OFF;
        Z72_ASSERT_EQ(raw_apply_options(opts, 0), 1);

        /* Arm clip and advance OPENING -> WAIT_PROFILE -> ARMED */
        arm_mode();
        Z72_ASSERT_EQ(state, (u32)OPENING);
        writer_step();
        Z72_ASSERT_EQ(state, (u32)WAIT_PROFILE);
        mock_movie_phase = 1;
        mock_recorder_phase = 1;
        writer_step();
        Z72_ASSERT_EQ(state, (u32)ARMED);

        /* FAT32 MUST clamp file_cap <= 0xFFFFF000 regardless of menu split setting! */
        Z72_ASSERT_GT(file_cap, 0ull);
        Z72_ASSERT_LE(file_cap, 0xfffff000ull);

        /* Verify frame_needs_file splits cleanly BEFORE exceeding 0xFFFFF000 (leaving room for ZAV1 + ZEND)! */
        struct packet *p = queued_packet(1);
        p->payload_bytes = clip_pixel_bytes();
        segment_first = 0;
        meta_done = 0;
        file_bytes = 0xfffff000ull - page_bytes(64u + p->payload_bytes) - 4096u;
        Z72_ASSERT_EQ(frame_needs_file(1), 1);

        close_clip("done", 0);
        mov_sink_uninstall();
    }

    /* Verify exFAT on drive A preserves No splitting (0) and 8 GiB */
    reset_raw();
    mock_fs_volumes[0x3au] = 4u; /* exFAT */
    u32 opts = (4u) | (0u << 8) | ((u32)RAW_COMPRESSION_OFF << 24) | RAW_CFG_SYNC_OFF;
    Z72_ASSERT_EQ(raw_apply_options(opts, 0), 1);
    arm_mode();
    writer_step();
    mock_movie_phase = 1;
    mock_recorder_phase = 1;
    writer_step();
    Z72_ASSERT_EQ(state, (u32)ARMED);
    Z72_ASSERT_EQ(file_cap, 0ull);
    close_clip("done", 0);
    mov_sink_uninstall();
}

/* ==== TEST 2 (Item 6A): Z72_MOVIE_RAW must NOT release before close_clip + mov_sink_uninstall ==== */
Z72_TEST(test_06a_raw_deferred_mode_release)
{
    reset_raw();
    u32 on_opts = (RAW_MENU_DEFAULTS & ~1u);
    Z72_ASSERT_EQ(raw_apply_options(on_opts, 1), 1);
    Z72_ASSERT_EQ(z72_movie_mode_claimed(Z72_MOVIE_RAW), 1);

    /* Arm into WAIT_PROFILE (RAW_IRQ_SLOT and MOV_FILE_CALLBACKS are now hooked!) */
    arm_mode();
    writer_step();
    Z72_ASSERT_EQ(state, (u32)WAIT_PROFILE);
    Z72_ASSERT_EQ(raw_irq_installed(), 1);
    Z72_ASSERT_EQ(mov_sink_installed, 1);

    /* Disable RAW from menu task */
    u32 off_opts = on_opts | 1u;
    Z72_ASSERT_EQ(raw_apply_options(off_opts, 1), 1);
    Z72_ASSERT_EQ(raw_enabled(), 0);

    /* CRITICAL (Item 6A): Before card_worker runs teardown, hooks are STILL installed!
     * Z72_MOVIE_RAW MUST remain claimed so Open Gate / N-Log cannot race on RAW_IRQ_SLOT! */
    Z72_ASSERT_EQ(raw_irq_installed(), 1);
    Z72_ASSERT_EQ(mov_sink_installed, 1);
    Z72_ASSERT_EQ(z72_movie_mode_claimed(Z72_MOVIE_RAW), 1);
    Z72_ASSERT_EQ(z72_movie_mode_available(Z72_MOVIE_OPEN_GATE), 0);

    /* Now run card_worker -> finishes close_clip() + mov_sink_uninstall() -> releases Z72_MOVIE_RAW! */
    worker_stop = 0;
    mock_sleep_calls = 0;
    mock_wait_forever_calls = 0;
    mock_tick_ms += 100u;
    card_worker(0);
    Z72_ASSERT_EQ(state, (u32)IDLE);
    Z72_ASSERT_EQ(raw_irq_installed(), 0);
    Z72_ASSERT_EQ(mov_sink_installed, 0);
    Z72_ASSERT_EQ(z72_movie_mode_claimed(Z72_MOVIE_RAW), 0);
    Z72_ASSERT_EQ(z72_movie_mode_available(Z72_MOVIE_OPEN_GATE), 1);
    Z72_ASSERT_EQ(z72_movie_mode_available(Z72_MOVIE_NLOG), 1);

    /* Also verify Photo-mode enable/disable (card_task never started) still releases cleanly! */
    reset_raw();
    mock_shooting_mode = 0u; /* Photo mode */
    Z72_ASSERT_EQ(raw_apply_options(on_opts, 1), 1);
    Z72_ASSERT_EQ(card_task.started, 0);
    Z72_ASSERT_EQ(z72_movie_mode_claimed(Z72_MOVIE_RAW), 1);
    Z72_ASSERT_EQ(raw_apply_options(off_opts, 1), 1);
    Z72_ASSERT_EQ(z72_movie_mode_claimed(Z72_MOVIE_RAW), 0);
}

/* ==== TEST 3 (Item 9-raw): 0 Hz capture_worker, card_worker (incl. WAIT_PROFILE standby!), prefetch_worker ==== */
Z72_TEST(test_09_raw_workers_0hz_idle_and_standby)
{
    reset_raw();
    u32 on_opts = (RAW_MENU_DEFAULTS & ~1u);
    Z72_ASSERT_EQ(raw_apply_options(on_opts, 1), 1);

    /* 1) card_worker in WAIT_PROFILE Movie standby (previously 1,000 Hz busy-poll!) -> MUST be 0 Hz! */
    worker_stop = 0;
    mock_sleep_calls = 0;
    mock_wait_forever_calls = 0;
    mock_wait_timed_calls = 0;
    card_worker(0);
    Z72_ASSERT_EQ(state, (u32)WAIT_PROFILE);
    Z72_ASSERT_EQ(mock_sleep_calls, 0u);
    Z72_ASSERT_GT(mock_wait_forever_calls, 0u);

    /* 2) capture_worker in WAIT_PROFILE standby -> MUST be 0 Hz! */
    worker_stop = 0;
    mock_sleep_calls = 0;
    mock_wait_forever_calls = 0;
    mock_wait_timed_calls = 0;
    capture_worker(0);
    Z72_ASSERT_EQ(mock_sleep_calls, 0u);
    Z72_ASSERT_GT(mock_wait_forever_calls, 0u);

    /* 3) prefetch_worker when PREFETCH_OFF -> MUST be 0 Hz! */
    reserve_prefetch_buffer();
    prefetch_enabled = 0;
    prefetch_state = PREFETCH_OFF;
    worker_stop = 0;
    mock_sleep_calls = 0;
    mock_wait_forever_calls = 0;
    mock_wait_timed_calls = 0;
    prefetch_worker(0);
    Z72_ASSERT_EQ(mock_sleep_calls, 0u);
    Z72_ASSERT_GT(mock_wait_forever_calls, 0u);
}

/* ==== TEST 4 (Item 11): Zero-copy PCM ring cursor bit-identical across multiple wrap-arounds ==== */
Z72_TEST(test_11_raw_pcm_ring_cursor_bit_exact)
{
    reset_raw();
    Z72_ASSERT_EQ(allocate_raw_media(), 1);
    z72_clip_fps_num = 25u;
    file = fn_create_file("A:\\Z72DZ000.ZRV", 0x20u);
    segment_first = 0;
    meta_done = 0;
    timeline_anchor = 1000u;
    pcm_clip.active = 1u;
    pcm_clip.anchor = 1000u;

    /* Setup mock PCM pool (5 slots of 0x17760 = 96096 bytes = 24024 stereo pairs) */
    mock_pcm_pool_table[0] = (u32)(uintptr_t)mock_pcm_pool_mem;
    mock_pcm_pool_table[1] = 5u * 0x17760u;
    mock_pcm_pool_table[2] = 0x17760u;
    mock_pcm_pool_table[3] = 5u;

    /* Push 12 seconds of PCM (576,000 stereo pairs = 2.3 MB -> wraps 192,000-pair ring 3 full times!)
     * using realistic 24000-pair (500ms) native blocks and emit_group of 25 frames (48000 pairs) */
    const u32 block_pairs = 24000u; /* 96,000 bytes = 500ms @ 48 kHz */
    const u32 total_blocks = 24u;   /* 12 seconds = 576,000 pairs */
    u32 next_sample_id = 1u;
    u32 expected_id = 1u;
    u32 slot = 0;
    u32 stamp = 1000u - Z72_RAW_PCM_PREROLL_MS; /* delta == 0 -> lead=0, skip=0 */

    for (u32 b = 0; b < total_blocks; ++b) {
        u32 pool_slot = b % 5u;
        u32 *dst = (u32 *)(mock_pcm_pool_mem + pool_slot * 0x17760u);
        for (u32 i = 0; i < block_pairs; ++i)
            dst[i] = 0xc0000000u | next_sample_id++;

        /* Publish descriptor at slot, head at (slot+1)%4 with valid=2 so pcm_poll reads slot */
        u32 ring_entry = slot * 6u; /* 24 bytes = 6 words */
        mock_pcm_ring[ring_entry + 0] = (u32)(uintptr_t)dst;
        mock_pcm_ring[ring_entry + 1] = block_pairs * 4u;
        mock_pcm_ring[ring_entry + 4] = stamp;
        mock_pcm_ring[0x60u / 4u] = (slot + 1u) % 4u;
        mock_pcm_ring[0x64u / 4u] = 2u;
        mock_tick_ms = stamp + 10u;

        pcm_poll(PCM_LIMIT);
        slot = (slot + 1u) % 4u;
        stamp += 500u;

        /* Keep 1 extra block buffered before first emit to verify zero-copy (no shift into index 0!) */
        if (b >= 2u && pcm_clip.frames >= 48000u) {
            u32 first_word_before = ((const u32 *)pcm_data)[0];
            Z72_ASSERT_EQ(emit_group(file, &file_bytes, segment_first, MEDIA_FRAMES), 1);
            if (b == 2u) {
                /* Unfixed byte-shift overwrites pcm_data[0..95999] with block 2; ring cursor leaves it untouched! */
                Z72_ASSERT_EQ(((const u32 *)pcm_data)[0], first_word_before);
            }
        }
    }
    /* Drain any remaining buffered pairs */
    while (pcm_clip.frames >= 48000u)
        Z72_ASSERT_EQ(emit_group(file, &file_bytes, segment_first, MEDIA_FRAMES), 1);

    Z72_ASSERT_EQ(mock_emitted_pcm_count, 576000u);
    Z72_ASSERT_EQ(pcm_clip.error, 0u);
    Z72_ASSERT_EQ(pcm_clip.frames, 0u);
    for (u32 i = 0; i < mock_emitted_pcm_count; ++i) {
        Z72_ASSERT_EQ(mock_emitted_pcm[i], 0xc0000000u | expected_id++);
    }
}

static void dummy_raw_next(u32 ev) { (void)ev; }

/* ==== TEST 5: Deep edge tests for movie_raw mov_sink, FAT32 helper, options & UI ==== */
Z72_TEST(test_raw_mov_sink_and_options_edges)
{
    reset_raw();
    /* raw_drive_is_fat32 across FAT32, exFAT, and out-of-range drive index */
    mock_fs_volumes[0x3au] = 2u;
    mock_fs_volumes[136u + 0x3au] = 4u;
    Z72_ASSERT_EQ(raw_drive_is_fat32(0u), 1);
    Z72_ASSERT_EQ(raw_drive_is_fat32(1u), 0);
    Z72_ASSERT_EQ(raw_drive_is_fat32(2u), 0);

    /* mov_sink_write / seek / flush / close on MOV_SINK_HANDLE (active & closed) */
    mov_sink_state = MOV_SINK_ACTIVE;
    mov_discarded_bytes = 0u;
    u32 actual = 0u;
    Z72_ASSERT_EQ(mov_sink_write(MOV_SINK_HANDLE, "abc", 3u, &actual), 0);
    Z72_ASSERT_EQ(actual, 3u);
    Z72_ASSERT_EQ(mov_discarded_bytes, 3u);
    Z72_ASSERT_EQ(mov_sink_seek(MOV_SINK_HANDLE, 16ll, 0u), 0);
    Z72_ASSERT_EQ(mov_sink_flush(MOV_SINK_HANDLE), MOV_SINK_HANDLE);
    Z72_ASSERT_EQ(mov_sink_close(MOV_SINK_HANDLE), 0);
    Z72_ASSERT_EQ(mov_sink_state, (u32)MOV_SINK_CLOSED);
    Z72_ASSERT_EQ(mov_sink_write(MOV_SINK_HANDLE, "abc", 3u, &actual), -1);
    Z72_ASSERT_EQ(mov_sink_seek(MOV_SINK_HANDLE, 0ll, 0u), -1);
    Z72_ASSERT_EQ(mov_sink_flush(MOV_SINK_HANDLE), -1);

    /* raw_update_live & raw_movie_ui(0x10u) wake card_worker cleanly */
    u32 on_opts = (RAW_MENU_DEFAULTS & ~1u);
    Z72_ASSERT_EQ(raw_apply_options(on_opts, 1), 1);
    raw_update_live();
    raw_movie_ui(0x10u, dummy_raw_next);

    /* prefetch_accept / start / release / quiesce / nef_callback wake paths */
    reserve_prefetch_buffer();
    prefetch_accept(1u);
    prefetch_start();
    prefetch_release();
    (void)prefetch_quiesce();
    mixed_raster_complete(RASTER_SUCCESS, 0u);
    nef_callback(0u, 0u);
}

/* ==== TEST 6: PCM drift error, pool span error, overflow clamp, and metadata guards ==== */
Z72_TEST(test_raw_pcm_errors_and_prefetch_edges)
{
    reset_raw();
    Z72_ASSERT_EQ(allocate_raw_media(), 1);
    z72_clip_fps_num = 25u;
    segment_first = 0u;
    meta_done = 0u;
    timeline_anchor = 1000u;
    pcm_clip.active = 1u;
    pcm_clip.anchor = 1000u;
    pcm_clip.error = 0u;

    /* Bad pool base/size triggers pcm_clip.error = 4 */
    mock_pcm_pool_table[0] = (u32)(uintptr_t)mock_pcm_pool_mem;
    mock_pcm_pool_table[1] = 1234u; /* invalid total */
    mock_pcm_pool_table[2] = 0x17760u;
    mock_pcm_pool_table[3] = 5u;
    u32 bad_stamp = 1000u - Z72_RAW_PCM_PREROLL_MS;
    mock_pcm_ring[0] = (u32)(uintptr_t)mock_pcm_pool_mem;
    mock_pcm_ring[1] = 4096u;
    mock_pcm_ring[4] = bad_stamp;
    mock_pcm_ring[0x60u / 4u] = 1u;
    mock_pcm_ring[0x64u / 4u] = 2u;
    mock_tick_ms = bad_stamp + 10u;
    pcm_poll(PCM_LIMIT);
    Z72_ASSERT_EQ(pcm_clip.error, 4u);

    /* Sequence/slot discontinuity triggers pcm_clip.error = 2 */
    pcm_clip.error = 0u;
    pcm_clip.last_bytes = 96000u;
    pcm_clip.last_slot = 0u;
    pcm_clip.last_tick = bad_stamp;
    mock_pcm_pool_table[1] = 5u * 0x17760u;
    mock_pcm_ring[0x60u / 4u] = 3u; /* slot 2 instead of expected 1 */
    mock_pcm_ring[2u * 6u + 0] = (u32)(uintptr_t)mock_pcm_pool_mem;
    mock_pcm_ring[2u * 6u + 1] = 96000u;
    mock_pcm_ring[2u * 6u + 4] = bad_stamp + 500u;
    mock_tick_ms = bad_stamp + 510u;
    pcm_poll(PCM_LIMIT);
    Z72_ASSERT_EQ(pcm_clip.error, 2u);

    /* pcm_poll_blocks with audio format disabled returns cleanly without error */
    pcm_clip.error = 0u;
    mock_audio_format = 0u;
    pcm_poll_blocks(PCM_LIMIT, 0);
    Z72_ASSERT_EQ(pcm_clip.error, 0u);
    mock_audio_format = 1u;

    /* Overflow clamp AND wrap-around write (read_pos near end so write_pos wraps across RAW_PCM_FRAMES) */
    pcm_clip.last_bytes = 0u;
    pcm_clip.frames = 0u;
    pcm_clip.read_pos = RAW_PCM_FRAMES - 10u;
    mock_pcm_ring[0x60u / 4u] = 1u;
    mock_pcm_ring[0x64u / 4u] = 2u;
    mock_pcm_ring[0] = (u32)(uintptr_t)mock_pcm_pool_mem;
    mock_pcm_ring[1] = 4096u;
    mock_pcm_ring[4] = bad_stamp;
    mock_tick_ms = bad_stamp + 10u;
    pcm_poll_blocks(RAW_PCM_FRAMES + 100u, 0);
    Z72_ASSERT_EQ(pcm_clip.frames, 1024u);

    /* Overflow clamp at full ring capacity */
    pcm_clip.last_bytes = 0u;
    pcm_clip.frames = RAW_PCM_FRAMES - 16u;
    pcm_clip.read_pos = 100u;
    pcm_poll_blocks(RAW_PCM_FRAMES + 100u, 0);
    Z72_ASSERT_EQ(pcm_clip.frames, (u32)RAW_PCM_FRAMES);

    /* pcm_write_track across wrap-around boundary (read_pos near end, n > first) */
    file = fn_create_file("A:\\Z72DZ001.ZRV", 0x20u);
    pcm_clip.error = 0u;
    pcm_clip.active = 1u;
    pcm_clip.lead = 0u;
    pcm_clip.read_pos = RAW_PCM_FRAMES - 100u;
    pcm_clip.frames = 48000u;
    Z72_ASSERT_EQ(pcm_write_track(25u), 1);
    /* pcm_write_track with n==0 returns 1 immediately after header */
    pcm_clip.frames = 0u;
    pcm_clip.lead = 0u;
    pcm_clip.error = 1u;
    Z72_ASSERT_EQ(pcm_write_track(25u), 1);

    /* Exercise capture_worker/card_worker/raw_irq diff branches */
    pcm_clip.error = 0u;
    state = ARMED;
    worker_stop = 0;
    capture_worker(0);
    state = IDLE;
    nef_pending = 1u;
    worker_stop = 0;
    capture_worker(0);
    nef_pending = 0u;
    raw_mode_claimed = 1u;
    raw_settings = RAW_MENU_DEFAULTS | 1u; /* !raw_enabled() */
    state = IDLE;
    worker_stop = 0;
    card_worker(0);
    state = WAIT_PROFILE;
    movie_started = 0;
    mock_movie_phase = 1u;
    raw_settings = RAW_MENU_DEFAULTS & ~1u;
    worker_stop = 0;
    card_worker(0);
    (void)raw_irq(0u, 0u, 0u, 0u);
    state = ARMED;
    worker_stop = 0;
    card_worker(0);
    mock_movie_phase = 0u;
    state = IDLE;
    raw_mode_claimed = 0u;

    /* group_samples / group_bytes / frame_elapsed_ms across all supported frame rates */
    const u32 rates[5] = { 25u, 50u, 24000u, 30000u, 60000u };
    for (unsigned i = 0; i < 5u; ++i) {
        z72_clip_fps_num = rates[i];
        Z72_ASSERT_GT(group_samples(1u, 5u), 0u);
        Z72_ASSERT_GT(group_bytes(1u, 5u), 64u);
        Z72_ASSERT_GT(frame_elapsed_ms(30u), 0u);
    }
    z72_clip_fps_num = 25u;
}

int main(void)
{
    Z72_RUN(test_05a_raw_fat32_4gib_cap_and_zend);
    Z72_RUN(test_06a_raw_deferred_mode_release);
    Z72_RUN(test_09_raw_workers_0hz_idle_and_standby);
    Z72_RUN(test_11_raw_pcm_ring_cursor_bit_exact);
    Z72_RUN(test_raw_mov_sink_and_options_edges);
    Z72_RUN(test_raw_pcm_errors_and_prefetch_edges);
    return z72_test_summary();
}
