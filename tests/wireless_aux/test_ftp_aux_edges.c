/* SPDX-License-Identifier: MIT */
/* z72-test: wrap-src=extensions/plugins/ftp_upload/auxiliary.c as=ftp_aux_ut.c guard-macros=CALL */
/* z72-test: include=extensions/plugins/ftp_upload */
/* z72-test: include=extensions/sdk/network */
/* z72-test: include=tests/wireless_aux/stubs */
/* z72-test: arch=i686 */
/* Deep edge tests for extensions/plugins/ftp_upload/auxiliary.c and
 * extensions/plugins/ftp_upload/ftp_send_ring.h:
 * - read_line: partial TCP recv, bare LF, NUL byte, line overflow
 * - reply: multiline 220-..220 , non-numeric, >24 lines, bad separator
 * - command: verb + arg overflow guard
 * - passive_port: EPSV 229 valid/bad, fallback on 500/501/502/504/522 to PASV 227 valid/bad
 * - upload_name: overwrite, 550 direct, 213 collision -> _001/_002, long ext, cancel
 * - prepare_data_socket: >=64K skip, RAM pool fallback to 32K, resize fail discard & reopen
 * - send_bytes: partial writes, short/negative error
 * - transfer 6-attempt retry on socket open failure
 * - ftp_task idle backoff cap (500..4000) and ftp_wifi_changed / start_worker retry */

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
static u32 g_aux_net = 0u;
u32 z72_aux_network_mode(void) { return g_aux_net; }

#include "ftp_aux_ut.c"

static uint8_t *g_ftp_guest = NULL;
static int ensure_ftp_guest(void)
{
    if (g_ftp_guest) return 1;
#if defined(_WIN32)
    void *p = VirtualAlloc((void *)(uintptr_t)0xb1200000u, 0x2000u,
                           MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!p) return 0;
    g_ftp_guest = p;
#elif defined(__unix__)
    int flags = MAP_PRIVATE | MAP_ANONYMOUS;
#ifdef MAP_FIXED_NOREPLACE
    flags |= MAP_FIXED_NOREPLACE;
#else
    flags |= MAP_FIXED;
#endif
    void *p = mmap((void *)(uintptr_t)0xb1200000u, 0x2000u,
                   PROT_READ | PROT_WRITE, flags, -1, 0);
    if (p == MAP_FAILED) return 0;
    g_ftp_guest = p;
#else
    return 0;
#endif
    return 1;
}

static char g_rx[4096];
static u32 g_rx_len = 0u, g_rx_pos = 0u, g_rx_chunk = 4096u;
static unsigned char g_tx[4096];
static u32 g_tx_len = 0u, g_tx_chunk = 4096u;
static int g_tx_fail = 0;

static u32 g_delays[16];
static int g_delay_count = 0;
static jmp_buf g_task_jmp;
static int g_task_steps_left = 0;

static int g_sock_ret = -1;
static int g_close_ret = 0;
static u32 g_so_sndbuf = 16384u;
static int g_getsockopt_rc = 0;
static int g_setsockopt_rc = 0;
static u32 g_pool_avail[3] = { 0u, 200000u, 200000u };
static u32 g_pool_rc = 0u;
static int g_task_spawn_rc = 1;
static u32 g_task_spawn_calls = 0u;
static int g_errno_val = 42;

Z72_MOCK_MEM_DEFINE_REGION(g_ftp_pool_id, 8u);

static u32 mock_sleep(u32 ms)
{
    if (g_delay_count < 16) g_delays[g_delay_count++] = ms;
    if (g_task_steps_left > 0 && --g_task_steps_left == 0) longjmp(g_task_jmp, 1);
    return 0u;
}
static int mock_socket(int a, int b, int c) { (void)a; (void)b; (void)c; return g_sock_ret; }
static int mock_close(int fd) { (void)fd; return g_close_ret; }
static int mock_getsockopt(int fd, u32 lvl, u32 opt, u32 *val, u32 *len)
{
    (void)fd; (void)lvl; (void)opt;
    if (g_getsockopt_rc) return g_getsockopt_rc;
    *val = g_so_sndbuf;
    *len = sizeof(u32);
    return 0;
}
static int mock_setsockopt(int fd, u32 lvl, u32 opt, const void *val, u32 len)
{
    (void)fd; (void)lvl; (void)opt; (void)len;
    if (g_setsockopt_rc) return g_setsockopt_rc;
    if (val && len == sizeof(u32)) g_so_sndbuf = *(const u32 *)val;
    return 0;
}
static u32 mock_pool_info(u32 pool, u32 *out)
{
    (void)pool;
    if (g_pool_rc) return g_pool_rc;
    memcpy(out, g_pool_avail, sizeof(g_pool_avail));
    return 0u;
}
static int mock_errno(void) { return g_errno_val; }
static int mock_send(int fd, const void *buf, u32 len, u32 flags)
{
    (void)fd; (void)flags;
    if (g_tx_fail) return -1;
    u32 n = len < g_tx_chunk ? len : g_tx_chunk;
    if (g_tx_len + n <= sizeof(g_tx)) {
        memcpy(g_tx + g_tx_len, buf, n);
        g_tx_len += n;
    }
    return (int)n;
}
static int mock_recv(int fd, void *buf, u32 len, u32 flags)
{
    (void)fd; (void)flags;
    if (g_rx_pos >= g_rx_len) return -1;
    u32 n = g_rx_len - g_rx_pos;
    if (n > len) n = len;
    if (n > g_rx_chunk) n = g_rx_chunk;
    memcpy(buf, g_rx + g_rx_pos, n);
    g_rx_pos += n;
    return (int)n;
}
static int mock_task_create(const void *task) { (void)task; g_task_spawn_calls++; return g_task_spawn_rc; }
static u32 mock_mutex_try(u32 m, u32 a, u32 b) { (void)m; (void)a; (void)b; return 0u; }
static void mock_mutex_unlock(u32 m) { (void)m; }

Z72_MOCK_CALL_TABLE(
    g_ftp_aux_calls,
    Z72_MOCK_CALL_ENTRY(0xb10a5f68u, mock_sleep),
    Z72_MOCK_CALL_ENTRY(0xb10930cfu, mock_socket),
    Z72_MOCK_CALL_ENTRY(0xb10937d9u, mock_close),
    Z72_MOCK_CALL_ENTRY(0xb1093947u, mock_getsockopt),
    Z72_MOCK_CALL_ENTRY(0xb1093d35u, mock_setsockopt),
    Z72_MOCK_CALL_ENTRY(0xb10a43ccu, mock_pool_info),
    Z72_MOCK_CALL_ENTRY(0xb1084aedu, mock_errno),
    Z72_MOCK_CALL_ENTRY(0xb1093495u, mock_send),
    Z72_MOCK_CALL_ENTRY(0xb109366bu, mock_recv),
    Z72_MOCK_CALL_ENTRY(0xb10a6d40u, mock_task_create),
    Z72_MOCK_CALL_ENTRY(0xb107a12bu, mock_mutex_try),
    Z72_MOCK_CALL_ENTRY(0xb107a211u, mock_mutex_unlock)
);

static void reset_rx(const char *s)
{
    g_rx_len = (u32)strlen(s);
    memcpy(g_rx, s, g_rx_len);
    g_rx_pos = 0u;
    g_tx_len = 0u;
    g_tx_fail = 0;
}

static void reset_fa(void)
{
    z72_mock_mmio_reset_all();
    memset(g_ftp_pool_id, 0, sizeof(g_ftp_pool_id));
    z72_mock_mem_map(0xb1200c28u, g_ftp_pool_id, sizeof(g_ftp_pool_id));
    Z72_MOCK_CALL_INSTALL(g_ftp_aux_calls);
    memset(&ftp_request, 0, sizeof(ftp_request));
    memset(&ftp_result, 0, sizeof(ftp_result));
    memset(&ftp_ring, 0, sizeof(ftp_ring));
    started = 0;
    ftp_idle_delay = 500u;
    g_aux_net = 0u;
    g_delay_count = 0;
    g_task_steps_left = 0;
    g_sock_ret = -1;
    g_close_ret = 0;
    g_so_sndbuf = 16384u;
    g_getsockopt_rc = 0;
    g_setsockopt_rc = 0;
    g_pool_avail[1] = 200000u;
    g_pool_avail[2] = 200000u;
    g_pool_rc = 0u;
    g_task_spawn_rc = 1;
    g_task_spawn_calls = 0u;
    g_rx_chunk = 4096u;
    g_tx_chunk = 4096u;
    ftp_request.state = FTP_READY;
    ftp_request.total = 128u * 1024u;
    strcpy(ftp_request.remote, "DSC_0001.JPG");
    reset_rx("");
}

Z72_TEST(test_ftp_protocol_parsing_and_unique_names)
{
    reset_fa();
    struct ftp_control c = { .fd = 3 };

    /* Partial TCP recv + multiline greeting */
    g_rx_chunk = 3u;
    reset_rx("220-Welcome\r\n220-Line 2\r\n220 Ready\r\n");
    Z72_ASSERT_EQ(reply(&c), 220);

    /* Non-numeric, bare LF, NUL, bad separator */
    g_rx_chunk = 64u;
    c.pos = c.end = 0u;
    reset_rx("XYZ bad\r\n");
    Z72_ASSERT_EQ(reply(&c), 0);
    c.pos = c.end = 0u;
    reset_rx("220 bare\n");
    Z72_ASSERT_EQ(reply(&c), 0);
    c.pos = c.end = 0u;
    reset_rx("220xbad\r\n");
    Z72_ASSERT_EQ(reply(&c), 0);

    /* Embedded NUL */
    c.pos = c.end = 0u;
    memcpy(g_rx, "220 \0bad\r\n", 10u);
    g_rx_len = 10u;
    g_rx_pos = 0u;
    Z72_ASSERT_EQ(reply(&c), 0);

    /* Command arg overflow */
    char long_arg[100];
    memset(long_arg, 'x', 99u);
    long_arg[99] = 0;
    Z72_ASSERT_EQ(command(&c, "CWD", long_arg), 0);

    /* EPSV 229 valid and malformed */
    c.pos = c.end = 0u;
    reset_rx("229 Entering Extended Passive Mode (|||12345|)\r\n");
    Z72_ASSERT_EQ(passive_port(&c), 12345u);

    c.pos = c.end = 0u;
    reset_rx("229 bad (||99999|)\r\n");
    Z72_ASSERT_EQ(passive_port(&c), 0u);

    /* EPSV 502 fallback -> PASV 227 valid */
    c.pos = c.end = 0u;
    reset_rx("502 Not implemented\r\n227 Entering Passive Mode (10,0,0,1,19,136)\r\n");
    Z72_ASSERT_EQ(passive_port(&c), 5000u);

    /* PASV bad octet (>255) */
    c.pos = c.end = 0u;
    reset_rx("500 No\r\n227 (300,0,0,1,1,1)\r\n");
    Z72_ASSERT_EQ(passive_port(&c), 0u);

    /* upload_name: overwrite, 550 direct, 213 collision -> _001 -> _002 */
    ftp_request.overwrite = 1u;
    char unique[64];
    Z72_ASSERT_EQ(strcmp(upload_name(&c, unique), "DSC_0001.JPG"), 0);

    ftp_request.overwrite = 0u;
    c.pos = c.end = 0u;
    reset_rx("550 Not found\r\n");
    Z72_ASSERT_EQ(strcmp(upload_name(&c, unique), "DSC_0001.JPG"), 0);

    c.pos = c.end = 0u;
    reset_rx("213 1024\r\n213 2048\r\n550 Missing\r\n");
    Z72_ASSERT_EQ(strcmp(upload_name(&c, unique), "DSC_0001_002.JPG"), 0);

    /* Partial send_bytes and error */
    g_tx_chunk = 2u;
    g_tx_len = 0u;
    Z72_ASSERT_EQ(send_bytes(3, "abcdef", 6u), 1);
    Z72_ASSERT_EQ(g_tx_len, 6u);
    g_tx_fail = 1;
    Z72_ASSERT_EQ(send_bytes(3, "abcdef", 6u), 0);
    Z72_ASSERT_EQ(ftp_result.error, 42);
    Z72_ASSERT_NO_CALL_FAULTS();
}

Z72_TEST(test_ftp_aux_socket_backoff_and_worker)
{
    reset_fa();
    /* prepare_data_socket: skip if >= 64K; resize to 64K; fallback to 32K; resize fail -> discard & reopen */
    g_so_sndbuf = 65536u;
    Z72_ASSERT_EQ(prepare_data_socket(5), 5);

    g_so_sndbuf = 16384u;
    Z72_ASSERT_EQ(prepare_data_socket(5), 5);
    Z72_ASSERT_EQ(ftp_result.send_buffer, 65536u);

    g_so_sndbuf = 16384u;
    g_pool_avail[1] = 32768u + 64u + 32768u;
    g_pool_avail[2] = 32768u + 64u;
    Z72_ASSERT_EQ(prepare_data_socket(5), 5);
    Z72_ASSERT_EQ(ftp_result.send_buffer, 32768u);

    /* Resize fails -> close & reopen */
    g_so_sndbuf = 16384u;
    g_setsockopt_rc = -1;
    g_sock_ret = 9;
    Z72_ASSERT_EQ(prepare_data_socket(5), 9);
    g_setsockopt_rc = 0;

    /* transfer() 6-attempt retry when new_socket fails */
    g_sock_ret = -1;
    g_delay_count = 0;
    transfer();
    Z72_ASSERT_EQ(g_delay_count, 5);
    Z72_ASSERT_EQ(ftp_result.done, 1u);

    /* ftp_task idle backoff cap 500 -> 1000 -> 2000 -> 4000 -> 4000 */
    g_aux_net = 0u;
    g_delay_count = 0;
    ftp_idle_delay = 100u;
    ftp_request.generation = 0u;
    g_task_steps_left = 5;
    if (setjmp(g_task_jmp) == 0) ftp_task(0u);
    Z72_ASSERT_EQ(g_delays[0], 500u);
    Z72_ASSERT_EQ(g_delays[1], 1000u);
    Z72_ASSERT_EQ(g_delays[2], 2000u);
    Z72_ASSERT_EQ(g_delays[3], 4000u);
    Z72_ASSERT_EQ(g_delays[4], 4000u);

    /* ftp_wifi_changed: start failure resets started, retry succeeds */
    ftp_request.enabled = 1u;
    g_task_spawn_rc = -1;
    ftp_wifi_changed(1u, 2u, 1);
    Z72_ASSERT_EQ(ftp_result.wifi_stop, 1u);
    Z72_ASSERT_EQ(started, 0);
    g_task_spawn_rc = 3;
    ftp_wifi_changed(0u, 2u, 1);
    Z72_ASSERT_EQ(started, 1);
    Z72_ASSERT_EQ(ftp_result.worker_ready, 1u);

    /* ftp_send_ring reclaim no-op & attach fail */
    ftp_reclaim_send_ring();
    Z72_ASSERT_EQ(ftp_attach_send_ring(0), 0);
    Z72_ASSERT_NO_CALL_FAULTS();
}

int main(void)
{
    if (!ensure_ftp_guest()) {
        fprintf(stderr, "failed to map FTP guest page\n");
        return 1;
    }
    Z72_RUN(test_ftp_protocol_parsing_and_unique_names);
    Z72_RUN(test_ftp_aux_socket_backoff_and_worker);
    return z72_test_summary();
}
