/* SPDX-License-Identifier: MIT */
/* z72-test: wrap-src=extensions/sdk/core/nef_file.c as=nef_file_wrapped.c guard-macros=CALL */
/* z72-test: wrap-src=extensions/sdk/storage/dcim_catalog.h as=dcim_catalog_wrapped.h guard-macros=Z72_CATALOG_CALL */
/* z72-test: flags=-Wno-sign-compare */
/* Comprehensive standalone host tests for nef_file.c, nef_unpack.h, exif_ifd.h,
 * dcim_catalog.h, dcim_date.h, dcim_index.h, and card_read.h. */

#include "z72_test.h"
#include "z72_mock_mmio.h"

#define CALL(a, r, ...)           ((r (*)(__VA_ARGS__))z72_mock_call_dispatch_((uintptr_t)(a)))
#define Z72_CATALOG_CALL(a, r, ...) ((r (*)(__VA_ARGS__))z72_mock_call_dispatch_((uintptr_t)(a)))
#define Z72_CARD_CALL(a, r, ...)  ((r (*)(__VA_ARGS__))z72_mock_call_dispatch_((uintptr_t)(a)))

#include "nef_file_wrapped.c"
#include "exif_ifd.h"
#include "dcim_date.h"
#include "dcim_catalog_wrapped.h"
#include "dcim_index.h"

/* --------------------------------------------------------------------------
 * Mock firmware media/image metadata and virtual file storage
 * -------------------------------------------------------------------------- */

enum {
    ADDR_ACQUIRE_GROUP  = 0x1063ea8bu,
    ADDR_ACQUIRE_FILE   = 0x10567c09u,
    ADDR_IMAGE_PATH     = 0x10567f61u,
    ADDR_IMAGE_RELEASE  = 0x1056788bu,
    ADDR_IMAGE_PROT     = 0x10567e19u,
    ADDR_IMAGE_DATE     = 0x10567f05u,
    ADDR_STRLEN         = 0x10509831u,
    ADDR_FS_INIT        = 0x104d3c01u,
    ADDR_FS_OPEN        = 0x104d3c05u,
    ADDR_FS_CLOSE       = 0x104d3c91u,
    ADDR_FS_SEEK        = 0x104d3d91u,
    ADDR_FS_READ        = 0x104d3d83u,
    ADDR_FS_WRITE       = 0x104d3d43u,
    ADDR_CACHE_INVAL    = 0x1034fa29u,
    ADDR_CACHE_CLEAN    = 0x1034f9edu,
    ADDR_PREV_FOLDER    = 0x10507d0du,
    ADDR_FIND_MEDIA     = 0x106d3285u,
    ADDR_CATALOG_OK     = 0x042b0080u
};

struct mock_io_request {
    z72_u32 kind;
    void *buffer;
    z72_u32 capacity;
};

struct mock_image_obj {
    const char *path;
    z72_u32 protected_flag;
    unsigned short date_val;
    int has_date;
};

static struct mock_image_obj g_img;
static int g_img_null;
static int g_use_file_acquire;
static z72_u32 g_release_calls;
static z72_u32 g_cache_inval_calls;
static z72_u32 g_cache_clean_calls;

static unsigned char g_vfs_data[8192];
static z72_u32 g_vfs_size;
static z72_u32 g_vfs_pos;
static char g_last_open_path[128];
static z72_u32 g_last_open_mode;
static z72_u32 g_last_open_flags;

static z72_u32 g_open_status;
static z72_u32 g_close_status;
static int g_seek_ret;
static int g_seek_bad_pos;
static z72_u32 g_read_status;
static int g_read_short_by;
static int g_read_fail_on_call;
static z72_u32 g_read_call_idx;
static z72_u32 g_write_status;
static int g_write_short_by;

static z72_u32 g_prev_folder_status;
static unsigned short g_prev_folder_out;
static int g_prev_folder_two_step;
static z72_u32 g_prev_folder_calls;

static z72_u32 g_find_status;
static z72_u32 g_find_out_id;
static z72_u32 g_last_find_formats;
static z72_u32 g_last_find_direction;

static void *mock_acquire_group(z72_u32 id)
{
    (void)id;
    return (g_img_null || g_use_file_acquire) ? NULL : &g_img;
}

static void *mock_acquire_file(z72_u32 id)
{
    (void)id;
    return (g_img_null || !g_use_file_acquire) ? NULL : &g_img;
}

static const char *mock_image_path(void *img)
{
    const struct mock_image_obj *o = (const struct mock_image_obj *)img;
    return o->path;
}

static void mock_image_release(void *img)
{
    (void)img;
    g_release_calls++;
}

static z72_u32 mock_image_prot(void *img)
{
    const struct mock_image_obj *o = (const struct mock_image_obj *)img;
    return o->protected_flag;
}

static const unsigned short *mock_image_date(void *img)
{
    const struct mock_image_obj *o = (const struct mock_image_obj *)img;
    return o->has_date ? &o->date_val : NULL;
}

static z72_u32 mock_strlen(const char *s)
{
    return (z72_u32)strlen(s);
}

static void mock_fs_init(z72_u32 *file, const char *path)
{
    (void)file;
    snprintf(g_last_open_path, sizeof(g_last_open_path), "%s", path ? path : "");
}

static z72_u32 mock_fs_open(z72_u32 *file, z72_u32 mode, z72_u32 flags)
{
    (void)file;
    g_last_open_mode = mode;
    g_last_open_flags = flags;
    return g_open_status;
}

static z72_u32 mock_fs_close(z72_u32 *file)
{
    (void)file;
    return g_close_status;
}

static int mock_fs_seek(z72_u32 *file, z72_u32 offset, z72_u32 whence, z72_u32 *out_pos)
{
    (void)file;
    (void)whence;
    if (!g_seek_ret) return 0;
    g_vfs_pos = offset;
    if (out_pos) *out_pos = g_seek_bad_pos ? (offset + 1u) : offset;
    return 1;
}

static z72_u32 mock_fs_read(z72_u32 *file, const void *req_ptr, z72_u32 bytes, z72_u32 *actual)
{
    (void)file;
    const struct mock_io_request *req = (const struct mock_io_request *)req_ptr;
    g_read_call_idx++;
    if (g_read_fail_on_call > 0 && (int)g_read_call_idx == g_read_fail_on_call) {
        if (actual) *actual = 0;
        return 1u;
    }
    if (g_read_status != NX_OK) {
        if (actual) *actual = 0;
        return g_read_status;
    }
    z72_u32 avail = (g_vfs_pos < sizeof(g_vfs_data)) ? (z72_u32)(sizeof(g_vfs_data) - g_vfs_pos) : 0u;
    z72_u32 copy = bytes < avail ? bytes : avail;
    if (copy > req->capacity) copy = req->capacity;
    if (copy > 0u) memcpy(req->buffer, g_vfs_data + g_vfs_pos, copy);
    g_vfs_pos += copy;
    if (actual) {
        *actual = (g_read_short_by > 0 && copy >= (z72_u32)g_read_short_by)
                      ? (copy - (z72_u32)g_read_short_by)
                      : bytes;
    }
    return NX_OK;
}

static z72_u32 mock_fs_write(z72_u32 *file, const void *req_ptr, z72_u32 bytes, z72_u32 *actual)
{
    (void)file;
    const struct mock_io_request *req = (const struct mock_io_request *)req_ptr;
    if (g_write_status != NX_OK) {
        if (actual) *actual = 0;
        return g_write_status;
    }
    if (g_vfs_pos + bytes <= sizeof(g_vfs_data)) {
        memcpy(g_vfs_data + g_vfs_pos, req->buffer, bytes);
    }
    g_vfs_pos += bytes;
    if (actual) {
        *actual = (g_write_short_by > 0 && bytes >= (z72_u32)g_write_short_by)
                      ? (bytes - (z72_u32)g_write_short_by)
                      : bytes;
    }
    return NX_OK;
}

static void mock_cache_inval(const void *p, z72_u32 n)
{
    (void)p;
    (void)n;
    g_cache_inval_calls++;
}

static void mock_cache_clean(const void *p, z72_u32 n)
{
    (void)p;
    (void)n;
    g_cache_clean_calls++;
}

static z72_u32 mock_prev_folder(z72_u32 card, unsigned short *folder, z72_u32 dir)
{
    (void)card;
    (void)dir;
    g_prev_folder_calls++;
    if (g_prev_folder_two_step && g_prev_folder_calls == 1u) {
        return 1u;
    }
    *folder = g_prev_folder_out;
    return g_prev_folder_status;
}

struct mock_query_head {
    unsigned char slot, pad;
    unsigned short folder;
    z72_u32 reserved[2], formats;
};

static z72_u32 mock_find_media(const void *query_ptr, const void *predicate, z72_u32 direction, z72_u32 *id)
{
    (void)predicate;
    const struct mock_query_head *q = (const struct mock_query_head *)query_ptr;
    g_last_find_formats = q->formats;
    g_last_find_direction = direction;
    if (id) *id = g_find_out_id;
    return g_find_status;
}

Z72_MOCK_CALL_TABLE(
    g_nef_storage_calls,
    Z72_MOCK_CALL_ENTRY(ADDR_ACQUIRE_GROUP, mock_acquire_group),
    Z72_MOCK_CALL_ENTRY(ADDR_ACQUIRE_FILE,  mock_acquire_file),
    Z72_MOCK_CALL_ENTRY(ADDR_IMAGE_PATH,    mock_image_path),
    Z72_MOCK_CALL_ENTRY(ADDR_IMAGE_RELEASE, mock_image_release),
    Z72_MOCK_CALL_ENTRY(ADDR_IMAGE_PROT,    mock_image_prot),
    Z72_MOCK_CALL_ENTRY(ADDR_IMAGE_DATE,    mock_image_date),
    Z72_MOCK_CALL_ENTRY(ADDR_STRLEN,        mock_strlen),
    Z72_MOCK_CALL_ENTRY(ADDR_FS_INIT,       mock_fs_init),
    Z72_MOCK_CALL_ENTRY(ADDR_FS_OPEN,       mock_fs_open),
    Z72_MOCK_CALL_ENTRY(ADDR_FS_CLOSE,      mock_fs_close),
    Z72_MOCK_CALL_ENTRY(ADDR_FS_SEEK,       mock_fs_seek),
    Z72_MOCK_CALL_ENTRY(ADDR_FS_READ,       mock_fs_read),
    Z72_MOCK_CALL_ENTRY(ADDR_FS_WRITE,      mock_fs_write),
    Z72_MOCK_CALL_ENTRY(ADDR_CACHE_INVAL,   mock_cache_inval),
    Z72_MOCK_CALL_ENTRY(ADDR_CACHE_CLEAN,   mock_cache_clean),
    Z72_MOCK_CALL_ENTRY(ADDR_PREV_FOLDER,   mock_prev_folder),
    Z72_MOCK_CALL_ENTRY(ADDR_FIND_MEDIA,    mock_find_media)
);

static void reset_mocks(void)
{
    z72_mock_mmio_reset_all();
    Z72_MOCK_CALL_INSTALL(g_nef_storage_calls);
    memset(&g_img, 0, sizeof(g_img));
    memset(g_vfs_data, 0, sizeof(g_vfs_data));
    memset(g_last_open_path, 0, sizeof(g_last_open_path));
    g_img_null = 0;
    g_use_file_acquire = 0;
    g_release_calls = 0;
    g_cache_inval_calls = 0;
    g_cache_clean_calls = 0;
    g_vfs_size = 0;
    g_vfs_pos = 0;
    g_last_open_mode = 0;
    g_last_open_flags = 0;
    g_open_status = NX_OK;
    g_close_status = NX_OK;
    g_seek_ret = 1;
    g_seek_bad_pos = 0;
    g_read_status = NX_OK;
    g_read_short_by = 0;
    g_read_fail_on_call = 0;
    g_read_call_idx = 0;
    g_write_status = NX_OK;
    g_write_short_by = 0;
    g_prev_folder_status = NX_OK;
    g_prev_folder_out = 0;
    g_prev_folder_two_step = 0;
    g_prev_folder_calls = 0;
    g_find_status = ADDR_CATALOG_OK;
    g_find_out_id = 0;
    g_last_find_formats = 0;
    g_last_find_direction = 0;
}

/* Helper to write a valid synthetic FX/L NEF header/IFD layout into g_vfs_data. */
static void put_ifd_entry(unsigned char *ifd, unsigned idx, unsigned tag, unsigned kind,
                          z72_u32 count, z72_u32 val)
{
    unsigned char *e = ifd + 2 + idx * NX_ENTRY;
    nx_put(e, tag, 2);
    nx_put(e + 2, kind, 2);
    nx_put(e + 4, count, 4);
    nx_put(e + 8, val, 4);
}

static void build_valid_nef(z72_u32 *file, int packed_ok)
{
    memset(g_vfs_data, 0, sizeof(g_vfs_data));
    memset(file, 0, 10u * sizeof(z72_u32));
    /* Header: II, 0x002a, root IFD at 0x0008 */
    nx_put(g_vfs_data + 0, 0x002a4949u, 4);
    nx_put(g_vfs_data + 4, 8u, 4);

    /* Root IFD at 0x0008: 3 entries (0x110 model, 0x14a subIFDs, 0x8769 ExifIFD) */
    unsigned char *root = g_vfs_data + 8;
    nx_put(root, 3u, 2);
    put_ifd_entry(root, 0, 0x0110u, 2u, 12u, 0x0100u);
    put_ifd_entry(root, 1, 0x014au, 4u, 2u,  0x0120u);
    put_ifd_entry(root, 2, 0x8769u, 4u, 1u,  0x0300u);
    nx_put(root + 2 + 3 * NX_ENTRY, 0u, 4);

    /* Model string at 0x0100 */
    memcpy(g_vfs_data + 0x0100u, "NIKON Z 7_2", 12u);

    /* SubIFD pointer array at 0x0120: [preview, raw=0x0200] */
    nx_put(g_vfs_data + 0x0120u, 0x0180u, 4);
    nx_put(g_vfs_data + 0x0124u, 0x0200u, 4);

    /* Raw IFD at 0x0200 */
    enum { PACKED_BYTES = NX_ROW_BYTES * NX_RAW_HEIGHT };
    unsigned char *raw = g_vfs_data + 0x0200u;
    nx_put(raw, 10u, 2);
    put_ifd_entry(raw, 0, 0x00feu, 4u, 1u, 0u);
    put_ifd_entry(raw, 1, 0x0100u, 4u, 1u, NX_RAW_WIDTH);
    put_ifd_entry(raw, 2, 0x0101u, 4u, 1u, NX_RAW_HEIGHT);
    put_ifd_entry(raw, 3, 0x0102u, 3u, 1u, 14u);
    put_ifd_entry(raw, 4, 0x0103u, 3u, 1u, 34713u);
    put_ifd_entry(raw, 5, 0x0106u, 3u, 1u, packed_ok ? 32803u : 1u);
    put_ifd_entry(raw, 6, 0x0111u, 4u, 1u, 0x1000u);
    put_ifd_entry(raw, 7, 0x0115u, 3u, 1u, 1u);
    put_ifd_entry(raw, 8, 0x0116u, 4u, 1u, NX_RAW_HEIGHT);
    put_ifd_entry(raw, 9, 0x0117u, 4u, 1u, PACKED_BYTES);
    nx_put(raw + 2 + 10 * NX_ENTRY, 0u, 4);

    /* Exif IFD at 0x0300: MakerNote tag 0x927c -> offset 0x0400, len 64 */
    unsigned char *exif = g_vfs_data + 0x0300u;
    nx_put(exif, 1u, 2);
    put_ifd_entry(exif, 0, 0x927cu, 7u, 64u, 0x0400u);
    nx_put(exif + 2 + NX_ENTRY, 0u, 4);

    file[6] = 0x05000000u; /* 80 MiB: accommodates metadata-only strip check */
    file[7] = 0u;
}

/* --------------------------------------------------------------------------
 * Tests: nef_file.c
 * -------------------------------------------------------------------------- */

Z72_TEST(test_nef_photo_path_validation)
{
    reset_mocks();
    char path[96];

    g_img_null = 1;
    Z72_ASSERT_EQ(nx_photo_path(1u, path, ".NEF"), 0);
    Z72_ASSERT_EQ(g_release_calls, 0u);

    g_img_null = 0;
    g_img.path = NULL;
    Z72_ASSERT_EQ(nx_photo_path(1u, path, ".NEF"), 0);
    Z72_ASSERT_EQ(g_release_calls, 1u);

    /* Short path (<16) */
    g_img.path = "A:\\DCIM\\1.NEF";
    Z72_ASSERT_EQ(pixel_nef_path(1u, path), 0);

    /* >=95 chars truncated */
    char long_path[120];
    memset(long_path, 'X', sizeof(long_path));
    memcpy(long_path, "A:\\DCIM\\", 8u);
    memcpy(long_path + 100, ".NEF", 5u);
    g_img.path = long_path;
    Z72_ASSERT_EQ(pixel_nef_path(1u, path), 0);

    /* Wrong drive, directory, extension */
    g_img.path = "C:\\DCIM\\100NZ7_2\\DSC_0001.NEF";
    Z72_ASSERT_EQ(pixel_nef_path(1u, path), 0);
    g_img.path = "A:\\MISC\\100NZ7_2\\DSC_0001.NEF";
    Z72_ASSERT_EQ(pixel_nef_path(1u, path), 0);
    g_img.path = "A:\\DCIM\\100NZ7_2\\DSC_0001.JPG";
    Z72_ASSERT_EQ(pixel_nef_path(1u, path), 0);

    /* Valid A: .NEF and B: .JPG */
    g_img.path = "A:\\DCIM\\100NZ7_2\\DSC_0001.NEF";
    Z72_ASSERT_EQ(pixel_nef_path(1u, path), 1);
    Z72_ASSERT_STR_EQ(path, "A:\\DCIM\\100NZ7_2\\DSC_0001.NEF");

    g_img.path = "B:\\DCIM\\100NZ7_2\\DSC_0002.JPG";
    Z72_ASSERT_EQ(nx_photo_path(2u, path, ".JPG"), 1);
    Z72_ASSERT_STR_EQ(path, "B:\\DCIM\\100NZ7_2\\DSC_0002.JPG");
    Z72_ASSERT_NO_CALL_FAULTS();
}

Z72_TEST(test_nef_io_and_errors)
{
    reset_mocks();
    z72_u32 file[10] = {0};
    unsigned char buf[16] = {1, 2, 3, 4, 5, 6, 7, 8};

    Z72_ASSERT_EQ(nx_open(file, "A:\\DCIM\\T.NEF"), 1);
    Z72_ASSERT_STR_EQ(g_last_open_path, "A:\\DCIM\\T.NEF");
    Z72_ASSERT_EQ(g_last_open_mode, 2u);
    Z72_ASSERT_EQ(g_last_open_flags, 0x20u);

    g_open_status = 0x1234u;
    Z72_ASSERT_EQ(nx_open(file, "A:\\DCIM\\T.NEF"), 0);

    Z72_ASSERT_EQ(nx_write(file, 16u, buf, 8u), 1);
    Z72_ASSERT_EQ(g_cache_clean_calls, 1u);
    Z72_ASSERT_MEM_EQ(g_vfs_data + 16u, buf, 8u);

    unsigned char out[16] = {0};
    Z72_ASSERT_EQ(nx_read(file, 16u, out, 8u), 1);
    Z72_ASSERT_EQ(g_cache_inval_calls, 2u);
    Z72_ASSERT_MEM_EQ(out, buf, 8u);

    /* Seek failure & mismatched position */
    g_seek_ret = 0;
    Z72_ASSERT_EQ(nx_seek(file, 0u), 0);
    Z72_ASSERT_EQ(nx_write(file, 0u, buf, 8u), 0);
    Z72_ASSERT_EQ(nx_read(file, 0u, out, 8u), 0);
    g_seek_ret = 1;
    g_seek_bad_pos = 1;
    Z72_ASSERT_EQ(nx_seek(file, 4u), 0);
    g_seek_bad_pos = 0;

    /* Read IO error & short read */
    g_read_status = 9u;
    Z72_ASSERT_EQ(nx_read_current(file, out, 8u), 0);
    g_read_status = NX_OK;
    g_read_short_by = 2;
    Z72_ASSERT_EQ(nx_read(file, 0u, out, 8u), 0);
    g_read_short_by = 0;

    /* Write IO error & short write */
    g_write_status = 9u;
    Z72_ASSERT_EQ(nx_write(file, 0u, buf, 8u), 0);
    g_write_status = NX_OK;
    g_write_short_by = 1;
    Z72_ASSERT_EQ(nx_write(file, 0u, buf, 8u), 0);

    Z72_ASSERT_EQ(nx_close(file), 1);
    g_close_status = 7u;
    Z72_ASSERT_EQ(nx_close(file), 0);
    Z72_ASSERT_NO_CALL_FAULTS();
}

Z72_TEST(test_nef_directory_and_tag_value)
{
    reset_mocks();
    unsigned char scan[NX_SCAN_BYTES];
    z72_u32 file[10] = {0};
    file[6] = 4096u;

    Z72_ASSERT_EQ(nx_directory(scan, file, 7u), 0);
    Z72_ASSERT_EQ(nx_directory(scan, file, 4097u), 0);
    Z72_ASSERT_EQ(nx_directory(scan, file, 4091u), 0);

    /* Exact EOF compatibility IFD: 18 bytes = 2 + 1*12 + 4 */
    file[6] = 100u + 18u;
    nx_put(g_vfs_data + 100u, 1u, 2);
    put_ifd_entry(g_vfs_data + 100u, 0, 0x0100u, 4u, 1u, 8288u);
    Z72_ASSERT_EQ(nx_directory(scan, file, 100u), 1);
    Z72_ASSERT_EQ(nx_tag_value(scan, 0x0100u, 4u), 8288u);
    Z72_ASSERT_EQ(nx_tag_value(scan, 0x0100u, 3u), 0u);
    Z72_ASSERT_EQ(nx_tag_value(scan, 0x9999u, 4u), 0u);

    /* Truncated IFD entry count */
    nx_put(g_vfs_data + 100u, 2u, 2);
    Z72_ASSERT_EQ(nx_directory(scan, file, 100u), 0);

    /* Read error inside nx_directory */
    file[6] = 4096u;
    g_read_status = 5u;
    Z72_ASSERT_EQ(nx_directory(scan, file, 8u), 0);
    Z72_ASSERT_NO_CALL_FAULTS();
}

Z72_TEST(test_nef_find_note_valid_and_rejects)
{
    reset_mocks();
    unsigned char scan[NX_SCAN_BYTES];
    z72_u32 file[10];
    z72_u32 where = 0, bytes = 0, root_ifd = 0;
    int packed = -1;

    /* Valid packed FX/L NEF */
    build_valid_nef(file, 1);
    z72_u32 desc_off = nx_find_note(scan, file, &where, &bytes, &root_ifd, &packed);
    Z72_ASSERT_EQ(desc_off, 0x0300u + 2u + 4u);
    Z72_ASSERT_EQ(where, 0x0400u);
    Z72_ASSERT_EQ(bytes, 64u);
    Z72_ASSERT_EQ(root_ifd, 8u);
    Z72_ASSERT_EQ(packed, 1);

    /* Non-packed (wrong photometric) still returns MakerNote descriptor with packed=0 */
    build_valid_nef(file, 0);
    desc_off = nx_find_note(scan, file, &where, &bytes, &root_ifd, &packed);
    Z72_ASSERT_NE(desc_off, 0u);
    Z72_ASSERT_EQ(packed, 0);

    /* File-level rejections */
    build_valid_nef(file, 1);
    file[7] = 1u;
    Z72_ASSERT_EQ(nx_find_note(scan, file, &where, &bytes, &root_ifd, &packed), 0u);
    file[7] = 0u;
    file[6] = NX_SCAN_BYTES - 1u;
    Z72_ASSERT_EQ(nx_find_note(scan, file, &where, &bytes, &root_ifd, &packed), 0u);
    file[6] = 0x7ff00001u;
    Z72_ASSERT_EQ(nx_find_note(scan, file, &where, &bytes, &root_ifd, &packed), 0u);

    /* Bad TIFF magic & root offset */
    build_valid_nef(file, 1);
    nx_put(g_vfs_data, 0xdeadbeefu, 4);
    Z72_ASSERT_EQ(nx_find_note(scan, file, &where, &bytes, &root_ifd, &packed), 0u);
    build_valid_nef(file, 1);
    nx_put(g_vfs_data + 4, 4u, 4);
    Z72_ASSERT_EQ(nx_find_note(scan, file, &where, &bytes, &root_ifd, &packed), 0u);

    /* Root tag failures: wrong model count, missing exif */
    build_valid_nef(file, 1);
    put_ifd_entry(g_vfs_data + 8, 0, 0x0110u, 2u, 11u, 0x0100u);
    Z72_ASSERT_EQ(nx_find_note(scan, file, &where, &bytes, &root_ifd, &packed), 0u);
    build_valid_nef(file, 1);
    put_ifd_entry(g_vfs_data + 8, 2, 0x8769u, 4u, 1u, 0u);
    Z72_ASSERT_EQ(nx_find_note(scan, file, &where, &bytes, &root_ifd, &packed), 0u);

    /* Model offset OOB and wrong model string */
    build_valid_nef(file, 1);
    put_ifd_entry(g_vfs_data + 8, 0, 0x0110u, 2u, 12u, file[6] - 4u);
    Z72_ASSERT_EQ(nx_find_note(scan, file, &where, &bytes, &root_ifd, &packed), 0u);
    build_valid_nef(file, 1);
    memcpy(g_vfs_data + 0x0100u, "NIKON Z 6_2", 12u);
    Z72_ASSERT_EQ(nx_find_note(scan, file, &where, &bytes, &root_ifd, &packed), 0u);

    /* SubIFD read failure */
    build_valid_nef(file, 1);
    g_read_call_idx = 0u;
    g_read_fail_on_call = 4;
    Z72_ASSERT_EQ(nx_find_note(scan, file, &where, &bytes, &root_ifd, &packed), 0u);
    g_read_fail_on_call = 0;

    /* Raw IFD missing/bad tags */
    build_valid_nef(file, 1);
    nx_put(g_vfs_data + 0x0124u, 0u, 4);
    Z72_ASSERT_EQ(nx_find_note(scan, file, &where, &bytes, &root_ifd, &packed), 0u);
    build_valid_nef(file, 1);
    put_ifd_entry(g_vfs_data + 0x0200u, 2, 0x0101u, 4u, 1u, 1234u);
    Z72_ASSERT_EQ(nx_find_note(scan, file, &where, &bytes, &root_ifd, &packed), 0u);

    /* Exif IFD read failure */
    build_valid_nef(file, 1);
    g_read_call_idx = 0u;
    g_read_fail_on_call = 6;
    Z72_ASSERT_EQ(nx_find_note(scan, file, &where, &bytes, &root_ifd, &packed), 0u);
    g_read_fail_on_call = 0;

    /* MakerNote missing/wrong type/too short/too big/OOB/overlapping EXIF */
    build_valid_nef(file, 1);
    put_ifd_entry(g_vfs_data + 0x0300u, 0, 0x927cu, 4u, 64u, 0x0400u);
    Z72_ASSERT_EQ(nx_find_note(scan, file, &where, &bytes, &root_ifd, &packed), 0u);
    build_valid_nef(file, 1);
    put_ifd_entry(g_vfs_data + 0x0300u, 0, 0x927cu, 7u, 23u, 0x0400u);
    Z72_ASSERT_EQ(nx_find_note(scan, file, &where, &bytes, &root_ifd, &packed), 0u);
    build_valid_nef(file, 1);
    put_ifd_entry(g_vfs_data + 0x0300u, 0, 0x927cu, 7u, NX_NOTE_LIMIT + 1u, 0x0400u);
    Z72_ASSERT_EQ(nx_find_note(scan, file, &where, &bytes, &root_ifd, &packed), 0u);
    build_valid_nef(file, 1);
    put_ifd_entry(g_vfs_data + 0x0300u, 0, 0x927cu, 7u, 64u, 4u);
    Z72_ASSERT_EQ(nx_find_note(scan, file, &where, &bytes, &root_ifd, &packed), 0u);
    build_valid_nef(file, 1);
    put_ifd_entry(g_vfs_data + 0x0300u, 0, 0x927cu, 7u, 64u, file[6] - 10u);
    Z72_ASSERT_EQ(nx_find_note(scan, file, &where, &bytes, &root_ifd, &packed), 0u);
    /* Overlap with EXIF IFD [0x0300..0x0312) */
    build_valid_nef(file, 1);
    put_ifd_entry(g_vfs_data + 0x0300u, 0, 0x927cu, 7u, 64u, 0x02f0u);
    Z72_ASSERT_EQ(nx_find_note(scan, file, &where, &bytes, &root_ifd, &packed), 0u);
    Z72_ASSERT_NO_CALL_FAULTS();
}

Z72_TEST(test_nef_insert_and_relocate)
{
    unsigned char ifd[256];
    memset(ifd, 0, sizeof(ifd));

    /* Sorted insert: 0x0020, 0x0005, 0x0011, 0x0030 */
    nx_insert(ifd, 0x0020u, 8u, 100u);
    nx_insert_typed(ifd, 0x0005u, 4u, 1u, 42u);
    nx_insert_typed(ifd, 0x0011u, 4u, 1u, 120u);
    nx_insert(ifd, 0x0030u, 4u, 0x11223344u);
    Z72_ASSERT_EQ(nx_u16(ifd), 4u);
    Z72_ASSERT_EQ(nx_u16(ifd + 2 + 0 * NX_ENTRY), 0x0005u);
    Z72_ASSERT_EQ(nx_u16(ifd + 2 + 1 * NX_ENTRY), 0x0011u);
    Z72_ASSERT_EQ(nx_u16(ifd + 2 + 2 * NX_ENTRY), 0x0020u);
    Z72_ASSERT_EQ(nx_u16(ifd + 2 + 3 * NX_ENTRY), 0x0030u);

    /* Valid relocation: pointer tag 0x0011 and >4B tag 0x0020 shift by +24 */
    Z72_ASSERT_EQ(nx_relocate(ifd, 100u, 200u, 0x0011u, 24u), 1);
    Z72_ASSERT_EQ(nx_u32(ifd + 2 + 0 * NX_ENTRY + 8), 42u);
    Z72_ASSERT_EQ(nx_u32(ifd + 2 + 1 * NX_ENTRY + 8), 144u);
    Z72_ASSERT_EQ(nx_u32(ifd + 2 + 2 * NX_ENTRY + 8), 124u);
    Z72_ASSERT_EQ(nx_u32(ifd + 2 + 3 * NX_ENTRY + 8), 0x11223344u);

    /* Out-of-bounds offset rejection */
    Z72_ASSERT_EQ(nx_relocate(ifd, 200u, 210u, 0x0011u, 12u), 0);

    /* Unsorted/duplicate tags rejected */
    unsigned char bad[64];
    memset(bad, 0, sizeof(bad));
    nx_put(bad, 2u, 2);
    put_ifd_entry(bad, 0, 0x0020u, 4u, 1u, 0u);
    put_ifd_entry(bad, 1, 0x0020u, 4u, 1u, 0u);
    Z72_ASSERT_EQ(nx_relocate(bad, 10u, 100u, 0x0011u, 12u), 0);

    /* Invalid kind 0 and kind >= 13 */
    nx_put(bad, 1u, 2);
    put_ifd_entry(bad, 0, 0x0010u, 0u, 1u, 0u);
    Z72_ASSERT_EQ(nx_relocate(bad, 10u, 100u, 0x0011u, 12u), 0);
    put_ifd_entry(bad, 0, 0x0010u, 13u, 1u, 0u);
    Z72_ASSERT_EQ(nx_relocate(bad, 10u, 100u, 0x0011u, 12u), 0);

    /* Count > size rejected */
    put_ifd_entry(bad, 0, 0x0010u, 1u, 101u, 0u);
    Z72_ASSERT_EQ(nx_relocate(bad, 10u, 100u, 0x0011u, 12u), 0);
}

Z72_TEST(test_nef_unpack_aligned_and_unaligned)
{
    static alignas(4) unsigned char packed_buf[2u * NX_ROW_BYTES + 4u];
    static alignas(4) unsigned short out_aligned[2u * NX_RAW_WIDTH];
    static alignas(4) unsigned short out_unaligned[2u * NX_RAW_WIDTH + 2u];
    static unsigned short expected[2u * NX_RAW_WIDTH];

    memset(packed_buf, 0, sizeof(packed_buf));
    /* Pack deterministic 14-bit values covering 0, 0x3fff, alternating bits */
    for (unsigned y = 0; y < 2u; ++y) {
        unsigned char *row = packed_buf + y * NX_ROW_BYTES;
        for (unsigned x = 0; x < NX_RAW_WIDTH; x += 4u) {
            unsigned p0 = ((x + y * 37u) * 257u) & 0x3fffu;
            unsigned p1 = (x == 0u) ? 0x3fffu : (((x + 1u + y * 13u) * 193u) & 0x3fffu);
            unsigned p2 = (x == 0u) ? 0u : (((x + 2u + y * 7u) * 521u) & 0x3fffu);
            unsigned p3 = 0x3fffu - p0;
            expected[y * NX_RAW_WIDTH + x + 0u] = (unsigned short)p0;
            expected[y * NX_RAW_WIDTH + x + 1u] = (unsigned short)p1;
            expected[y * NX_RAW_WIDTH + x + 2u] = (unsigned short)p2;
            expected[y * NX_RAW_WIDTH + x + 3u] = (unsigned short)p3;
            unsigned char *g = row + (x / 4u) * 7u;
            g[0] = (unsigned char)(p0 & 0xffu);
            g[1] = (unsigned char)(((p0 >> 8) & 0x3fu) | ((p1 & 0x03u) << 6));
            g[2] = (unsigned char)((p1 >> 2) & 0xffu);
            g[3] = (unsigned char)(((p1 >> 10) & 0x0fu) | ((p2 & 0x0fu) << 4));
            g[4] = (unsigned char)((p2 >> 4) & 0xffu);
            g[5] = (unsigned char)(((p2 >> 12) & 0x03u) | ((p3 & 0x3fu) << 2));
            g[6] = (unsigned char)((p3 >> 6) & 0xffu);
        }
    }

    memset(out_aligned, 0xee, sizeof(out_aligned));
    nx_unpack_packed(out_aligned, packed_buf, 2u);
    Z72_ASSERT_MEM_EQ(out_aligned, expected, sizeof(expected));

    memset(out_unaligned, 0xee, sizeof(out_unaligned));
    nx_unpack_packed_rows(out_unaligned + 1, packed_buf, 2u);
    Z72_ASSERT_MEM_EQ(out_unaligned + 1, expected, sizeof(expected));
}

/* --------------------------------------------------------------------------
 * Tests: storage/exif_ifd.h, dcim_date.h, dcim_catalog.h, dcim_index.h, card_read.h
 * -------------------------------------------------------------------------- */

Z72_TEST(test_storage_exif_ifd)
{
    unsigned char buf[128];
    memset(buf, 0, sizeof(buf));
    unsigned values = 64u;
    struct merge_tiff_ifd ifd = { buf, 8u, 10u, &values };

    merge_tiff_tag(&ifd, 0x0100u, 4u, 1u, 8256u);
    const unsigned char odd[3] = { 'A', 'B', 0 };
    unsigned off1 = merge_tiff_data(&ifd, odd, 3u);
    Z72_ASSERT_EQ(off1, 64u);
    Z72_ASSERT_EQ(values, 68u); /* padded to even boundary */
    const unsigned char even[4] = { 1, 2, 3, 4 };
    unsigned off2 = merge_tiff_data(&ifd, even, 4u);
    Z72_ASSERT_EQ(off2, 68u);
    Z72_ASSERT_EQ(values, 72u);
    merge_tiff_tag(&ifd, 0x0110u, 2u, 3u, off1);
    merge_tiff_finish(&ifd);

    Z72_ASSERT_EQ(nx_u16(buf + 8u), 2u);
    Z72_ASSERT_EQ(nx_u16(buf + 10u), 0x0100u);
    Z72_ASSERT_EQ(nx_u32(buf + 18u), 8256u);
    Z72_ASSERT_MEM_EQ(buf + 64u, odd, 3u);
    Z72_ASSERT_MEM_EQ(buf + 68u, even, 4u);
}

Z72_TEST(test_storage_dcim_date)
{
    Z72_ASSERT_EQ(dcim_days_in_month(2023u, 2u), 28u);
    Z72_ASSERT_EQ(dcim_days_in_month(2024u, 2u), 29u);
    Z72_ASSERT_EQ(dcim_days_in_month(2100u, 2u), 28u);
    Z72_ASSERT_EQ(dcim_days_in_month(2000u, 2u), 29u);
    Z72_ASSERT_EQ(dcim_days_in_month(2024u, 4u), 30u);
    Z72_ASSERT_EQ(dcim_days_in_month(2024u, 12u), 31u);

    Z72_ASSERT_EQ(dcim_date_valid(0u), 1);
    /* Encode FAT date: ((year - 1980) << 9) | (month << 5) | day */
    Z72_ASSERT_EQ(dcim_date_valid((19u << 9) | (1u << 5) | 1u), 0);   /* 1999 */
    Z72_ASSERT_EQ(dcim_date_valid((120u << 9) | (1u << 5) | 1u), 0);  /* 2100 */
    Z72_ASSERT_EQ(dcim_date_valid((44u << 9) | (0u << 5) | 1u), 0);   /* month 0 */
    Z72_ASSERT_EQ(dcim_date_valid((44u << 9) | (13u << 5) | 1u), 0);  /* month 13 */
    Z72_ASSERT_EQ(dcim_date_valid((44u << 9) | (2u << 5) | 0u), 0);   /* day 0 */
    Z72_ASSERT_EQ(dcim_date_valid((43u << 9) | (2u << 5) | 29u), 0);  /* 2023-02-29 */
    Z72_ASSERT_EQ(dcim_date_valid((44u << 9) | (2u << 5) | 29u), 1);  /* 2024-02-29 */
    Z72_ASSERT_EQ(dcim_date_valid((44u << 9) | (4u << 5) | 31u), 0);  /* 2024-04-31 */
}

Z72_TEST(test_storage_dcim_catalog)
{
    reset_mocks();
    z72_u32 id_ok = (0u << 29) | (100u << 19) | 1u;
    z72_u32 id_sd = (1u << 29) | (999u << 19) | 2u;
    Z72_ASSERT_EQ(dcim_card_id(id_ok), 1);
    Z72_ASSERT_EQ(dcim_card_id(id_sd), 1);
    Z72_ASSERT_EQ(dcim_card_id((2u << 29) | (100u << 19)), 0);
    Z72_ASSERT_EQ(dcim_card_id((0u << 29) | (99u << 19)), 0);
    Z72_ASSERT_EQ(dcim_card_id((0u << 29) | (1000u << 19)), 0);

    unsigned short folder = 100u;
    Z72_ASSERT_EQ(dcim_previous_folder(DCIM_CF, &folder), 0);

    folder = 105u;
    g_prev_folder_out = 102u;
    g_prev_folder_status = NX_OK;
    Z72_ASSERT_EQ(dcim_previous_folder(DCIM_CF, &folder), 1);
    Z72_ASSERT_EQ(folder, 102u);

    /* Reject bad status, out-of-range, and non-decreasing result */
    folder = 105u;
    g_prev_folder_status = 1u;
    Z72_ASSERT_EQ(dcim_previous_folder(DCIM_CF, &folder), 0);
    g_prev_folder_status = NX_OK;
    g_prev_folder_out = 99u;
    Z72_ASSERT_EQ(dcim_previous_folder(DCIM_CF, &folder), 0);
    g_prev_folder_out = 105u;
    Z72_ASSERT_EQ(dcim_previous_folder(DCIM_CF, &folder), 0);

    /* dcim_previous_card_folder: same card, SD->CF fallback, exhausted */
    struct dcim_folder f = { DCIM_SD, 102u };
    g_prev_folder_out = 101u;
    Z72_ASSERT_EQ(dcim_previous_card_folder(&f), 1);
    Z72_ASSERT_EQ(f.card, DCIM_SD);
    Z72_ASSERT_EQ(f.number, 101u);

    g_prev_folder_two_step = 1;
    g_prev_folder_calls = 0u;
    g_prev_folder_out = 150u;
    f = (struct dcim_folder){ DCIM_SD, 101u };
    Z72_ASSERT_EQ(dcim_previous_card_folder(&f), 1);
    Z72_ASSERT_EQ(f.card, DCIM_CF);
    Z72_ASSERT_EQ(f.number, 150u);

    g_prev_folder_two_step = 0;
    g_prev_folder_status = 1u;
    f = (struct dcim_folder){ DCIM_CF, 101u };
    Z72_ASSERT_EQ(dcim_previous_card_folder(&f), 0);
    Z72_ASSERT_EQ(f.number, 0u);

    /* dcim_find_photo & dcim_find_media */
    z72_u32 base = (1u << 29) | (105u << 19);
    g_find_status = ADDR_CATALOG_OK;
    g_find_out_id = base | 10u;
    Z72_ASSERT_EQ(dcim_find_photo(DCIM_SD, 105u, base | 20u, 1u, NULL), base | 10u);
    Z72_ASSERT_EQ(g_last_find_formats, 7u | (1u << 5) | (1u << 6));
    Z72_ASSERT_EQ(g_last_find_direction, 1u);

    /* Non-monotonic forward & reverse rejected */
    g_find_out_id = base | 20u;
    Z72_ASSERT_EQ(dcim_find_media(DCIM_SD, 105u, base | 20u, 1u, NULL, 7u), 0u);
    g_find_out_id = base | 15u;
    Z72_ASSERT_EQ(dcim_find_media(DCIM_SD, 105u, base | 20u, 0u, NULL, 7u), 0u);
    /* Wrong card/folder/status rejected */
    g_find_out_id = (0u << 29) | (105u << 19) | 10u;
    Z72_ASSERT_EQ(dcim_find_media(DCIM_SD, 105u, 0u, 1u, NULL, 7u), 0u);
    g_find_out_id = (1u << 29) | (106u << 19) | 10u;
    Z72_ASSERT_EQ(dcim_find_media(DCIM_SD, 105u, 0u, 1u, NULL, 7u), 0u);
    g_find_status = 1u;
    g_find_out_id = base | 10u;
    Z72_ASSERT_EQ(dcim_find_media(DCIM_SD, 105u, 0u, 1u, NULL, 7u), 0u);
    Z72_ASSERT_NO_CALL_FAULTS();
}

Z72_TEST(test_storage_dcim_index_and_card_read)
{
    reset_mocks();
    char path[DCIM_PATH_BYTES];
    z72_u32 id_cf = (0u << 29) | (100u << 19) | 1u;
    z72_u32 id_sd = (1u << 29) | (100u << 19) | 0u;

    /* Format detection */
    Z72_ASSERT_EQ(dcim_media_format("XJPG"), DCIM_MEDIA_UNKNOWN);
    Z72_ASSERT_EQ(dcim_media_format(".JPG"), DCIM_MEDIA_JPEG);
    Z72_ASSERT_EQ(dcim_media_format(".NEF"), DCIM_MEDIA_NEF);
    Z72_ASSERT_EQ(dcim_media_format(".MOV"), DCIM_MEDIA_MOV);
    Z72_ASSERT_EQ(dcim_media_format(".MP4"), DCIM_MEDIA_MP4);
    Z72_ASSERT_EQ(dcim_media_format(".TXT"), DCIM_MEDIA_UNKNOWN);

    /* dcim_media_key: JPEG/NEF share slot on same card/photo */
    Z72_ASSERT_EQ(dcim_media_key(id_cf), dcim_media_key(id_cf & ~1u));
    Z72_ASSERT_NE(dcim_media_key(id_cf), dcim_media_key(id_sd));
    Z72_ASSERT_EQ(dcim_media_key((0u << 29) | (100u << 19) | 3u),
                  (0u << 29) | (100u << 19) | 3u);

    /* Bad card id & NULL acquire */
    Z72_ASSERT_EQ(dcim_photo_path((2u << 29) | (100u << 19), path), 0);
    g_img_null = 1;
    Z72_ASSERT_EQ(dcim_photo_path(id_cf, path), 0);
    g_img_null = 0;

    /* Protection and date filtering */
    g_img.path = "A:\\DCIM\\100NZ7_2\\DSC_0001.JPG";
    g_img.protected_flag = 1u;
    g_img.has_date = 1;
    g_img.date_val = 0x5825u;
    Z72_ASSERT_EQ(dcim_media_path(id_cf, path, 2u, 0u), 0);
    Z72_ASSERT_EQ(dcim_media_path(id_cf, path, 1u, (0x5820u) | (0x5830u << 16)), DCIM_MEDIA_JPEG);
    Z72_ASSERT_EQ(dcim_media_path(id_cf, path, 1u, (0x5826u) | (0x5830u << 16)), 0);
    Z72_ASSERT_EQ(dcim_media_path(id_cf, path, 1u, (0x5810u) | (0x5824u << 16)), 0);
    Z72_ASSERT_EQ(dcim_media_path(id_cf, path, 1u, 0x5820u), DCIM_MEDIA_JPEG);
    g_img.has_date = 0;
    Z72_ASSERT_EQ(dcim_media_path(id_cf, path, 0u, 0x5820u), 0);

    /* Physical file path via dcim_file_path */
    g_use_file_acquire = 1;
    g_img.path = "B:\\DCIM\\100NZ7_2\\DSC_0002.NEF";
    Z72_ASSERT_EQ(dcim_file_path(id_sd, path), DCIM_MEDIA_NEF);
    Z72_ASSERT_STR_EQ(path, "B:\\DCIM\\100NZ7_2\\DSC_0002.NEF");

    /* Invalid paths: too long (>=32), too short (<13), wrong drive, bad char */
    g_img.path = "B:\\DCIM\\100NZ7_2\\VERYLONGFILENAME123.NEF";
    Z72_ASSERT_EQ(dcim_file_path(id_sd, path), 0);
    g_img.path = "B:\\DCIM\\A.NE";
    Z72_ASSERT_EQ(dcim_file_path(id_sd, path), 0);
    g_img.path = "A:\\DCIM\\100NZ7_2\\DSC_0002.NEF";
    Z72_ASSERT_EQ(dcim_file_path(id_sd, path), 0);
    g_img.path = "B:\\DCIM\\100NZ7_2\\DSC$0002.NEF";
    Z72_ASSERT_EQ(dcim_file_path(id_sd, path), 0);

    /* card_read.h helpers */
    z72_u32 file[10] = {0};
    unsigned char buf[64] = {0};
    g_vfs_data[0] = 0x5au;
    g_vfs_data[1] = 0xa5u;
    publish(buf, 64u);
    Z72_ASSERT_EQ(g_cache_clean_calls, 1u);
    Z72_ASSERT_EQ(card_open(file, "A:\\TEST.BIN"), 1);
    Z72_ASSERT_EQ(card_read(file, buf, 64u, 2u, 0u), 1);
    Z72_ASSERT_EQ(buf[0], 0x5au);
    Z72_ASSERT_EQ(buf[1], 0xa5u);
    g_read_short_by = 1;
    Z72_ASSERT_EQ(card_read(file, buf, 64u, 2u, 0u), 0);
    g_read_short_by = 0;
    Z72_ASSERT_EQ(card_close(file), 1);
    g_open_status = 99u;
    Z72_ASSERT_EQ(card_open(file, "A:\\MISS.BIN"), 0);
    Z72_ASSERT_EQ(valid_path("", 1), 0);
    Z72_ASSERT_EQ(valid_path("DCIM\\", 1), 0);
    Z72_ASSERT_EQ(valid_path("A/B.TXT", 0), 0);
    Z72_ASSERT_EQ(valid_path("A/B.TXT", 1), 1);
    Z72_ASSERT_NO_CALL_FAULTS();
}

int main(void)
{
    Z72_RUN(test_nef_photo_path_validation);
    Z72_RUN(test_nef_io_and_errors);
    Z72_RUN(test_nef_directory_and_tag_value);
    Z72_RUN(test_nef_find_note_valid_and_rejects);
    Z72_RUN(test_nef_insert_and_relocate);
    Z72_RUN(test_nef_unpack_aligned_and_unaligned);
    Z72_RUN(test_storage_exif_ifd);
    Z72_RUN(test_storage_dcim_date);
    Z72_RUN(test_storage_dcim_catalog);
    Z72_RUN(test_storage_dcim_index_and_card_read);
    return Z72_TEST_SUMMARY();
}
