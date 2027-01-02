/* SPDX-License-Identifier: MIT */
/* z72-test: arch=i686 */
/* z72-test: flags=-Wno-sign-compare -Wno-missing-field-initializers -Wno-unused-parameter */
/* z72-test: include=host */
/* z72-test: include=tools/usb_gdb */
/* z72-test: include=extensions/sdk/settings */
/* z72-test: include=extensions/sdk/core */
/* z72-test: include=extensions/sdk/abi */
/* z72-test: wrap-src=host/dev_pair.c as=dev_pair_wrapped.c guard-macros=NATIVE,WORD */
/* Deep host-C edge and error-path tests for host/dev_pair.c using z72_mock_mmio.h. */

#include "z72.h"
#include "z72_test.h"
#include "z72_mock_mmio.h"
#include "extension_settings.h"
#include "dev_pair.h"

typedef z72_u32 u32;

/* Redirect firmware calls and MMIO words used by host/dev_pair.c through z72_mock_mmio.h. */
static void *dp_mock_call(u32 addr);
#define NATIVE(a, result, ...) ((result (*)(__VA_ARGS__))dp_mock_call((u32)(a)))
#define WORD(a) z72_mock_word((u32)(a))

/* Override card_read.h inline helpers via clean fake file table. */
#define Z72_CARD_READ_H
enum { FS_OK = 0 };
static inline void publish(const volatile void *data, z72_u32 bytes)
{
    (void)data;
    (void)bytes;
}

/* Override slave_peer.h and stage.h dependencies cleanly. */
#define Z72_SLAVE_PEER_H
static z72_u32 mock_slave_image;
static inline z72_u32 z72_slave_peer_image(void) { return mock_slave_image; }

#define Z72_STAGE_H
static int mock_stage_install_ok = 1;
static u32 mock_stage_abort_calls;
static const void *mock_stage_op_ptr;
static u32 mock_stage_last_opcode;
static int z72_stage_install(void) { return mock_stage_install_ok; }
static void z72_stage_abort(void) { ++mock_stage_abort_calls; }
static const void *z72_stage_operation(u32 opcode)
{
    mock_stage_last_opcode = opcode;
    return mock_stage_op_ptr;
}

static int mock_menu_install_calls;
void z72_dev_menu_install(const void *fallback_rows)
{
    (void)fallback_rows;
    ++mock_menu_install_calls;
}

/* ----------------------------------------------------------- mock filesystem */
enum { MAX_DP_FILES = 16, MAX_DP_DATA = 128 };
struct dp_file {
    int used;
    char path[64];
    unsigned char data[MAX_DP_DATA];
    u32 logical_size;
    u32 size_high;
};

static struct dp_file dp_files[MAX_DP_FILES];
static char dp_pending_path[64];
static char mock_module_drive = 'A';
static int mock_cfg_mode_val = -1;
static int mock_cfg_save_ok = 1;
static int mock_rel_has_record;
static u32 mock_rel_record[2];
static int mock_rel_save_ok = 1;
static int mock_create_fail;
static int mock_write_fail;
static int mock_close_writer_fail;
static int mock_rename_fail;
static int mock_remove_fail;
static int mock_open_close_fail;
static int mock_read_fail;
static int mock_ext_init_calls;
static int mock_ext_finish_calls;
static u32 mock_chain_calls;
static u32 mock_command_native_calls;
static u32 mock_packet_words[4];
static int mock_write_handle_active;
static char mock_write_path[64];

static int dp_find(const char *path)
{
    for (int i = 0; i < MAX_DP_FILES; ++i) {
        if (dp_files[i].used && strcmp(dp_files[i].path, path) == 0) return i;
    }
    return -1;
}

static struct dp_file *dp_put(const char *path, const void *bytes, u32 data_len, u32 logical_size)
{
    int idx = dp_find(path);
    if (idx < 0) {
        for (int i = 0; i < MAX_DP_FILES; ++i) {
            if (!dp_files[i].used) { idx = i; break; }
        }
    }
    if (idx < 0) abort();
    dp_files[idx].used = 1;
    snprintf(dp_files[idx].path, sizeof(dp_files[idx].path), "%s", path);
    memset(dp_files[idx].data, 0, sizeof(dp_files[idx].data));
    if (bytes && data_len) {
        u32 copy = data_len > MAX_DP_DATA ? MAX_DP_DATA : data_len;
        memcpy(dp_files[idx].data, bytes, copy);
    }
    dp_files[idx].logical_size = logical_size;
    dp_files[idx].size_high = 0;
    return &dp_files[idx];
}

static void dp_add_pair(const char *path, u32 main_sz, u32 slave_sz, u32 magic, u32 ver)
{
    u32 hdr[4] = { magic, ver, main_sz, slave_sz };
    dp_put(path, hdr, sizeof(hdr), 16u + main_sz + slave_sz);
}

static void dp_add_trial(const char *path, u32 magic, u32 id, u32 inv_id)
{
    u32 rec[3] = { magic, id, inv_id };
    dp_put(path, rec, sizeof(rec), 12u);
}

static int card_open(u32 *file, const char *path)
{
    int idx = dp_find(path);
    if (idx < 0) return 0;
    memset(file, 0, 10u * sizeof(u32));
    file[0] = (u32)(idx + 1);
    file[6] = dp_files[idx].logical_size;
    file[7] = dp_files[idx].size_high;
    return 1;
}

static int card_read(u32 *file, void *buffer, u32 capacity, u32 bytes, int eof)
{
    (void)eof;
    if (mock_read_fail) return 0;
    int idx = (int)file[0] - 1;
    if (idx < 0 || idx >= MAX_DP_FILES || !dp_files[idx].used) return 0;
    u32 n = bytes > capacity ? capacity : bytes;
    if (n > MAX_DP_DATA) n = MAX_DP_DATA;
    memcpy(buffer, dp_files[idx].data, n);
    return 1;
}

static int card_close(u32 *file)
{
    (void)file;
    return !mock_open_close_fail;
}

void extension_settings_init(void) { ++mock_ext_init_calls; }
void extension_settings_finish_startup(void) { ++mock_ext_finish_calls; }
char extension_settings_module_drive(void) { return mock_module_drive; }
int extension_settings_select(struct extension_settings_file *settings)
{
    (void)settings;
    return mock_cfg_mode_val;
}
int extension_settings_save(const struct extension_settings_file *settings, z72_u32 value)
{
    (void)settings;
    if (!mock_cfg_save_ok) return 0;
    mock_cfg_mode_val = (int)value;
    return 1;
}
z72_u32 extension_settings_load_record(struct extension_settings_file *settings, z72_u32 *words,
                                       z72_u32 capacity, extension_record_valid valid)
{
    (void)settings;
    if (!mock_rel_has_record || capacity < 2u) return 0;
    if (valid && !valid(mock_rel_record, 2u)) return 0;
    words[0] = mock_rel_record[0];
    words[1] = mock_rel_record[1];
    return 2u;
}
int extension_settings_save_record(const struct extension_settings_file *settings, const z72_u32 *words,
                                   z72_u32 count, extension_record_valid valid)
{
    (void)settings;
    if (!mock_rel_save_ok || count != 2u || (valid && !valid(words, count))) return 0;
    mock_rel_has_record = 1;
    mock_rel_record[0] = words[0];
    mock_rel_record[1] = words[1];
    return 1;
}

/* Native stubs routed through dp_mock_call() */
static void fw_open_init(u32 *file, const char *path)
{
    (void)file;
    snprintf(dp_pending_path, sizeof(dp_pending_path), "%s", path);
}
static u32 fw_open(u32 *file, u32 a, u32 b)
{
    (void)a;
    (void)b;
    int idx = dp_find(dp_pending_path);
    if (idx < 0) return 0x043a0084u; /* FS_MISSING */
    file[0] = (u32)(idx + 1);
    file[6] = dp_files[idx].logical_size;
    file[7] = dp_files[idx].size_high;
    return FS_OK;
}
static u32 fw_close(u32 *file) { (void)file; return 0; }
static u32 fw_remove(const char *path)
{
    if (mock_remove_fail) return 1;
    int idx = dp_find(path);
    if (idx < 0) return 1; /* missing() returns true so remove_if_present() succeeds */
    dp_files[idx].used = 0;
    return 0;
}
static int fw_create(const char *path, u32 flags)
{
    (void)flags;
    if (mock_create_fail) return -1;
    mock_write_handle_active = 1;
    snprintf(mock_write_path, sizeof(mock_write_path), "%s", path);
    return 7;
}
struct dp_write_req { u32 kind; void *data; u32 bytes; };
static u32 fw_write(int handle, void *req_ptr, u32 bytes, u32 *actual)
{
    (void)handle;
    if (mock_write_fail) { *actual = 0; return 1; }
    struct dp_write_req *req = (struct dp_write_req *)req_ptr;
    dp_put(mock_write_path, req->data, req->bytes, bytes);
    *actual = bytes;
    return 0;
}
static u32 fw_close_writer(int handle)
{
    (void)handle;
    mock_write_handle_active = 0;
    return mock_close_writer_fail ? 1u : 0u;
}
static u32 fw_rename(const char *from, const char *to)
{
    if (mock_rename_fail) return 1;
    int idx = dp_find(from);
    if (idx < 0) return 1;
    int dst = dp_find(to);
    if (dst >= 0) dp_files[dst].used = 0;
    snprintf(dp_files[idx].path, sizeof(dp_files[idx].path), "%s", to);
    return 0;
}
static const u32 *fw_get_packet(void) { return mock_packet_words; }
static void fw_command_native(void *task, u32 events)
{
    (void)task;
    (void)events;
    ++mock_command_native_calls;
}
static void fw_chain_handler(void *task, u32 events)
{
    (void)task;
    (void)events;
    ++mock_chain_calls;
}

static void *dp_mock_call(u32 addr)
{
    switch (addr) {
    case 0x104d3c01u: return (void *)fw_open_init;
    case 0x104d3c05u: return (void *)fw_open;
    case 0x104d3c91u: return (void *)fw_close;
    case 0x105beb81u: return (void *)fw_remove;
    case 0x105beb2bu: return (void *)fw_create;
    case 0x105bea79u: return (void *)fw_write;
    case 0x105be9ddu: return (void *)fw_close_writer;
    case 0x105beb5bu: return (void *)fw_rename;
    case 0x1063c3c9u: return (void *)fw_get_packet;
    case 0x10463a41u: return (void *)fw_command_native;
    case 0x10101011u: return (void *)fw_chain_handler;
    default:
        fprintf(stderr, "Unstubbed dev_pair native call 0x%08x\n", addr);
        abort();
    }
}

#include "dev_pair_wrapped.c"

static u32 mmio_cmd_slot;
static u32 mmio_table_cache;
static u32 mmio_transport;

static void dp_reset(void)
{
    z72_mock_mmio_reset_all();
    z72_mock_mem_map(COMMAND_SLOT, &mmio_cmd_slot, sizeof(mmio_cmd_slot));
    z72_mock_mem_map(TABLE_CACHE, &mmio_table_cache, sizeof(mmio_table_cache));
    z72_mock_mem_map(TRANSPORT, &mmio_transport, sizeof(mmio_transport));
    mmio_cmd_slot = 0x10101011u;
    mmio_table_cache = 0xdeadbeefu;
    mmio_transport = USB;

    memset(dp_files, 0, sizeof(dp_files));
    drive = 'A';
    trial_id = 0;
    active_id = 0;
    main_result = 0;
    chain = 0;
    command_installed = 0;
    mode = 0;
    release_at_boot = 0;

    mock_module_drive = 'A';
    mock_cfg_mode_val = -1;
    mock_cfg_save_ok = 1;
    mock_rel_has_record = 0;
    mock_rel_record[0] = 0;
    mock_rel_record[1] = 0;
    mock_rel_save_ok = 1;
    mock_create_fail = 0;
    mock_write_fail = 0;
    mock_close_writer_fail = 0;
    mock_rename_fail = 0;
    mock_remove_fail = 0;
    mock_open_close_fail = 0;
    mock_read_fail = 0;
    mock_slave_image = 0;
    mock_stage_install_ok = 1;
    mock_stage_abort_calls = 0;
    mock_stage_op_ptr = 0;
    mock_stage_last_opcode = 0;
    mock_menu_install_calls = 0;
    mock_ext_init_calls = 0;
    mock_ext_finish_calls = 0;
    mock_chain_calls = 0;
    mock_command_native_calls = 0;
    memset(mock_packet_words, 0, sizeof(mock_packet_words));
    mock_write_handle_active = 0;
}

Z72_TEST(test_boot_init_and_mode_save_paths)
{
    dp_reset();
    mock_module_drive = 'B';
    mock_cfg_mode_val = 1;
    mock_rel_has_record = 1;
    mock_rel_record[0] = 0x11112222u;
    mock_rel_record[1] = 0u;
    z72_dev_boot_init(1);
    Z72_ASSERT_EQ(z72_dev_release_drive(), 'B');
    Z72_ASSERT_EQ(z72_dev_mode_enabled(), 1);
    Z72_ASSERT_EQ(z72_dev_release_at_boot(), 0x11112222u);
    Z72_ASSERT_EQ(mock_ext_init_calls, 1);
    Z72_ASSERT_EQ(mock_ext_finish_calls, 1);

    /* Invalid mode value rejected; saving current value is idempotent. */
    Z72_ASSERT_EQ(z72_dev_mode_save(2u), 0);
    Z72_ASSERT_EQ(z72_dev_mode_save(1u), 1);

    /* Disable sets RESET_UPLOAD; usb_active fast/slow clears and aborts once. */
    mock_cfg_save_ok = 0;
    Z72_ASSERT_EQ(z72_dev_mode_save(0u), 0);
    mock_cfg_save_ok = 1;
    Z72_ASSERT_EQ(z72_dev_mode_save(0u), 1);
    Z72_ASSERT_EQ(z72_dev_mode_enabled(), 0);
    Z72_ASSERT_EQ(z72_dev_usb_active(), 0);
    Z72_ASSERT_EQ(mock_stage_abort_calls, 1u);
    Z72_ASSERT_EQ(z72_dev_usb_active(), 0);
    Z72_ASSERT_EQ(mock_stage_abort_calls, 1u);

    /* Enabling with missing COMMAND_SLOT or stage install failure returns 0. */
    mmio_cmd_slot = 0u;
    Z72_ASSERT_EQ(z72_dev_mode_save(1u), 0);
    mmio_cmd_slot = 0x10101011u;
    mock_stage_install_ok = 0;
    Z72_ASSERT_EQ(z72_dev_mode_save(1u), 0);
    mock_stage_install_ok = 1;
    Z72_ASSERT_EQ(z72_dev_mode_save(1u), 1);
    Z72_ASSERT_EQ(command_installed, 1);
    /* Second install_usb while already installed returns 1 without rewriting slot. */
    Z72_ASSERT_EQ(install_usb(), 1);
    Z72_ASSERT_NO_MMIO_FAULTS();
}

Z72_TEST(test_pair_trial_and_boot_control_edges)
{
    dp_reset();
    drive = 'A';
    mode = MODE_ON;
    u32 status[8];

    /* Queue trial fails on id=0, invalid pair magic/size, and existing marker. */
    Z72_ASSERT_EQ(z72_dev_boot_control(Z72_DEV_SELECT, 0u, status), 0);
    dp_add_pair("A:\\Z72DEV\\0000000A.PAK", 256u, 256u, 0xbad00000u, 1u);
    Z72_ASSERT_EQ(z72_dev_boot_control(Z72_DEV_SELECT, 0x0au, status), 0);

    dp_add_pair("A:\\Z72DEV\\0000000B.PAK", 256u, 256u, PAIR_MAGIC, 1u);
    mock_create_fail = 1;
    Z72_ASSERT_EQ(z72_dev_boot_control(Z72_DEV_SELECT, 0x0bu, status), 0);
    mock_create_fail = 0;
    mock_write_fail = 1;
    Z72_ASSERT_EQ(z72_dev_boot_control(Z72_DEV_SELECT, 0x0bu, status), 0);
    mock_write_fail = 0;
    mock_rename_fail = 1;
    Z72_ASSERT_EQ(z72_dev_boot_control(Z72_DEV_SELECT, 0x0bu, status), 0);
    mock_rename_fail = 0;

    /* Valid select + status + rollback. */
    Z72_ASSERT_EQ(z72_dev_boot_control(Z72_DEV_SELECT, 0x0bu, status), 1);
    Z72_ASSERT_EQ(status[0], (u32)BOOT_MAGIC);
    Z72_ASSERT_EQ(status[2], (u32)'A');
    Z72_ASSERT_EQ(status[3], 0x0bu);

    /* Duplicate select rejected while NEXT.ID exists. */
    Z72_ASSERT_EQ(z72_dev_boot_control(Z72_DEV_SELECT, 0x0bu, status), 0);

    /* Take trial when mode disabled clears marker and returns 0. */
    struct z72_dev_pair pair;
    mode = 0;
    Z72_ASSERT_EQ(z72_dev_take_trial(&pair), 0);
    Z72_ASSERT_EQ(dp_find("A:\\Z72DEV\\NEXT.ID"), -1);

    /* Corrupt trial marker returns 0. */
    dp_add_trial("A:\\Z72DEV\\NEXT.ID", BOOT_MAGIC, 0x0bu, 0x0bu);
    mode = MODE_ON;
    Z72_ASSERT_EQ(z72_dev_take_trial(&pair), 0);

    /* Valid trial loads pair metadata cleanly. */
    dp_add_trial("A:\\Z72DEV\\NEXT.ID", BOOT_MAGIC, 0x0bu, ~0x0bu);
    Z72_ASSERT_EQ(z72_dev_take_trial(&pair), 1);
    Z72_ASSERT_EQ(pair.id, 0x0bu);
    Z72_ASSERT_EQ(pair.main_bytes, 256u);
    Z72_ASSERT_EQ(pair.slave_bytes, 256u);
    z72_dev_boot_result(0x0bu, 0x0bu, RELEASE_LOADED);
    Z72_ASSERT_EQ(z72_dev_boot_control(Z72_DEV_ROLLBACK, 0u, status), 1);
    Z72_ASSERT_EQ(status[4], 0x0bu);
    Z72_ASSERT_EQ(status[5], 0x0bu);
    Z72_ASSERT_EQ(status[6], (u32)RELEASE_LOADED);
    struct z72_dev_pair opened;
    Z72_ASSERT_EQ(z72_dev_open_release(0x0bu, &opened), 1);
    Z72_ASSERT_NO_MMIO_FAULTS();
}

Z72_TEST(test_release_control_lifecycle_and_guards)
{
    dp_reset();
    drive = 'A';
    u32 status[8];

    /* Drive mismatch rejected. */
    mock_module_drive = 'B';
    Z72_ASSERT_EQ(z72_dev_release_control(Z72_DEV_RELEASE_STATUS, 0u, 0u, status), 0);
    mock_module_drive = 'A';

    /* Legacy release record + root pair reports bit 3 (0x8) until migrated/cleaned. */
    dp_put("A:\\Z72MAIN.BIN", "M", 1, 1);
    dp_add_pair("A:\\Z72DEV\\00000010.PAK", 256u, 256u, PAIR_MAGIC, 1u);
    dp_add_pair("A:\\Z72DEV\\00000020.PAK", 256u, 256u, PAIR_MAGIC, 1u);
    Z72_ASSERT_EQ(z72_dev_release_control(Z72_DEV_RELEASE_STATUS, 0u, 0u, status), 1);
    Z72_ASSERT_NE(status[7] & 8u, 0u);

    /* Non-legacy record[0]=0 with root pair reports bit 2 (cleanup) and blocks install until cleaned. */
    mock_rel_has_record = 1;
    mock_rel_record[0] = 0u;
    mock_rel_record[1] = Z72_DEV_RELEASE_LEGACY;
    Z72_ASSERT_EQ(z72_dev_release_control(Z72_DEV_RELEASE_STATUS, 0u, 0u, status), 1);
    Z72_ASSERT_NE(status[7] & 4u, 0u);
    Z72_ASSERT_EQ(z72_dev_release_control(Z72_DEV_RELEASE_INSTALL, 0u, 0x10u, status), 0);
    Z72_ASSERT_EQ(z72_dev_release_control(Z72_DEV_RELEASE_CLEAN, 0u, 0u, status), 1);
    Z72_ASSERT_EQ(dp_find("A:\\Z72MAIN.BIN"), -1);

    /* Install rejects legacy/zero/same id and invalid expected. */
    Z72_ASSERT_EQ(z72_dev_release_control(Z72_DEV_RELEASE_INSTALL, 1u, 0x10u, status), 0);
    Z72_ASSERT_EQ(z72_dev_release_control(Z72_DEV_RELEASE_INSTALL, 0u, Z72_DEV_RELEASE_LEGACY, status), 0);
    Z72_ASSERT_EQ(z72_dev_release_control(Z72_DEV_RELEASE_INSTALL, 0u, 0u, status), 0);
    mock_rel_save_ok = 0;
    Z72_ASSERT_EQ(z72_dev_release_control(Z72_DEV_RELEASE_INSTALL, 0u, 0x10u, status), 0);
    mock_rel_save_ok = 1;
    Z72_ASSERT_EQ(z72_dev_release_control(Z72_DEV_RELEASE_INSTALL, 0u, 0x10u, status), 1);
    Z72_ASSERT_EQ(status[3], 0x10u);
    /* Restart allowed now that record[0] != release_at_boot. */
    Z72_ASSERT_EQ(z72_dev_release_control(Z72_DEV_RELEASE_RESTART, 0x10u, 0u, status), 1);
    /* Install/remove blocked until reboot matches release_at_boot. */
    Z72_ASSERT_EQ(z72_dev_release_control(Z72_DEV_RELEASE_INSTALL, 0x10u, 0x20u, status), 0);
    Z72_ASSERT_EQ(z72_dev_release_control(Z72_DEV_RELEASE_REMOVE, 0x10u, 0u, status), 0);

    /* Simulate reboot into 0x10; clean requires both main and slave ready. */
    release_at_boot = 0x10u;
    Z72_ASSERT_EQ(z72_dev_release_control(Z72_DEV_RELEASE_INSTALL, 0x10u, 0x20u, status), 1);
    release_at_boot = 0x20u;
    Z72_ASSERT_EQ(z72_dev_release_control(Z72_DEV_RELEASE_CLEAN, 0x20u, 0u, status), 0);
    main_result = RELEASE_LOADED;
    mock_slave_image = 1u;
    Z72_ASSERT_EQ(z72_dev_release_control(Z72_DEV_RELEASE_CLEAN, 0x20u, 0u, status), 1);
    Z72_ASSERT_EQ(dp_find("A:\\Z72DEV\\00000010.PAK"), -1);
    Z72_ASSERT_EQ(z72_dev_release_control(Z72_DEV_RELEASE_REMOVE, 0x20u, 0u, status), 1);
    Z72_ASSERT_EQ(status[3], 0u);
    Z72_ASSERT_NO_MMIO_FAULTS();
}

Z72_TEST(test_command_hook_and_usb_start)
{
    dp_reset();
    mode = MODE_ON;
    mock_stage_install_ok = 0;
    z72_dev_usb_start((const void *)0x1234u);
    Z72_ASSERT_EQ(z72_dev_mode_enabled(), 0);
    Z72_ASSERT_EQ(mock_menu_install_calls, 1);

    mock_stage_install_ok = 1;
    mode = MODE_ON;
    Z72_ASSERT_EQ(install_usb(), 1);
    Z72_ASSERT_EQ(chain, 0x10101011u);

    /* Non-matching opcode chains to original handler. */
    mock_packet_words[1] = 0x10010001u;
    mock_stage_op_ptr = 0;
    command(0, 8u);
    Z72_ASSERT_EQ(mock_chain_calls, 1u);
    Z72_ASSERT_EQ(mock_command_native_calls, 0u);

    /* Matching opcode temporarily swaps TABLE_CACHE and restores it. */
    static const int fake_op = 42;
    mock_stage_op_ptr = &fake_op;
    command(0, 8u);
    Z72_ASSERT_EQ(mock_command_native_calls, 1u);
    Z72_ASSERT_EQ(mmio_table_cache, 0xdeadbeefu);

    /* USB disconnect / close-session opcode triggers z72_stage_abort(). */
    mock_packet_words[1] = (0x1003u << 16) | 1u;
    command(0, 8u);
    Z72_ASSERT_EQ(mock_stage_abort_calls, 1u);
    mmio_transport = 0u;
    command(0, 0u);
    Z72_ASSERT_EQ(mock_stage_abort_calls, 2u);
    Z72_ASSERT_NO_MMIO_FAULTS();
}

int main(void)
{
    Z72_RUN(test_boot_init_and_mode_save_paths);
    Z72_RUN(test_pair_trial_and_boot_control_edges);
    Z72_RUN(test_release_control_lifecycle_and_guards);
    Z72_RUN(test_command_hook_and_usb_start);
    return z72_test_summary();
}
