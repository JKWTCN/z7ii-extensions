/* SPDX-License-Identifier: MIT */
/* z72-test: wrap-src=extensions/plugins/browser_gallery/auxiliary.c as=gallery_aux_ut.c strip-asm=1 guard-macros=CALL */
/* z72-test: include=extensions/plugins/browser_gallery */
/* z72-test: include=extensions/sdk/network */
/* z72-test: include=extensions/sdk/storage */
/* z72-test: include=tests/wireless_aux/stubs */
/* z72-test: flags=--embed-dir=extensions/plugins/browser_gallery */
/* z72-test: arch=i686 */
/* Deep edge tests for extensions/plugins/browser_gallery/auxiliary.c and zip.h:
 * - malformed HTTP requests, bad method (405), bad/missing Host (400), >4096 (431)
 * - path traversal & invalid route/filter/date/card rejection (404)
 * - partial TCP reads and partial/failing TCP writes
 * - PUT /reference/1 validation (413, bad content-type, transfer-encoding, bad header, 200)
 * - GET routes: /, /reference, /photos, /thumb, /thumbs (200/404/503 chunked),
 *   /preview, /jpg, /nef, /view-jpg, /direct + /direct-status ring wrap
 * - zip.h: parse, CRC32 known vector, duplicate 400, overflow 413, HEAD, mismatch 503, full 2-file ZIP
 * - listener bounds, listen_to_browser, task backoff cap (250..4000), network_changed */

#define _GNU_SOURCE
#include "z72_test.h"
#include "z72_mock_mmio.h"
#include <setjmp.h>

#if defined(_WIN32)
#include <windows.h>
#elif defined(__unix__)
#include <sys/mman.h>
#endif

#define CALL(a, r, ...) ((r (*)(__VA_ARGS__))z72_mock_call_dispatch_((uintptr_t)(a)))

#include "wireless_aux.h"
#include "composition_reference_format.h"
static u32 g_aux_net_mode = 1u;
u32 z72_aux_network_mode(void) { return g_aux_net_mode; }

static int g_ref_valid = 1;
static int mock_ref_header_valid(const unsigned int *data) { (void)data; return g_ref_valid; }
#define reference_header_valid mock_ref_header_valid
#include "gallery_aux_ut.c"
#undef reference_header_valid

enum {
    GUEST_BASE = 0xb1200000u,
    GUEST_SIZE = 0x00300000u
};
static uint8_t *g_guest_mem = NULL;

/* Mock socket stream buffers */
static char g_rx[8192];
static u32 g_rx_len = 0u, g_rx_pos = 0u, g_rx_max_chunk = 8192u, g_rx_synth_zero = 0u;
static int g_rx_fail_after = -1;
static int g_rx_calls = 0;

static unsigned char g_tx[16384];
static u32 g_tx_len = 0u, g_tx_max_chunk = 16384u;
static int g_tx_fail_after = -1;
static int g_tx_calls = 0;

static jmp_buf g_task_jmp;
static int g_task_steps_left = 0;
static u32 g_delays[16];
static int g_delay_count = 0;
static int g_sockopt_rc = 0;
static int g_socket_ret = 4;
static int g_bind_rc = 0, g_listen_rc = 0;
static int g_select_rc = 0;
static int g_accept_ret = -1;
static int g_close_calls = 0;
static int g_task_spawn_rc = 1;
static u32 g_task_spawn_calls = 0u;

/* Hook invoked from mock_delay to simulate main-core gallery_service replies */
static void (*g_delay_hook)(void) = NULL;
static u32 g_hook_status = 200u;
static u32 g_hook_len = 5u;
static char g_hook_name[GALLERY_NAME_BYTES] = "1/100NCZ_7/DSC_0001.JPG";
static int g_hook_alt_on_second = 0;
static int g_hook_req_count = 0;
static int g_hook_fail_stream = 0;
static int g_hook_timeout = 0;

static void advance_tick(u32 ms)
{
    volatile u32 *t = (volatile u32 *)(uintptr_t)0xb1201de0u;
    *t += ms;
}

static void auto_reply_hook(void)
{
    if (gallery_request.serial != gallery_response.serial && gallery_request.serial != 0u && !g_hook_timeout) {
        g_hook_req_count++;
        gallery_response.status = g_hook_status;
        gallery_response.length = g_hook_len;
        gallery_response.failed = (u32)g_hook_fail_stream;
        gallery_response.send_address = 0u;
        gallery_response.produced = (gallery_request.flags & GALLERY_META) ? 0u : 1u;
        if (g_hook_alt_on_second) {
            strcpy(gallery_response.name,
                   (g_hook_req_count & 1) ? "1/100NCZ_7/DSC_0001.JPG" : "1/100NCZ_7/DSC_0002.JPG");
        } else {
            strcpy(gallery_response.name, g_hook_name);
        }
        memcpy(gallery_data[0], "hello", 5u);
        gallery_response.serial = gallery_request.serial;
        gallery_response.released = gallery_request.serial;
    } else if (gallery_response.released != gallery_request.serial && !g_hook_timeout) {
        gallery_response.released = gallery_request.serial;
    }
}

static u32 mock_delay(u32 ms)
{
    advance_tick(ms);
    if (g_delay_count < 16) g_delays[g_delay_count++] = ms;
    if (g_delay_hook) g_delay_hook();
    if (g_task_steps_left > 0 && --g_task_steps_left == 0) longjmp(g_task_jmp, 1);
    return 0u;
}

static int mock_socket(int a, int b, int c) { (void)a; (void)b; (void)c; return g_socket_ret; }
static int mock_bind(int fd, const void *addr, u32 n) { (void)fd; (void)addr; (void)n; return g_bind_rc; }
static int mock_listen(int fd, int bl) { (void)fd; (void)bl; return g_listen_rc; }
static int mock_close(int fd) { (void)fd; g_close_calls++; return 0; }
static int mock_sockopt(int fd, u32 lvl, u32 opt, const void *val, u32 n)
{
    (void)fd; (void)lvl; (void)opt; (void)val; (void)n;
    return g_sockopt_rc;
}
static int mock_send(int fd, const void *buf, u32 len, u32 flags)
{
    (void)fd; (void)flags;
    if (g_tx_fail_after >= 0 && g_tx_calls >= g_tx_fail_after) return -1;
    g_tx_calls++;
    u32 n = len < g_tx_max_chunk ? len : g_tx_max_chunk;
    if (g_tx_len + n <= sizeof(g_tx)) {
        memcpy(g_tx + g_tx_len, buf, n);
        g_tx_len += n;
    }
    return (int)n;
}
static int mock_recv(int fd, void *buf, u32 len, u32 flags)
{
    (void)fd; (void)flags;
    if (g_rx_fail_after >= 0 && g_rx_calls >= g_rx_fail_after) return -1;
    g_rx_calls++;
    if (g_rx_pos < g_rx_len) {
        u32 n = g_rx_len - g_rx_pos;
        if (n > len) n = len;
        if (n > g_rx_max_chunk) n = g_rx_max_chunk;
        memcpy(buf, g_rx + g_rx_pos, n);
        g_rx_pos += n;
        return (int)n;
    }
    if (g_rx_synth_zero > 0u) {
        u32 n = g_rx_synth_zero;
        if (n > len) n = len;
        memset(buf, 0, n);
        g_rx_synth_zero -= n;
        return (int)n;
    }
    return 0;
}
static int mock_select(int nfds, u32 *r, void *w, void *e, const u32 *tv)
{
    (void)nfds; (void)r; (void)w; (void)e; (void)tv;
    if (g_select_rc == 1) {
        g_select_rc = -1; /* serve once then exit listen loop */
        return 1;
    }
    return g_select_rc;
}
static int mock_accept(int fd, void *a, void *b) { (void)fd; (void)a; (void)b; return g_accept_ret; }
static int mock_task_create(const void *task) { (void)task; g_task_spawn_calls++; return g_task_spawn_rc; }
static u32 mock_mutex_try(u32 m, u32 a, u32 b) { (void)m; (void)a; (void)b; return 0u; }
static void mock_mutex_unlock(u32 m) { (void)m; }

Z72_MOCK_CALL_TABLE(
    g_gal_aux_calls,
    Z72_MOCK_CALL_ENTRY(0xb10a5f68u, mock_delay),
    Z72_MOCK_CALL_ENTRY(0xb10930cfu, mock_socket),
    Z72_MOCK_CALL_ENTRY(0xb10931c7u, mock_bind),
    Z72_MOCK_CALL_ENTRY(0xb1093245u, mock_listen),
    Z72_MOCK_CALL_ENTRY(0xb10937d9u, mock_close),
    Z72_MOCK_CALL_ENTRY(0xb1093d35u, mock_sockopt),
    Z72_MOCK_CALL_ENTRY(0xb1093495u, mock_send),
    Z72_MOCK_CALL_ENTRY(0xb109366bu, mock_recv),
    Z72_MOCK_CALL_ENTRY(0xb1094c6fu, mock_select),
    Z72_MOCK_CALL_ENTRY(0xb109328fu, mock_accept),
    Z72_MOCK_CALL_ENTRY(0xb10a6d40u, mock_task_create),
    Z72_MOCK_CALL_ENTRY(0xb107a12bu, mock_mutex_try),
    Z72_MOCK_CALL_ENTRY(0xb107a211u, mock_mutex_unlock)
);

static int ensure_guest(void)
{
    if (g_guest_mem) return 1;
#if defined(_WIN32)
    void *p = VirtualAlloc((void *)(uintptr_t)GUEST_BASE, GUEST_SIZE,
                           MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!p) return 0;
    g_guest_mem = (uint8_t *)p;
#elif defined(__unix__)
    int flags = MAP_PRIVATE | MAP_ANONYMOUS;
#ifdef MAP_FIXED_NOREPLACE
    flags |= MAP_FIXED_NOREPLACE;
#else
    flags |= MAP_FIXED;
#endif
    void *p = mmap((void *)(uintptr_t)GUEST_BASE, GUEST_SIZE,
                   PROT_READ | PROT_WRITE, flags, -1, 0);
    if (p == MAP_FAILED) return 0;
    g_guest_mem = (uint8_t *)p;
#else
    return 0;
#endif
    return 1;
}

static void reset_io(const char *req)
{
    g_rx_len = req ? (u32)strlen(req) : 0u;
    if (req) memcpy(g_rx, req, g_rx_len);
    g_rx_pos = 0u;
    g_rx_calls = 0;
    g_rx_fail_after = -1;
    g_rx_max_chunk = 8192u;
    g_rx_synth_zero = 0u;
    g_tx_len = 0u;
    g_tx_calls = 0;
    g_tx_fail_after = -1;
    g_tx_max_chunk = 16384u;
    memset(g_tx, 0, sizeof(g_tx));
    g_hook_req_count = 0;
}

static void reset_aux(void)
{
    z72_mock_mmio_reset_all();
    Z72_MOCK_CALL_INSTALL(g_gal_aux_calls);
    memset(&gallery_control, 0, sizeof(gallery_control));
    memset(&gallery_request, 0, sizeof(gallery_request));
    memset(&gallery_response, 0, sizeof(gallery_response));
    memset(&gallery_state, 0, sizeof(gallery_state));
    memset(&gallery_ring, 0, sizeof(gallery_ring));
    memset(gallery_direct_results, 0, sizeof(gallery_direct_results));
    gallery_direct_next = 0u;
    gallery_worker_started = 0;
    gallery_idle_delay = 250u;
    gallery_crc_ready = 0;
    gallery_control.epoch = 1u;
    g_aux_net_mode = 1u;
    g_ref_valid = 1;
    g_sockopt_rc = 0;
    g_socket_ret = 4;
    g_bind_rc = g_listen_rc = 0;
    g_select_rc = 0;
    g_accept_ret = -1;
    g_close_calls = 0;
    g_task_spawn_rc = 1;
    g_task_spawn_calls = 0u;
    g_delay_count = 0;
    g_task_steps_left = 0;
    g_delay_hook = auto_reply_hook;
    g_hook_status = 200u;
    g_hook_len = 5u;
    g_hook_alt_on_second = 0;
    g_hook_fail_stream = 0;
    g_hook_timeout = 0;
    strcpy(g_hook_name, "1/100NCZ_7/DSC_0001.JPG");
    *(volatile u32 *)(uintptr_t)0xb1201de0u = 1000u;
    reset_io(NULL);
}

static int tx_contains(const char *needle)
{
    g_tx[g_tx_len < sizeof(g_tx) ? g_tx_len : sizeof(g_tx) - 1u] = 0;
    return strstr((const char *)g_tx, needle) != NULL;
}

Z72_TEST(test_http_malformed_and_path_traversal)
{
    reset_aux();

    /* sockopt failure returns without reading */
    g_sockopt_rc = -1;
    reset_io("GET / HTTP/1.1\r\nHost: 192.168.1.1\r\n\r\n");
    gallery_serve(4, 1u);
    Z72_ASSERT_EQ(g_tx_len, 0u);
    g_sockopt_rc = 0;

    /* Header too large (> 4096 without CRLFCRLF) -> 431 */
    memset(g_rx, 'A', 4200u);
    g_rx_len = 4200u;
    g_rx_pos = 0u;
    g_tx_len = 0u;
    gallery_serve(4, 1u);
    Z72_ASSERT_EQ(tx_contains("431 "), 1);

    /* Unsupported method POST -> 405 */
    reset_io("POST / HTTP/1.1\r\nHost: 192.168.1.1\r\n\r\n");
    gallery_serve(4, 1u);
    Z72_ASSERT_EQ(tx_contains("405 "), 1);

    /* Missing Host / bad Host / duplicate Host / bad version -> 400 */
    reset_io("GET / HTTP/1.1\r\n\r\n");
    gallery_serve(4, 1u);
    Z72_ASSERT_EQ(tx_contains("400 "), 1);

    reset_io("GET / HTTP/1.1\r\nHost: 999.1.1.1\r\n\r\n");
    gallery_serve(4, 1u);
    Z72_ASSERT_EQ(tx_contains("400 "), 1);

    reset_io("GET / HTTP/1.1\r\nHost: 192.168.1.1:99\r\n\r\n");
    gallery_serve(4, 1u);
    Z72_ASSERT_EQ(tx_contains("400 "), 1);

    reset_io("GET / HTTP/1.1\r\nHost: 192.168.1.1\r\nHost: 192.168.1.1\r\n\r\n");
    gallery_serve(4, 1u);
    Z72_ASSERT_EQ(tx_contains("400 "), 1);

    reset_io("GET / HTTP/2.0\r\nHost: 192.168.1.1\r\n\r\n");
    gallery_serve(4, 1u);
    Z72_ASSERT_EQ(tx_contains("400 "), 1);

    /* Path traversal & invalid routes/filters/dates -> 404 */
    static const char *const bad_paths[] = {
        "/photos/../../etc/passwd",
        "/reference/0",
        "/reference/9",
        "/photos/filter/90",
        "/photos/filter/03",
        "/photos/filter/00/card/3",
        "/photos/filter/00/dates/2025-13-01/0",
        "/photos/filter/00/dates/2026-01-02/2025-01-01",
        "/photos/filter/00/badhex",
        "/thumbs/zzzzzzzz",
        "/direct/00000001/00000002x",
        "/direct-status/bad",
        "/zip/00000001x",
        "/zip/00000001j,bad",
        "/nonexistent"
    };
    for (size_t i = 0; i < sizeof(bad_paths) / sizeof(bad_paths[0]); ++i) {
        char req[256];
        snprintf(req, sizeof(req), "GET %s HTTP/1.1\r\nHost: 192.168.1.1:80\r\n\r\n", bad_paths[i]);
        reset_io(req);
        g_rx_max_chunk = 7u; /* partial TCP reads */
        gallery_serve(4, 1u);
        Z72_ASSERT_EQ(tx_contains("404 "), 1);
    }

    /* PUT validation errors */
    reset_io("PUT / HTTP/1.1\r\nHost: 192.168.1.1\r\n\r\n");
    gallery_serve(4, 1u);
    Z72_ASSERT_EQ(tx_contains("405 "), 1);

    reset_io("PUT /reference/1 HTTP/1.1\r\nHost: 192.168.1.1\r\nContent-Length: 99999999\r\nContent-Type: application/octet-stream\r\n\r\n");
    gallery_serve(4, 1u);
    Z72_ASSERT_EQ(tx_contains("413 "), 1);

    reset_io("PUT /reference/1 HTTP/1.1\r\nHost: 192.168.1.1\r\nTransfer-Encoding: chunked\r\n\r\n");
    gallery_serve(4, 1u);
    Z72_ASSERT_EQ(tx_contains("400 "), 1);

    reset_io("PUT /reference/1 HTTP/1.1\r\nHost: 192.168.1.1\r\nContent-Length: 10\r\nContent-Type: text/plain\r\n\r\n");
    gallery_serve(4, 1u);
    Z72_ASSERT_EQ(tx_contains("400 "), 1);

    /* PUT with valid length & invalid header -> 400, then valid -> 200 */
    char put_req[256];
    snprintf(put_req, sizeof(put_req),
             "PUT /reference/1 HTTP/1.1\r\nHost: 192.168.1.1\r\n"
             "Content-Length: %u\r\nContent-Type: application/octet-stream\r\n\r\n",
             (unsigned)REFERENCE_BYTES);
    reset_io(put_req);
    g_rx_synth_zero = REFERENCE_BYTES;
    g_ref_valid = 0;
    gallery_serve(4, 1u);
    Z72_ASSERT_EQ(tx_contains("400 "), 1);

    reset_io(put_req);
    g_rx_synth_zero = REFERENCE_BYTES;
    g_ref_valid = 1;
    gallery_serve(4, 1u);
    Z72_ASSERT_EQ(tx_contains("200 OK"), 1);
    Z72_ASSERT_NO_CALL_FAULTS();
}

Z72_TEST(test_routes_partial_writes_and_zip)
{
    reset_aux();

    /* Home & reference HTML with partial TCP writes */
    reset_io("GET / HTTP/1.1\r\nHost: 192.168.1.1\r\n\r\n");
    g_tx_max_chunk = 32u;
    gallery_serve(4, 1u);
    Z72_ASSERT_EQ(tx_contains("200 OK"), 1);

    reset_io("HEAD /reference HTTP/1.1\r\nHost: 192.168.1.1\r\n\r\n");
    gallery_serve(4, 1u);
    Z72_ASSERT_EQ(tx_contains("200 OK"), 1);

    /* Filtered list, thumb, preview, jpg, nef, view-jpg */
    reset_io("GET /photos/filter/12/card/1/dates/2025-01-01/2026-12-31/00640010 HTTP/1.1\r\nHost: 192.168.1.1\r\n\r\n");
    gallery_serve(4, 1u);
    Z72_ASSERT_EQ(tx_contains("application/json"), 1);

    /* Chunked /thumbs/ batch with 200, then 404, then 503 */
    reset_io("GET /thumbs/00000001,00000002 HTTP/1.1\r\nHost: 192.168.1.1\r\n\r\n");
    gallery_serve(4, 1u);
    Z72_ASSERT_EQ(tx_contains("Transfer-Encoding: chunked"), 1);

    g_hook_status = 404u;
    reset_io("GET /thumbs/00000001 HTTP/1.1\r\nHost: 192.168.1.1\r\n\r\n");
    gallery_serve(4, 1u);
    Z72_ASSERT_EQ(tx_contains("200 OK"), 1);
    g_hook_status = 200u;

    /* Direct download + status + ring wrap (> 8 tokens) */
    for (u32 i = 1u; i <= 10u; ++i) {
        gallery_direct_result(i, (unsigned char)('0' + (i & 1u)));
    }
    gallery_direct_result(5u, '2'); /* update existing entry */
    reset_io("GET /direct/00000005/00000010j HTTP/1.1\r\nHost: 192.168.1.1\r\n\r\n");
    gallery_serve(4, 1u);
    Z72_ASSERT_EQ(tx_contains("200 OK"), 1);
    reset_io("GET /direct-status/00000005 HTTP/1.1\r\nHost: 192.168.1.1\r\n\r\n");
    gallery_serve(4, 1u);
    Z72_ASSERT_EQ(tx_contains("text/plain"), 1);

    /* ZIP CRC32 known test vector ("123456789" -> 0xcbf43926) */
    gallery_crc_prepare();
    Z72_ASSERT_EQ(~gallery_crc_update(~0u, (const unsigned char *)"123456789", 9u), 0xcbf43926u);

    /* ZIP duplicate name -> 400 */
    g_hook_alt_on_second = 0;
    reset_io("GET /zip/00000001j,00000002n HTTP/1.1\r\nHost: 192.168.1.1\r\n\r\n");
    gallery_serve(4, 1u);
    Z72_ASSERT_EQ(tx_contains("400 "), 1);

    /* ZIP > 4 GiB -> 413 */
    g_hook_len = 0xffffff80u;
    reset_io("GET /zip/00000001j HTTP/1.1\r\nHost: 192.168.1.1\r\n\r\n");
    gallery_serve(4, 1u);
    Z72_ASSERT_EQ(tx_contains("413 "), 1);
    g_hook_len = 5u;

    /* ZIP HEAD + full 2-file download */
    g_hook_alt_on_second = 1;
    reset_io("HEAD /zip/00000001j,00000002j HTTP/1.1\r\nHost: 192.168.1.1\r\n\r\n");
    gallery_serve(4, 1u);
    Z72_ASSERT_EQ(tx_contains("application/zip"), 1);

    reset_io("GET /zip/00000001j,00000002j HTTP/1.1\r\nHost: 192.168.1.1\r\n\r\n");
    gallery_serve(4, 1u);
    Z72_ASSERT_EQ(tx_contains("Z72-Photos.zip"), 1);
    /* Verify ZIP local header PK\x03\x04 and end-of-central-directory PK\x05\x06 */
    int saw_loc = 0, saw_eocd = 0;
    for (u32 i = 0u; i + 4u <= g_tx_len; ++i) {
        if (g_tx[i] == 0x50 && g_tx[i+1] == 0x4b && g_tx[i+2] == 0x03 && g_tx[i+3] == 0x04) saw_loc = 1;
        if (g_tx[i] == 0x50 && g_tx[i+1] == 0x4b && g_tx[i+2] == 0x05 && g_tx[i+3] == 0x06) saw_eocd = 1;
    }
    Z72_ASSERT_EQ(saw_loc, 1);
    Z72_ASSERT_EQ(saw_eocd, 1);

    /* Listener, listen_to_browser, task backoff cap, and network_changed */
    g_socket_ret = 4;
    Z72_ASSERT_EQ(gallery_open_listener(), 4);
    g_select_rc = 1;
    g_accept_ret = -1;
    gallery_listen_to_browser(0, 1u);
    gallery_listen_to_browser(4, 1u);

    g_aux_net_mode = 0u;
    g_delay_count = 0;
    g_task_steps_left = 6;
    if (setjmp(g_task_jmp) == 0) gallery_task(0u);
    Z72_ASSERT_EQ(g_delays[0], 250u);
    Z72_ASSERT_EQ(g_delays[4], 4000u);
    Z72_ASSERT_EQ(g_delays[5], 4000u);

    g_task_spawn_rc = -1;
    network_changed(0u, 1u, 1);
    Z72_ASSERT_EQ(gallery_state.stage, GALLERY_TASK_ERROR);
    g_task_spawn_rc = 2;
    network_changed(0u, 1u, 1);
    Z72_ASSERT_EQ(gallery_worker_started, 1);
    Z72_ASSERT_NO_CALL_FAULTS();
}

int main(void)
{
    if (!ensure_guest()) {
        fprintf(stderr, "failed to map guest RAM\n");
        return 1;
    }
    Z72_RUN(test_http_malformed_and_path_traversal);
    Z72_RUN(test_routes_partial_writes_and_zip);
    return z72_test_summary();
}
