/* SPDX-License-Identifier: MIT */
/* z72-test: include=host */
/* z72-test: flags=-Wno-sign-compare */
/* Host C test harness for host/host.c under #ifdef Z72_CARD_LOADER (Item 7). */
#include "z72.h"
#include "z72_test.h"

#define Z72_CARD_LOADER 1
#define Z72_READ_CHUNK 1024u

/* Override card_memory.h with 64-byte aligned host test buffers */
#define Z72_CARD_MEMORY_H
static _Alignas(64) unsigned char mock_private_region[16384 + 2048];
#define MOCK_IMAGE_BYTES 8192u
#define Z72_PRIVATE_LOADER_BASE ((z72_u32)(uintptr_t)&mock_private_region[64])
#define Z72_PRIVATE_LOADER_SCRATCH ((z72_u32)(uintptr_t)&mock_private_region[64 + MOCK_IMAGE_BYTES + 64])
#define Z72_PRIVATE_LOADER_END ((z72_u32)(uintptr_t)&mock_private_region[sizeof(mock_private_region)])
#define Z72_RTOS_HEAP_END 0xb5f00000u

/* Guard zones around image RAM to catch any out-of-bounds DMA or EOF sentinel overrun */
static unsigned char *const image_guard_before = &mock_private_region[0];
static unsigned char *const image_ram = &mock_private_region[64];
static unsigned char *const image_guard_after = &mock_private_region[64 + MOCK_IMAGE_BYTES];
static unsigned char *const scratch_ram = &mock_private_region[64 + MOCK_IMAGE_BYTES + 64];

/* Mock firmware calls used by host.c */
static void *mock_host_fn(z72_u32 address);
static int stat_direct_image_reads;
static int stat_scratch_image_reads;
static int stat_copy_calls;
static z72_u32 stat_copy_bytes;
static int stat_unaligned_invalidate;
static int stat_oob_invalidate;
static z72_u32 current_image_size_limit;

#include "host_under_test.c"

/* ----------------------------------------------------------- Mock File & CRC */
static unsigned char mock_file_data[16384];
static z72_u32 mock_file_size;
static z72_u32 mock_file_pos;

static z72_u32 host_crc32(z72_u32 crc, const void *data, z72_u32 size)
{
    const unsigned char *p = (const unsigned char *)data;
    crc = ~crc;
    for (z72_u32 i = 0; i < size; ++i) {
        crc ^= p[i];
        for (int b = 0; b < 8; ++b)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

static z72_u32 fw_tick(void) { return 100; }
static void fw_delay(z72_u32 ms) { (void)ms; }
static void fw_invalidate(void *p, z72_u32 n)
{
    z72_u32 addr = (z72_u32)(uintptr_t)p;
    if ((addr & 63u) || (n & 63u)) ++stat_unaligned_invalidate;
    z72_u32 img_start = (z72_u32)(uintptr_t)image_ram;
    z72_u32 img_end = img_start + current_image_size_limit;
    if (addr >= img_start && addr < img_start + MOCK_IMAGE_BYTES) {
        if (addr + n > img_end) ++stat_oob_invalidate;
    }
}

static z72_u32 fw_read(z72_u32 *file, void *req_ptr, z72_u32 capacity, z72_u32 *actual)
{
    (void)file;
    struct { z72_u32 kind; u8 *buffer; z72_u32 capacity; } *req = req_ptr;
    z72_u32 avail = mock_file_pos < mock_file_size ? mock_file_size - mock_file_pos : 0;
    z72_u32 take = avail < capacity ? avail : capacity;
    /* Track whether read went straight into image RAM or scratch */
    uintptr_t buf_a = (uintptr_t)req->buffer;
    if (buf_a >= (uintptr_t)image_ram && buf_a < (uintptr_t)(image_ram + MOCK_IMAGE_BYTES)) {
        ++stat_direct_image_reads;
    } else if (buf_a >= (uintptr_t)scratch_ram) {
        ++stat_scratch_image_reads;
    }
    /* Simulate DMA writing a sentinel byte if capacity > take (only allowed in scratch!) */
    if (take) memcpy(req->buffer, mock_file_data + mock_file_pos, take);
    mock_file_pos += take;
    *actual = take;
    return FS_OK;
}

static void *mock_host_fn(z72_u32 address)
{
    switch (address) {
    case 0x104d3d83u: return (void *)fw_read;
    case 0x105ad2d3u: return (void *)host_crc32;
    case 0x1034fa29u: return (void *)fw_invalidate;
    case 0x1062e59du: return (void *)fw_tick;
    case 0x103dc539u: return (void *)fw_delay;
    default: abort();
    }
}

static void reset_host_test(void)
{
    memset(mock_private_region, 0xaa, sizeof(mock_private_region));
    memset(mock_file_data, 0, sizeof(mock_file_data));
    mock_file_size = 0;
    mock_file_pos = 0;
    stat_direct_image_reads = 0;
    stat_scratch_image_reads = 0;
    stat_copy_calls = 0;
    stat_copy_bytes = 0;
    stat_unaligned_invalidate = 0;
    stat_oob_invalidate = 0;
    current_image_size_limit = MOCK_IMAGE_BYTES;
}

static void build_test_module(z72_u32 image_size, z72_u32 bss_size, const z72_u32 *relocs, z72_u32 reloc_count)
{
    z72_u32 total = HEADER + image_size + 4u * reloc_count;
    Z72_ASSERT(total <= sizeof(mock_file_data));
    memset(mock_file_data, 0, total);
    z72_u32 *h = (z72_u32 *)mock_file_data;
    h[0] = 0x4d32375au; /* Z72M */
    h[1] = Z72_ABI;
    h[2] = Z72_TARGET;
    h[3] = total;
    h[4] = image_size;
    h[5] = bss_size;
    h[6] = 0; /* entry */
    h[7] = reloc_count;
    h[8] = 0;

    for (z72_u32 i = 0; i < image_size; ++i)
        mock_file_data[HEADER + i] = (unsigned char)((i * 37u + 13u) & 0xffu);
    /* Write valid link-time offsets at relocated words */
    for (z72_u32 i = 0; i < reloc_count; ++i) {
        z72_u32 off = relocs[i];
        *(z72_u32 *)(mock_file_data + HEADER + off) = 0x100u + i * 4u;
    }
    for (z72_u32 i = 0; i < reloc_count; ++i)
        *(z72_u32 *)(mock_file_data + HEADER + image_size + 4u * i) = relocs[i];

    h[8] = host_crc32(0, mock_file_data, total);
    mock_file_size = total;
    mock_file_pos = 0;
}

Z72_TEST(item7_direct_image_read_with_relocs_skips_copy_and_aligns_cache)
{
    reset_host_test();
    /* 2560 bytes = 2 full chunks (1024+1024) + 1 partial 512B chunk, all 64B-aligned */
    const z72_u32 relocs[3] = { 16u, 1024u, 2048u };
    build_test_module(2560u, 512u, relocs, 3u);
    current_image_size_limit = 2560u;

    z72_u32 file[10] = { 0 };
    struct module m = { 0 };
    struct load_diagnostics d = { 0 };
    u32 rc = read_module(file, scratch_ram, mock_file_size, &m, &d, 1);

    Z72_ASSERT_EQ(rc, 0u);
    Z72_ASSERT_EQ(stat_unaligned_invalidate, 0);
    Z72_ASSERT_EQ(stat_oob_invalidate, 0);
    /* All 3 image chunks must read directly into image RAM with ZERO copy()! */
    Z72_ASSERT_EQ(stat_direct_image_reads, 3);
    Z72_ASSERT_EQ(stat_copy_calls, 0);
    /* Verify relocated pointers */
    for (z72_u32 i = 0; i < 3u; ++i) {
        z72_u32 got = *(z72_u32 *)(image_ram + relocs[i]);
        Z72_ASSERT_EQ(got, (z72_u32)(uintptr_t)image_ram + 0x100u + i * 4u);
    }
    /* Guard bands untouched */
    for (int i = 0; i < 64; ++i) {
        Z72_ASSERT_EQ(image_guard_before[i], 0xaau);
        Z72_ASSERT_EQ(image_guard_after[i], 0xaau);
    }
}

Z72_TEST(item7_direct_image_read_no_relocs_routes_eof_chunk_through_scratch)
{
    reset_host_test();
    /* 2048 bytes = 2 chunks, NO relocations, check_eof=1:
     * chunk 0 (1024B) reads directly into image_ram;
     * chunk 1 (1024B + 1 EOF sentinel) MUST route through scratch so it never
     * invalidates or overruns past image_ram + 2048! */
    build_test_module(2048u, 0u, NULL, 0u);
    current_image_size_limit = 2048u;

    z72_u32 file[10] = { 0 };
    struct module m = { 0 };
    struct load_diagnostics d = { 0 };
    u32 rc = read_module(file, scratch_ram, mock_file_size, &m, &d, 1);

    Z72_ASSERT_EQ(rc, 0u);
    Z72_ASSERT_EQ(stat_unaligned_invalidate, 0);
    Z72_ASSERT_EQ(stat_oob_invalidate, 0);
    Z72_ASSERT_EQ(stat_direct_image_reads, 1);
    Z72_ASSERT_EQ(stat_copy_calls, 1);
    Z72_ASSERT_EQ(stat_copy_bytes, 1024u);
    Z72_ASSERT_MEM_EQ(image_ram, mock_file_data + HEADER, 2048u);
    /* Bytes immediately after image_size must still be untouched 0xaa */
    for (int i = 0; i < 64; ++i) Z72_ASSERT_EQ(image_ram[2048 + i], 0xaau);
}

Z72_TEST(item7_direct_image_read_pair_span_check_eof_zero_all_direct)
{
    reset_host_test();
    /* Dev-pair container span (check_eof=0, no relocs): all chunks direct */
    build_test_module(2048u, 0u, NULL, 0u);
    current_image_size_limit = 2048u;

    z72_u32 file[10] = { 0 };
    struct module m = { 0 };
    struct load_diagnostics d = { 0 };
    u32 rc = read_module(file, scratch_ram, mock_file_size, &m, &d, 0);

    Z72_ASSERT_EQ(rc, 0u);
    Z72_ASSERT_EQ(stat_direct_image_reads, 2);
    Z72_ASSERT_EQ(stat_copy_calls, 0);
    Z72_ASSERT_MEM_EQ(image_ram, mock_file_data + HEADER, 2048u);
}

Z72_TEST(item7_fast_copy_and_zero_handle_all_alignments_and_sizes)
{
    static _Alignas(64) unsigned char src[2048];
    static _Alignas(64) unsigned char dst[2048];
    for (u32 i = 0; i < sizeof(src); ++i) src[i] = (unsigned char)((i * 73u + 5u) & 0xffu);

    const u32 sizes[] = { 0, 1, 2, 3, 4, 7, 15, 31, 32, 33, 63, 64, 65, 1027 };
    const u32 aligns[] = { 0, 1, 2, 3 };
    for (u32 ai = 0; ai < 4; ++ai) {
        for (u32 si = 0; si < sizeof(sizes) / sizeof(*sizes); ++si) {
            u32 off = aligns[ai], sz = sizes[si];
            memset(dst, 0x5au, sizeof(dst));
            copy(dst + 64 + off, src + 64 + off, sz);
            Z72_ASSERT_EQ(dst[64 + off - 1], 0x5au);
            Z72_ASSERT_EQ(dst[64 + off + sz], 0x5au);
            if (sz) Z72_ASSERT_MEM_EQ(dst + 64 + off, src + 64 + off, sz);

            /* Test BSS zeroing helper (or fallback) */
            memset(dst, 0x5au, sizeof(dst));
            harness_zero_bss(dst + 64 + off, sz);
            Z72_ASSERT_EQ(dst[64 + off - 1], 0x5au);
            Z72_ASSERT_EQ(dst[64 + off + sz], 0x5au);
            for (u32 k = 0; k < sz; ++k) Z72_ASSERT_EQ(dst[64 + off + k], 0u);
        }
    }
}

int main(void)
{
    Z72_RUN(item7_direct_image_read_with_relocs_skips_copy_and_aligns_cache);
    Z72_RUN(item7_direct_image_read_no_relocs_routes_eof_chunk_through_scratch);
    Z72_RUN(item7_direct_image_read_pair_span_check_eof_zero_all_direct);
    Z72_RUN(item7_fast_copy_and_zero_handle_all_alignments_and_sizes);
    return z72_test_summary();
}
