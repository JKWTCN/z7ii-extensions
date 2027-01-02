/* SPDX-License-Identifier: MIT */
/* z72-test: wrap-src=extensions/plugins/browser_gallery/service.c as=gallery_service_ut.c */
/* z72-test: wrap-src=extensions/sdk/storage/card_read.h as=card_read.h */
/* z72-test: wrap-src=extensions/sdk/network/tcp_send_storage.h as=tcp_send_storage.h */
/* z72-test: wrap-src=extensions/sdk/core/task_wake.h as=task_wake.h */
/* z72-test: include=extensions/plugins/browser_gallery */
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
/* Deep edge tests for extensions/plugins/browser_gallery/service.c:
 * - reference upload validation (slot bounds, bad header, save ok/500/503)
 * - 4 MiB send buffer cooldown, pending serial guard, large_in_use guard, release
 * - open_photo size/64-bit checks, gallery_list rating/protection/dates/card filters
 * - gallery_open routes (thumb/preview/jpg/nef/view-jpg + fallback), stream errors
 * - gallery_worker idle wait states, probe window, wakeup armed/unarmed, 400/404/200
 * - prepare_worker alignment/bounds, start_worker lifecycle, gallery_publish_enabled */

#include "z72_test.h"
#include "z72_mock_mmio.h"
#include <setjmp.h>

#define Z72_CARD_CALL(a, r, ...) ((r (*)(__VA_ARGS__))z72_mock_call_dispatch_((uintptr_t)(a)))

#include "card_read.h"
#include "gallery.h"
#include "dcim_date.h"
#include "dcim_index.h"
#include "preview.h"
#include "reference_files.h"
#include "work_buffer.h"
#include "wireless.h"
#include "wireless_offsets.h"

/* Intercept task_wake.h direct firmware addresses cleanly for host */
static z72_u32 g_now = 1000u;
static z72_u32 g_last_wait_ms = 0u;
static z72_u32 g_wait_count = 0u;
static z72_u32 g_ev_sig_count = 0u;
static int g_ev_twait_rc = 0;

static z72_u32 mock_now(void) { return g_now; }
static void mock_sleep(z72_u32 ms) { g_now += ms; g_last_wait_ms = ms; }
static void mock_dcache(void *p, z72_u32 n) { (void)p; (void)n; }

/* Card FS mocks */
static int g_fs_open_fail = 0;
static z72_u32 g_fs_file_lo = 5u * 1024u * 1024u;
static z72_u32 g_fs_file_hi = 0u;
static int g_fs_read_fail = 0;
static z72_u32 g_fs_actual_override = 0u;
static int g_fs_close_rc = FS_OK;

static void mock_fs_init(z72_u32 *f, const char *p) { (void)p; f[6] = g_fs_file_lo; f[7] = g_fs_file_hi; }
static z72_u32 mock_fs_open(z72_u32 *f, z72_u32 a, z72_u32 b)
{
    (void)f; (void)a; (void)b;
    return g_fs_open_fail ? 1u : FS_OK;
}
static z72_u32 mock_fs_close(z72_u32 *f) { (void)f; return (z72_u32)g_fs_close_rc; }
static z72_u32 mock_fs_read(z72_u32 *f, void *req, z72_u32 size, z72_u32 *actual)
{
    (void)f;
    struct { z72_u32 kind; void *buffer; z72_u32 capacity; } *r = req;
    if (g_fs_read_fail) { *actual = 0u; return 1u; }
    *actual = g_fs_actual_override ? g_fs_actual_override : size;
    if (r && r->buffer) memset(r->buffer, 0x5au, size < 64u ? size : 64u);
    return FS_OK;
}

/* Worker template & task spawn mocks */
static alignas(4) unsigned char g_tmpl_buf[32];
static const unsigned char *g_tmpl_ret = g_tmpl_buf;
static int g_task_start_rc = 0;
static int g_task_id_val = 42;
static const unsigned char *mock_get_tmpl(z72_u32 id) { (void)id; return g_tmpl_ret; }
static int mock_task_create(void *ctl, void (*fn)(void *), void *desc)
{
    (void)fn; (void)desc;
    ((z72_u32 *)ctl)[0] = (z72_u32)g_task_id_val;
    return 0;
}
static int mock_task_start(void *ctl) { (void)ctl; return g_task_start_rc; }

Z72_MOCK_CALL_TABLE(
    g_gal_svc_calls,
    Z72_MOCK_CALL_ENTRY(0x1062e59du, mock_now),
    Z72_MOCK_CALL_ENTRY(0x103dc539u, mock_sleep),
    Z72_MOCK_CALL_ENTRY(0x1034f9edu, mock_dcache),
    Z72_MOCK_CALL_ENTRY(0x1034fa29u, mock_dcache),
    Z72_MOCK_CALL_ENTRY(0x104d3c01u, mock_fs_init),
    Z72_MOCK_CALL_ENTRY(0x104d3c05u, mock_fs_open),
    Z72_MOCK_CALL_ENTRY(0x104d3c91u, mock_fs_close),
    Z72_MOCK_CALL_ENTRY(0x104d3d83u, mock_fs_read),
    Z72_MOCK_CALL_ENTRY(0x103d3dffu, mock_get_tmpl),
    Z72_MOCK_CALL_ENTRY(0x103dc46bu, mock_task_create),
    Z72_MOCK_CALL_ENTRY(0x103606dfu, mock_task_start)
);

/* Shared buffers & module stubs */
static struct gallery_control g_ctrl;
static struct gallery_request g_req;
static struct gallery_response g_resp;
static struct gallery_state g_state;
static unsigned char g_data[GALLERY_SLOTS][GALLERY_SLOT_BYTES];
static unsigned char g_upload[REFERENCE_BYTES];
static unsigned char g_large_pool[4096];

static int g_ref_valid = 1, g_ref_save_rc = 1, g_ref_cancel_in_save = 0;
static int g_wireless_acq_rc = 1, g_wb_release_calls = 0;
static z72_u32 g_net_hint = 0u;
static int g_wakeup_armed = 1;
static int g_menu_polls = 0;
static int g_find_left = 0;
static int g_prev_folder_left = 0;
static int g_dcim_format = DCIM_MEDIA_JPEG;
static int g_seek_ok = 1;
static z72_u32 g_embed_len = 128u;
static z72_u32 g_embed_off = 0u;

void gallery_menu_poll(void) { g_menu_polls++; }
static int mock_ref_header_valid(const unsigned int *data) { (void)data; return g_ref_valid; }
int z72_reference_save(z72_u32 slot, const void *data, int (*active)(void *), void *ctx)
{
    (void)slot; (void)data;
    if (g_ref_cancel_in_save) g_req.cancelled = g_req.serial;
    if (active && !active(ctx)) return 0;
    return g_ref_save_rc;
}
int z72_wireless_acquire(struct z72_buffer *buf, z72_u32 bytes, z72_u32 keep)
{
    (void)bytes; (void)keep;
    if (!g_wireless_acq_rc) return 0;
    buf->data = g_large_pool;
    buf->owner = buf;
    buf->source = Z72_BUFFER_GENERAL;
    return 1;
}
void z72_buffer_release(struct z72_buffer *buf)
{
    g_wb_release_calls++;
    buf->data = NULL;
    buf->owner = NULL;
    buf->source = Z72_BUFFER_NONE;
}
void *z72_wireless_shared(z72_u32 off)
{
    switch (off) {
    case Z72_AUX_GALLERY_CONTROL:  return &g_ctrl;
    case Z72_AUX_GALLERY_REQUEST:  return &g_req;
    case Z72_AUX_GALLERY_RESPONSE: return &g_resp;
    case Z72_AUX_GALLERY_STATE:    return &g_state;
    case Z72_AUX_GALLERY_DATA:     return g_data;
    case Z72_AUX_GALLERY_UPLOAD:   return g_upload;
    default: return NULL;
    }
}
void z72_wireless_register_wake(struct z72_task_wake *w) { (void)w; }
z72_u32 z72_wireless_network_hint(void) { return g_net_hint; }
int z72_wireless_network_wakeup_armed(void) { return g_wakeup_armed; }

static int mock_dcim_previous_folder(z72_u32 card, unsigned short *folder)
{
    (void)card;
    if (g_prev_folder_left <= 0) return 0;
    g_prev_folder_left--;
    *folder = 100u;
    return 1;
}
static int mock_dcim_previous_card_folder(struct dcim_folder *f)
{
    if (g_prev_folder_left <= 0) return 0;
    g_prev_folder_left--;
    f->card = DCIM_SD;
    f->number = 100u;
    return 1;
}
static z72_u32 mock_dcim_find_photo(z72_u32 card, unsigned short folder, z72_u32 cur, z72_u32 back, const unsigned short *pred)
{
    (void)card; (void)folder; (void)back; (void)pred;
    if (g_find_left <= 0) return 0u;
    g_find_left--;
    return cur ? cur + 0x10u : 0x00640010u;
}
static int mock_dcim_media_path(z72_u32 id, char out[DCIM_PATH_BYTES], z72_u32 prot, z72_u32 dates)
{
    (void)id; (void)prot; (void)dates;
    strcpy(out, "1:\\DCIM\\100NCZ_7\\DSC_0001.JPG");
    return g_dcim_format;
}
static int mock_dcim_photo_path(z72_u32 id, char out[DCIM_PATH_BYTES])
{
    (void)id;
    strcpy(out, "1:\\DCIM\\100NCZ_7\\DSC_0001.JPG");
    return g_dcim_format;
}
struct gallery_image gallery_embedded(z72_u32 *file, int raw, int large)
{
    (void)file; (void)raw; (void)large;
    return (struct gallery_image){ g_embed_off, g_embed_len };
}
int gallery_seek(z72_u32 *file, z72_u32 off) { (void)file; (void)off; return g_seek_ok; }

/* Provide stubbed z72_task_wake_* symbols by guarding task_wake.h before service.c */
static jmp_buf g_worker_jmp;
static int g_worker_steps_left = 0;
static void (*g_next_step_hook)(void) = NULL;
#define Z72_TASK_WAKE_H
#define Z72_WAKE_FOREVER 0xffffffffu
struct z72_task_wake { z72_u32 event; };
static inline int z72_task_wake_init(struct z72_task_wake *w) { w->event = 1u; return 1; }
static inline void z72_task_wake_signal(struct z72_task_wake *w) { (void)w; g_ev_sig_count++; }
static inline int z72_task_wake_wait(struct z72_task_wake *w, z72_u32 ms)
{
    (void)w;
    g_wait_count++;
    g_last_wait_ms = ms;
    g_now += (ms == Z72_WAKE_FOREVER) ? 1000u : ms;
    if (g_next_step_hook) g_next_step_hook();
    if (--g_worker_steps_left <= 0) longjmp(g_worker_jmp, 1);
    return g_ev_twait_rc;
}

#define reference_header_valid mock_ref_header_valid
#define dcim_previous_folder mock_dcim_previous_folder
#define dcim_previous_card_folder mock_dcim_previous_card_folder
#define dcim_find_photo mock_dcim_find_photo
#define dcim_media_path mock_dcim_media_path
#define dcim_photo_path mock_dcim_photo_path
#include "gallery_service_ut.c"
#undef reference_header_valid
#undef dcim_previous_folder
#undef dcim_previous_card_folder
#undef dcim_find_photo
#undef dcim_media_path
#undef dcim_photo_path

static void reset_gal(void)
{
    z72_mock_mmio_reset_all();
    Z72_MOCK_CALL_INSTALL(g_gal_svc_calls);
    memset(&g_ctrl, 0, sizeof(g_ctrl));
    memset(&g_req, 0, sizeof(g_req));
    memset(&g_resp, 0, sizeof(g_resp));
    memset(&g_state, 0, sizeof(g_state));
    memset(g_data, 0, sizeof(g_data));
    memset(g_upload, 0, sizeof(g_upload));
    memset(&gallery_send, 0, sizeof(gallery_send));
    memset(gallery_task_control, 0, sizeof(gallery_task_control));
    gallery_worker_supported = 0;
    gallery_worker_started = 0;
    gallery_send_serial = 0u;
    gallery_send_last_used = 0u;
    gallery_last_serve_tick = 0u;
    gallery_probe_until = 0u;
    gallery_seen_hint = 0u;

    g_now = 1000u;
    g_last_wait_ms = 0u;
    g_wait_count = 0u;
    g_ev_sig_count = 0u;
    g_ev_twait_rc = 0;
    g_fs_open_fail = 0;
    g_fs_file_lo = 5u * 1024u * 1024u;
    g_fs_file_hi = 0u;
    g_fs_read_fail = 0;
    g_fs_actual_override = 0u;
    g_fs_close_rc = FS_OK;
    g_tmpl_ret = g_tmpl_buf;
    g_task_start_rc = 0;
    g_task_id_val = 42;
    g_ref_valid = 1;
    g_ref_save_rc = 1;
    g_ref_cancel_in_save = 0;
    g_wireless_acq_rc = 1;
    g_wb_release_calls = 0;
    g_net_hint = 0u;
    g_wakeup_armed = 1;
    g_menu_polls = 0;
    g_find_left = 0;
    g_prev_folder_left = 0;
    g_dcim_format = DCIM_MEDIA_JPEG;
    g_seek_ok = 1;
    g_embed_len = 128u;
    g_embed_off = 0u;
    g_next_step_hook = NULL;

    gallery_service_bind();
}

Z72_TEST(test_gallery_ref_upload_and_buffer_release)
{
    reset_gal();
    g_ctrl.epoch = 1u;
    g_req.serial = 10u;
    g_req.epoch = 1u;

    /* Bad slot & invalid header */
    Z72_ASSERT_EQ(gallery_save_reference(0u, 10u, 1u), 400u);
    Z72_ASSERT_EQ(gallery_save_reference(Z72_REFERENCE_SLOTS + 1u, 10u, 1u), 400u);
    g_ref_valid = 0;
    Z72_ASSERT_EQ(gallery_save_reference(1u, 10u, 1u), 400u);

    /* Save ok / 500 / 503 */
    g_ref_valid = 1;
    Z72_ASSERT_EQ(gallery_save_reference(1u, 10u, 1u), 200u);
    g_ref_save_rc = 0;
    Z72_ASSERT_EQ(gallery_save_reference(1u, 10u, 1u), 500u);
    g_ref_cancel_in_save = 1;
    Z72_ASSERT_EQ(gallery_save_reference(1u, 10u, 1u), 503u);

    /* Buffer cooldown & release guards */
    gallery_send.data = g_large_pool;
    gallery_send_serial = 10u;
    gallery_send_last_used = 1000u;
    g_state.network = 1u;
    g_now = 2000u; /* within 30s cooldown */
    gallery_release_buffer();
    Z72_ASSERT_EQ(gallery_send.data != NULL, 1);

    /* Past cooldown, still matching uncancelled serial */
    g_now = 40000u;
    g_req.cancelled = 0u;
    gallery_release_buffer();
    Z72_ASSERT_EQ(gallery_send.data != NULL, 1);

    /* Cancelled serial, but large_in_use==1 */
    g_req.cancelled = 10u;
    g_state.large_in_use = 1u;
    gallery_release_buffer();
    Z72_ASSERT_EQ(gallery_send.data != NULL, 1);

    /* Now releasable */
    g_state.large_in_use = 0u;
    gallery_release_buffer();
    Z72_ASSERT_EQ(gallery_send.data == NULL, 1);
    Z72_ASSERT_EQ(g_wb_release_calls, 1);
    Z72_ASSERT_NO_CALL_FAULTS();
}

Z72_TEST(test_gallery_open_list_stream_and_worker)
{
    reset_gal();
    g_ctrl.epoch = 1u;
    g_state.network = 0u;

    /* open_photo checks: fail open, 64-bit, zero size, valid */
    z72_u32 file[10] = {0};
    g_fs_open_fail = 1;
    Z72_ASSERT_EQ(open_photo(file, "x.JPG"), 0);
    g_fs_open_fail = 0;
    g_fs_file_hi = 1u;
    Z72_ASSERT_EQ(open_photo(file, "x.JPG"), 0);
    g_fs_file_hi = 0u;
    g_fs_file_lo = 0u;
    Z72_ASSERT_EQ(open_photo(file, "x.JPG"), 0);
    g_fs_file_lo = 2048u;
    Z72_ASSERT_EQ(open_photo(file, "x.JPG"), 1);

    /* gallery_list with filter & paired companion */
    g_req.serial = 2u;
    g_req.epoch = 1u;
    g_prev_folder_left = 1;
    g_find_left = 2;
    g_dcim_format = DCIM_MEDIA_JPEG;
    z72_u32 json_len = gallery_list(0x00640011u, 2u, 1u, (1u << GALLERY_PROTECTION_SHIFT) | (1u << GALLERY_CARD_SHIFT), 0u);
    Z72_ASSERT_GT(json_len, 10u);

    /* gallery_open preview fallback and seek fail */
    char path[DCIM_PATH_BYTES];
    struct gallery_image img = {0};
    g_embed_len = 0u;
    Z72_ASSERT_EQ(gallery_open(GALLERY_PREVIEW, 0x00640010u, file, path, &img), 0);
    g_embed_len = 128u;
    g_seek_ok = 0;
    Z72_ASSERT_EQ(gallery_open(GALLERY_THUMB, 0x00640010u, file, path, &img), 0);
    g_seek_ok = 1;
    Z72_ASSERT_EQ(gallery_open(GALLERY_THUMB, 0x00640010u, file, path, &img), 1);

    /* gallery_stream read failure sets response->failed */
    g_fs_read_fail = 1;
    g_req.consumed = 0u;
    gallery_stream(2u, 1u, file, (struct gallery_image){ 0u, 1024u });
    Z72_ASSERT_EQ(g_resp.failed, 1u);

    /* Step gallery_worker: idle -> network probe -> wakeup armed -> hot serve */
    g_req.serial = 0u;
    g_net_hint = 1u;
    g_wakeup_armed = 0;
    g_worker_steps_left = 1;
    if (setjmp(g_worker_jmp) == 0) gallery_worker(NULL);
    Z72_ASSERT_EQ(g_last_wait_ms, 250u); /* probe active */

    g_now += 30000u; /* probe expired */
    g_worker_steps_left = 1;
    if (setjmp(g_worker_jmp) == 0) gallery_worker(NULL);
    Z72_ASSERT_EQ(g_last_wait_ms, 2000u); /* unarmed fallback */

    g_wakeup_armed = 1;
    g_worker_steps_left = 1;
    if (setjmp(g_worker_jmp) == 0) gallery_worker(NULL);
    Z72_ASSERT_EQ(g_last_wait_ms, Z72_WAKE_FOREVER);

    /* Worker handles bad route (404), bad list filter (400), valid download (200) */
    g_state.network = 1u;
    g_req.serial = 5u;
    g_req.epoch = 1u;
    g_req.route = 99u;
    g_worker_steps_left = 1;
    if (setjmp(g_worker_jmp) == 0) gallery_worker(NULL);
    Z72_ASSERT_EQ(g_resp.status, 404u);
    Z72_ASSERT_EQ(g_resp.released, 5u);

    g_req.serial = 6u;
    g_req.route = GALLERY_LIST;
    g_req.value = 0u;
    g_req.flags = 3u << GALLERY_CARD_SHIFT; /* invalid card=3 */
    g_worker_steps_left = 1;
    if (setjmp(g_worker_jmp) == 0) gallery_worker(NULL);
    Z72_ASSERT_EQ(g_resp.status, 400u);

    g_req.serial = 7u;
    g_req.route = GALLERY_JPG;
    g_req.cancelled = 0u;
    g_fs_file_lo = 5u * 1024u * 1024u;
    g_fs_read_fail = 1;
    g_req.flags = GALLERY_ARCHIVE | GALLERY_LARGE;
    g_worker_steps_left = 1;
    if (setjmp(g_worker_jmp) == 0) gallery_worker(NULL);
    Z72_ASSERT_EQ(g_resp.status, 200u);
    Z72_ASSERT_EQ(g_resp.send_address, (z72_u32)(uintptr_t)g_large_pool);

    /* GALLERY_REFERENCE_UPLOAD through worker */
    g_req.serial = 8u;
    g_req.route = GALLERY_REFERENCE_UPLOAD;
    g_req.value = 1u;
    g_ref_valid = 1;
    g_ref_save_rc = 1;
    g_ref_cancel_in_save = 0;
    g_worker_steps_left = 1;
    if (setjmp(g_worker_jmp) == 0) gallery_worker(NULL);
    Z72_ASSERT_EQ(g_resp.status, 200u);
    Z72_ASSERT_NO_CALL_FAULTS();
}

Z72_TEST(test_gallery_lifecycle_and_holds_wifi)
{
    reset_gal();
    z72_u32 buf_state = 99u;
    Z72_ASSERT_EQ(gallery_status(&buf_state), GALLERY_OFF);
    Z72_ASSERT_EQ(buf_state, GALLERY_BUFFER_UNUSED);

    /* prepare_worker rejects misaligned/out-of-range descriptor */
    g_tmpl_ret = (const unsigned char *)(uintptr_t)0x12345679u;
    gallery_service_prepare();
    Z72_ASSERT_EQ(gallery_worker_supported, 0);
    Z72_ASSERT_EQ(gallery_start_worker(), 0);

    /* Note: on host g_tmpl_buf is outside 0x10020000..0x12497b78 and 0xb1800000..0xb5f00000;
     * verify guard rejects host pointer, then exercise start_worker directly. */
    g_tmpl_ret = g_tmpl_buf;
    gallery_service_prepare();
    Z72_ASSERT_EQ(gallery_worker_supported, 0);
    gallery_worker_supported = 1;
    g_task_start_rc = 1;
    Z72_ASSERT_EQ(gallery_start_worker(), 0);
    g_task_start_rc = 0;
    Z72_ASSERT_EQ(gallery_start_worker(), 1);
    Z72_ASSERT_EQ(gallery_start_worker(), 1); /* idempotent */

    gallery_publish_enabled(1);
    Z72_ASSERT_EQ(gallery_enabled(), 1);
    gallery_publish_enabled(1); /* no-op */
    gallery_wake_worker();
    Z72_ASSERT_GT(g_ev_sig_count, 0u);

    g_state.network = 1u;
    g_state.stage = GALLERY_SERVE;
    g_state.download_buffer = GALLERY_BUFFER_LARGE;
    Z72_ASSERT_EQ(gallery_status(&buf_state), GALLERY_SERVE);
    Z72_ASSERT_EQ(buf_state, GALLERY_BUFFER_LARGE);
    Z72_ASSERT_EQ(gallery_holds_wifi(), 1);

    g_state.stage = GALLERY_WAIT_AP;
    Z72_ASSERT_EQ(gallery_holds_wifi(), 0);
    g_state.stage = GALLERY_LISTEN;
    g_state.last_activity_tick = 0u;
    Z72_ASSERT_EQ(gallery_holds_wifi(), 0);
    g_state.last_activity_tick = 1000u;
    g_state.aux_tick = 1000u + 179999u;
    Z72_ASSERT_EQ(gallery_holds_wifi(), 1);
    g_state.aux_tick = 1000u + 180000u;
    Z72_ASSERT_EQ(gallery_holds_wifi(), 0);
    Z72_ASSERT_NO_CALL_FAULTS();
}

int main(void)
{
    Z72_RUN(test_gallery_ref_upload_and_buffer_release);
    Z72_RUN(test_gallery_open_list_stream_and_worker);
    Z72_RUN(test_gallery_lifecycle_and_holds_wifi);
    return z72_test_summary();
}
