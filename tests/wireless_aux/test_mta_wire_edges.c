/* SPDX-License-Identifier: MIT */
/* z72-test: wrap-src=extensions/plugins/android_mta/send_wire.c as=send_wire_ut.c */
/* z72-test: wrap-src=extensions/plugins/android_mta/send_tls.c as=send_tls_ut.c strip-asm=1 */
/* z72-test: include=extensions/plugins/android_mta */
/* z72-test: include=extensions/sdk/abi */
/* z72-test: include=tests/wireless_aux/stubs */
/* z72-test: arch=i686 */
/* Deep edge tests for extensions/plugins/android_mta/send_wire.c and
 * extensions/plugins/android_mta/send_tls.c (non-crypto framing, error,
 * partial-write, parallel-TLS, integrity-error, and timeout fallback paths). */

#define _GNU_SOURCE
#include "z72_test.h"
#include "z72_mock_mmio.h"

#if defined(_WIN32)
#include <windows.h>
#elif defined(__unix__)
#include <sys/mman.h>
#endif

#include "send_wire.h"
#include "send_tls.h"
#include "send_check.h"

void mta_wipe(void *data, u32 bytes)
{
    volatile unsigned char *p = data;
    while (bytes--) *p++ = 0u;
}

/* Minimal BearSSL stub implementations */
static unsigned char g_mock_enc_buf[MTA_TLS_RECORD_BYTES + 128u];
static int g_fallback_enc_calls = 0;
static int g_gcm_init_calls = 0;
static void stub_max_pt(const br_sslrec_out_class *const *c, size_t *s, size_t *e) { (void)c; *s = 0; *e = MTA_TLS_RECORD_BYTES; }
static unsigned char *stub_enc(const br_sslrec_out_class **c, int t, unsigned v, void *d, size_t *l)
{
    (void)c; (void)t; (void)v; (void)d;
    g_fallback_enc_calls++;
    *l += 29u;
    return g_mock_enc_buf;
}
static void stub_gcm_init(const br_sslrec_out_gcm_class **c, const br_block_ctr_class *ci,
                          const void *k, size_t kb, br_ghash g, const void *iv)
{
    (void)c; (void)ci; (void)k; (void)kb; (void)g; (void)iv;
    g_gcm_init_calls++;
}
const br_sslrec_out_gcm_class br_sslrec_out_gcm_vtable = {
    { sizeof(br_sslrec_gcm_context), stub_max_pt, stub_enc }, stub_gcm_init
};
const br_sslrec_out_gcm_class br_sslrec_in_gcm_vtable = {
    { sizeof(br_sslrec_gcm_context), stub_max_pt, stub_enc }, stub_gcm_init
};
const br_ec_impl br_ec_p256_m31 = { 0u };
const br_hash_class br_sha256_vtable = { 0u };

/* Mock SSL I/O stream */
static unsigned char g_rx[4096], g_tx[8192];
static size_t g_rx_len = 0, g_rx_pos = 0, g_tx_len = 0;
static int g_flush_fail = 0, g_write_fail = 0;
static int g_photo_write_override = -1;

static void io_reset(void)
{
    g_rx_len = g_rx_pos = g_tx_len = 0;
    g_flush_fail = g_write_fail = 0;
}
static void rx_push(const void *p, size_t n) { memcpy(g_rx + g_rx_len, p, n); g_rx_len += n; }
static void rx_push_str(const char *s) { rx_push(s, strlen(s)); }
static void rx_push_ws(unsigned op, int fin, const void *payload, size_t len)
{
    unsigned char mask[4] = { 0x12, 0x34, 0x56, 0x78 };
    unsigned char h[4];
    h[0] = (unsigned char)((fin ? 0x80u : 0u) | (op & 15u));
    if (len < 126u) {
        h[1] = (unsigned char)(0x80u | len);
        rx_push(h, 2);
    } else {
        h[1] = 0x80u | 126u;
        h[2] = (unsigned char)(len >> 8);
        h[3] = (unsigned char)(len & 255u);
        rx_push(h, 4);
    }
    rx_push(mask, 4);
    const unsigned char *s = payload;
    for (size_t i = 0; i < len; ++i) {
        unsigned char b = (unsigned char)(s[i] ^ mask[i & 3u]);
        rx_push(&b, 1);
    }
}

int br_sslio_read_all(br_sslio_context *ctx, void *dst, size_t len)
{
    (void)ctx;
    if (g_rx_pos + len > g_rx_len) return -1;
    memcpy(dst, g_rx + g_rx_pos, len);
    g_rx_pos += len;
    return 0;
}
int br_sslio_write_all(br_sslio_context *ctx, const void *src, size_t len)
{
    (void)ctx;
    if (g_write_fail) return -1;
    if (g_tx_len + len <= sizeof(g_tx)) {
        memcpy(g_tx + g_tx_len, src, len);
    }
    g_tx_len += len;
    return 0;
}
int br_sslio_flush(br_sslio_context *ctx) { (void)ctx; return g_flush_fail ? -1 : 0; }
void br_sha1_init(br_sha1_context *c) { (void)c; }
void br_sha1_update(br_sha1_context *c, const void *d, size_t l) { (void)c; (void)d; (void)l; }
void br_sha1_out(const br_sha1_context *c, void *o)
{
    (void)c;
    for (size_t i = 0; i < 20; ++i) ((unsigned char *)o)[i] = (unsigned char)i;
}
void br_sha256_init(br_sha256_context *c) { (void)c; }
void br_sha256_update(br_sha256_context *c, const void *d, size_t l) { (void)c; (void)d; (void)l; }
void br_sha256_out(const br_sha256_context *c, void *o) { (void)c; memset(o, 0x33, 32); }
void br_ssl_server_init_minf2g(br_ssl_server_context *cc, const br_x509_certificate *ch, size_t n, const br_ec_private_key *k)
{
    (void)cc; (void)ch; (void)n; (void)k;
}
void br_ssl_engine_set_gcm(br_ssl_engine_context *cc, const br_sslrec_out_gcm_class *in, const br_sslrec_out_gcm_class *out)
{
    (void)in;
    cc->out.vtable = &out->inner;
}
void br_ssl_engine_set_ec(br_ssl_engine_context *cc, const br_ec_impl *i) { (void)cc; (void)i; }
void br_ssl_engine_set_versions(br_ssl_engine_context *cc, unsigned a, unsigned b) { (void)cc; (void)a; (void)b; }
void br_ssl_engine_add_flags(br_ssl_engine_context *cc, uint32_t f) { (void)cc; (void)f; }
void br_ssl_engine_set_buffer(br_ssl_engine_context *cc, void *b, size_t l, int bi) { (void)l; (void)bi; cc->obuf = b; }
void br_ssl_engine_inject_entropy(br_ssl_engine_context *cc, const void *d, size_t l) { (void)cc; (void)d; (void)l; }
static int g_srv_reset_rc = 1;
static unsigned g_srv_state_rc = 0u;
int br_ssl_server_reset(br_ssl_server_context *cc) { (void)cc; return g_srv_reset_rc; }
void br_sslio_init(br_sslio_context *ctx, br_ssl_engine_context *eng,
                   int (*lr)(void *, unsigned char *, size_t), void *rc,
                   int (*lw)(void *, const unsigned char *, size_t), void *wc)
{
    (void)lr; (void)rc; (void)lw; (void)wc;
    ctx->engine = eng;
}
unsigned br_ssl_engine_current_state(const br_ssl_engine_context *cc) { (void)cc; return g_srv_state_rc; }
static size_t g_keygen_rc = 32u, g_pub_rc = 65u, g_sign_rc = 70u;
void br_hmac_drbg_init(br_hmac_drbg_context *c, const br_hash_class *d, const void *s, size_t l) { (void)c; (void)d; (void)s; (void)l; }
size_t br_ec_keygen(const void *r, const br_ec_impl *i, br_ec_private_key *k, void *b, int cu) { (void)r; (void)i; (void)k; (void)b; (void)cu; return g_keygen_rc; }
void br_hmac_drbg_generate(br_hmac_drbg_context *c, void *o, size_t l) { (void)c; memset(o, 0x7f, l); }
size_t br_ec_compute_pub(const br_ec_impl *i, br_ec_private_key *d, void *p, const br_ec_private_key *k) { (void)i; (void)d; (void)k; memset(p, 0x04, 65); return g_pub_rc; }
size_t br_ecdsa_i31_sign_asn1(const br_ec_impl *i, const br_hash_class *h, const void *hv, const br_ec_private_key *k, void *s) { (void)i; (void)h; (void)hv; (void)k; memset(s, 0x30, 70); return g_sign_rc; }

/* Include wrapped sources */
#include "send_wire_ut.c"
#include "send_tls_ut.c"

/* Override weak? No: send_wire calls mta_sender_tls_write_photo directly from send_tls_ut.c! */
static unsigned char g_photo_data[MTA_TLS_RECORD_BYTES * 2u + 100u];
static u32 g_photo_crcs[4];
static int g_photo_reads_left = 0;
static const void *mock_read_photo(void *ctx, const u32 **checks)
{
    (void)ctx;
    if (g_photo_reads_left <= 0) return NULL;
    g_photo_reads_left--;
    *checks = g_photo_crcs;
    return g_photo_data;
}
static u32 g_photo_consumed = 0u;
static void mock_consume_photo(void *ctx, u32 bytes) { (void)ctx; g_photo_consumed += bytes; }

static int g_low_write_calls = 0;
static int g_low_write_fail = 0;
static int g_low_write_chunk = 0;
static int g_low_read_calls = 0;
static int mock_low_write(void *sock, const unsigned char *buf, size_t n)
{
    (void)sock; (void)buf;
    g_low_write_calls++;
    if (g_low_write_fail) return -1;
    if (g_low_write_chunk > 0 && n > (size_t)g_low_write_chunk) return g_low_write_chunk;
    return (int)n;
}
static int mock_low_read(void *sock, unsigned char *buf, size_t n)
{
    (void)sock; (void)buf; (void)n;
    g_low_read_calls++;
    return 0;
}

static uint8_t *g_tls_guest_mem = NULL;
static int ensure_tls_guest(void)
{
    if (g_tls_guest_mem) return 1;
#if defined(_WIN32)
    void *p = VirtualAlloc((void *)(uintptr_t)0xb1201000u, 0x2000u,
                           MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!p) return 0;
    g_tls_guest_mem = p;
#elif defined(__unix__)
    int flags = MAP_PRIVATE | MAP_ANONYMOUS;
#ifdef MAP_FIXED_NOREPLACE
    flags |= MAP_FIXED_NOREPLACE;
#else
    flags |= MAP_FIXED;
#endif
    void *p = mmap((void *)(uintptr_t)0xb1201000u, 0x2000u,
                   PROT_READ | PROT_WRITE, flags, -1, 0);
    if (p == MAP_FAILED) return 0;
    g_tls_guest_mem = p;
#else
    return 0;
#endif
    return 1;
}

static void init_valid_batch(struct mta_send_batch *b)
{
    memset(b, 0, sizeof(*b));
    b->count = 1u;
    strcpy(b->task, "0123456789abcdef01234567");
    strcpy(b->sender, "abcdef01");
    strcpy(b->files[0].name, "DSC_0001.JPG");
    b->files[0].bytes = 64u;
}

Z72_TEST(test_send_wire_upgrade_download_and_malformed_ws)
{
    (void)g_photo_write_override;
    struct mta_send_batch batch;
    init_valid_batch(&batch);
    br_sslio_context io = {0};

    /* 1. Invalid batch rejected */
    batch.count = 0u;
    Z72_ASSERT_EQ(mta_send_invite(&io, &batch), 0);
    init_valid_batch(&batch);
    strcpy(batch.files[0].name, "../bad.jpg");
    Z72_ASSERT_EQ(mta_send_invite(&io, &batch), 0);
    init_valid_batch(&batch);

    /* 2. Upgrade missing headers rejected */
    io_reset();
    rx_push_str("GET /websocket HTTP/1.1\r\nHost: x\r\n\r\n");
    Z72_ASSERT_EQ(mta_send_invite(&io, &batch), 0);

    /* 3. Valid upgrade + versionNegotiation + sendRequest + acks */
    io_reset();
    rx_push_str("GET /websocket HTTP/1.1\r\n"
                "Sec-WebSocket-Key: 0123456789abcdef012345==\r\n"
                "Sec-WebSocket-Version: 13\r\n"
                "Connection: keep-alive, Upgrade\r\n"
                "Upgrade: websocket\r\n\r\n");
    rx_push_ws(1u, 1, "ack:0:versionNegotiation?{\"version\":1}", 38u);
    rx_push_ws(1u, 1, "ack:1:sendRequest?{}", 20u);
    Z72_ASSERT_EQ(mta_send_invite(&io, &batch), 1);

    /* 4. WS malformed frames: unmasked, reserved bit, close op, 127-len, bad cont */
    char out[CONTROL_BYTES];
    io_reset();
    rx_push("\x81\x01" "a", 3u); /* unmasked */
    Z72_ASSERT_EQ(read_text(&io, out), 0);
    io_reset();
    rx_push("\x91\x80\x00\x00\x00\x00", 6u); /* reserved bit */
    Z72_ASSERT_EQ(read_text(&io, out), 0);
    io_reset();
    rx_push_ws(8u, 1, "", 0u); /* close */
    Z72_ASSERT_EQ(read_text(&io, out), 0);
    io_reset();
    rx_push("\x81\xff\x00\x00\x00\x00", 6u); /* 64-bit length rejected */
    Z72_ASSERT_EQ(read_text(&io, out), 0);
    io_reset();
    rx_push_ws(0u, 1, "x", 1u); /* stray continuation */
    Z72_ASSERT_EQ(read_text(&io, out), 0);
    io_reset();
    rx_push_ws(1u, 1, "a\0b", 3u); /* NUL in text */
    Z72_ASSERT_EQ(read_text(&io, out), 0);
    io_reset();
    rx_push_ws(9u, 1, "ping", 4u); /* ping -> pong fails on write error */
    g_write_fail = 1;
    Z72_ASSERT_EQ(read_text(&io, out), 0);

    /* 5. mta_send_download full TAR streaming & CRC check + missing Content-Type */
    memset(g_photo_data, 0xab, 64u);
    g_photo_crcs[0] = mta_photo_crc(g_photo_data, 64u);
    g_photo_reads_left = 1;
    g_photo_consumed = 0u;
    io_reset();
    rx_push_str("GET /download?taskId=0123456789abcdef01234567 HTTP/1.1\r\n"
                "Content-Type: application/x-tar\r\n\r\n");
    Z72_ASSERT_EQ(mta_send_download(&io, &batch, mock_read_photo, mock_consume_photo, NULL), 1);
    Z72_ASSERT_EQ(g_photo_consumed, 64u);

    io_reset();
    rx_push_str("GET /download?taskId=0123456789abcdef01234567 HTTP/1.1\r\n\r\n");
    Z72_ASSERT_EQ(mta_send_download(&io, &batch, mock_read_photo, mock_consume_photo, NULL), 0);

    /* 6. mta_send_confirmed edge rejections */
    const char *conf_msg = "action:1:status?{\"taskId\":\"0123456789abcdef01234567\",\"type\":1,\"s\":\"a\\nb\"}";
    io_reset();
    rx_push_ws(1u, 1, conf_msg, strlen(conf_msg));
    Z72_ASSERT_EQ(mta_send_confirmed(&io, &batch), 1);
    io_reset();
    rx_push_ws(1u, 1, "action:12345678901:status?{}", 28u); /* id > 10 */
    Z72_ASSERT_EQ(mta_send_confirmed(&io, &batch), 0);
}

Z72_TEST(test_send_tls_drain_cert_and_integrity_edges)
{
    /* Certificate error branches & happy path */
    struct mta_sender_tls_identity id;
    unsigned char ent[MTA_ENTROPY_BYTES] = {1};
    g_keygen_rc = 0u;
    Z72_ASSERT_EQ(mta_sender_certificate(&id, ent), 0);
    g_keygen_rc = 32u;
    g_sign_rc = 0u;
    Z72_ASSERT_EQ(mta_sender_certificate(&id, ent), 0);
    g_sign_rc = 70u;
    Z72_ASSERT_EQ(mta_sender_certificate(&id, ent), 1);
    Z72_ASSERT_GT(id.certificate.data_len, 100u);

    /* Accept with empty cert fails; accept with valid cert & mailboxes sets up pipeline */
    struct mta_sender_tls_channel ch = {0};
    struct mta_tls_mailbox mb[MTA_TLS_SLOTS] = {0};
    volatile u32 par = 0u;
    id.certificate.data_len = 0u;
    Z72_ASSERT_EQ(mta_sender_tls_accept(&ch, &id, ent, NULL, mock_low_read, mock_low_write, mb, &par), 0);
    id.certificate.data_len = 200u;
    g_srv_reset_rc = 0;
    Z72_ASSERT_EQ(mta_sender_tls_accept(&ch, &id, ent, NULL, mock_low_read, mock_low_write, mb, &par), 0);
    g_srv_reset_rc = 1;
    Z72_ASSERT_EQ(mta_sender_tls_accept(&ch, &id, ent, NULL, mock_low_read, mock_low_write, mb, &par), 1);

    /* Drain partial writes & download_read / download_write mismatch restoring obuf */
    static unsigned char orig_obuf[64], temp_obuf[64];
    pipeline.engine->obuf = temp_obuf;
    pipeline.original_buffer = orig_obuf;
    pipeline.record_bytes = 32u;
    g_low_write_fail = 0;
    g_low_write_chunk = 8;
    Z72_ASSERT_EQ(download_write(NULL, temp_obuf, 16u), -1); /* wrong length restores obuf */
    Z72_ASSERT_EQ(pipeline.engine->obuf == orig_obuf, 1);

    pipeline.engine->obuf = temp_obuf;
    pipeline.original_buffer = orig_obuf;
    pipeline.record_bytes = 16u;
    Z72_ASSERT_EQ(download_write(NULL, temp_obuf, 16u), 16);
    Z72_ASSERT_EQ(pipeline.pending_bytes, 16u);
    Z72_ASSERT_EQ(download_read(NULL, temp_obuf, 4u), 0);
    Z72_ASSERT_EQ(pipeline.pending_bytes, 0u);

    /* Finish download with failed drain */
    pipeline.pending = temp_obuf;
    pipeline.pending_bytes = 10u;
    g_low_write_fail = 1;
    Z72_ASSERT_EQ(mta_sender_tls_finish_download(1), 0);
    g_low_write_fail = 0;

    /* write_checked_photo integrity mismatch sets MTA_INTEGRITY_JPEG_SLOT */
    Z72_ASSERT_EQ(mta_sender_tls_accept(&ch, &id, ent, NULL, mock_low_read, mock_low_write, mb, &par), 1);
    g_photo_crcs[0] = 0xdeadbeefu;
    Z72_ASSERT_EQ(mta_sender_tls_write_photo(&ch.io, g_photo_data, 64u, g_photo_crcs), 0);
    u32 err_off = 0u;
    Z72_ASSERT_EQ(mta_tls_integrity(&err_off), MTA_INTEGRITY_JPEG_SLOT);

    /* Parallel photo path with no peer -> PARALLEL_NO_PEER */
    Z72_ASSERT_EQ(mta_sender_tls_accept(&ch, &id, ent, NULL, mock_low_read, mock_low_write, mb, &par), 1);
    g_photo_crcs[0] = mta_photo_crc(g_photo_data, MTA_TLS_RECORD_BYTES);
    g_photo_crcs[1] = mta_photo_crc(g_photo_data + MTA_TLS_RECORD_BYTES, MTA_TLS_RECORD_BYTES);
    Z72_ASSERT_EQ(mta_sender_tls_write_photo(&ch.io, g_photo_data, 2u * MTA_TLS_RECORD_BYTES, g_photo_crcs), 1);
    Z72_ASSERT_EQ(mta_tls_parallel_state(), PARALLEL_NO_PEER);

    /* Engine mismatch -> PARALLEL_ENGINE */
    par = 1u;
    ch.server.eng.version_out = 0x0301u;
    Z72_ASSERT_EQ(mta_sender_tls_write_photo(&ch.io, g_photo_data, 2u * MTA_TLS_RECORD_BYTES, g_photo_crcs), 1);
    Z72_ASSERT_EQ(mta_tls_parallel_state(), PARALLEL_ENGINE);

    /* Stats getters */
    Z72_ASSERT_EQ(mta_tls_main_records(), 0u);
    Z72_ASSERT_EQ(mta_tls_pipelined_records(), 0u);
    Z72_ASSERT_EQ(mta_tls_reply_wait_ms(), 0u);
    Z72_ASSERT_EQ(mta_tls_parallel_pairs(), 0u);
}

int main(void)
{
    if (!ensure_tls_guest()) {
        fprintf(stderr, "failed to map TLS guest tick page\n");
        return 1;
    }
    Z72_RUN(test_send_wire_upgrade_download_and_malformed_ws);
    Z72_RUN(test_send_tls_drain_cert_and_integrity_edges);
    return z72_test_summary();
}
