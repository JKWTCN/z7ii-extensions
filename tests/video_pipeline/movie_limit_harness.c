/* SPDX-License-Identifier: MIT */
/* Host C test harness executing real extensions/plugins/movie_limit/movie_limit.c (Item 8). */
#include "z72.h"
#include "z72_test.h"

typedef z72_u32 u32;
typedef unsigned char u8;

static void *harness_call(u32 address);
static void *harness_mem(u32 address);

/* Include real movie_limit.c with ML_WORD/ML_BYTE/ML_CALL redirected */
const struct z72_movie_timing *z72_active_movie_timing(void) { return 0; }
#include "movie_limit_under_test.c"

static u8 mock_limit_blocked = 0;
static u8 mock_rec_active = 0;
static u32 mock_budget = 0;
static u8 mock_config_mem[256];
static u8 mock_parent_mem[256];
static u8 mock_ui_desc_mem[256];
static int mock_mutex_held = 0;
static int mock_mutex_contended = 0;
static int mock_mutex_held_during_capacity = -1;
static int mock_trylock_attempts = 0;
static int mock_mutex_acquires = 0;
static int mock_mutex_releases = 0;
static int mock_native_record_called = 0;

static void *harness_mem(u32 address)
{
    if (address == 0xb188abd2u) return &mock_limit_blocked;
    if (address == 0xb1811798u) return &mock_rec_active;
    if (address == 0xb18117dcu) return &mock_budget;
    if (address >= 0xb1f598c8u && address < 0xb1f598c8u + sizeof(mock_config_mem))
        return mock_config_mem + (address - 0xb1f598c8u);
    if (address >= 0xb1f59078u && address < 0xb1f59078u + sizeof(mock_parent_mem))
        return mock_parent_mem + (address - 0xb1f59078u);
    if (address >= 0xb2982518u && address < 0xb2982518u + sizeof(mock_ui_desc_mem))
        return mock_ui_desc_mem + (address - 0xb2982518u);
    static u32 dummy[16];
    return &dummy[(address >> 2) & 15u];
}

static int fn_trylock(u32 mutex, u32 timeout_ms)
{
    if (timeout_ms != 0u) {
        fprintf(stderr, "Expected non-blocking timeout 0, got %u\n", timeout_ms);
        abort();
    }
    if (mutex == 0xb188abd8u) {
        ++mock_trylock_attempts;
        if (mock_mutex_contended) return 0;
        mock_mutex_held = 1;
        ++mock_mutex_acquires;
    }
    return 1;
}

static void fn_unlock(u32 mutex)
{
    if (mutex == 0xb188abd8u) {
        mock_mutex_held = 0;
        ++mock_mutex_releases;
    }
}

static u32 fn_calc_duration(u32 req_addr)
{
    (void)req_addr;
    /* Observe whether UI capacity mutex 0xb188abd8 was held during 64-bit read! */
    mock_mutex_held_during_capacity = mock_mutex_held;
    return 7200000u; /* 2 hours > ML_STOCK_MS */
}

static void fn_native_record(u32 events)
{
    (void)events;
    ++mock_native_record_called;
}

static void *harness_call(u32 address)
{
    switch (address) {
    case 0x10360f2fu: return (void *)fn_trylock;
    case 0x10360f13u: return (void *)fn_unlock;
    case 0x1048fcfdu: return (void *)fn_calc_duration;
    case Z72_MOVIE_RECORD_NATIVE: return (void *)fn_native_record;
    default:
        fprintf(stderr, "Unexpected movie_limit call 0x%08x\n", address);
        abort();
    }
}

static void reset_ml_state(void)
{
    memset(mock_config_mem, 0, sizeof(mock_config_mem));
    memset(mock_parent_mem, 0, sizeof(mock_parent_mem));
    memset(mock_ui_desc_mem, 0, sizeof(mock_ui_desc_mem));
    mock_limit_blocked = 0;
    mock_rec_active = 0;
    mock_mutex_held = 0;
    mock_mutex_contended = 0;
    mock_mutex_held_during_capacity = -1;
    mock_trylock_attempts = 0;
    mock_mutex_acquires = 0;
    mock_mutex_releases = 0;
    mock_native_record_called = 0;

    /* Valid normal movie start packet */
    *(u32 *)(mock_config_mem + 0x5c) = ML_STOCK_MS;
    *(u32 *)(mock_parent_mem + 0x5c) = ML_STOCK_MS;

    /* Valid UI capacity descriptor at 0xb2982518u (64-bit free bytes: hi=2, lo=0x100000) */
    *(u32 *)(mock_ui_desc_mem + 0x00) = 1u;      /* valid */
    *(u32 *)(mock_ui_desc_mem + 0x40) = 1u;      /* volumes present */
    *(u8 *)(mock_ui_desc_mem + 0x48) = 5u;       /* volume[0] ready */
    *(u32 *)(mock_ui_desc_mem + 0x50) = 0x100000u; /* lo */
    *(u32 *)(mock_ui_desc_mem + 0x54) = 2u;        /* hi (64-bit!) */
    *(u8 *)(mock_ui_desc_mem + 0x5c) = 1u;         /* exFAT */
    *(u32 *)(mock_ui_desc_mem + 0x60) = 100u;      /* free files */
    *(u8 *)(mock_ui_desc_mem + 0x88) = 0u;         /* selected volume 0 */
    *(u32 *)(mock_ui_desc_mem + 0x90) = 1u;        /* file reserve */
    *(u32 *)(mock_ui_desc_mem + 0x94) = 0x1000u;   /* byte reserve */
    *(u32 *)(mock_ui_desc_mem + 0xcc) = 1u;        /* files needed */
}

Z72_TEST(test_08_movie_limit_record_holds_mutex)
{
    reset_ml_state();
    movie_limit_record(1u);

    Z72_ASSERT_EQ(mock_native_record_called, 1);
    Z72_ASSERT_EQ(mock_mutex_held_during_capacity, 1);
    Z72_ASSERT_EQ(mock_trylock_attempts, 1);
    Z72_ASSERT_EQ(mock_mutex_acquires, 1);
    Z72_ASSERT_EQ(mock_mutex_releases, 1);
    Z72_ASSERT_EQ(mock_mutex_held, 0);
    Z72_ASSERT_EQ(*(u32 *)(mock_config_mem + 0x5c), 7200000u);
    Z72_ASSERT_EQ(*(u32 *)(mock_parent_mem + 0x5c), 7200000u);
}

Z72_TEST(test_08_movie_limit_record_contended_nonblocking)
{
    reset_ml_state();
    mock_mutex_contended = 1;
    movie_limit_record(1u | 8u);

    Z72_ASSERT_EQ(mock_trylock_attempts, 1);
    Z72_ASSERT_EQ(mock_mutex_acquires, 0);
    Z72_ASSERT_EQ(mock_mutex_releases, 0);
    Z72_ASSERT_EQ(mock_mutex_held_during_capacity, -1);
    Z72_ASSERT_EQ(mock_native_record_called, 1);
    Z72_ASSERT_EQ(*(u32 *)(mock_config_mem + 0x5c), ML_STOCK_MS);
    Z72_ASSERT_EQ(*(u32 *)(mock_parent_mem + 0x5c), ML_STOCK_MS);
}

int main(void)
{
    Z72_RUN(test_08_movie_limit_record_holds_mutex);
    Z72_RUN(test_08_movie_limit_record_contended_nonblocking);
    return z72_test_summary();
}
