/* SPDX-License-Identifier: MIT */
/* z72-test: flags=-Wno-sign-compare */
/* Host C test harness for burst_playback (Items 1, 2, 4). */
#include "z72.h"
#include "z72_test.h"

/* Override photo_capture_state.h so z72_photo_powering_off() is test-controlled. */
#define Z72_PHOTO_CAPTURE_STATE_H
static int mock_powering_off;
static int z72_photo_powering_off(void) { return mock_powering_off; }

/* Override card_slots.h so z72_ready_drive() is test-controlled. */
#define Z72_CARD_SLOTS_H
enum { Z72_CARD_CFB, Z72_CARD_SD };
static char z72_ready_drive(z72_u32 index) { return index == 0 ? 'A' : 'B'; }

/* Mock MMIO words read by index_worker() */
static volatile z72_u32 mock_capture_busy_word;
static volatile unsigned char mock_capture_busy_byte;

/* Worker loop control for testing index_worker() synchronously */
static int mock_worker_stop;
static int mock_worker_sleep_limit;
static int mock_worker_wake_forever_seen;
static int mock_worker_wait_calls;
static int mock_worker_sleep_250_calls;
static int mock_worker_sleep_3000_calls;
static void (*mock_on_worker_wake_forever)(void);

/* Seqlock preemption probe hook */
static int mock_preempt_armed;
static int mock_preempt_called;
static z72_u32 mock_preempt_key;
static z72_u32 mock_preempt_observed_group;
static int mock_preempt_observed_visible;
static void (*mock_preempt_cb)(void);

static void *mock_card_call(z72_u32 address);
#define Z72_CARD_CALL(a, r, ...) ((r (*)(__VA_ARGS__))mock_card_call(a))

static void *mock_pb_call(z72_u32 address);
static volatile unsigned char mock_grid_layout;
static volatile unsigned char mock_stick_mode;
static volatile z72_u32 mock_stick_id;
static volatile unsigned char mock_menu_state;
static volatile unsigned char mock_play_state;
static volatile unsigned char mock_review_state;
static volatile z72_u32 mock_delete_popup[16];
static z72_u32 mock_del_stock_header[6];
static z72_u32 mock_del_stock_callbacks[5];
static z72_u32 mock_del_stock_events[42][4];

#define Z72_DCIM_IDENTITY_H
struct z72_file_identity { z72_u32 time, size, high; };
static struct z72_file_identity g_mock_ident;
static int g_mock_ident_rc = 1;
static int g_mock_ident_prot = 0;
static int g_mock_ident_split_mode = 0;
static inline int z72_file_identity(z72_u32 id, struct z72_file_identity *out, int *prot)
{
    if (g_mock_ident_split_mode && g_mock_ident_rc > 0) {
        z72_u32 card = id >> 29;
        z72_u32 type = id & 1u;
        if ((card == 0u && type != 0u) || (card == 1u && type != 1u)) return 0;
    }
    if (out) *out = g_mock_ident;
    if (prot) *prot = g_mock_ident_prot;
    return g_mock_ident_rc;
}

#include "burst_under_test.c"

/* ---------------------------------------------------------- SDK / HW mocks */
static int mock_setting_val = 1;
static int mock_setting_save_ok = 1;
static char mock_module_drive = 'A';
static int mock_dir_ready = 1;

char extension_settings_module_drive(void) { return mock_module_drive; }
int extension_settings_directory_ready(char drive) { (void)drive; return mock_dir_ready; }
int extension_settings_select(struct extension_settings_file *settings)
{
    (void)settings;
    return mock_setting_val;
}
int extension_settings_save(const struct extension_settings_file *settings, z72_u32 value)
{
    (void)settings; (void)value;
    return mock_setting_save_ok;
}
char *extension_settings_path(char path[Z72_SETTINGS_PATH_BYTES], const char *name, const char suffix[3])
{
    snprintf(path, Z72_SETTINGS_PATH_BYTES, "%c:\\EXTENSIONS\\%s.%c%c%c",
             mock_module_drive ? mock_module_drive : 'A', name, suffix[0], suffix[1], suffix[2]);
    return path + 14;
}

static z72_u32 mock_card_gen[2] = { 1, 1 };
static z72_u32 mock_card_hdl[2] = { 0x1001, 0x1002 };
z72_u32 z72_card_generation(z72_u32 card) { return mock_card_gen[card & 1u]; }
z72_u32 z72_card_handle(z72_u32 card) { return mock_card_hdl[card & 1u]; }

static z72_delete_override *mock_del_override;
void z72_delete_set_override(z72_delete_override *override) { mock_del_override = override; }
z72_u32 z72_stock_delete(z72_u32 id, z72_u32 mode, z72_u32 cascade)
{
    (void)id; (void)mode; (void)cascade;
    return 0;
}

int z72_shutter_input_ready(void) { return 1; }
int z72_shutter_input_install(void) { return 1; }
enum z72_inline_result z72_raw_input_install(void) { return Z72_INLINE_READY; }
z72_u32 z72_playback_translate(z72_u32 address) { return address; }
int z72_playback_patch_call(z72_u32 site, z72_u32 target) { (void)site; (void)target; return 1; }
int z72_playback_patch_calls(const z72_u32 *sites, z72_u32 count, z72_u32 target)
{
    (void)sites; (void)count; (void)target;
    return 1;
}
void z72_picture_encode(const unsigned char *pixels, unsigned char *out) { (void)pixels; (void)out; }
void z72_menu_text_begin(struct z72_menu_text_edit *edit, struct z72_menu_dynamic_text *dyn)
{
    (void)dyn;
    memset(edit, 0, sizeof(*edit));
}
z72_u32 z72_menu_text_put(struct z72_menu_text_edit *edit, const unsigned short *text)
{
    (void)edit; (void)text;
    return 1;
}
void z72_menu_text_end(struct z72_menu_text_edit *edit) { (void)edit; }

/* Inline hook install mocks for Item 1 */
static enum z72_inline_result mock_watch_result = Z72_INLINE_READY;
static int mock_watch_calls;

enum z72_inline_result z72_card_watch_install(void)
{
    ++mock_watch_calls;
    return mock_watch_result;
}

struct hook_log_entry {
    z72_u32 site;
    z72_u32 target;
};
static struct hook_log_entry mock_hook_log[64];
static int mock_hook_log_count;
static enum z72_inline_result mock_site_result_send = Z72_INLINE_READY;
static enum z72_inline_result mock_site_result_query = Z72_INLINE_READY;
static enum z72_inline_result mock_site_result_check = Z72_INLINE_READY;
static enum z72_inline_result mock_site_result_open = Z72_INLINE_READY;

enum z72_inline_result z72_inline_call_install(const struct z72_inline_site *site, z72_u32 target)
{
    if (mock_hook_log_count < 64) {
        mock_hook_log[mock_hook_log_count].site = site->site;
        mock_hook_log[mock_hook_log_count].target = target;
        ++mock_hook_log_count;
    }
    if (site->site == 0x107244a0u) return mock_site_result_send;
    if (site->site == 0x107243a8u) return mock_site_result_query;
    if (site->site == 0x10724328u) return mock_site_result_check;
    if (site->site == 0x107243d0u) return mock_site_result_open;
    return Z72_INLINE_READY;
}

/* ----------------------------------------------------------- Mock Card FS */
enum { MAX_MOCK_FILES = 8 };
struct mock_disk_file {
    int used;
    char path[64];
    unsigned char *data;
    z72_u32 size;
    z72_u32 high;
};
static struct mock_disk_file disk_files[MAX_MOCK_FILES];
static int mock_force_open_err;
static int mock_force_read_err;
static int mock_force_close_err;
static int mock_disk_open_calls;
static int mock_disk_read_calls;
static int mock_disk_write_calls;
static int mock_task_create_calls;
static int mock_task_start_calls;
static z72_u32 mock_task_template[7] = { 0, 1, 4096, 0, 0, 0, 0x100 };

struct mock_write_handle {
    int used;
    char path[64];
    unsigned char *buf;
    z72_u32 size;
};
static struct mock_write_handle write_handles[4];

static void mock_disk_reset(void)
{
    for (int i = 0; i < MAX_MOCK_FILES; ++i) {
        if (disk_files[i].data) free(disk_files[i].data);
        memset(&disk_files[i], 0, sizeof(disk_files[i]));
    }
    for (int i = 0; i < 4; ++i) {
        if (write_handles[i].buf) free(write_handles[i].buf);
        memset(&write_handles[i], 0, sizeof(write_handles[i]));
    }
    mock_force_open_err = 0;
    mock_force_read_err = 0;
    mock_force_close_err = 0;
    mock_disk_open_calls = 0;
    mock_disk_read_calls = 0;
    mock_disk_write_calls = 0;
    mock_task_create_calls = 0;
    mock_task_start_calls = 0;
}

static int find_disk_file(const char *path)
{
    for (int i = 0; i < MAX_MOCK_FILES; ++i)
        if (disk_files[i].used && strcmp(disk_files[i].path, path) == 0) return i;
    return -1;
}

static void put_disk_file(const char *path, const void *bytes, z72_u32 size, z72_u32 high)
{
    int idx = find_disk_file(path);
    if (idx < 0) {
        for (int i = 0; i < MAX_MOCK_FILES; ++i)
            if (!disk_files[i].used) { idx = i; break; }
    }
    if (idx < 0) abort();
    if (disk_files[idx].data) free(disk_files[idx].data);
    disk_files[idx].used = 1;
    snprintf(disk_files[idx].path, sizeof(disk_files[idx].path), "%s", path);
    disk_files[idx].size = size;
    disk_files[idx].high = high;
    if (size) {
        disk_files[idx].data = (unsigned char *)malloc(size);
        if (bytes) memcpy(disk_files[idx].data, bytes, size);
        else memset(disk_files[idx].data, 0, size);
    } else {
        disk_files[idx].data = NULL;
    }
}

static char open_pending_path[64];
static void fw_open_init(z72_u32 *file, const char *path)
{
    memset(file, 0, 10 * sizeof(z72_u32));
    snprintf(open_pending_path, sizeof(open_pending_path), "%s", path);
}
static z72_u32 fw_open(z72_u32 *file, z72_u32 a, z72_u32 b)
{
    (void)a; (void)b;
    ++mock_disk_open_calls;
    if (mock_force_open_err) return 0x043a0001u;
    int idx = find_disk_file(open_pending_path);
    if (idx < 0) return INDEX_MISSING;
    file[0] = (z72_u32)(idx + 1);
    file[6] = disk_files[idx].size;
    file[7] = disk_files[idx].high;
    return FS_OK;
}
static z72_u32 fw_read(z72_u32 *file, void *req_ptr, z72_u32 size, z72_u32 *actual)
{
    struct { z72_u32 kind; void *buffer; z72_u32 capacity; } *req = req_ptr;
    ++mock_disk_read_calls;
    if (mock_force_read_err) { *actual = 0; return 0x043a0002u; }
    int idx = (int)file[0] - 1;
    if (idx < 0 || idx >= MAX_MOCK_FILES || !disk_files[idx].used) { *actual = 0; return 0x043a0002u; }
    z72_u32 avail = disk_files[idx].size;
    z72_u32 take = avail < size ? avail : size;
    if (take && disk_files[idx].data) memcpy(req->buffer, disk_files[idx].data, take);
    *actual = take;
    return FS_OK;
}
static z72_u32 fw_close(z72_u32 *file)
{
    (void)file;
    if (mock_force_close_err) return 0x043a0003u;
    return FS_OK;
}
static void fw_cache_nop(const void *p, z72_u32 n) { (void)p; (void)n; }
static int fw_create_write(const char *path, z72_u32 mode)
{
    (void)mode;
    for (int i = 0; i < 4; ++i) {
        if (!write_handles[i].used) {
            write_handles[i].used = 1;
            snprintf(write_handles[i].path, sizeof(write_handles[i].path), "%s", path);
            write_handles[i].buf = NULL;
            write_handles[i].size = 0;
            return i + 1;
        }
    }
    return -1;
}
static z72_u32 fw_write(int fd, void *req_ptr, z72_u32 bytes, z72_u32 *actual)
{
    struct { z72_u32 kind; void *buffer; z72_u32 capacity; } *req = req_ptr;
    ++mock_disk_write_calls;
    if (fd <= 0 || fd > 4 || !write_handles[fd - 1].used) return 1;
    struct mock_write_handle *h = &write_handles[fd - 1];
    h->buf = (unsigned char *)malloc(bytes ? bytes : 1);
    if (bytes) memcpy(h->buf, req->buffer, bytes);
    h->size = bytes;
    *actual = bytes;
    return 0;
}
static z72_u32 fw_close_write(int fd)
{
    if (fd <= 0 || fd > 4 || !write_handles[fd - 1].used) return 1;
    struct mock_write_handle *h = &write_handles[fd - 1];
    put_disk_file(h->path, h->buf, h->size, 0);
    if (h->buf) free(h->buf);
    memset(h, 0, sizeof(*h));
    return 0;
}
static z72_u32 fw_unlink(const char *path)
{
    int idx = find_disk_file(path);
    if (idx < 0) return 1;
    if (disk_files[idx].data) free(disk_files[idx].data);
    memset(&disk_files[idx], 0, sizeof(disk_files[idx]));
    return 0;
}
static z72_u32 fw_rename(const char *src, const char *dst)
{
    int idx = find_disk_file(src);
    if (idx < 0) return 1;
    if (find_disk_file(dst) >= 0) return 1;
    snprintf(disk_files[idx].path, sizeof(disk_files[idx].path), "%s", dst);
    return 0;
}
static z72_u32 fw_file_identity(z72_u32 id, void *entry_ptr, z72_u32 *physical)
{
    struct {
        z72_u32 id, name;
        unsigned char capacity, attributes;
        unsigned short date[3];
        z72_u32 size, high, tail[10];
    } *e = entry_ptr;
    memset(e, 0, sizeof(*e));
    e->id = id;
    e->date[0] = 0x5621;
    e->date[1] = 0x1234;
    e->size = 4096;
    *physical = 1;
    return FS_OK;
}
static void fw_sleep(z72_u32 ms)
{
    z72_mock_rtos_sleep(ms);
    if (ms == 250) ++mock_worker_sleep_250_calls;
    if (ms == 3000) ++mock_worker_sleep_3000_calls;
    if (mock_worker_sleep_limit > 0 && (int)z72_mock_rtos.sleep_calls >= mock_worker_sleep_limit)
        mock_worker_stop = 1;
}
static const z72_u32 *fw_task_template(z72_u32 id) { (void)id; return mock_task_template; }
static int fw_task_create(void *task, void (*fn)(void *), void *desc)
{
    (void)fn; (void)desc;
    ++mock_task_create_calls;
    ((z72_u32 *)task)[0] = 42;
    return 0;
}
static int fw_task_start(void *task)
{
    (void)task;
    ++mock_task_start_calls;
    z72_mock_rtos_task_spawn();
    return 0;
}

/* Mock event-flag primitives for task_wake.h */
static void fw_event_create(z72_u32 *id) { *id = (z72_u32)z72_mock_event_create(0); }
static void fw_event_set(z72_u32 *id, z72_u32 bits) { z72_mock_event_set((int)*id, bits); }
static void fw_event_clear(z72_u32 *id, z72_u32 bits) { z72_mock_event_clear_bits((int)*id, bits); }
static void fw_event_wait_forever(z72_u32 *id, z72_u32 bits, z72_u32 *out)
{
    ++mock_worker_wait_calls;
    z72_u32 got = 0;
    int rc = z72_mock_event_wait((int)*id, bits, 1, 0, &got);
    if (rc != Z72_MOCK_RTOS_E_OK) {
        mock_worker_wake_forever_seen = 1;
        if (mock_on_worker_wake_forever) {
            void (*cb)(void) = mock_on_worker_wake_forever;
            mock_on_worker_wake_forever = NULL;
            cb();
            rc = z72_mock_event_wait((int)*id, bits, 1, 0, &got);
        } else {
            mock_worker_stop = 1;
        }
    }
    *out = (rc == Z72_MOCK_RTOS_E_OK) ? got : 0;
}
static int fw_event_wait_timeout(z72_u32 *id, z72_u32 bits, z72_u32 *out, z72_u32 timeout_ms)
{
    ++mock_worker_wait_calls;
    z72_u32 got = 0;
    int rc = z72_mock_event_wait((int)*id, bits, 0, timeout_ms, &got);
    *out = (rc == Z72_MOCK_RTOS_E_OK) ? got : 0;
    if (mock_worker_sleep_limit > 0 && mock_worker_wait_calls >= mock_worker_sleep_limit)
        mock_worker_stop = 1;
    return rc == Z72_MOCK_RTOS_E_OK ? 1 : 0;
}

static void *mock_card_call(z72_u32 address)
{
    switch (address) {
    case 0x104d3c01u: return (void *)fw_open_init;
    case 0x104d3c05u: return (void *)fw_open;
    case 0x104d3d83u: return (void *)fw_read;
    case 0x104d3c91u: return (void *)fw_close;
    case 0x1034f9edu: return (void *)fw_cache_nop;
    case 0x1034fa29u: return (void *)fw_cache_nop;
    case 0x105beb2bu: return (void *)fw_create_write;
    case 0x105bea79u: return (void *)fw_write;
    case 0x105be9ddu: return (void *)fw_close_write;
    case 0x105beb81u: return (void *)fw_unlink;
    case 0x105beb5bu: return (void *)fw_rename;
    case 0x105072efu: return (void *)fw_file_identity;
    case 0x103dc539u: return (void *)fw_sleep;
    case 0x103d3dffu: return (void *)fw_task_template;
    case 0x103dc46bu: return (void *)fw_task_create;
    case 0x103606dfu: return (void *)fw_task_start;
    case 0x10361083u: return (void *)fw_event_create;
    case 0x103610cdu: return (void *)fw_event_set;
    case 0x103610d3u: return (void *)fw_event_clear;
    case 0x103610dbu: return (void *)fw_event_wait_forever;
    case 0x10361117u: return (void *)fw_event_wait_timeout;
    default: abort();
    }
}

/* ----------------------------------------------------------- Reset helpers */
static void reset_burst_state(void)
{
    press = used = restored = down = bursts = grouping = 0;
    enabled = 1;
    revision = 0;
    indexed = group_count = 0;
    memset(notices, 0, sizeof(notices));
    memset(confirmed, 0, sizeof(confirmed));
    memset(capture_generation, 0, sizeof(capture_generation));
    memset(capture_peer, 0, sizeof(capture_peer));
    memset(capture_files, 0, sizeof(capture_files));
    memset(photos, 0, sizeof(photos));
    memset(groups, 0, sizeof(groups));
    memset(buffers, 0, sizeof(buffers));
    active_bank = 0;
    worker_state = 0;
    memset(index_path, 0, sizeof(index_path));
    delete_hook = delete_send_hook = delete_query_hook = delete_check_hook = Z72_INLINE_BUSY;
    memset(&deletion, 0, sizeof(deletion));
    deletion.map = 1; /* simulate prepare_group_delete() succeeded */
    mock_watch_result = Z72_INLINE_READY;
    mock_watch_calls = 0;
    mock_hook_log_count = 0;
    mock_site_result_send = Z72_INLINE_READY;
    mock_site_result_query = Z72_INLINE_READY;
    mock_site_result_check = Z72_INLINE_READY;
    mock_site_result_open = Z72_INLINE_READY;
    mock_powering_off = 0;
    mock_capture_busy_word = 0;
    mock_capture_busy_byte = 0;
    mock_worker_stop = 0;
    mock_worker_sleep_limit = 0;
    mock_worker_wake_forever_seen = 0;
    mock_worker_wait_calls = 0;
    mock_worker_sleep_250_calls = 0;
    mock_worker_sleep_3000_calls = 0;
    mock_on_worker_wake_forever = NULL;
    mock_preempt_armed = 0;
    mock_preempt_called = 0;
    mock_preempt_key = 0;
    mock_preempt_observed_group = 0;
    mock_preempt_observed_visible = 0;
    mock_preempt_cb = NULL;
    mock_setting_val = 1;
    mock_setting_save_ok = 1;
    mock_module_drive = 'A';
    mock_dir_ready = 1;
    mock_card_gen[0] = 1;
    mock_card_gen[1] = 1;
    mock_disk_reset();
    z72_mock_rtos_reset();
    harness_reset_extra();
}

static z72_u32 make_key(z72_u32 card, z72_u32 folder, z72_u32 number)
{
    return (card << 29) | (folder << 19) | (number << 5);
}

static int hook_was_attempted(z72_u32 site)
{
    for (int i = 0; i < mock_hook_log_count; ++i)
        if (mock_hook_log[i].site == site) return 1;
    return 0;
}

static void build_valid_index_file(const char *path, z72_u32 gen, z72_u32 key1, z72_u32 key2)
{
    struct burst_index tmp;
    memset(&tmp, 0, sizeof(tmp));
    tmp.magic = INDEX_MAGIC;
    tmp.generation = gen;
    tmp.count = 2;
    tmp.entries[0].shot.record = (struct burst_record){ key1, 1 };
    tmp.entries[1].shot.record = (struct burst_record){ key2, 1 };
    tmp.hash = checksum(&tmp);
    z72_u32 bytes = 16 + tmp.count * sizeof(struct burst_index_entry);
    put_disk_file(path, &tmp, bytes, 0);
}

static void fire_single_shot(z72_u32 key, z72_u32 type)
{
    shutter(0x1022aa5du);
    z72_u32 arg[5] = { key | type, 0, 0, 0, 0 };
    z72_u32 tok = image_before(0x041f0002u, (z72_u32)(uintptr_t)arg);
    if (tok) image_after(tok);
    shutter(0x1022aa25u);
}

static void fire_dual_card_single_shot(z72_u32 key0, z72_u32 key1)
{
    shutter(0x1022aa5du);
    /* Native owner struct: +0x10 has group[0]=2, entry0={1, key0|0, 0}, entry1={1, key1|1, 0} */
    z72_u32 owner[12] = { 0 };
    owner[4] = 2;
    owner[5] = 1; owner[6] = key0 | 0u;
    owner[8] = 1; owner[9] = key1 | 1u;
    z72_u32 file_arg[4] = { 0, 0, 0, (z72_u32)(uintptr_t)owner };
    file_before(0x041b0030u, (z72_u32)(uintptr_t)file_arg);
    z72_u32 arg0[5] = { key0 | 0u, 0, 0, 0, 0 };
    z72_u32 tok0 = image_before(0x041f0002u, (z72_u32)(uintptr_t)arg0);
    if (tok0) image_after(tok0);
    z72_u32 arg1[5] = { key1 | 1u, 0, 0, 0, 0 };
    z72_u32 tok1 = image_before(0x041f0002u, (z72_u32)(uintptr_t)arg1);
    if (tok1) image_after(tok1);
    shutter(0x1022aa25u);
}

/* ====================================================== ITEM 1 TESTS ====== */

Z72_TEST(item1_query_mismatch_aborts_chain_and_latches)
{
    reset_burst_state();
    mock_site_result_query = Z72_INLINE_MISMATCH;

    install_group_delete();

    /* Must NOT fall through to check (0x10724328) or open_delete (0x107243d0) */
    Z72_ASSERT(!hook_was_attempted(0x10724328u));
    Z72_ASSERT(!hook_was_attempted(0x107243d0u));
    Z72_ASSERT_EQ(delete_hook, Z72_INLINE_MISMATCH);

    /* Subsequent 60 Hz GUI frames must NOT re-enter or retry */
    int log_before = mock_hook_log_count;
    int watch_before = mock_watch_calls;
    for (int i = 0; i < 10; ++i) install_group_delete();
    Z72_ASSERT_EQ(mock_hook_log_count, log_before);
    Z72_ASSERT_EQ(mock_watch_calls, watch_before);
}

Z72_TEST(item1_check_mismatch_aborts_chain_and_latches)
{
    reset_burst_state();
    mock_site_result_check = Z72_INLINE_MISMATCH;

    install_group_delete();

    /* Must NOT fall through to open_delete (0x107243d0) */
    Z72_ASSERT(!hook_was_attempted(0x107243d0u));
    Z72_ASSERT_EQ(delete_hook, Z72_INLINE_MISMATCH);

    int log_before = mock_hook_log_count;
    int watch_before = mock_watch_calls;
    for (int i = 0; i < 10; ++i) install_group_delete();
    Z72_ASSERT_EQ(mock_hook_log_count, log_before);
    Z72_ASSERT_EQ(mock_watch_calls, watch_before);
}

Z72_TEST(item1_send_mismatch_latches_no_60hz_reentry)
{
    reset_burst_state();
    mock_site_result_send = Z72_INLINE_MISMATCH;

    install_group_delete();

    Z72_ASSERT(!hook_was_attempted(0x107243a8u));
    Z72_ASSERT(!hook_was_attempted(0x10724328u));
    Z72_ASSERT(!hook_was_attempted(0x107243d0u));
    Z72_ASSERT_EQ(delete_hook, Z72_INLINE_MISMATCH);

    /* Subsequent 60 Hz calls must exit immediately without calling card_watch again */
    int watch_before = mock_watch_calls;
    for (int i = 0; i < 10; ++i) install_group_delete();
    Z72_ASSERT_EQ(mock_watch_calls, watch_before);
}

Z72_TEST(item1_busy_retries_then_succeeds)
{
    reset_burst_state();
    mock_site_result_query = Z72_INLINE_BUSY;
    install_group_delete();
    Z72_ASSERT_EQ(delete_hook, Z72_INLINE_BUSY);
    Z72_ASSERT(!hook_was_attempted(0x10724328u));

    mock_site_result_query = Z72_INLINE_READY;
    install_group_delete();
    Z72_ASSERT_EQ(delete_hook, Z72_INLINE_READY);
    Z72_ASSERT(hook_was_attempted(0x107243d0u));
}

/* ====================================================== ITEM 2 TESTS ====== */

static void preempt_read_mid_reuse(void)
{
    mock_preempt_called = 1;
    mock_preempt_observed_group = photo_group(mock_preempt_key);
    mock_preempt_observed_visible = burst_visible(mock_preempt_key);
}

Z72_TEST(item2a_seqlock_prevents_torn_group_notice_read)
{
    reset_burst_state();
    z72_u32 k1 = make_key(0, 100, 1);
    z72_u32 k2 = make_key(0, 100, 2);
    z72_u32 k3 = make_key(0, 100, 3);

    /* Group 1: k1, k2 (press 1) */
    notices[0] = (struct burst_record){ k1, 1 }; confirmed[0] = BURST_CONFIRMED;
    notices[1] = (struct burst_record){ k2, 1 }; confirmed[1] = BURST_CONFIRMED;
    used = 2;
    Z72_ASSERT_EQ(burst_snapshot(1), 1);
    Z72_ASSERT_EQ(photo_group(k1), 1u);

    /* Group 2 reuses k1 (press 2): k1, k3 */
    notices[2] = (struct burst_record){ k1, 2 }; confirmed[2] = BURST_CONFIRMED;
    notices[3] = (struct burst_record){ k3, 2 }; confirmed[3] = BURST_CONFIRMED;
    used = 4;

    /* Arm preemption right while photos[slot(k1)] is partially rewritten:
     * simulate store reordering where new notice=2 is already visible while
     * old group=1 is still in photos[i].group (before writer finishes). */
    mock_preempt_armed = 1;
    mock_preempt_key = k1;
    mock_preempt_cb = preempt_read_mid_reuse;

    Z72_ASSERT_EQ(burst_snapshot(1), 1);
    Z72_ASSERT_EQ(mock_preempt_called, 1);
    /* A concurrent reader MUST NEVER observe the torn (old group=1, new notice=2) pair! */
    Z72_ASSERT_NE(mock_preempt_observed_group, 1u);
    /* After burst_snapshot completes, reader sees consistent new group=2 */
    Z72_ASSERT_EQ(photo_group(k1), 2u);
    Z72_ASSERT_EQ(photo_group(k3), 2u);
}

Z72_TEST(item2b_truncated_zero_byte_bak_returns_minus2_and_recovers)
{
    reset_burst_state();
    z72_u32 k1 = make_key(0, 100, 1);
    z72_u32 k2 = make_key(0, 100, 2);
    build_valid_index_file("A:\\EXTENSIONS\\BURST.IDX", 5, k1, k2);
    /* Power cut left a 0-byte truncated BURST.BAK */
    put_disk_file("A:\\EXTENSIONS\\BURST.BAK", NULL, 0, 0);

    load_index();
    Z72_ASSERT_EQ(active_bank, 0u);
    Z72_ASSERT_EQ(buffers[0].data.generation, 5u);

    /* read_index must distinguish truncated file (-2) from genuine I/O error (-1) */
    int rc = read_index("A:\\EXTENSIONS\\BURST.BAK", &buffers[1]);
    Z72_ASSERT_EQ(rc, -2);

    /* save_index must overwrite the truncated BURST.BAK with generation 6 */
    Z72_ASSERT_EQ(save_index(), 1);
    Z72_ASSERT_EQ(active_bank, 1u);
    Z72_ASSERT_EQ(read_index("A:\\EXTENSIONS\\BURST.BAK", &buffers[1]), 1);
    Z72_ASSERT_EQ(buffers[1].data.generation, 6u);
}

Z72_TEST(item2b_zeroed_magic_corrupt_bak_returns_minus2_and_recovers)
{
    reset_burst_state();
    z72_u32 k1 = make_key(0, 100, 1);
    z72_u32 k2 = make_key(0, 100, 2);
    build_valid_index_file("A:\\EXTENSIONS\\BURST.IDX", 5, k1, k2);
    /* Power cut left 64 zero bytes (bad magic) in BURST.BAK */
    unsigned char zeros[64] = { 0 };
    put_disk_file("A:\\EXTENSIONS\\BURST.BAK", zeros, sizeof(zeros), 0);

    load_index();
    int rc = read_index("A:\\EXTENSIONS\\BURST.BAK", &buffers[1]);
    Z72_ASSERT_EQ(rc, -2);
    Z72_ASSERT_EQ(save_index(), 1);
    Z72_ASSERT_EQ(active_bank, 1u);
    Z72_ASSERT_EQ(buffers[1].data.generation, 6u);
}

Z72_TEST(item2b_genuine_card_io_error_still_returns_minus1)
{
    reset_burst_state();
    z72_u32 k1 = make_key(0, 100, 1);
    z72_u32 k2 = make_key(0, 100, 2);
    build_valid_index_file("A:\\EXTENSIONS\\BURST.IDX", 5, k1, k2);
    build_valid_index_file("A:\\EXTENSIONS\\BURST.BAK", 4, k1, k2);
    load_index();

    /* Open I/O error -> -1, save_index must refuse to overwrite */
    mock_force_open_err = 1;
    Z72_ASSERT_EQ(read_index("A:\\EXTENSIONS\\BURST.BAK", &buffers[1]), -1);
    Z72_ASSERT_EQ(save_index(), 0);
    mock_force_open_err = 0;

    /* Read I/O error -> -1 */
    mock_force_read_err = 1;
    Z72_ASSERT_EQ(read_index("A:\\EXTENSIONS\\BURST.BAK", &buffers[1]), -1);
    Z72_ASSERT_EQ(save_index(), 0);
    mock_force_read_err = 0;

    /* Close I/O error -> -1 */
    mock_force_close_err = 1;
    Z72_ASSERT_EQ(read_index("A:\\EXTENSIONS\\BURST.BAK", &buffers[1]), -1);
    Z72_ASSERT_EQ(save_index(), 0);
    mock_force_close_err = 0;
}

/* ====================================================== ITEM 4 TESTS ====== */

Z72_TEST(item4_disabled_skips_boot_reads_and_worker_then_loads_on_enable)
{
    reset_burst_state();
    z72_u32 k1 = make_key(0, 100, 1);
    z72_u32 k2 = make_key(0, 100, 2);
    build_valid_index_file("A:\\EXTENSIONS\\BURST.IDX", 5, k1, k2);
    build_valid_index_file("A:\\EXTENSIONS\\BURST.BAK", 4, k1, k2);

    mock_setting_val = 0; /* burst_playback disabled */
    load_settings();
    Z72_ASSERT_EQ(burst_playback_enabled(), 0);
    /* Must NOT open/read BURST.IDX or BURST.BAK at boot when disabled */
    Z72_ASSERT_EQ(mock_disk_open_calls, 0);
    Z72_ASSERT_EQ(mock_disk_read_calls, 0);

    start_index_worker();
    /* Must NOT spawn index_worker when disabled */
    Z72_ASSERT_EQ(mock_task_create_calls, 0);
    Z72_ASSERT_EQ(mock_task_start_calls, 0);

    /* Enabling later in the same boot must cleanly load saved groups */
    Z72_ASSERT_EQ(burst_playback_set_enabled(1), 1);
    Z72_ASSERT_EQ(burst_playback_enabled(), 1);
    Z72_ASSERT_EQ(used, 2u);
    Z72_ASSERT_EQ(burst_snapshot(1), 1);
    Z72_ASSERT_EQ(photo_group(k1), 1u);
    Z72_ASSERT_EQ(photo_group(k2), 1u);
}

Z72_TEST(item4_single_shots_do_not_dirty_index_but_bursts_do)
{
    reset_burst_state();
    load_settings();
    z72_u32 rev0 = LOAD(revision);

    /* 5 single-shot photos (including dual-card RAW+JPEG single shot) */
    fire_single_shot(make_key(0, 100, 10), 0);
    fire_single_shot(make_key(0, 100, 11), 0);
    fire_dual_card_single_shot(make_key(0, 100, 12), make_key(1, 100, 12));
    Z72_ASSERT_EQ(LOAD(revision), rev0);

    /* Now take an actual 2-shot burst (same shutter press) */
    shutter(0x1022aa5du);
    z72_u32 b1 = make_key(0, 100, 20);
    z72_u32 b2 = make_key(0, 100, 21);
    z72_u32 arg1[5] = { b1, 0, 0, 0, 0 };
    z72_u32 arg2[5] = { b2, 0, 0, 0, 0 };
    z72_u32 t1 = image_before(0x041f0002u, (z72_u32)(uintptr_t)arg1);
    if (t1) image_after(t1);
    /* Still only 1 shot in this press -> not yet a burst */
    Z72_ASSERT_EQ(LOAD(revision), rev0);
    z72_u32 t2 = image_before(0x041f0002u, (z72_u32)(uintptr_t)arg2);
    if (t2) image_after(t2);
    shutter(0x1022aa25u);

    /* 2nd shot forms count >= 2 burst -> revision MUST advance */
    Z72_ASSERT_GT(LOAD(revision), rev0);

    /* Deleting a single-shot photo (count == 1) must NOT dirty revision */
    Z72_ASSERT_EQ(burst_snapshot(1), 1);
    z72_u32 rev_before_single_del = LOAD(revision);
    z72_u32 single_k = make_key(0, 100, 10);
    u32 g_single = photo_group(single_k);
    Z72_ASSERT(g_single != 0);
    Z72_ASSERT_EQ(groups[g_single].count, 1u);
    remove_member(photos[slot(single_k)].notice, g_single);
    Z72_ASSERT_EQ(LOAD(revision), rev_before_single_del);

    /* Deleting a burst member (count == 2) MUST dirty revision */
    u32 g_burst = photo_group(b1);
    Z72_ASSERT_EQ(groups[g_burst].count, 2u);
    remove_member(photos[slot(b1)].notice, g_burst);
    Z72_ASSERT_GT(LOAD(revision), rev_before_single_del);
}

static void trigger_burst_while_worker_idle(void)
{
    shutter(0x1022aa5du);
    z72_u32 b1 = make_key(0, 100, 50);
    z72_u32 b2 = make_key(0, 100, 51);
    z72_u32 arg1[5] = { b1, 0, 0, 0, 0 };
    z72_u32 arg2[5] = { b2, 0, 0, 0, 0 };
    z72_u32 t1 = image_before(0x041f0002u, (z72_u32)(uintptr_t)arg1);
    if (t1) image_after(t1);
    z72_u32 t2 = image_before(0x041f0002u, (z72_u32)(uintptr_t)arg2);
    if (t2) image_after(t2);
    shutter(0x1022aa25u);
}

Z72_TEST(item4_index_worker_zero_hz_idle_and_wakes_on_burst)
{
    reset_burst_state();
    load_settings();
    start_index_worker();

    /* Step 1: Run index_worker while idle (nothing dirty).
     * Unfixed code sleeps 250ms in a polling loop; fixed code must immediately
     * enter blocking Z72_WAKE_FOREVER wait with 0 sleep(250) polls! */
    mock_worker_sleep_limit = 5;
    mock_on_worker_wake_forever = NULL;
    index_worker(NULL);
    Z72_ASSERT_EQ(mock_worker_sleep_250_calls, 0);
    Z72_ASSERT_EQ(mock_worker_wake_forever_seen, 1);
    Z72_ASSERT_ZERO_IDLE_POLLING();

    /* Step 2: Run index_worker, fire a 2-shot burst when it parks on FOREVER,
     * verify it wakes, settles, writes BURST.IDX/BAK, and returns to 0 Hz FOREVER! */
    mock_worker_stop = 0;
    mock_worker_wake_forever_seen = 0;
    mock_worker_wait_calls = 0;
    mock_worker_sleep_limit = 20;
    mock_disk_write_calls = 0;
    mock_on_worker_wake_forever = trigger_burst_while_worker_idle;
    index_worker(NULL);

    Z72_ASSERT_GT(mock_disk_write_calls, 0);
    Z72_ASSERT_EQ(mock_worker_wake_forever_seen, 1);
    Z72_ASSERT_EQ(mock_worker_sleep_250_calls, 0);
}

static z72_u32 g_pb_tick = 1000u;
static unsigned short g_pb_page[2] = { 3u, 0x10u };
static z72_u32 g_pb_tile_id;
static z72_u32 g_pb_widget[48];
static z72_u32 g_pb_info[12];
static z72_u32 g_pb_seek_seq[4];
static int g_pb_seek_idx;
static int g_pb_send_calls;
static int g_pb_badge_draw_calls;
static int g_pb_text_fallback_calls;
static z72_u32 g_pb_last_sent_op;
static z72_u32 g_pb_last_icon;
static unsigned short g_del_text_buf[40];

static z72_u32 pb_tick(void) { return g_pb_tick; }
static const unsigned short *pb_page(void) { return g_pb_page; }
static const z72_u32 *pb_tile(u32 tile) { (void)tile; return &g_pb_tile_id; }
static const z72_u32 *pb_tile_info(u32 tile) { (void)tile; g_pb_info[7] = 1u; g_pb_info[8] = 99u; return g_pb_info; }
static z72_u32 *pb_widget_obj(u32 a, u32 b) { (void)a; (void)b; return g_pb_widget; }
static void pb_set_widget_icon(u32 *w, u32 icon, u32 kind) { w[2] = icon; w[3] = kind; g_pb_last_icon = icon; g_pb_badge_draw_calls++; }
static void pb_show_widget(u32 a, u32 b, u32 c) { (void)a; (void)b; (void)c; }
static void pb_text_fallback(u32 tile, u32 show, const char *s) { (void)tile; (void)show; (void)s; g_pb_text_fallback_calls++; }
static int pb_snprintf(char *out, u32 n, const char *fmt, u32 v) { return snprintf(out, n, fmt, v); }
static u32 pb_date_seek_cb(const void *d, u32 dir, const void *dt, u32 *id)
{
    (void)d; (void)dir; (void)dt;
    if (g_pb_seek_idx < 4 && g_pb_seek_seq[g_pb_seek_idx]) {
        *id = g_pb_seek_seq[g_pb_seek_idx++];
        return 0x043a0080u;
    }
    return 0x043a0083u;
}
static u32 pb_send_move(u32 op, u32 sz, const void *req, u32 *bytes, u32 *out)
{
    (void)sz; (void)req;
    g_pb_send_calls++;
    g_pb_last_sent_op = op;
    if (out) out[0] = g_pb_tile_id;
    if (bytes) *bytes = 4u;
    return 1u;
}
static u32 pb_query_del(u32 img, u32 mode, u32 *reply) { (void)mode; reply[0] = reply[1] = 0u; return img; }
static u32 pb_open_del(u32 scene, u32 page) { (void)scene; return page; }
static u32 pb_noop(void) { return 0u; }
static void pb_noop_v(u32 a) { (void)a; }
static void pb_noop_vp(const u32 *p) { (void)p; }
static u32 pb_confirm_ok(u32 a, u32 b, u32 c, u32 d) { (void)a; (void)b; (void)c; (void)d; return 1u; }
static const u32 *pb_cur_tile(void) { return &g_pb_tile_id; }

static void pb_memcpy(void *d, const void *s, u32 n) { memcpy(d, s, n); }
static void *mock_pb_call(z72_u32 address)
{
    switch (address) {
    case 0x10360facu: return (void *)pb_memcpy;
    case 0x1062e59du: return (void *)pb_tick;
    case 0x1063c2b3u: case 0x1070f52bu: return (void *)pb_page;
    case 0x1070b7b1u: return (void *)pb_tile;
    case 0x105dced1u: return (void *)pb_tile_info;
    case 0x105dc8d9u: return (void *)pb_widget_obj;
    case 0x106361c9u: return (void *)pb_set_widget_icon;
    case 0x105dc8f5u: return (void *)pb_show_widget;
    case 0x105dd653u: return (void *)pb_text_fallback;
    case 0x103fd621u: return (void *)pb_snprintf;
    case 0x105681bbu: return (void *)pb_date_seek_cb;
    case 0x10655e19u: return (void *)pb_send_move;
    case 0x1065603fu: return (void *)pb_query_del;
    case 0x1063ab75u: return (void *)pb_open_del;
    case 0x1070f3b5u: return (void *)pb_cur_tile;
    case 0x10724437u: case 0x10723aebu: return (void *)pb_confirm_ok;
    case 0x1060b489u: case 0x1065fe99u: return (void *)pb_noop_v;
    case 0x1076b2b9u: return (void *)pb_noop_vp;
    case 0x106186c5u: case 0x1066cb29u: case 0x1066cb39u: case 0x107243e1u:
    default: return (void *)pb_noop;
    }
}

Z72_TEST(edge_badge_navigation_and_burst_apis)
{
    reset_burst_state();
    bind_badges(200u);
    memset(counts, 0, sizeof(counts));
    mock_menu_state = 0u;
    mock_play_state = 1u;
    mock_review_state = 0u;
    mock_grid_layout = 2u;
    mock_stick_mode = 1u;
    g_pb_page[0] = 3u; g_pb_page[1] = 0x10u;
    g_pb_badge_draw_calls = g_pb_text_fallback_calls = g_pb_send_calls = 0;

    /* Record a 3-shot burst (keys 100, 101, 102) + snapshot grouping ON. */
    shutter(0x1022aa5du);
    z72_u32 k0 = make_key(0, 100, 100), k1 = make_key(0, 100, 101), k2 = make_key(0, 100, 102);
    z72_u32 a0[5] = { k0 }, a1[5] = { k1 }, a2[5] = { k2 };
    image_after(image_before(0x041f0002u, (z72_u32)(uintptr_t)a0));
    image_after(image_before(0x041f0002u, (z72_u32)(uintptr_t)a1));
    image_after(image_before(0x041f0002u, (z72_u32)(uintptr_t)a2));
    shutter(0x1022aa25u);
    Z72_ASSERT_EQ(burst_snapshot(1), 1);
    Z72_ASSERT_EQ(burst_browsing(2u), 1);
    Z72_ASSERT_EQ(burst_browsing(4u), 1);
    Z72_ASSERT_EQ(burst_visible(k0), 1);
    Z72_ASSERT_EQ(burst_visible(k1), 0);

    /* burst_next_hidden finds k1 and k2, not cover k0. */
    z72_u32 cur = 0u, hidden_cnt = 0u;
    while (burst_next_hidden(k0 & ~0x7ffffu, &cur)) ++hidden_cnt;
    Z72_ASSERT_EQ(hidden_cnt, 2u);

    /* date_seek skips hidden k1 and returns cover k0 / next visible k99. */
    g_pb_seek_idx = 0;
    g_pb_seek_seq[0] = k1; g_pb_seek_seq[1] = k2; g_pb_seek_seq[2] = make_key(0, 100, 105); g_pb_seek_seq[3] = 0u;
    z72_u32 sid = k0;
    mock_stick_mode = 2u;
    Z72_ASSERT_EQ(date_seek(NULL, 0u, NULL, &sid), 0x043a0080u);
    Z72_ASSERT_EQ(sid, make_key(0, 100, 105));

    /* badge() creates, reuses, and overflows cleanly after BADGES slots (9). */
    Z72_ASSERT_EQ(badge(3u), 200u);
    Z72_ASSERT_EQ(badge(3u), 200u);
    for (z72_u32 c = 4u; c <= 11u; ++c) Z72_ASSERT_GT(badge(c), 0u);
    Z72_ASSERT_EQ(badge(12u), 0u);
    Z72_ASSERT_EQ(badge(1000u), 0u);

    /* tile_number draws badge icon on cover tile, falls back on overflow/non-cover. */
    g_pb_tile_id = k0;
    g_pb_widget[2] = 0u; g_pb_widget[3] = 2u;
    tile_number(0u, 1u, "1");
    Z72_ASSERT_EQ(g_pb_badge_draw_calls, 1);
    g_pb_widget[3] = 0u; g_pb_widget[2] = 200u; /* restore path (1 restore + 1 badge draw) */
    tile_number(0u, 1u, "1");
    Z72_ASSERT_EQ(g_pb_badge_draw_calls, 3);
    g_pb_tile_id = k1; /* hidden non-cover falls back to stock */
    tile_number(0u, 1u, "2");
    Z72_ASSERT_EQ(g_pb_text_fallback_calls, 1);

    /* navigation: map_stick/final_stick + move_picture UP/DOWN/LEFT/RIGHT + adjacent(). */
    g_pb_page[1] = 2u; /* single-photo page -> playback_controls() == 2 */
    seek_hook = Z72_INLINE_READY;
    mock_stick_id = k0;
    z72_u32 pkt[16] = {0};
    pkt[0x2c / 4] = DOWN;
    final_stick((z72_u32)(uintptr_t)pkt);
    Z72_ASSERT_EQ(pending, (z72_u32)DOWN);
    struct move_request mreq = { .id = k0, .distance = 1u, .direction = 0u };
    z72_u32 out_bytes = 0u, out_id[2] = {0};
    g_pb_tile_id = k0;
    Z72_ASSERT_EQ(move_picture(15u, sizeof(mreq), &mreq, &out_bytes, out_id), 1u);
    Z72_ASSERT_EQ(adjacent(k0, photo_group(k0), 1u), k1);
    Z72_ASSERT_EQ(adjacent(k2, photo_group(k2), 0u), k1);
    pkt[0x2c / 4] = 0u;
    map_stick((z72_u32)(uintptr_t)pkt); /* release */
    pkt[0x2c / 4] = UP; /* blocked on cover */
    map_stick((z72_u32)(uintptr_t)pkt);
    Z72_ASSERT_EQ(blocked, 1u);
    pkt[0x2c / 4] = 0u;
    map_stick((z72_u32)(uintptr_t)pkt);
    pkt[0x2c / 4] = RIGHT;
    map_stick((z72_u32)(uintptr_t)pkt);
    g_pb_tile_id = k2; /* causes cover-redirect second send */
    Z72_ASSERT_EQ(move_picture(15u, sizeof(mreq), &mreq, &out_bytes, out_id), 1u);
    Z72_ASSERT_GE(g_pb_send_calls, 3);

    /* Burst configure/target + register_services. */
    Z72_ASSERT_EQ(burst_target(0u, 0x105681bbu), (z72_u32)(uintptr_t)date_seek);
    Z72_ASSERT_EQ(burst_configure(), 1);
    struct z72_services svc = {0};
    register_services(&svc);
    Z72_ASSERT_PTR_EQ(svc.burst_snapshot, burst_snapshot);
}

Z72_TEST(edge_delete_inspection_popup_and_worker)
{
    reset_burst_state();
    delete_hook = Z72_INLINE_READY;
    delete_text.storage = g_del_text_buf;
    mock_grid_layout = 2u;
    g_pb_page[0] = 3u; g_pb_page[1] = 0x10u;
    mock_delete_popup[4] = 0x10971d14u;
    mock_delete_popup[10] = DELETE_HEADER;
    g_mock_ident = (struct z72_file_identity){ .time = 12345u, .size = 4096u, .high = 0u };
    g_mock_ident_rc = 1;
    g_mock_ident_prot = 0;
    g_mock_ident_split_mode = 1;

    /* Record a split 2-card file_before + confirmed 2-shot burst (including peer on card 1) with saved identities. */
    shutter(0x1022aa5du);
    z72_u32 k0 = make_key(0, 100, 10), k1 = make_key(0, 100, 11);
    z72_u32 p0 = make_key(1, 100, 10) | 1u;
    z72_u32 owner[12] = {0};
    owner[4] = 2u; owner[5] = 1u; owner[6] = k0; owner[8] = 1u; owner[9] = p0;
    z72_u32 farg[4] = { 0u, 0u, 0u, (z72_u32)(uintptr_t)owner };
    file_before(0x041b0030u, (z72_u32)(uintptr_t)farg);
    z72_u32 a0[5] = { k0 }, ap0[5] = { p0 }, a1[5] = { k1 };
    image_after(image_before(0x041f0002u, (z72_u32)(uintptr_t)a0));
    image_after(image_before(0x041f0002u, (z72_u32)(uintptr_t)ap0));
    image_after(image_before(0x041f0002u, (z72_u32)(uintptr_t)a1));
    shutter(0x1022aa25u);
    Z72_ASSERT_EQ(burst_snapshot(1), 1);

    /* prepare_delete_popup stages group confirmation, query_delete/open_delete/check_delete/confirm_delete/close_delete. */
    g_pb_tile_id = k0;
    Z72_ASSERT_EQ(prepare_delete_popup(0), 1);
    Z72_ASSERT_EQ(delete_popup_prepared(), 1);
    z72_u32 reply[2] = { 9, 9 };
    Z72_ASSERT_EQ(query_delete(k0, 0u, reply), k0);
    Z72_ASSERT_EQ(open_delete(3u, 0x44u), 0x43u);
    Z72_ASSERT_EQ(check_delete(), 0u);
    Z72_ASSERT_EQ(delete_label(1) > 0u, 1);
    Z72_ASSERT_EQ(delete_label(0) > 0u, 1);

    /* send_group_delete rewrites private request variant 0 -> 1. */
    deletion.submitted = 1u;
    z72_u32 req[4] = { 0u, DELETE_REQUEST, 0u, 0u }, rb = 0u, rout[2] = {0};
    Z72_ASSERT_EQ(send_group_delete(9u, 16u, req, &rb, rout), 1u);
    deletion.submitted = 0u;

    /* delete_selected/delete_count/delete_next/delete_member flow. */
    z72_u32 dreq[4] = { 0u, DELETE_REQUEST, 0u, 0u };
    z72_u32 dpar[4] = { 0u, 0u, 0u, (z72_u32)(uintptr_t)dreq };
    z72_u32 dmsg[6] = { 0u, 0u, 0u, 0u, 0u, (z72_u32)(uintptr_t)dpar };
    delete_selected(dmsg);
    deletion.running = 1u; deletion.submitted = 1u; deletion.next = 0u;
    Z72_ASSERT_GE(delete_count(), 1u);
    z72_u32 next_id = delete_next();
    Z72_ASSERT_NE(next_id, 0u);
    Z72_ASSERT_EQ(delete_member(next_id, 0u, 1u), 0u);
    deletion.running = 0u; deletion.submitted = 0u;
    close_delete(NULL);
    Z72_ASSERT_EQ(deletion.image, 0u);
    /* delete_stock retires when both physical files vanish. */
    g_mock_ident_rc = 0;
    Z72_ASSERT_EQ(delete_stock(k1, 0u, 1u), 0u);
}

int main(void)
{
    Z72_RUN(item1_query_mismatch_aborts_chain_and_latches);
    Z72_RUN(item1_check_mismatch_aborts_chain_and_latches);
    Z72_RUN(item1_send_mismatch_latches_no_60hz_reentry);
    Z72_RUN(item1_busy_retries_then_succeeds);
    Z72_RUN(item2a_seqlock_prevents_torn_group_notice_read);
    Z72_RUN(item2b_truncated_zero_byte_bak_returns_minus2_and_recovers);
    Z72_RUN(item2b_zeroed_magic_corrupt_bak_returns_minus2_and_recovers);
    Z72_RUN(item2b_genuine_card_io_error_still_returns_minus1);
    Z72_RUN(item4_disabled_skips_boot_reads_and_worker_then_loads_on_enable);
    Z72_RUN(item4_single_shots_do_not_dirty_index_but_bursts_do);
    Z72_RUN(item4_index_worker_zero_hz_idle_and_wakes_on_burst);
    Z72_RUN(edge_badge_navigation_and_burst_apis);
    Z72_RUN(edge_delete_inspection_popup_and_worker);
    return z72_test_summary();
}
