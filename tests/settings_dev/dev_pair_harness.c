/* SPDX-License-Identifier: MIT */
/* z72-test: include=tools/usb_gdb */
/* z72-test: flags=-Wno-sign-compare */
/* Host C test harness compiled by test_dev_host.py against real host/dev_pair.c. */
#include "z72.h"
#include "z72_test.h"
#include "extension_settings.h"

typedef z72_u32 u32;

static void *harness_call(u32 address);
static void *harness_memory(u32 address);

#define Z72_CARD_CALL(a, r, ...) ((r (*)(__VA_ARGS__))harness_call(a))
#define Z72_SLAVE_PEER_H
static const volatile void *z72_slave_peer_image(void) { return 0; }

/* Stubs for stage / extension_settings / dev_menu */
static int mock_stage_abort_calls;
static int mock_stage_install_calls;
static int mock_settings_save_fail;
static u32 mock_saved_mode;
static int mock_settings_save_calls;

void z72_stage_abort(void) { ++mock_stage_abort_calls; }
int z72_stage_install(void) { ++mock_stage_install_calls; return 1; }
const void *z72_stage_operation(z72_u32 kind) { (void)kind; return 0; }
void z72_dev_menu_install(const void *rows) { (void)rows; }

void extension_settings_init(void) {}
void extension_settings_finish_startup(void) {}
char extension_settings_module_drive(void) { return 'A'; }
int extension_settings_select(struct extension_settings_file *s) { (void)s; return (int)mock_saved_mode; }
z72_u32 extension_settings_load_record(struct extension_settings_file *s, z72_u32 *w,
                                       z72_u32 cap, extension_record_valid v)
{ (void)s; (void)w; (void)cap; (void)v; return 0; }
int extension_settings_save_record(const struct extension_settings_file *s, const z72_u32 *w,
                                   z72_u32 count, extension_record_valid v)
{
    ++mock_settings_save_calls;
    if (mock_settings_save_fail) return 0;
    if (v && !v(w, count)) return 0;
    if (!v && s->valid && (count != 1 || !s->valid(w[0]))) return 0;
    mock_saved_mode = w[0];
    return 1;
}
int extension_settings_save(const struct extension_settings_file *s, z72_u32 val)
{
    return extension_settings_save_record(s, &val, 1, 0);
}

#include "dev_pair_under_test.c"

static u32 mem_command_slot = 0x10463a41u;
static u32 mem_table_cache;
static u32 mem_transport = USB;

static void *harness_memory(u32 address)
{
    switch (address) {
    case COMMAND_SLOT: return &mem_command_slot;
    case TABLE_CACHE: return &mem_table_cache;
    case TRANSPORT: return &mem_transport;
    default:
        fprintf(stderr, "Unstubbed dev_pair memory 0x%08x\n", address);
        abort();
    }
}

static void fw_nop(void) {}
static void *harness_call(u32 address) { (void)address; return (void *)fw_nop; }

static void reset_pair(void)
{
    drive = 'A';
    mode = 0;
    command_installed = 0;
    chain = 0;
    mem_command_slot = 0x10463a41u;
    mock_stage_abort_calls = 0;
    mock_stage_install_calls = 0;
    mock_settings_save_fail = 0;
    mock_settings_save_calls = 0;
    mock_saved_mode = 0;
}

Z72_TEST(test_invalid_mode_value_does_not_install_usb_hooks)
{
    reset_pair();
    Z72_ASSERT_EQ(z72_dev_mode_save(2u), 0);
    Z72_ASSERT_EQ(mock_stage_install_calls, 0);
    Z72_ASSERT_EQ(command_installed, 0);
    Z72_ASSERT_EQ(z72_dev_mode_enabled(), 0);
}

Z72_TEST(test_off_then_on_preserves_reset_upload_until_ptp_aborts)
{
    reset_pair();
    /* Turn ON */
    Z72_ASSERT_EQ(z72_dev_mode_save(1u), 1);
    Z72_ASSERT_EQ(z72_dev_mode_enabled(), 1);
    Z72_ASSERT_EQ(z72_dev_usb_active(), 1);
    Z72_ASSERT_EQ(mock_stage_abort_calls, 0);

    /* Turn OFF while USB transfer might be active, then back ON before PTP polls. */
    Z72_ASSERT_EQ(z72_dev_mode_save(0u), 1);
    Z72_ASSERT_EQ(z72_dev_mode_enabled(), 0);
    Z72_ASSERT_EQ(z72_dev_mode_save(1u), 1);
    Z72_ASSERT_EQ(z72_dev_mode_enabled(), 1);

    /* Next PTP z72_dev_usb_active() MUST abort the stale upload AND stay active! */
    Z72_ASSERT_EQ(z72_dev_usb_active(), 1);
    Z72_ASSERT_EQ(mock_stage_abort_calls, 1);

    /* Subsequent PTP call must NOT abort again. */
    Z72_ASSERT_EQ(z72_dev_usb_active(), 1);
    Z72_ASSERT_EQ(mock_stage_abort_calls, 1);

    /* Turn OFF and verify PTP aborts and returns 0. */
    Z72_ASSERT_EQ(z72_dev_mode_save(0u), 1);
    Z72_ASSERT_EQ(z72_dev_usb_active(), 0);
    Z72_ASSERT_EQ(mock_stage_abort_calls, 2);
    Z72_ASSERT_EQ(z72_dev_usb_active(), 0);
    Z72_ASSERT_EQ(mock_stage_abort_calls, 2);
}

int main(void)
{
    Z72_RUN(test_invalid_mode_value_does_not_install_usb_hooks);
    Z72_RUN(test_off_then_on_preserves_reset_upload_until_ptp_aborts);
    return z72_test_summary();
}
