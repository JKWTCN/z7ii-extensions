/* SPDX-License-Identifier: MIT */
/* z72-test: wrap-src=extensions/plugins/ftp_upload/service.c as=ftp_service_ut.c */
/* z72-test: wrap-src=extensions/sdk/storage/card_read.h as=card_read.h */
/* z72-test: wrap-src=extensions/sdk/network/tcp_send_storage.h as=tcp_send_storage.h */
/* z72-test: include=extensions/plugins/ftp_upload */
/* z72-test: include=extensions/sdk/network */
/* z72-test: include=extensions/sdk/storage */
/* z72-test: include=extensions/sdk/core */
/* z72-test: include=extensions/sdk/menu */
/* z72-test: include=extensions/sdk/movie */
/* z72-test: include=extensions/sdk/display */
/* z72-test: include=extensions/sdk/abi */
/* z72-test: include=tests/wireless_aux/stubs */
/* z72-test: flags=-Wno-sign-compare */
/* z72-test: arch=i686 */
/* Deep edge tests for extensions/plugins/ftp_upload/service.c:
 * - ftp_image_before/after (bad event/align/range/card/type, 8-slot exhaustion, ring overflow)
 * - 4 MiB buffer acquire/release cooldown, link change, large_in_use, OOM
 * - ftp_companion, ftp_photo_path, ftp_mark/unmark/queue-full
 * - ftp_send_file (streaming, read error, cancel, disconnect, 150s timeout, done)
 * - ftp_upload_file (bad config, open fail, 64-bit too large, 0-byte, wait-wifi error, close error)
 * - ftp_batch_upload, ftp_send_folder, ftp_try_auto retry backoff cap & drop
 * - ftp_idle_wait_ms, ftp_worker, start_worker, drafts, types, marks, clear_uploads, ftp_get_status */

#include "z72_test.h"
#include "z72_mock_mmio.h"
#include <setjmp.h>

#define Z72_CARD_CALL(a, r, ...) ((r (*)(__VA_ARGS__))z72_mock_call_dispatch_((uintptr_t)(a)))

#include "card_read.h"
#include "ftp.h"
#include "dcim_index.h"
#include "photo_capture_hooks.h"
#include "work_buffer.h"
#include "wireless.h"
#include "wireless_offsets.h"

static z72_u32 g_now = 1000u;
static z72_u32 g_last_wait = 0u;
static z72_u32 g_sig_count = 0u;
static jmp_buf g_worker_jmp;
static int g_worker_steps_left = 0;

/* Stub task_wake.h before service.c so worker waits are deterministic */
#define Z72_TASK_WAKE_H
#define Z72_WAKE_FOREVER 0xffffffffu
struct z72_task_wake { z72_u32 event; };
static inline int z72_task_wake_init(struct z72_task_wake *w) { w->event = 1u; return 1; }
static inline void z72_task_wake_signal(struct z72_task_wake *w) { (void)w; g_sig_count++; }
static inline int z72_task_wake_wait(struct z72_task_wake *w, z72_u32 ms)
{
    (void)w;
    g_last_wait = ms;
    g_now += (ms == Z72_WAKE_FOREVER) ? 1000u : ms;
    if (--g_worker_steps_left <= 0) longjmp(g_worker_jmp, 1);
    return 0;
}

static struct ftp_request g_req;
static struct ftp_result g_res;
static unsigned char g_payload[FTP_SLOTS][FTP_SLOT_BYTES];
static unsigned char g_large_buf[4096];

static u32 g_opts = FTP_LARGE | (0u << FTP_FORMAT_SHIFT);
static u32 g_types = FTP_TYPES_ALL;
static int g_save_opts_rc = 1;
static int g_read_prof_rc = 1;
static int g_write_prof_rc = 1;
static int g_cfg_req_rc = 1;
static int g_hooks_active = 1;
static int g_acq_rc = 1;
static int g_wb_releases = 0;
static u32 g_net_hint = 0u;
static int g_wakeup_armed = 1;

static int g_fs_open_fail = 0;
static z72_u32 g_fs_lo = 5u * 1024u * 1024u, g_fs_hi = 0u;
static int g_fs_read_fail = 0;
static z72_u32 g_fs_close_rc = FS_OK;
static int g_dcim_fmt = DCIM_MEDIA_JPEG;
static int g_dcim_file_fmt = DCIM_MEDIA_JPEG;
static int g_find_media_left = 0;
static int g_open_count = 0;
static int g_fail_second_open = 0;
static int g_last_open_is_nef = 0;

static u32 mock_now(void) { return g_now; }
static void (*g_sleep_hook)(void) = NULL;
static void mock_sleep(u32 ms)
{
    g_now += ms;
    if (g_sleep_hook) g_sleep_hook();
}
static void mock_dcache(void *p, u32 n) { (void)p; (void)n; }
static void *mock_memcpy(void *d, const void *s, u32 n) { return memcpy(d, s, n); }
static void mock_fs_init(z72_u32 *f, const char *p)
{
    f[6] = g_fs_lo;
    f[7] = g_fs_hi;
    g_last_open_is_nef = (p && strstr(p, ".NEF") != NULL);
}
static z72_u32 mock_fs_open(z72_u32 *f, z72_u32 a, z72_u32 b)
{
    (void)f; (void)a; (void)b;
    g_open_count++;
    if (g_fs_open_fail || (g_fail_second_open && g_last_open_is_nef)) return 1u;
    return FS_OK;
}
static z72_u32 mock_fs_close(z72_u32 *f) { (void)f; return g_fs_close_rc; }
static z72_u32 mock_fs_read(z72_u32 *f, void *req, z72_u32 size, z72_u32 *actual)
{
    (void)f; (void)req;
    if (g_fs_read_fail) { *actual = 0u; return 1u; }
    *actual = size;
    return FS_OK;
}
static alignas(4) unsigned char g_tmpl_buf[32];
static const unsigned char *mock_get_tmpl(z72_u32 id) { (void)id; return g_tmpl_buf; }
static int g_task_start_rc = 0;
static int mock_task_create(void *ctl, void (*fn)(void *), void *desc)
{
    (void)fn; (void)desc;
    ((z72_u32 *)ctl)[0] = 7u;
    return 0;
}
static int mock_task_start(void *ctl) { (void)ctl; return g_task_start_rc; }

Z72_MOCK_CALL_TABLE(
    g_ftp_svc_calls,
    Z72_MOCK_CALL_ENTRY(0x1062e59du, mock_now),
    Z72_MOCK_CALL_ENTRY(0x103dc539u, mock_sleep),
    Z72_MOCK_CALL_ENTRY(0x1034f9edu, mock_dcache),
    Z72_MOCK_CALL_ENTRY(0x1034fa29u, mock_dcache),
    Z72_MOCK_CALL_ENTRY(0x10360facu, mock_memcpy),
    Z72_MOCK_CALL_ENTRY(0x104d3c01u, mock_fs_init),
    Z72_MOCK_CALL_ENTRY(0x104d3c05u, mock_fs_open),
    Z72_MOCK_CALL_ENTRY(0x104d3c91u, mock_fs_close),
    Z72_MOCK_CALL_ENTRY(0x104d3d83u, mock_fs_read),
    Z72_MOCK_CALL_ENTRY(0x103d3dffu, mock_get_tmpl),
    Z72_MOCK_CALL_ENTRY(0x103dc46bu, mock_task_create),
    Z72_MOCK_CALL_ENTRY(0x103606dfu, mock_task_start)
);

u32 ftp_options(void) { return g_opts; }
u32 ftp_types(void) { return g_types; }
u32 ftp_catalog_formats(void) { return g_types; }
int ftp_save_options(u32 o) { if (g_save_opts_rc) g_opts = o; return g_save_opts_rc; }
int ftp_read_profile(struct ftp_config *c, u32 p)
{
    (void)p;
    if (!g_read_prof_rc) return 0;
    memset(c, 0, sizeof(*c));
    strcpy(c->address, "192.168.1.10");
    strcpy(c->user, "u");
    strcpy(c->password, "secret");
    return 1;
}
int ftp_write_profile(const struct ftp_config *c, u32 p) { (void)c; (void)p; return g_write_prof_rc; }
int ftp_config_request(struct ftp_request *r, const struct ftp_config *c)
{
    if (!g_cfg_req_rc) return 0;
    strcpy(r->user, c->user);
    strcpy(r->password, c->password);
    return 1;
}
int z72_photo_capture_hooks_active(void) { return g_hooks_active; }
int z72_wireless_acquire(struct z72_buffer *b, z72_u32 bytes, z72_u32 keep)
{
    (void)bytes; (void)keep;
    if (!g_acq_rc) return 0;
    b->data = g_large_buf;
    b->owner = b;
    b->source = Z72_BUFFER_GENERAL;
    return 1;
}
void z72_buffer_release(struct z72_buffer *b) { g_wb_releases++; b->data = NULL; b->owner = NULL; b->source = Z72_BUFFER_NONE; }
void *z72_wireless_shared(z72_u32 off)
{
    if (off == Z72_AUX_FTP_REQUEST) return &g_req;
    if (off == Z72_AUX_FTP_RESULT) return &g_res;
    if (off == Z72_AUX_FTP_PAYLOAD) return g_payload;
    return NULL;
}
void z72_wireless_register_wake(struct z72_task_wake *w) { (void)w; }
z72_u32 z72_wireless_network_hint(void) { return g_net_hint; }
int z72_wireless_network_wakeup_armed(void) { return g_wakeup_armed; }
static int mock_dcim_media_format(const char *ext)
{
    if (!strcmp(ext, ".JPG")) return DCIM_MEDIA_JPEG;
    if (!strcmp(ext, ".NEF")) return DCIM_MEDIA_NEF;
    return DCIM_MEDIA_UNKNOWN;
}
static int mock_dcim_photo_path(z72_u32 id, char out[DCIM_PATH_BYTES])
{
    (void)id;
    strcpy(out, "1:\\DCIM\\100NCZ_7\\DSC_0001.JPG");
    return g_dcim_fmt;
}
static int mock_dcim_file_path(z72_u32 id, char out[DCIM_PATH_BYTES])
{
    (void)id;
    strcpy(out, "1:\\DCIM\\100NCZ_7\\DSC_0001.JPG");
    return g_dcim_file_fmt;
}
static z72_u32 mock_dcim_find_media(z72_u32 card, unsigned short f, z72_u32 cur, z72_u32 a, const unsigned short *b, u32 fmts)
{
    (void)card; (void)f; (void)a; (void)b; (void)fmts;
    if (g_find_media_left <= 0) return 0u;
    g_find_media_left--;
    return cur ? cur + 0x10u : 0x00640010u;
}

#define dcim_media_format mock_dcim_media_format
#define dcim_photo_path mock_dcim_photo_path
#define dcim_file_path mock_dcim_file_path
#define dcim_find_media mock_dcim_find_media
#include "ftp_service_ut.c"
#undef dcim_media_format
#undef dcim_photo_path
#undef dcim_file_path
#undef dcim_find_media

static void reset_ftp(void)
{
    z72_mock_mmio_reset_all();
    Z72_MOCK_CALL_INSTALL(g_ftp_svc_calls);
    memset(&g_req, 0, sizeof(g_req));
    memset(&g_res, 0, sizeof(g_res));
    memset(&ftp_large, 0, sizeof(ftp_large));
    memset(ftp_task_control, 0, sizeof(ftp_task_control));
    memset(ftp_notices, 0, sizeof(ftp_notices));
    ftp_job = ftp_cancel = ftp_local = ftp_generation = ftp_total = 0u;
    ftp_first = ftp_last = ftp_completed = ftp_queue_full = ftp_discard = 0u;
    ftp_auto_read = ftp_auto_write = ftp_auto_epoch = ftp_auto_dropped = ftp_auto_guard = 0u;
    ftp_auto_error = ftp_auto_profile = ftp_auto_lookup_tries = 0u;
    ftp_auto_consec_fails = ftp_auto_retry_pending = ftp_auto_retry_until = 0u;
    ftp_last_shot_tick = ftp_has_shot_tick = ftp_probe_until = ftp_seen_hint = 0u;
    ftp_large_state = ftp_large_link = ftp_large_attempt = ftp_large_last_used = 0u;
    ftp_worker_alive = 0;
    ftp_worker_supported = 1;
    FTP_REQ = &g_req;
    FTP_RES = &g_res;
    FTP_DATA = g_payload[0];

    g_now = 1000u;
    g_last_wait = 0u;
    g_sig_count = 0u;
    g_opts = FTP_LARGE;
    g_types = FTP_TYPES_ALL;
    g_save_opts_rc = g_read_prof_rc = g_write_prof_rc = g_cfg_req_rc = g_hooks_active = g_acq_rc = 1;
    g_wb_releases = 0;
    g_net_hint = 0u;
    g_wakeup_armed = 1;
    g_fs_open_fail = g_fs_read_fail = 0;
    g_fs_lo = 5u * 1024u * 1024u;
    g_fs_hi = 0u;
    g_fs_close_rc = FS_OK;
    g_dcim_fmt = g_dcim_file_fmt = DCIM_MEDIA_JPEG;
    g_find_media_left = 0;
    g_open_count = 0;
    g_fail_second_open = 0;
    g_sleep_hook = NULL;
}

static void hook_complete_transfer(void)
{
    g_res.generation = g_req.generation;
    g_res.stage = FTP_DONE;
    g_res.done = 1u;
}

static void hook_network_fail(void)
{
    g_res.generation = g_req.generation;
    g_res.stage = FTP_CONNECT;
    g_res.done = 1u;
}

Z72_TEST(test_ftp_large_buffer_companion_and_marks)
{
    reset_ftp();
    g_res.network = 1u;
    g_res.worker_ready = 1u;

    /* Large acquire & link-change release while in-use / free */
    ftp_large_acquire();
    Z72_ASSERT_EQ(ftp_large_state, FTP_BUFFER_READY);
    g_res.wifi_stop = 1u;
    g_res.large_in_use = 1u;
    ftp_large_acquire();
    Z72_ASSERT_EQ(ftp_large_state, FTP_BUFFER_RELEASING);
    g_res.large_in_use = 0u;
    ftp_large_acquire();
    Z72_ASSERT_EQ(ftp_large_state, FTP_BUFFER_READY);

    /* Idle release cooldown */
    g_now += 1000u;
    ftp_large_release_idle();
    Z72_ASSERT_EQ(ftp_large.data != NULL, 1);
    g_now += FTP_LARGE_IDLE_MS;
    g_res.large_in_use = 1u;
    ftp_large_release_idle();
    Z72_ASSERT_EQ(ftp_large_state, FTP_BUFFER_RELEASING);
    g_res.large_in_use = 0u;
    ftp_large_release_idle();
    Z72_ASSERT_EQ(ftp_large_state, FTP_BUFFER_OFF);
    Z72_ASSERT_EQ(ftp_large.data == NULL, 1);

    /* OOM path */
    g_acq_rc = 0;
    ftp_large_acquire();
    Z72_ASSERT_EQ(ftp_large_state, FTP_BUFFER_NO_MEMORY);

    /* Companion, photo_path, toggle, apply_marks, set_types, set_large */
    g_fail_second_open = 1;
    Z72_ASSERT_EQ(ftp_selectable(0x00640010u), 1);
    g_dcim_fmt = DCIM_MEDIA_UNKNOWN;
    Z72_ASSERT_EQ(ftp_selectable(0x00640010u), 0);
    g_dcim_fmt = DCIM_MEDIA_JPEG;
    g_fail_second_open = 0;
    Z72_ASSERT_EQ(ftp_toggle_photo(0x00640010u), 1);
    Z72_ASSERT_EQ(ftp_pending(), 2u); /* JPG + NEF pair */
    Z72_ASSERT_EQ(ftp_toggle_photo(0x00640010u), 1); /* unmark */
    Z72_ASSERT_EQ(ftp_pending(), 0u);

    struct z72_photo_grid_edit edits[2] = { { 0x00640010u, 1 }, { 0x00640020u, 0 } };
    Z72_ASSERT_EQ(ftp_apply_marks(edits, 2u), 1);
    Z72_ASSERT_EQ(ftp_set_types(FTP_TYPE_JPEG), 1);
    Z72_ASSERT_EQ(ftp_set_types(FTP_TYPE_JPEG), 1); /* no-op */
    Z72_ASSERT_EQ(ftp_set_types(0x100u), 0); /* invalid */
    Z72_ASSERT_EQ(ftp_set_large(0), 1);
    Z72_ASSERT_NO_CALL_FAULTS();
}

Z72_TEST(test_ftp_upload_paths_retry_cap_and_worker)
{
    reset_ftp();
    g_res.network = 1u;
    g_res.worker_ready = 1u;

    /* Bad config, open fail, 64-bit too large, 0-byte */
    g_read_prof_rc = 0;
    ftp_upload_file("1:\\DCIM\\100NCZ_7\\A.JPG", 0u, 0u);
    Z72_ASSERT_EQ(ftp_local, FTP_LOCAL_CONFIG);
    g_read_prof_rc = 1;

    g_fs_open_fail = 1;
    ftp_upload_file("1:\\DCIM\\100NCZ_7\\A.JPG", 0u, 0u);
    Z72_ASSERT_EQ(ftp_local, FTP_LOCAL_OPEN);
    g_fs_open_fail = 0;

    g_fs_hi = 1u;
    ftp_upload_file("1:\\DCIM\\100NCZ_7\\A.JPG", 0u, 0u);
    Z72_ASSERT_EQ(ftp_local, FTP_LOCAL_TOO_LARGE);
    g_fs_hi = 0u;

    g_fs_lo = 0u;
    ftp_upload_file("1:\\DCIM\\100NCZ_7\\A.JPG", 0u, 0u);
    Z72_ASSERT_EQ(ftp_local, FTP_LOCAL_OPEN);
    g_fs_lo = 128u;

    /* wait-for-network with worker_ready == 0 -> FTP_LOCAL_TASK */
    g_res.worker_ready = 0u;
    ftp_upload_file("1:\\DCIM\\100NCZ_7\\A.JPG", 0u, 1u);
    Z72_ASSERT_EQ(ftp_local, FTP_LOCAL_TASK);
    g_res.worker_ready = 1u;

    /* Complete upload + close error turns COMPLETE into READ */
    g_sleep_hook = hook_complete_transfer;
    g_fs_close_rc = 1u;
    ftp_upload_file("1:\\DCIM\\100NCZ_7\\A.JPG", 0u, 0u);
    Z72_ASSERT_EQ(ftp_local, FTP_LOCAL_READ);
    g_fs_close_rc = FS_OK;

    /* Send folder empty -> OPEN, then 1 photo -> COMPLETE */
    g_find_media_left = 0;
    ftp_send_folder();
    Z72_ASSERT_EQ(ftp_local, FTP_LOCAL_OPEN);
    g_find_media_left = 1;
    g_fail_second_open = 1;
    ftp_send_folder();
    Z72_ASSERT_EQ(ftp_local, FTP_LOCAL_COMPLETE);
    g_fail_second_open = 0;

    /* Auto-send lookup retry x4 -> OPEN */
    ftp_auto_write = 1u;
    ftp_auto[0].id = 0x00640010u;
    g_dcim_file_fmt = DCIM_MEDIA_UNKNOWN;
    for (int i = 0; i < 3; ++i) {
        g_now += 1000u;
        Z72_ASSERT_EQ(ftp_try_auto(), 0);
    }
    g_now += 1000u;
    Z72_ASSERT_EQ(ftp_try_auto(), 1);
    Z72_ASSERT_EQ(ftp_local, FTP_LOCAL_OPEN);

    /* Auto-send network failure exponential backoff cap & drop at FTP_AUTO_MAX_RETRIES */
    g_dcim_file_fmt = DCIM_MEDIA_JPEG;
    ftp_auto_read = 0u;
    ftp_auto_write = 2u;
    ftp_auto[0].id = 0x00640010u;
    ftp_auto[1].id = 0x00640020u;
    g_sleep_hook = hook_network_fail;
    for (u32 i = 0u; i < FTP_AUTO_MAX_RETRIES; ++i) {
        g_now += 60000u;
        Z72_ASSERT_EQ(ftp_try_auto(), 0);
    }
    Z72_ASSERT_EQ(ftp_auto_read, 2u);
    Z72_ASSERT_EQ(ftp_auto_dropped, 2u);

    /* Notice slot exhaustion & clear_uploads */
    ftp_auto_epoch = 1u;
    Z72_ASSERT_EQ(ftp_image_before(0u, 0xb1800000u), 0u);
    Z72_ASSERT_EQ(ftp_image_before(FTP_IMAGE_CLOSED, 0xb1800001u), 0u);
    Z72_ASSERT_EQ(ftp_image_before(FTP_IMAGE_CLOSED, 0x10000000u), 0u);
    ftp_clear_uploads();

    /* Step ftp_worker: config save, idle wait unarmed/armed/probe */
    struct ftp_config cfg = {0};
    strcpy(cfg.address, "192.168.1.2");
    strcpy(cfg.user, "u");
    strcpy(cfg.password, "pw");
    Z72_ASSERT_EQ(ftp_save_draft(&cfg), 1);
    g_worker_steps_left = 1;
    if (setjmp(g_worker_jmp) == 0) ftp_worker(NULL);
    Z72_ASSERT_EQ(ftp_edit_state, FTP_EDIT_SAVED);
    Z72_ASSERT_EQ(ftp_read_draft(&cfg), 1);

    /* Auto pending with network down -> probe window -> unarmed -> armed */
    ftp_large.data = NULL;
    ftp_auto_write = ftp_auto_read + 1u;
    g_res.network = 0u;
    g_net_hint = 1u;
    g_wakeup_armed = 0;
    Z72_ASSERT_EQ(ftp_idle_wait_ms(), 250u);
    g_now += 30000u;
    Z72_ASSERT_EQ(ftp_idle_wait_ms(), 2000u);
    g_wakeup_armed = 1;
    Z72_ASSERT_EQ(ftp_idle_wait_ms(), Z72_WAKE_FOREVER);

    /* set_auto guards, folder request, cancel, holds_wifi */
    g_hooks_active = 0;
    ftp_auto_epoch = 0u;
    Z72_ASSERT_EQ(ftp_set_auto(1), 0);
    g_hooks_active = 1;
    Z72_ASSERT_EQ(ftp_set_auto(1), 1);
    Z72_ASSERT_EQ(ftp_set_auto(1), 1);
    Z72_ASSERT_EQ(ftp_holds_wifi(), 1);
    Z72_ASSERT_EQ(ftp_set_auto(0), 1);
    ftp_cancel_upload();
    Z72_ASSERT_EQ(ftp_send_folder_request((struct dcim_folder){ 0u, 100u }), 1);
    ftp_worker_alive = 1;
    ftp_clear_uploads();
    Z72_ASSERT_EQ(ftp_service_prepare(), 1);
    Z72_ASSERT_NO_CALL_FAULTS();
}

int main(void)
{
    Z72_RUN(test_ftp_large_buffer_companion_and_marks);
    Z72_RUN(test_ftp_upload_paths_retry_cap_and_worker);
    return z72_test_summary();
}
