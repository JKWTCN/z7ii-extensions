/* SPDX-License-Identifier: MIT */
/* z72-test: flags=-Wno-sign-compare */
/* Host C tests for host/dev_file_write.h (included by tools/usb_gdb/stage.c). */
#include "z72.h"
#include "z72_test.h"

typedef z72_u32 u32;
typedef unsigned long long u64;

static void *mock_native_call(u32 address);
#define Z72_CARD_CALL(a, r, ...) ((r (*)(__VA_ARGS__))mock_native_call(a))
#define NATIVE(a, r, ...) ((r (*)(__VA_ARGS__))mock_native_call(a))

#include "card_read.h"
#define Z72_CARD_SLOTS_H
enum { Z72_CARD_CFB = 0, Z72_CARD_SD = 1 };

/* Mock photo_capture_state.h before dev_file_write.h includes it. */
#define Z72_PHOTO_CAPTURE_STATE_H
static int mock_powering_off;
static int z72_photo_powering_off(void) { return mock_powering_off; }

/* Stage/protocol symbols expected by host/dev_file_write.h */
enum { CHUNK = 65536, FILE_MISSING = 0x043a0084u };
#include "../../extensions/plugins/diagnostics/usb_file_protocol.h"

static char remote_path[264];
static int mock_card_ready = 1;
static int mock_path_valid = 1;
static int card_path(void) { return mock_path_valid; }
static char z72_ready_drive(u32 slot) { return mock_card_ready ? (slot == Z72_CARD_SD ? 'B' : 'A') : 0; }

#include "../../host/dev_file_write.h"

/* ------------------------------------------------------------------ mock FS */
static int mock_writer_open;
static int mock_writer_close_calls;
static int mock_reader_open;
static int mock_reader_close_calls;
static int mock_remove_calls;
static char last_removed_path[PATH_LIMIT];
static unsigned char mock_temp_bytes[131072];
static u32 mock_temp_size;
static u32 mock_next_crc = 0x12345678u;

static void mock_reset(void)
{
    memset(&file_write, 0, sizeof(file_write));
    memset(rename_from, 0, sizeof(rename_from));
    rename_size = 0;
    mock_powering_off = 0;
    mock_card_ready = 1;
    mock_path_valid = 1;
    mock_writer_open = 0;
    mock_writer_close_calls = 0;
    mock_reader_open = 0;
    mock_reader_close_calls = 0;
    mock_remove_calls = 0;
    last_removed_path[0] = 0;
    mock_temp_size = 0;
    snprintf(remote_path, sizeof(remote_path), "A:\\TEST\\FILE.BIN");
}

static void fw_cache_nop(volatile void *p, u32 n) { (void)p; (void)n; }
static u32 fw_is_dir(const char *path) { (void)path; return 0; }

static char open_target[PATH_LIMIT];
static void fw_open_init(u32 *file, const char *path)
{
    (void)file;
    snprintf(open_target, sizeof(open_target), "%s", path);
}

static u32 fw_open(u32 *file, u32 a, u32 b)
{
    (void)a; (void)b;
    if (file_write.temporary[0] && strcmp(open_target, file_write.temporary) == 0) {
        mock_reader_open = 1;
        file[0] = 7u;
        file[6] = mock_temp_size;
        file[7] = 0;
        return FS_OK;
    }
    return FILE_MISSING;
}

static u32 fw_close(u32 *file)
{
    (void)file;
    ++mock_reader_close_calls;
    mock_reader_open = 0;
    return FS_OK;
}

struct read_req { u32 kind; void *buffer; u32 capacity; };
static u32 fw_read(u32 *file, void *req_ptr, u32 size, u32 *actual)
{
    (void)file;
    struct read_req *req = (struct read_req *)req_ptr;
    u32 want = size > 0 ? size : 0;
    if (want > mock_temp_size) want = mock_temp_size;
    memcpy(req->buffer, mock_temp_bytes, want);
    *actual = size > mock_temp_size ? mock_temp_size : size;
    /* card_read passes size = count + eof; return exact count requested by verify_file_write. */
    if (size == CHUNK) *actual = CHUNK;
    else if (size > 0 && size == (mock_temp_size - file_write.offset) + 1u) *actual = size - 1u;
    return FS_OK;
}

static int fw_create(const char *path, u32 flags)
{
    (void)path; (void)flags;
    mock_writer_open = 1;
    return 42;
}

static u32 fw_close_writer(int handle)
{
    (void)handle;
    ++mock_writer_close_calls;
    mock_writer_open = 0;
    return 0;
}

static u32 fw_remove(const char *path)
{
    ++mock_remove_calls;
    snprintf(last_removed_path, sizeof(last_removed_path), "%s", path);
    return 0;
}

static u32 fw_rename(const char *a, const char *b) { (void)a; (void)b; return 0; }
static u32 fw_mkdir(const char *p, u32 a) { (void)p; (void)a; return FS_OK; }
static u32 fw_crc(u32 crc, const void *buf, u32 len) { (void)buf; (void)len; return crc ^ mock_next_crc; }

static void *mock_native_call(u32 address)
{
    switch (address) {
    case 0x1034f9edu: case 0x1034fa29u: return (void *)fw_cache_nop;
    case 0x104d3ef1u: return (void *)fw_is_dir;
    case 0x104d3c01u: return (void *)fw_open_init;
    case 0x104d3c05u: return (void *)fw_open;
    case 0x104d3c91u: return (void *)fw_close;
    case 0x104d3d83u: return (void *)fw_read;
    case 0x105beb2bu: return (void *)fw_create;
    case 0x105be9ddu: return (void *)fw_close_writer;
    case 0x105beb81u: return (void *)fw_remove;
    case 0x105beb5bu: return (void *)fw_rename;
    case 0x104d3ea5u: return (void *)fw_mkdir;
    case 0x105ad2d3u: return (void *)fw_crc;
    default:
        fprintf(stderr, "Unstubbed native call 0x%08x\n", address);
        abort();
    }
}

/* -------------------------------------------------------------------- tests */
Z72_TEST(test_verify_unready_card_cancels_and_closes_writer)
{
    mock_reset();
    struct log_reply out;
    memset(&out, 0, sizeof(out));

    /* FILE_BEGIN for 1024-byte file */
    u32 begin_pkt[8] = { 32, 0, 1, FILE_BEGIN, 1024, 0, 0x000001u, 0 };
    Z72_ASSERT_EQ(modify_file(begin_pkt, &out), (u32)LOG_OK);
    Z72_ASSERT_EQ(file_write.phase, (u32)FILE_WRITING);
    Z72_ASSERT_EQ(mock_writer_open, 1);
    file_write.offset = 1024;
    mock_temp_size = 1024;

    /* Card removed before FILE_VERIFY */
    mock_card_ready = 0;
    u32 verify_pkt[4] = { 16, 0, 2, FILE_VERIFY };
    Z72_ASSERT_EQ(modify_file(verify_pkt, &out), (u32)LOG_BUSY);

    /* Must have cancelled write, closed open writer handle, and cleared temp path. */
    Z72_ASSERT_EQ(file_write.phase, (u32)FILE_CLOSED);
    Z72_ASSERT_EQ(mock_writer_open, 0);
    Z72_ASSERT_EQ(mock_writer_close_calls, 1);
    Z72_ASSERT_EQ(mock_remove_calls, 1);
    Z72_ASSERT_EQ(file_write.temporary[0], 0);
}

Z72_TEST(test_commit_unready_card_cancels_and_clears_temp)
{
    mock_reset();
    struct log_reply out;
    memset(&out, 0, sizeof(out));

    u32 begin_pkt[8] = { 32, 0, 1, FILE_BEGIN, 512, 0, 0x000002u, 0 };
    Z72_ASSERT_EQ(modify_file(begin_pkt, &out), (u32)LOG_OK);
    file_write.offset = 512;
    mock_temp_size = 512;

    u32 verify_pkt[4] = { 16, 0, 2, FILE_VERIFY };
    Z72_ASSERT_EQ(modify_file(verify_pkt, &out), (u32)LOG_OK);
    Z72_ASSERT_EQ(file_write.phase, (u32)FILE_VERIFIED);
    Z72_ASSERT_NE(file_write.temporary[0], 0);

    /* Powering off right before FILE_COMMIT */
    mock_powering_off = 1;
    u32 commit_pkt[5] = { 20, 0, 3, FILE_COMMIT, file_write.crc };
    Z72_ASSERT_EQ(modify_file(commit_pkt, &out), (u32)LOG_BUSY);

    Z72_ASSERT_EQ(file_write.phase, (u32)FILE_CLOSED);
    Z72_ASSERT_EQ(mock_remove_calls, 1);
    Z72_ASSERT_EQ(file_write.temporary[0], 0);
}

Z72_TEST(test_verify_mid_read_unready_card_closes_reader)
{
    mock_reset();
    struct log_reply out;
    memset(&out, 0, sizeof(out));

    u32 total = CHUNK + 1024u;
    u32 begin_pkt[8] = { 32, 0, 1, FILE_BEGIN, total, 0, 0x000003u, 0 };
    Z72_ASSERT_EQ(modify_file(begin_pkt, &out), (u32)LOG_OK);
    file_write.offset = total;
    mock_temp_size = total;

    /* First verify chunk transitions FILE_WRITING -> FILE_VERIFYING (reader open). */
    u32 verify_pkt[4] = { 16, 0, 2, FILE_VERIFY };
    Z72_ASSERT_EQ(modify_file(verify_pkt, &out), (u32)LOG_OK);
    Z72_ASSERT_EQ(file_write.phase, (u32)FILE_VERIFYING);
    Z72_ASSERT_EQ(mock_reader_open, 1);

    /* Card removed before second verify chunk. */
    mock_card_ready = 0;
    Z72_ASSERT_EQ(modify_file(verify_pkt, &out), (u32)LOG_BUSY);

    Z72_ASSERT_EQ(file_write.phase, (u32)FILE_CLOSED);
    Z72_ASSERT_EQ(mock_reader_open, 0);
    Z72_ASSERT_EQ(mock_reader_close_calls, 1);
    Z72_ASSERT_EQ(mock_remove_calls, 1);
}

Z72_TEST(test_verify_idle_returns_busy_without_clearing_rename)
{
    mock_reset();
    struct log_reply out;
    memset(&out, 0, sizeof(out));
    snprintf(rename_from, sizeof(rename_from), "A:\\TEST\\OLD.BIN");

    u32 verify_pkt[4] = { 16, 0, 1, FILE_VERIFY };
    Z72_ASSERT_EQ(modify_file(verify_pkt, &out), (u32)LOG_BUSY);
    Z72_ASSERT_STR_EQ(rename_from, "A:\\TEST\\OLD.BIN");
    Z72_ASSERT_EQ(mock_remove_calls, 0);
}

Z72_TEST(test_allowed_path_guards_and_file_ops_edges)
{
    mock_reset();
    /* Protected system paths and invalid FAT/exFAT names must be rejected. */
    Z72_ASSERT_EQ(allowed_path("A:\\"), 0);
    Z72_ASSERT_EQ(allowed_path("A:\\Z72DEV\\NEXT.ID"), 0);
    Z72_ASSERT_EQ(allowed_path("A:\\BAD\"NAME.TXT"), 0);
    Z72_ASSERT_EQ(allowed_path("A:\\TRAIL.\\FILE"), 0);
    Z72_ASSERT_EQ(allowed_path("A:\\TRAIL \\FILE"), 0);
    Z72_ASSERT_EQ(allowed_path("A:\\Z72APP.BIN"), 0);
    Z72_ASSERT_EQ(allowed_path("A:\\Z72MAIN.BIN"), 0);
    Z72_ASSERT_EQ(allowed_path("A:\\Z72SLV.BIN"), 0);
    Z72_ASSERT_EQ(allowed_path("A:\\Z72SMAIN.BIN"), 0);
    Z72_ASSERT_EQ(allowed_path("A:\\ASPEC\\COREM.APM"), 0);
    Z72_ASSERT_EQ(allowed_path("A:\\ASPEC\\CORES.APM"), 0);
    Z72_ASSERT_EQ(allowed_path("A:\\EXTENSIONS\\DEVMODE.CFG"), 0);
    Z72_ASSERT_EQ(allowed_path("A:\\Z72EXT\\USBREL.BAK"), 0);
    Z72_ASSERT_EQ(allowed_path("A:\\EXTENSIONS\\FEATURE.CFG"), 1);
    Z72_ASSERT_EQ(allowed_path("A:\\DCIM\\100NCZ_7\\TEST.JPG"), 1);

    struct log_reply out;
    memset(&out, 0, sizeof(out));

    /* FILE_BEGIN rejects bad id, replace>1, and protected path. */
    u32 bad_id[8] = { 32, 0, 1, FILE_BEGIN, 128, 0, 0, 0 };
    Z72_ASSERT_EQ(modify_file(bad_id, &out), (u32)LOG_IO);
    u32 bad_rep[8] = { 32, 0, 1, FILE_BEGIN, 128, 0, 1, 2 };
    Z72_ASSERT_EQ(modify_file(bad_rep, &out), (u32)LOG_IO);
    snprintf(remote_path, sizeof(remote_path), "A:\\Z72MAIN.BIN");
    u32 ok_begin[8] = { 32, 0, 1, FILE_BEGIN, 128, 0, 1, 0 };
    Z72_ASSERT_EQ(modify_file(ok_begin, &out), (u32)FILE_PROTECTED);

    /* FILE_MKDIR on absent path succeeds. */
    snprintf(remote_path, sizeof(remote_path), "A:\\TEST\\SUBDIR");
    u32 mkdir_pkt[4] = { 16, 0, 1, FILE_MKDIR };
    Z72_ASSERT_EQ(modify_file(mkdir_pkt, &out), (u32)LOG_OK);

    /* FILE_RENAME_TO without prior FILE_RENAME_FROM or across directories fails. */
    u32 ren_to[4] = { 16, 0, 2, FILE_RENAME_TO };
    Z72_ASSERT_EQ(modify_file(ren_to, &out), (u32)FILE_PROTECTED);
    snprintf(rename_from, sizeof(rename_from), "A:\\OTHER\\OLD.BIN");
    Z72_ASSERT_EQ(modify_file(ren_to, &out), (u32)FILE_PROTECTED);

    /* FILE_CANCEL resets state cleanly. */
    u32 cancel_pkt[4] = { 16, 0, 3, FILE_CANCEL };
    Z72_ASSERT_EQ(modify_file(cancel_pkt, &out), (u32)LOG_OK);
    Z72_ASSERT_EQ(rename_from[0], 0);

    /* Full begin -> verify (offset mismatch fails) -> verify ok -> commit (bad CRC fails). */
    snprintf(remote_path, sizeof(remote_path), "A:\\TEST\\NEW.BIN");
    u32 begin_pkt[8] = { 32, 0, 4, FILE_BEGIN, 256, 0, 0x10u, 0 };
    Z72_ASSERT_EQ(modify_file(begin_pkt, &out), (u32)LOG_OK);
    u32 verify_pkt[4] = { 16, 0, 5, FILE_VERIFY };
    Z72_ASSERT_EQ(modify_file(verify_pkt, &out), (u32)FILE_CHANGED); /* offset 0 != 256 */

    Z72_ASSERT_EQ(modify_file(begin_pkt, &out), (u32)LOG_OK);
    file_write.offset = 256;
    mock_temp_size = 256;
    Z72_ASSERT_EQ(modify_file(verify_pkt, &out), (u32)LOG_OK);
    u32 bad_commit[5] = { 20, 0, 6, FILE_COMMIT, file_write.crc ^ 1u };
    Z72_ASSERT_EQ(modify_file(bad_commit, &out), (u32)FILE_CHANGED);

    /* Happy-path commit. */
    Z72_ASSERT_EQ(modify_file(begin_pkt, &out), (u32)LOG_OK);
    file_write.offset = 256;
    mock_temp_size = 256;
    Z72_ASSERT_EQ(modify_file(verify_pkt, &out), (u32)LOG_OK);
    u32 good_commit[5] = { 20, 0, 7, FILE_COMMIT, file_write.crc };
    Z72_ASSERT_EQ(modify_file(good_commit, &out), (u32)LOG_OK);
    Z72_ASSERT_EQ(file_write.phase, (u32)FILE_CLOSED);
}

int main(void)
{
    Z72_RUN(test_verify_unready_card_cancels_and_closes_writer);
    Z72_RUN(test_commit_unready_card_cancels_and_clears_temp);
    Z72_RUN(test_verify_mid_read_unready_card_closes_reader);
    Z72_RUN(test_verify_idle_returns_busy_without_clearing_rename);
    Z72_RUN(test_allowed_path_guards_and_file_ops_edges);
    return z72_test_summary();
}
