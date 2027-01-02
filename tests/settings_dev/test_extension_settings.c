/* SPDX-License-Identifier: MIT */
/* z72-test: flags=-Wno-sign-compare */
/* Host C tests for extensions/sdk/settings/extension_settings.c. */
#include "z72.h"
#include "z72_test.h"

/* Override host_version.h so z72_host_load_slot() is controlled by the test. */
#define Z72_HOST_VERSION_H
enum { Z72_LOAD_SLOT_UNKNOWN = -1, Z72_LOAD_SLOT_CFB, Z72_LOAD_SLOT_SD };
static int mock_load_slot = Z72_LOAD_SLOT_CFB;
static int z72_host_load_slot(void) { return mock_load_slot; }

/* Redirect all firmware calls in card_read.h and extension_settings.c. */
static void *mock_card_call(z72_u32 address);
#define Z72_CARD_CALL(a, r, ...) ((r (*)(__VA_ARGS__))mock_card_call(a))

#include "../../extensions/sdk/settings/extension_settings.c"

/* ------------------------------------------------------------------ mock FS */
enum { MAX_FILES = 16, MAX_FILE_BYTES = 512, MAX_SCAN_ENTRIES = 16 };

struct mock_file {
    int used;
    char path[64];
    unsigned char data[MAX_FILE_BYTES];
    z72_u32 size;
};

struct mock_handle {
    int used;
    int file_idx;
    char path[64];
    unsigned char data[MAX_FILE_BYTES];
    z72_u32 size;
};

static struct mock_file mock_files[MAX_FILES];
static struct mock_handle mock_handles[8];
static struct settings_directory_entry mock_scan_entries[MAX_SCAN_ENTRIES];
static z72_u32 mock_scan_count;
static z72_u32 mock_scan_status = FILE_MISSING;
static int mock_dir_exists = 1;
static z72_u32 mock_clock_ms;

static z72_u32 stat_open_calls;
static z72_u32 stat_dir_scan_calls;

static void mock_fs_reset(void)
{
    memset(mock_files, 0, sizeof(mock_files));
    memset(mock_handles, 0, sizeof(mock_handles));
    memset(mock_scan_entries, 0, sizeof(mock_scan_entries));
    mock_scan_count = 0;
    mock_scan_status = FILE_MISSING;
    mock_dir_exists = 1;
    mock_clock_ms = 100;
    stat_open_calls = 0;
    stat_dir_scan_calls = 0;
    mock_load_slot = Z72_LOAD_SLOT_CFB;
}

static int ci_eq(const char *a, const char *b)
{
    while (*a && *b) {
        unsigned char x = (unsigned char)*a++, y = (unsigned char)*b++;
        if (x >= 'a' && x <= 'z') x -= 32;
        if (y >= 'a' && y <= 'z') y -= 32;
        if (x != y) return 0;
    }
    return *a == *b;
}

static int find_file(const char *path)
{
    for (int i = 0; i < MAX_FILES; ++i) {
        if (mock_files[i].used && ci_eq(mock_files[i].path, path)) return i;
    }
    return -1;
}

static void add_record_file(const char *path, z72_u32 magic, z72_u32 word)
{
    int idx = find_file(path);
    if (idx < 0) {
        for (int i = 0; i < MAX_FILES; ++i) {
            if (!mock_files[i].used) { idx = i; break; }
        }
    }
    if (idx < 0) abort();
    mock_files[idx].used = 1;
    snprintf(mock_files[idx].path, sizeof(mock_files[idx].path), "%s", path);
    z72_u32 raw[3] = { magic, word, ~word };
    memcpy(mock_files[idx].data, raw, sizeof(raw));
    mock_files[idx].size = sizeof(raw);
}

static void add_scan_entry(const char *alias, unsigned char attrs)
{
    if (mock_scan_count >= MAX_SCAN_ENTRIES) abort();
    struct settings_directory_entry *e = &mock_scan_entries[mock_scan_count++];
    memset(e, 0, sizeof(*e));
    snprintf(e->alias, sizeof(e->alias), "%s", alias);
    e->attributes = attrs;
}

/* Firmware stubs */
static void fw_cache_nop(volatile void *p, z72_u32 n) { (void)p; (void)n; }
static z72_u32 fw_clock(void) { return ++mock_clock_ms; }
static int use_probe_invalid;
static z72_u32 fw_probe_name(const char *path) { (void)path; return use_probe_invalid ? 0x80001001u : FILE_MISSING; }
static z72_u32 fw_probe_wrap(const char *path) { return fw_probe_name(path); }
static z72_u32 fw_dir_exists(const char *path) { (void)path; return (z72_u32)mock_dir_exists; }
static z72_u32 fw_mkdir(const char *path, z72_u32 attr)
{
    (void)path; (void)attr;
    mock_dir_exists = 1;
    return FS_OK;
}

static char pending_open_path[64];
static void fw_open_init(z72_u32 *file, const char *path)
{
    (void)file;
    snprintf(pending_open_path, sizeof(pending_open_path), "%s", path);
}

static z72_u32 fw_open(z72_u32 *file, z72_u32 a, z72_u32 b)
{
    (void)a; (void)b;
    ++stat_open_calls;
    int idx = find_file(pending_open_path);
    if (idx < 0) return FILE_MISSING;
    file[0] = (z72_u32)(idx + 1);
    file[6] = mock_files[idx].size;
    file[7] = 0;
    return FS_OK;
}

static z72_u32 fw_close(z72_u32 *file)
{
    file[0] = 0;
    return FS_OK;
}

struct read_req { z72_u32 kind; void *buffer; z72_u32 capacity; };
static z72_u32 fw_read(z72_u32 *file, void *req_ptr, z72_u32 size, z72_u32 *actual)
{
    struct read_req *req = (struct read_req *)req_ptr;
    int idx = (int)file[0] - 1;
    if (idx < 0 || idx >= MAX_FILES || !mock_files[idx].used) return 1u;
    z72_u32 avail = mock_files[idx].size;
    z72_u32 n = size < avail ? size : avail;
    memcpy(req->buffer, mock_files[idx].data, n);
    *actual = n;
    return FS_OK;
}

static z72_u32 fw_scan_dir(const char *path, z72_u32 flags, directory_callback cb, z72_u32 limit)
{
    (void)path; (void)flags; (void)limit;
    ++stat_dir_scan_calls;
    if (mock_scan_count > 0 && cb) cb(mock_scan_entries, mock_scan_count);
    return mock_scan_status;
}

static int fw_create(const char *path, z72_u32 mode)
{
    (void)mode;
    for (int i = 0; i < 8; ++i) {
        if (!mock_handles[i].used) {
            mock_handles[i].used = 1;
            mock_handles[i].size = 0;
            snprintf(mock_handles[i].path, sizeof(mock_handles[i].path), "%s", path);
            return i + 1;
        }
    }
    return -1;
}

static z72_u32 fw_write(int handle, void *req_ptr, z72_u32 bytes, z72_u32 *actual)
{
    struct read_req *req = (struct read_req *)req_ptr;
    int idx = handle - 1;
    if (idx < 0 || idx >= 8 || !mock_handles[idx].used || bytes > MAX_FILE_BYTES) return 1u;
    memcpy(mock_handles[idx].data, req->buffer, bytes);
    mock_handles[idx].size = bytes;
    *actual = bytes;
    return 0;
}

static z72_u32 fw_close_write(int handle)
{
    int idx = handle - 1;
    if (idx < 0 || idx >= 8 || !mock_handles[idx].used) return 1u;
    int f = find_file(mock_handles[idx].path);
    if (f < 0) {
        for (int i = 0; i < MAX_FILES; ++i) {
            if (!mock_files[i].used) { f = i; break; }
        }
    }
    if (f < 0) return 1u;
    mock_files[f].used = 1;
    snprintf(mock_files[f].path, sizeof(mock_files[f].path), "%s", mock_handles[idx].path);
    memcpy(mock_files[f].data, mock_handles[idx].data, mock_handles[idx].size);
    mock_files[f].size = mock_handles[idx].size;
    mock_handles[idx].used = 0;
    return 0;
}

static z72_u32 fw_remove(const char *path)
{
    int idx = find_file(path);
    if (idx < 0) return 1u;
    mock_files[idx].used = 0;
    return 0;
}

static z72_u32 fw_rename(const char *src, const char *dst)
{
    int s = find_file(src);
    if (s < 0 || find_file(dst) >= 0) return 1u;
    snprintf(mock_files[s].path, sizeof(mock_files[s].path), "%s", dst);
    return 0;
}

static void *mock_card_call(z72_u32 address)
{
    switch (address) {
    case 0x1034f9edu: case 0x1034fa29u: return (void *)fw_cache_nop;
    case 0x1062e59du: return (void *)fw_clock;
    case 0x105bedc5u: return (void *)fw_probe_wrap;
    case 0x104d3ef1u: return (void *)fw_dir_exists;
    case 0x104d3ea5u: return (void *)fw_mkdir;
    case 0x104d3c01u: return (void *)fw_open_init;
    case 0x104d3c05u: return (void *)fw_open;
    case 0x104d3c91u: return (void *)fw_close;
    case 0x104d3d83u: return (void *)fw_read;
    case 0x104d3e93u: return (void *)fw_scan_dir;
    case 0x105beb2bu: return (void *)fw_create;
    case 0x105bea79u: return (void *)fw_write;
    case 0x105be9ddu: return (void *)fw_close_write;
    case 0x105beb81u: return (void *)fw_remove;
    case 0x105beb5bu: return (void *)fw_rename;
    default:
        fprintf(stderr, "Unstubbed card call 0x%08x\n", address);
        abort();
    }
}

static int valid_any(z72_u32 v) { return v <= 100u; }

/* -------------------------------------------------------------------- tests */
Z72_TEST(test_empty_directory_startup_no_redundant_card_opens)
{
    mock_fs_reset();
    mock_scan_count = 0;
    mock_scan_status = FILE_MISSING;
    extension_settings_init();

    for (unsigned i = 0; i < 48; ++i) {
        struct extension_settings_file f = Z72_EXTENSION_SETTINGS("FEAT00", 0x11223344u, valid_any);
        snprintf(f.stem, sizeof(f.stem), "F%02u", i);
        z72_u32 word = 0;
        Z72_ASSERT_EQ(extension_settings_read_slot(&f, &word, 1, 0, 0), 0u);
    }

    Z72_ASSERT_EQ(stat_dir_scan_calls, 1u);
    /* Only the very first UNUSED->SEEN lookup probes card_open; empty index skips all others. */
    Z72_ASSERT_LE(stat_open_calls, 1u);
    extension_settings_finish_startup();
}

Z72_TEST(test_empty_u_slot_fs_ok_no_redundant_card_opens)
{
    mock_fs_reset();
    mock_scan_count = 0;
    mock_scan_status = FS_OK;
    extension_settings_init();

    for (unsigned i = 0; i < 48; ++i) {
        struct extension_settings_file f = Z72_EXTENSION_SETTINGS("SLOT00", 0x22334455u, valid_any);
        snprintf(f.stem, sizeof(f.stem), "S%02u", i);
        z72_u32 word = 0;
        Z72_ASSERT_EQ(extension_settings_read_slot(&f, &word, 1, 0, 1), 0u);
    }

    Z72_ASSERT_EQ(stat_dir_scan_calls, 1u);
    Z72_ASSERT_LE(stat_open_calls, 1u);
    extension_settings_finish_startup();
}

Z72_TEST(test_subdirs_only_directory_indexes_empty_without_fallback)
{
    mock_fs_reset();
    /* EXTENSIONS/ contains only U1..U3 directories (attribute bit 0x10). */
    add_scan_entry("U1", 0x10u);
    add_scan_entry("U2", 0x10u);
    add_scan_entry("U3", 0x10u);
    mock_scan_status = FILE_MISSING;
    extension_settings_init();

    for (unsigned i = 0; i < 24; ++i) {
        struct extension_settings_file f = Z72_EXTENSION_SETTINGS("SUB00", 0x33445566u, valid_any);
        snprintf(f.stem, sizeof(f.stem), "D%02u", i);
        z72_u32 word = 0;
        Z72_ASSERT_EQ(extension_settings_read_slot(&f, &word, 1, 0, 0), 0u);
    }

    Z72_ASSERT_EQ(stat_dir_scan_calls, 1u);
    Z72_ASSERT_LE(stat_open_calls, 1u);
    extension_settings_finish_startup();
}

Z72_TEST(test_real_fs_error_falls_back_safely)
{
    mock_fs_reset();
    mock_scan_count = 0;
    mock_scan_status = 0x80005555u; /* Real FS error, neither FS_OK nor FILE_MISSING */
    add_record_file("A:\\EXTENSIONS\\GOOD.CFG", 0x44556677u, 42u);
    extension_settings_init();

    struct extension_settings_file first = Z72_EXTENSION_SETTINGS("MISS0", 0x44556677u, valid_any);
    struct extension_settings_file good = Z72_EXTENSION_SETTINGS("GOOD", 0x44556677u, valid_any);
    z72_u32 word = 0;
    /* First lookup moves UNUSED->SEEN (CFG), then triggers scan on BAK, which fails to FALLBACK. */
    Z72_ASSERT_EQ(extension_settings_read_slot(&first, &word, 1, 0, 0), 0u);
    Z72_ASSERT_EQ(stat_dir_scan_calls, 1u);
    /* Because of FALLBACK, GOOD.CFG must still be found via card_open(). */
    Z72_ASSERT_EQ(extension_settings_read_slot(&good, &word, 1, 0, 0), 1u);
    Z72_ASSERT_EQ(word, 42u);
    extension_settings_finish_startup();
}

Z72_TEST(test_populated_index_and_startup_write_invalidation)
{
    mock_fs_reset();
    add_scan_entry("PRESENT.CFG", 0x20u);
    add_record_file("A:\\EXTENSIONS\\PRESENT.CFG", 0x55667788u, 77u);
    mock_scan_status = FILE_MISSING;
    extension_settings_init();

    struct extension_settings_file a = Z72_EXTENSION_SETTINGS("ABSENT1", 0x55667788u, valid_any);
    struct extension_settings_file b = Z72_EXTENSION_SETTINGS("ABSENT2", 0x55667788u, valid_any);
    struct extension_settings_file p = Z72_EXTENSION_SETTINGS("PRESENT", 0x55667788u, valid_any);
    z72_u32 word = 0;

    Z72_ASSERT_EQ(extension_settings_read_slot(&a, &word, 1, 0, 0), 0u);
    Z72_ASSERT_EQ(stat_dir_scan_calls, 1u);
    z72_u32 opens_after_scan = stat_open_calls;

    /* ABSENT2 is filtered by bitmap without any card_open. */
    Z72_ASSERT_EQ(extension_settings_read_slot(&b, &word, 1, 0, 0), 0u);
    Z72_ASSERT_EQ(stat_open_calls, opens_after_scan);

    /* PRESENT is in bitmap and loads cleanly. */
    Z72_ASSERT_EQ(extension_settings_read_slot(&p, &word, 1, 0, 0), 1u);
    Z72_ASSERT_EQ(word, 77u);

    /* Writing ABSENT2 during startup invalidates the index so re-reading finds it. */
    z72_u32 written = 19u;
    Z72_ASSERT_EQ(extension_settings_write_slot(&b, &written, 1, 0, 0), 1);
    word = 0;
    Z72_ASSERT_EQ(extension_settings_read_slot(&b, &word, 1, 0, 0), 1u);
    Z72_ASSERT_EQ(word, 19u);
    extension_settings_finish_startup();
}

static int mock_route_rc = -1;
static int mock_route_calls;
static int custom_save_route(const struct extension_settings_file *s, const z72_u32 *w,
                             z72_u32 c, extension_record_valid v)
{
    (void)s; (void)w; (void)c; (void)v;
    ++mock_route_calls;
    return mock_route_rc;
}

Z72_TEST(test_drive_fallback_wide_index_bak_and_clear_slot)
{
    mock_fs_reset();
    use_probe_invalid = 0;
    mock_load_slot = Z72_LOAD_SLOT_UNKNOWN;
    extension_settings_init();
    Z72_ASSERT_EQ(extension_settings_module_drive(), 0);

    mock_load_slot = Z72_LOAD_SLOT_SD;
    use_probe_invalid = 1;
    extension_settings_init();
    Z72_ASSERT_EQ(extension_settings_module_drive(), 'B');
    {
        char ext_path[Z72_SETTINGS_PATH_BYTES];
        extension_settings_path(ext_path, "CHECK", "CFG");
        Z72_ASSERT_STR_EQ(ext_path, "B:\\Z72EXT\\CHECK.CFG");
    }
    use_probe_invalid = 0;
    extension_settings_init();
    Z72_ASSERT_EQ(extension_settings_module_drive(), 'B');

    /* Verify BAK recovery, corrupt complement rejection, and wrong magic rejection. */
    struct extension_settings_file f = Z72_EXTENSION_SETTINGS("REC01", 0x99887766u, valid_any);
    z72_u32 word = 0;
    add_record_file("B:\\EXTENSIONS\\REC01.CFG", 0x11111111u, 11u); /* wrong magic */
    add_record_file("B:\\EXTENSIONS\\REC01.BAK", 0x99887766u, 33u); /* valid BAK */
    extension_settings_finish_startup();
    Z72_ASSERT_EQ(extension_settings_select(&f), 33);

    /* Corrupt complement on CFG and invalid validator value fall back to 0. */
    int idx = find_file("B:\\EXTENSIONS\\REC01.BAK");
    Z72_ASSERT_GE(idx, 0);
    z72_u32 bad[3] = { 0x99887766u, 33u, 33u };
    memcpy(mock_files[idx].data, bad, sizeof(bad));
    Z72_ASSERT_EQ(extension_settings_select(&f), -1);

    /* Wide-char directory entry indexing + BAK retention on corrupt primary write. */
    mock_fs_reset();
    add_scan_entry("WIDE.CFG", 0x20u);
    const char *wname = "WIDE.CFG";
    for (int i = 0; wname[i]; ++i) mock_scan_entries[0].name[i] = (unsigned short)wname[i];
    mock_scan_entries[0].name[8] = 0;
    mock_scan_status = FS_OK;
    extension_settings_init();
    Z72_ASSERT_EQ(extension_settings_module_drive(), 'A');

    struct extension_settings_file wf = Z72_EXTENSION_SETTINGS("WIDE", 0x12340001u, valid_any);
    wf.drive = 'A';
    add_record_file("A:\\EXTENSIONS\\WIDE.CFG", 0xdeadbeefu, 5u);
    add_record_file("A:\\EXTENSIONS\\WIDE.BAK", 0x12340001u, 22u);
    z72_u32 new_val = 44u;
    Z72_ASSERT_EQ(extension_settings_write_slot(&wf, &new_val, 1, 0, 0), 1);
    Z72_ASSERT_EQ(extension_settings_read_slot(&wf, &word, 1, 0, 0), 1u);
    Z72_ASSERT_EQ(word, 44u);

    /* Overwrite valid primary + existing backup exercises backup replacement path. */
    add_record_file("A:\\EXTENSIONS\\WIDE.BAK", 0x12340001u, 21u);
    new_val = 55u;
    Z72_ASSERT_EQ(extension_settings_write_slot(&wf, &new_val, 1, 0, 0), 1);
    Z72_ASSERT_EQ(extension_settings_read_slot(&wf, &word, 1, 0, 0), 1u);
    Z72_ASSERT_EQ(word, 55u);

    /* Clear slot: rejects slot 0 and out-of-range; returns 1 on missing dir; removes BAK/TMP/CFG. */
    Z72_ASSERT_EQ(extension_settings_clear_slot(0), 0);
    Z72_ASSERT_EQ(extension_settings_clear_slot(Z72_SETTINGS_USER_SLOTS + 1u), 0);
    mock_dir_exists = 0;
    Z72_ASSERT_EQ(extension_settings_clear_slot(1), 1);
    Z72_ASSERT_EQ(extension_settings_slot_exists(1), 0);
    mock_dir_exists = 1;
    Z72_ASSERT_EQ(extension_settings_slot_exists(1), 1);
    mock_scan_count = 0;
    add_scan_entry("ITEM.BAK", 0x20u);
    add_scan_entry("ITEM.TMP", 0x20u);
    add_scan_entry("ITEM.CFG", 0x20u);
    add_scan_entry("BAD*!.CFG", 0x20u); /* skipped invalid char */
    add_scan_entry("A.C", 0x20u);       /* skipped too short */
    add_record_file("A:\\EXTENSIONS\\U1\\ITEM.BAK", 1u, 1u);
    add_record_file("A:\\EXTENSIONS\\U1\\ITEM.TMP", 1u, 1u);
    add_record_file("A:\\EXTENSIONS\\U1\\ITEM.CFG", 1u, 1u);
    Z72_ASSERT_EQ(extension_settings_clear_slot(1), 1);
    Z72_ASSERT_EQ(find_file("A:\\EXTENSIONS\\U1\\ITEM.CFG"), -1);

    /* save_route override and fallback. */
    mock_route_calls = 0;
    mock_route_rc = 1;
    extension_settings_route_saves(custom_save_route);
    Z72_ASSERT_EQ(extension_settings_save(&wf, 12u), 1);
    Z72_ASSERT_EQ(mock_route_calls, 1);
    mock_route_rc = -1;
    Z72_ASSERT_EQ(extension_settings_save(&wf, 13u), 1);
    Z72_ASSERT_EQ(mock_route_calls, 2);
    extension_settings_route_saves(0);
    Z72_ASSERT_GT(extension_settings_startup_ms(), 0u);
    char pbuf[Z72_SETTINGS_PATH_BYTES];
    char *fn = extension_settings_path(pbuf, "TESTNAME", "CFG");
    Z72_ASSERT_STR_EQ(fn, "TESTNAME.CFG");
    (void)fw_probe_wrap;
    extension_settings_finish_startup();
}

int main(void)
{
    Z72_RUN(test_empty_directory_startup_no_redundant_card_opens);
    Z72_RUN(test_empty_u_slot_fs_ok_no_redundant_card_opens);
    Z72_RUN(test_subdirs_only_directory_indexes_empty_without_fallback);
    Z72_RUN(test_real_fs_error_falls_back_safely);
    Z72_RUN(test_populated_index_and_startup_write_invalidation);
    Z72_RUN(test_drive_fallback_wide_index_bak_and_clear_slot);
    return z72_test_summary();
}
