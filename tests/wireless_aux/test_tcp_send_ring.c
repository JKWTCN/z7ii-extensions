/* SPDX-License-Identifier: MIT */
/* z72-test: wrap-src=extensions/sdk/network/tcp_send_ring.h as=tcp_send_ring_ut.h */
/* z72-test: include=extensions/sdk/network */
/* z72-test: arch=i686 */
/* Comprehensive host C tests for extensions/sdk/network/tcp_send_ring.h and
 * extensions/sdk/network/tcp_send_buffer.h:
 * - RAM range and alignment validation
 * - active TCB list traversal, not-found, corruption, cycle, and 16-node bound
 * - manager and socket mutex contention / missing handle
 * - attach validation (owner busy, fd bounds, size bounds, shared RAM bounds,
 *   alignment, descriptor type/protocol, TCP state, header/ring integrity)
 * - ring attach (default 4 MiB and custom size) and reclaim (normal restore,
 *   missing socket, active==0, active==2, lock failure, replaced header/data,
 *   in-flight bytes, mismatched capacity) */

#define _GNU_SOURCE
#include "z72_test.h"
#include "z72_mock_mmio.h"

#if defined(_WIN32)
#include <windows.h>
#elif defined(__unix__)
#include <sys/mman.h>
#endif

typedef uint32_t u32;
#define CALL(a, r, ...) ((r (*)(__VA_ARGS__))z72_mock_call_dispatch_((uintptr_t)(a)))

#include "tcp_send_ring_ut.h"

enum {
    ADDR_MUTEX_TRY_LOCK = 0xb107a12bu,
    ADDR_MUTEX_UNLOCK   = 0xb107a211u,
    GUEST_BASE          = 0xb1200000u,
    GUEST_SIZE          = 0x00300000u,
    TCB_POOL_ADDR       = 0xb1210000u,
    HDR_POOL_ADDR       = 0xb1220000u,
    MGR_MUTEX_ID        = 0x1111u,
    SOCK_MUTEX_ID       = 0x2222u
};

static uint8_t *g_guest_mem = NULL;
static u32 g_mgr_lock_rc = 0u;
static u32 g_sock_lock_rc = 0u;
static u32 g_mgr_unlocks = 0u;
static u32 g_sock_unlocks = 0u;

static u32 mock_mutex_try_lock(u32 mutex, u32 a1, u32 a2)
{
    (void)a1;
    (void)a2;
    if (mutex == MGR_MUTEX_ID) return g_mgr_lock_rc;
    if (mutex == SOCK_MUTEX_ID) return g_sock_lock_rc;
    return 1u;
}

static void mock_mutex_unlock(u32 mutex)
{
    if (mutex == MGR_MUTEX_ID) g_mgr_unlocks++;
    else if (mutex == SOCK_MUTEX_ID) g_sock_unlocks++;
}

Z72_MOCK_CALL_TABLE(
    g_tcp_calls,
    Z72_MOCK_CALL_ENTRY(ADDR_MUTEX_TRY_LOCK, mock_mutex_try_lock),
    Z72_MOCK_CALL_ENTRY(ADDR_MUTEX_UNLOCK,   mock_mutex_unlock)
);

static int ensure_guest_mem(void)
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

static u32 tcb_addr(unsigned idx) { return TCB_POOL_ADDR + idx * 0x200u; }
static u32 hdr_addr(unsigned idx) { return HDR_POOL_ADDR + idx * 0x40u; }

static void reset_env(void)
{
    z72_mock_mmio_reset_all();
    Z72_MOCK_CALL_INSTALL(g_tcp_calls);
    g_mgr_lock_rc = 0u;
    g_sock_lock_rc = 0u;
    g_mgr_unlocks = 0u;
    g_sock_unlocks = 0u;
    memset((void *)(uintptr_t)TCP_MANAGER_LOCK, 0, 0x100u);
    memset((void *)(uintptr_t)TCP_DESCRIPTOR_TABLE, 0, 32u * 12u);
    memset((void *)(uintptr_t)TCB_POOL_ADDR, 0, 32u * 0x200u);
    memset((void *)(uintptr_t)HDR_POOL_ADDR, 0, 32u * 0x40u);
    *(volatile u32 *)(uintptr_t)TCP_MANAGER_LOCK = MGR_MUTEX_ID;
}

static void setup_valid_socket(int fd, unsigned idx, u32 next_tcb_node)
{
    u32 sock = tcb_addr(idx);
    u32 hdr = hdr_addr(idx);
    volatile u32 *desc = (volatile u32 *)(uintptr_t)(TCP_DESCRIPTOR_TABLE + 12u * (u32)fd);
    desc[0] = 1u;
    desc[1] = TCP_PROTOCOL;
    desc[2] = sock;
    *(volatile u32 *)(uintptr_t)(sock + 8u) = next_tcb_node;
    *(volatile u32 *)(uintptr_t)(sock + 0x1cu) = SOCK_MUTEX_ID;
    *(volatile u32 *)(uintptr_t)(sock + 0x28u) = TCP_INITIAL_SEND_BYTES;
    *(volatile unsigned char *)(uintptr_t)(sock + 0xe4u) = 5u;
    *(volatile u32 *)(uintptr_t)(sock + TCP_RING_OFFSET) = hdr;
    volatile u32 *ring = (volatile u32 *)(uintptr_t)hdr;
    ring[0] = 123u;
    ring[1] = 456u;
    ring[2] = TCP_INITIAL_SEND_BYTES;
    ring[3] = 0u;
    ring[4] = hdr + 20u;
}

Z72_TEST(test_ram_range_and_active_list_guards)
{
    reset_env();
    Z72_ASSERT_EQ(tcp_ram(0xb1000000u, 8u), 1);
    Z72_ASSERT_EQ(tcp_ram(0xb1000002u, 8u), 0); /* unaligned */
    Z72_ASSERT_EQ(tcp_ram(0xb0fffffcu, 8u), 0); /* below RAM */
    Z72_ASSERT_EQ(tcp_ram(TCP_SHARED_RAM_END - 4u, 8u), 0); /* past end */
    Z72_ASSERT_EQ(tcp_ram(TCP_SHARED_RAM_END - 8u, 8u), 1);

    /* Empty active list */
    *(volatile u32 *)(uintptr_t)TCP_ACTIVE_LIST = 0u;
    Z72_ASSERT_EQ(tcp_list_contains(tcb_addr(0)), 0u);

    /* Corrupt pointer in list (unaligned or out of range) */
    *(volatile u32 *)(uintptr_t)TCP_ACTIVE_LIST = 0x10000000u;
    Z72_ASSERT_EQ(tcp_list_contains(tcb_addr(0)), 2u);
    *(volatile u32 *)(uintptr_t)TCP_ACTIVE_LIST = tcb_addr(0) + 1u;
    Z72_ASSERT_EQ(tcp_list_contains(tcb_addr(0)), 2u);

    /* Chain of 3 nodes: find middle, miss absent */
    *(volatile u32 *)(uintptr_t)(tcb_addr(0) + 8u) = tcb_addr(1) + 8u;
    *(volatile u32 *)(uintptr_t)(tcb_addr(1) + 8u) = tcb_addr(2) + 8u;
    *(volatile u32 *)(uintptr_t)(tcb_addr(2) + 8u) = 0u;
    *(volatile u32 *)(uintptr_t)TCP_ACTIVE_LIST = tcb_addr(0) + 8u;
    Z72_ASSERT_EQ(tcp_list_contains(tcb_addr(1)), 1u);
    Z72_ASSERT_EQ(tcp_list_contains(tcb_addr(5)), 0u);

    /* Cycle detection */
    *(volatile u32 *)(uintptr_t)(tcb_addr(1) + 8u) = tcb_addr(0) + 8u;
    Z72_ASSERT_EQ(tcp_list_contains(tcb_addr(5)), 2u);

    /* Over-limit chain (17 nodes without match) */
    for (unsigned i = 0u; i < 17u; ++i) {
        *(volatile u32 *)(uintptr_t)(tcb_addr(i) + 8u) = (i < 16u) ? (tcb_addr(i + 1u) + 8u) : 0u;
    }
    *(volatile u32 *)(uintptr_t)TCP_ACTIVE_LIST = tcb_addr(0) + 8u;
    Z72_ASSERT_EQ(tcp_list_contains(tcb_addr(20)), 2u);
    Z72_ASSERT_EQ(tcp_list_contains(tcb_addr(15)), 1u);
    Z72_ASSERT_NO_CALL_FAULTS();
}

Z72_TEST(test_attach_validation_and_lock_contention)
{
    reset_env();
    const u32 shared_buf = TCP_SHARED_RAM_MIN;
    struct tcp_send_ring owner = {0};

    /* Owner already holds a socket */
    owner.socket = tcb_addr(0);
    Z72_ASSERT_EQ(tcp_attach_send_ring(&owner, 1, shared_buf), 0);
    owner.socket = 0u;

    /* Invalid fd bounds */
    Z72_ASSERT_EQ(tcp_attach_send_ring(&owner, 0, shared_buf), 0);
    Z72_ASSERT_EQ(tcp_attach_send_ring(&owner, 32, shared_buf), 0);

    /* Invalid size bounds */
    Z72_ASSERT_EQ(tcp_attach_send_ring_sized(&owner, 1, shared_buf, TCP_INITIAL_SEND_BYTES - 1u), 0);
    Z72_ASSERT_EQ(tcp_attach_send_ring_sized(&owner, 1, shared_buf, TCP_LARGE_SEND_BYTES + 1u), 0);

    /* Invalid shared RAM address / alignment */
    Z72_ASSERT_EQ(tcp_attach_send_ring(&owner, 1, TCP_SHARED_RAM_MIN - 64u), 0);
    Z72_ASSERT_EQ(tcp_attach_send_ring(&owner, 1, TCP_SHARED_RAM_END - TCP_LARGE_SEND_BYTES + 64u), 0);
    Z72_ASSERT_EQ(tcp_attach_send_ring(&owner, 1, shared_buf + 32u), 0);

    /* Manager mutex missing or contended */
    *(volatile u32 *)(uintptr_t)TCP_MANAGER_LOCK = 0u;
    Z72_ASSERT_EQ(tcp_attach_send_ring(&owner, 1, shared_buf), 0);
    *(volatile u32 *)(uintptr_t)TCP_MANAGER_LOCK = MGR_MUTEX_ID;
    g_mgr_lock_rc = 1u;
    Z72_ASSERT_EQ(tcp_attach_send_ring(&owner, 1, shared_buf), 0);
    Z72_ASSERT_EQ(g_mgr_unlocks, 0u);
    g_mgr_lock_rc = 0u;

    /* Descriptor checks */
    setup_valid_socket(3, 0, 0u);
    *(volatile u32 *)(uintptr_t)TCP_ACTIVE_LIST = tcb_addr(0) + 8u;
    volatile u32 *desc = (volatile u32 *)(uintptr_t)(TCP_DESCRIPTOR_TABLE + 12u * 3u);

    desc[0] = 0u; /* not open */
    Z72_ASSERT_EQ(tcp_attach_send_ring(&owner, 3, shared_buf), 0);
    desc[0] = 1u;
    desc[1] = TCP_PROTOCOL + 4u; /* wrong protocol */
    Z72_ASSERT_EQ(tcp_attach_send_ring(&owner, 3, shared_buf), 0);
    desc[1] = TCP_PROTOCOL;
    desc[2] = 0x10000000u; /* socket outside RAM */
    Z72_ASSERT_EQ(tcp_attach_send_ring(&owner, 3, shared_buf), 0);
    desc[2] = tcb_addr(0);

    /* Socket absent from active list */
    *(volatile u32 *)(uintptr_t)TCP_ACTIVE_LIST = 0u;
    Z72_ASSERT_EQ(tcp_attach_send_ring(&owner, 3, shared_buf), 0);
    *(volatile u32 *)(uintptr_t)TCP_ACTIVE_LIST = tcb_addr(0) + 8u;

    /* Socket mutex missing or contended */
    *(volatile u32 *)(uintptr_t)(tcb_addr(0) + 0x1cu) = 0u;
    Z72_ASSERT_EQ(tcp_attach_send_ring(&owner, 3, shared_buf), 0);
    *(volatile u32 *)(uintptr_t)(tcb_addr(0) + 0x1cu) = SOCK_MUTEX_ID;
    g_sock_lock_rc = 1u;
    Z72_ASSERT_EQ(tcp_attach_send_ring(&owner, 3, shared_buf), 0);
    Z72_ASSERT_EQ(g_sock_unlocks, 0u);
    g_sock_lock_rc = 0u;

    /* Socket state, capacity, header RAM, ring fields */
    u32 sock = tcb_addr(0);
    u32 hdr = hdr_addr(0);
    volatile u32 *ring = (volatile u32 *)(uintptr_t)hdr;

    *(volatile unsigned char *)(uintptr_t)(sock + 0xe4u) = 4u; /* not ESTABLISHED */
    Z72_ASSERT_EQ(tcp_attach_send_ring(&owner, 3, shared_buf), 0);
    *(volatile unsigned char *)(uintptr_t)(sock + 0xe4u) = 5u;

    *(volatile u32 *)(uintptr_t)(sock + 0x28u) = 8192u;
    Z72_ASSERT_EQ(tcp_attach_send_ring(&owner, 3, shared_buf), 0);
    *(volatile u32 *)(uintptr_t)(sock + 0x28u) = TCP_INITIAL_SEND_BYTES;

    *(volatile u32 *)(uintptr_t)(sock + TCP_RING_OFFSET) = 0x10000000u;
    Z72_ASSERT_EQ(tcp_attach_send_ring(&owner, 3, shared_buf), 0);
    *(volatile u32 *)(uintptr_t)(sock + TCP_RING_OFFSET) = hdr;

    ring[2] = 8192u;
    Z72_ASSERT_EQ(tcp_attach_send_ring(&owner, 3, shared_buf), 0);
    ring[2] = TCP_INITIAL_SEND_BYTES;

    ring[3] = 16u; /* non-empty */
    Z72_ASSERT_EQ(tcp_attach_send_ring(&owner, 3, shared_buf), 0);
    ring[3] = 0u;

    ring[4] = hdr + 24u; /* unexpected data ptr */
    Z72_ASSERT_EQ(tcp_attach_send_ring(&owner, 3, shared_buf), 0);
    ring[4] = hdr + 20u;

    Z72_ASSERT_EQ(owner.socket, 0u);
    Z72_ASSERT_NO_CALL_FAULTS();
}

Z72_TEST(test_attach_and_reclaim_lifecycle)
{
    reset_env();
    const u32 buf_4m = TCP_SHARED_RAM_MIN + 0x10000u;
    const u32 buf_custom = TCP_SHARED_RAM_END - 65536u;
    struct tcp_send_ring owner = {0};

    /* Reclaim on empty owner is a no-op */
    tcp_reclaim_send_ring(&owner);
    Z72_ASSERT_EQ(g_mgr_unlocks, 0u);

    /* Attach default 4 MiB on fd 31 (max valid fd) */
    setup_valid_socket(31, 2, 0u);
    *(volatile u32 *)(uintptr_t)TCP_ACTIVE_LIST = tcb_addr(2) + 8u;
    Z72_ASSERT_EQ(tcp_attach_send_ring(&owner, 31, buf_4m), 1);
    Z72_ASSERT_EQ(owner.socket, tcb_addr(2));
    Z72_ASSERT_EQ(owner.header, hdr_addr(2));
    Z72_ASSERT_EQ(owner.data, buf_4m);
    Z72_ASSERT_EQ(owner.capacity, TCP_LARGE_SEND_BYTES);

    volatile u32 *ring = (volatile u32 *)(uintptr_t)hdr_addr(2);
    Z72_ASSERT_EQ(ring[0], 0u);
    Z72_ASSERT_EQ(ring[1], 0u);
    Z72_ASSERT_EQ(ring[2], TCP_LARGE_SEND_BYTES);
    Z72_ASSERT_EQ(ring[4], buf_4m);
    Z72_ASSERT_EQ(*(volatile u32 *)(uintptr_t)(tcb_addr(2) + 0x28u), TCP_LARGE_SEND_BYTES);

    /* Reclaim blocked by manager lock contention */
    g_mgr_lock_rc = 1u;
    tcp_reclaim_send_ring(&owner);
    Z72_ASSERT_EQ(owner.socket, tcb_addr(2));
    g_mgr_lock_rc = 0u;

    /* Reclaim blocked by corrupted active list (active == 2) */
    *(volatile u32 *)(uintptr_t)TCP_ACTIVE_LIST = 0x10000000u;
    tcp_reclaim_send_ring(&owner);
    Z72_ASSERT_EQ(owner.socket, tcb_addr(2));
    *(volatile u32 *)(uintptr_t)TCP_ACTIVE_LIST = tcb_addr(2) + 8u;

    /* Reclaim blocked by socket lock contention */
    g_sock_lock_rc = 1u;
    tcp_reclaim_send_ring(&owner);
    Z72_ASSERT_EQ(owner.socket, tcb_addr(2));
    g_sock_lock_rc = 0u;

    /* Reclaim blocked when ring has pending bytes or mismatched capacity */
    ring[3] = 512u;
    tcp_reclaim_send_ring(&owner);
    Z72_ASSERT_EQ(owner.socket, tcb_addr(2));
    ring[3] = 0u;
    ring[2] = TCP_LARGE_SEND_BYTES / 2u;
    tcp_reclaim_send_ring(&owner);
    Z72_ASSERT_EQ(owner.socket, tcb_addr(2));
    ring[2] = TCP_LARGE_SEND_BYTES;

    /* Normal reclaim restores initial ring */
    ring[0] = 77u;
    ring[1] = 88u;
    tcp_reclaim_send_ring(&owner);
    Z72_ASSERT_EQ(owner.socket, 0u);
    Z72_ASSERT_EQ(ring[0], 0u);
    Z72_ASSERT_EQ(ring[1], 0u);
    Z72_ASSERT_EQ(ring[2], TCP_INITIAL_SEND_BYTES);
    Z72_ASSERT_EQ(ring[4], hdr_addr(2) + 20u);
    Z72_ASSERT_EQ(*(volatile u32 *)(uintptr_t)(tcb_addr(2) + 0x28u), TCP_INITIAL_SEND_BYTES);

    /* Custom sized attach + reclaim when socket removed from active list (active == 0) */
    setup_valid_socket(5, 3, 0u);
    *(volatile u32 *)(uintptr_t)TCP_ACTIVE_LIST = tcb_addr(3) + 8u;
    Z72_ASSERT_EQ(tcp_attach_send_ring_sized(&owner, 5, buf_custom, 65536u), 1);
    *(volatile u32 *)(uintptr_t)TCP_ACTIVE_LIST = 0u;
    tcp_reclaim_send_ring(&owner);
    Z72_ASSERT_EQ(owner.socket, 0u);

    /* Reclaim when header or ring data pointer was replaced externally */
    setup_valid_socket(6, 4, 0u);
    *(volatile u32 *)(uintptr_t)TCP_ACTIVE_LIST = tcb_addr(4) + 8u;
    Z72_ASSERT_EQ(tcp_attach_send_ring_sized(&owner, 6, buf_custom, 32768u), 1);
    *(volatile u32 *)(uintptr_t)(tcb_addr(4) + TCP_RING_OFFSET) = hdr_addr(5);
    tcp_reclaim_send_ring(&owner);
    Z72_ASSERT_EQ(owner.socket, 0u);

    setup_valid_socket(7, 6, 0u);
    *(volatile u32 *)(uintptr_t)TCP_ACTIVE_LIST = tcb_addr(6) + 8u;
    Z72_ASSERT_EQ(tcp_attach_send_ring_sized(&owner, 7, buf_custom, 32768u), 1);
    *(volatile u32 *)(uintptr_t)(hdr_addr(6) + 16u) = hdr_addr(6) + 20u;
    tcp_reclaim_send_ring(&owner);
    Z72_ASSERT_EQ(owner.socket, 0u);
    Z72_ASSERT_NO_CALL_FAULTS();
}

int main(void)
{
    if (!ensure_guest_mem()) {
        fprintf(stderr, "failed to map guest RAM window\n");
        return 1;
    }
    Z72_RUN(test_ram_range_and_active_list_guards);
    Z72_RUN(test_attach_validation_and_lock_contention);
    Z72_RUN(test_attach_and_reclaim_lifecycle);
    return z72_test_summary();
}
