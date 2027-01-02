/* SPDX-License-Identifier: MIT */
/* Header-only C11/GNU11 MMIO, call-dispatch, and RTOS mock helpers building on z72_test.h. */
#ifndef Z72_MOCK_MMIO_H
#define Z72_MOCK_MMIO_H

#include "z72_test.h"

#include <stdalign.h>

/* =========================================================================
 * 1. Guest-Address -> Host-Buffer MMIO / RAM Region Mapping
 * ========================================================================= */

#ifndef Z72_MOCK_MEM_MAX_REGIONS
#define Z72_MOCK_MEM_MAX_REGIONS 64u
#endif

#ifndef Z72_MOCK_MEM_MAX_ACCESS_LOG
#define Z72_MOCK_MEM_MAX_ACCESS_LOG 1024u
#endif

typedef uint32_t (*z72_mock_mmio_read_hook_fn)(uintptr_t addr, unsigned width,
                                               uint32_t raw_val, void *ctx);
typedef uint32_t (*z72_mock_mmio_write_hook_fn)(uintptr_t addr, unsigned width,
                                                uint32_t val, void *ctx);

struct z72_mock_mem_region {
    int active;
    uintptr_t guest_addr;
    uint8_t *host_buf;
    size_t size;
};

struct z72_mock_mem_access {
    uintptr_t addr;
    uint32_t value;
    uint8_t width;
    uint8_t is_write;
};

struct z72_mock_mem_state {
    struct z72_mock_mem_region regions[Z72_MOCK_MEM_MAX_REGIONS];
    uint32_t region_count;
    uint32_t read_count;
    uint32_t write_count;
    uint32_t unmapped_faults;
    uintptr_t last_read_addr;
    uintptr_t last_write_addr;
    uintptr_t last_fault_addr;
    struct z72_mock_mem_access log[Z72_MOCK_MEM_MAX_ACCESS_LOG];
    uint32_t log_count;
    int log_overflow;
    z72_mock_mmio_read_hook_fn on_read;
    void *on_read_ctx;
    z72_mock_mmio_write_hook_fn on_write;
    void *on_write_ctx;
    alignas(8) volatile uint8_t fault_sink[8];
};

#ifndef Z72_TEST_EXTERN
Z72_TEST_LINK_ struct z72_mock_mem_state z72_mock_mem = {0};
#else
extern struct z72_mock_mem_state z72_mock_mem;
#endif

#define Z72_MOCK_MEM_DEFINE_REGION(name, bytes) \
    alignas(8) static uint8_t name[(bytes)] = {0}

static inline void z72_mock_mem_reset(void)
{
    memset(&z72_mock_mem, 0, sizeof(z72_mock_mem));
}

static inline int z72_mock_mem_map(uintptr_t guest_addr, void *host_buf, size_t size)
{
    if (!host_buf || size == 0u) return -1;
    if ((uint64_t)guest_addr + (uint64_t)size < (uint64_t)guest_addr) return -1;

    /* Replace an existing region with the exact same base address. */
    for (uint32_t i = 0u; i < Z72_MOCK_MEM_MAX_REGIONS; ++i) {
        if (z72_mock_mem.regions[i].active &&
            z72_mock_mem.regions[i].guest_addr == guest_addr) {
            z72_mock_mem.regions[i].host_buf = (uint8_t *)host_buf;
            z72_mock_mem.regions[i].size = size;
            return 0;
        }
    }
    for (uint32_t i = 0u; i < Z72_MOCK_MEM_MAX_REGIONS; ++i) {
        if (!z72_mock_mem.regions[i].active) {
            z72_mock_mem.regions[i].active = 1;
            z72_mock_mem.regions[i].guest_addr = guest_addr;
            z72_mock_mem.regions[i].host_buf = (uint8_t *)host_buf;
            z72_mock_mem.regions[i].size = size;
            z72_mock_mem.region_count++;
            return 0;
        }
    }
    return -1;
}

static inline int z72_mock_mem_unmap(uintptr_t guest_addr)
{
    for (uint32_t i = 0u; i < Z72_MOCK_MEM_MAX_REGIONS; ++i) {
        if (z72_mock_mem.regions[i].active &&
            z72_mock_mem.regions[i].guest_addr == guest_addr) {
            z72_mock_mem.regions[i].active = 0;
            z72_mock_mem.regions[i].guest_addr = 0u;
            z72_mock_mem.regions[i].host_buf = NULL;
            z72_mock_mem.regions[i].size = 0u;
            if (z72_mock_mem.region_count > 0u) z72_mock_mem.region_count--;
            return 0;
        }
    }
    return -1;
}

static inline uint8_t *z72_mock_mem_translate_quiet_(uintptr_t guest_addr, size_t size)
{
    if (size == 0u) return NULL;
    /* Search newest slot first so narrower test overrides take precedence cleanly. */
    for (uint32_t idx = Z72_MOCK_MEM_MAX_REGIONS; idx > 0u; --idx) {
        const struct z72_mock_mem_region *r = &z72_mock_mem.regions[idx - 1u];
        if (!r->active) continue;
        if (guest_addr < r->guest_addr) continue;
        size_t off = (size_t)(guest_addr - r->guest_addr);
        if (off <= r->size && size <= r->size - off) {
            return r->host_buf + off;
        }
    }
    return NULL;
}

static inline int z72_mock_mem_is_mapped(uintptr_t guest_addr, size_t size)
{
    return z72_mock_mem_translate_quiet_(guest_addr, size) != NULL;
}

static inline void *z72_mock_mem_ptr(uintptr_t guest_addr, size_t size)
{
    uint8_t *p = z72_mock_mem_translate_quiet_(guest_addr, size);
    if (!p) {
        z72_mock_mem.unmapped_faults++;
        z72_mock_mem.last_fault_addr = guest_addr;
    }
    return p;
}

static inline void z72_mock_mem_log_(uintptr_t addr, uint32_t value, uint8_t width, uint8_t is_write)
{
    if (z72_mock_mem.log_count < Z72_MOCK_MEM_MAX_ACCESS_LOG) {
        struct z72_mock_mem_access *e = &z72_mock_mem.log[z72_mock_mem.log_count++];
        e->addr = addr;
        e->value = value;
        e->width = width;
        e->is_write = is_write;
    } else {
        z72_mock_mem.log_overflow = 1;
    }
}

static inline uint8_t z72_mock_mem_read8(uintptr_t guest_addr)
{
    z72_mock_mem.read_count++;
    z72_mock_mem.last_read_addr = guest_addr;
    uint8_t *p = z72_mock_mem_translate_quiet_(guest_addr, 1u);
    uint32_t v = 0u;
    if (!p) {
        z72_mock_mem.unmapped_faults++;
        z72_mock_mem.last_fault_addr = guest_addr;
    } else {
        v = *p;
    }
    if (z72_mock_mem.on_read) {
        v = z72_mock_mem.on_read(guest_addr, 1u, v, z72_mock_mem.on_read_ctx);
    }
    z72_mock_mem_log_(guest_addr, v & 0xffu, 1u, 0u);
    return (uint8_t)(v & 0xffu);
}

static inline uint16_t z72_mock_mem_read16(uintptr_t guest_addr)
{
    z72_mock_mem.read_count++;
    z72_mock_mem.last_read_addr = guest_addr;
    uint8_t *p = z72_mock_mem_translate_quiet_(guest_addr, 2u);
    uint16_t raw = 0u;
    if (!p) {
        z72_mock_mem.unmapped_faults++;
        z72_mock_mem.last_fault_addr = guest_addr;
    } else {
        memcpy(&raw, p, sizeof(raw));
    }
    uint32_t v = raw;
    if (z72_mock_mem.on_read) {
        v = z72_mock_mem.on_read(guest_addr, 2u, v, z72_mock_mem.on_read_ctx);
    }
    z72_mock_mem_log_(guest_addr, v & 0xffffu, 2u, 0u);
    return (uint16_t)(v & 0xffffu);
}

static inline uint32_t z72_mock_mem_read32(uintptr_t guest_addr)
{
    z72_mock_mem.read_count++;
    z72_mock_mem.last_read_addr = guest_addr;
    uint8_t *p = z72_mock_mem_translate_quiet_(guest_addr, 4u);
    uint32_t v = 0u;
    if (!p) {
        z72_mock_mem.unmapped_faults++;
        z72_mock_mem.last_fault_addr = guest_addr;
    } else {
        memcpy(&v, p, sizeof(v));
    }
    if (z72_mock_mem.on_read) {
        v = z72_mock_mem.on_read(guest_addr, 4u, v, z72_mock_mem.on_read_ctx);
    }
    z72_mock_mem_log_(guest_addr, v, 4u, 0u);
    return v;
}

static inline void z72_mock_mem_write8(uintptr_t guest_addr, uint8_t value)
{
    uint32_t v = value;
    if (z72_mock_mem.on_write) {
        v = z72_mock_mem.on_write(guest_addr, 1u, v, z72_mock_mem.on_write_ctx);
    }
    uint8_t b = (uint8_t)(v & 0xffu);
    z72_mock_mem.write_count++;
    z72_mock_mem.last_write_addr = guest_addr;
    uint8_t *p = z72_mock_mem_translate_quiet_(guest_addr, 1u);
    if (!p) {
        z72_mock_mem.unmapped_faults++;
        z72_mock_mem.last_fault_addr = guest_addr;
    } else {
        *p = b;
    }
    z72_mock_mem_log_(guest_addr, b, 1u, 1u);
}

static inline void z72_mock_mem_write16(uintptr_t guest_addr, uint16_t value)
{
    uint32_t v = value;
    if (z72_mock_mem.on_write) {
        v = z72_mock_mem.on_write(guest_addr, 2u, v, z72_mock_mem.on_write_ctx);
    }
    uint16_t h = (uint16_t)(v & 0xffffu);
    z72_mock_mem.write_count++;
    z72_mock_mem.last_write_addr = guest_addr;
    uint8_t *p = z72_mock_mem_translate_quiet_(guest_addr, 2u);
    if (!p) {
        z72_mock_mem.unmapped_faults++;
        z72_mock_mem.last_fault_addr = guest_addr;
    } else {
        memcpy(p, &h, sizeof(h));
    }
    z72_mock_mem_log_(guest_addr, h, 2u, 1u);
}

static inline void z72_mock_mem_write32(uintptr_t guest_addr, uint32_t value)
{
    uint32_t v = value;
    if (z72_mock_mem.on_write) {
        v = z72_mock_mem.on_write(guest_addr, 4u, v, z72_mock_mem.on_write_ctx);
    }
    z72_mock_mem.write_count++;
    z72_mock_mem.last_write_addr = guest_addr;
    uint8_t *p = z72_mock_mem_translate_quiet_(guest_addr, 4u);
    if (!p) {
        z72_mock_mem.unmapped_faults++;
        z72_mock_mem.last_fault_addr = guest_addr;
    } else {
        memcpy(p, &v, sizeof(v));
    }
    z72_mock_mem_log_(guest_addr, v, 4u, 1u);
}

/* Valid volatile lvalue pointers for firmware WORD/HALF/BYTE macro redirection.
 * Unmapped accesses increment z72_mock_mem.unmapped_faults and safely redirect
 * to z72_mock_mem.fault_sink rather than dereferencing NULL. */
static inline volatile uint32_t *z72_mock_word_ptr(uintptr_t guest_addr)
{
    uint8_t *p = z72_mock_mem_translate_quiet_(guest_addr, 4u);
    if (!p) {
        z72_mock_mem.unmapped_faults++;
        z72_mock_mem.last_fault_addr = guest_addr;
        return (volatile uint32_t *)(volatile void *)z72_mock_mem.fault_sink;
    }
    return (volatile uint32_t *)(void *)p;
}

static inline volatile uint16_t *z72_mock_half_ptr(uintptr_t guest_addr)
{
    uint8_t *p = z72_mock_mem_translate_quiet_(guest_addr, 2u);
    if (!p) {
        z72_mock_mem.unmapped_faults++;
        z72_mock_mem.last_fault_addr = guest_addr;
        return (volatile uint16_t *)(volatile void *)z72_mock_mem.fault_sink;
    }
    return (volatile uint16_t *)(void *)p;
}

static inline volatile uint8_t *z72_mock_byte_ptr(uintptr_t guest_addr)
{
    uint8_t *p = z72_mock_mem_translate_quiet_(guest_addr, 1u);
    if (!p) {
        z72_mock_mem.unmapped_faults++;
        z72_mock_mem.last_fault_addr = guest_addr;
        return &z72_mock_mem.fault_sink[0];
    }
    return (volatile uint8_t *)p;
}

#define z72_mock_word(addr) (*z72_mock_word_ptr((uintptr_t)(addr)))
#define z72_mock_half(addr) (*z72_mock_half_ptr((uintptr_t)(addr)))
#define z72_mock_byte(addr) (*z72_mock_byte_ptr((uintptr_t)(addr)))

#define Z72_ASSERT_NO_MMIO_FAULTS() Z72_ASSERT_EQ(z72_mock_mem.unmapped_faults, 0u)

/* =========================================================================
 * 2. Guest-Address Call Dispatch Table & Invocation Recorder
 * ========================================================================= */

#ifndef Z72_MOCK_CALL_MAX_ENTRIES
#define Z72_MOCK_CALL_MAX_ENTRIES 128u
#endif

#ifndef Z72_MOCK_CALL_MAX_LOG
#define Z72_MOCK_CALL_MAX_LOG 1024u
#endif

struct z72_mock_call_entry {
    uintptr_t addr;
    const char *name;
    void *fn;
    uint32_t calls;
};

struct z72_mock_call_log_entry {
    uintptr_t addr;
    uintptr_t args[4];
    uint8_t argc;
};

struct z72_mock_call_state {
    struct z72_mock_call_entry entries[Z72_MOCK_CALL_MAX_ENTRIES];
    uint32_t entry_count;
    struct z72_mock_call_log_entry log[Z72_MOCK_CALL_MAX_LOG];
    uint32_t log_count;
    int log_overflow;
    uint32_t total_calls;
    uint32_t unregistered_calls;
    uintptr_t last_unregistered_addr;
    int entry_overflow;
};

#ifndef Z72_TEST_EXTERN
Z72_TEST_LINK_ struct z72_mock_call_state z72_mock_calls = {0};
#else
extern struct z72_mock_call_state z72_mock_calls;
#endif

static inline uintptr_t z72_mock_call_noop_(void)
{
    return 0u;
}

static inline void z72_mock_call_reset(void)
{
    memset(&z72_mock_calls, 0, sizeof(z72_mock_calls));
}

static inline struct z72_mock_call_entry *z72_mock_call_find_or_add_(uintptr_t addr)
{
    for (uint32_t i = 0u; i < z72_mock_calls.entry_count; ++i) {
        if (z72_mock_calls.entries[i].addr == addr) {
            return &z72_mock_calls.entries[i];
        }
    }
    if (z72_mock_calls.entry_count >= Z72_MOCK_CALL_MAX_ENTRIES) {
        z72_mock_calls.entry_overflow = 1;
        return NULL;
    }
    struct z72_mock_call_entry *e = &z72_mock_calls.entries[z72_mock_calls.entry_count++];
    e->addr = addr;
    e->name = NULL;
    e->fn = NULL;
    e->calls = 0u;
    return e;
}

static inline int z72_mock_call_register(uintptr_t addr, const char *name, void *fn)
{
    struct z72_mock_call_entry *e = z72_mock_call_find_or_add_(addr);
    if (!e) return -1;
    if (name) e->name = name;
    e->fn = fn;
    return 0;
}

static inline int z72_mock_call_install_table(const struct z72_mock_call_entry *table, size_t count)
{
    if (!table && count > 0u) return -1;
    for (size_t i = 0u; i < count; ++i) {
        if (z72_mock_call_register(table[i].addr, table[i].name, table[i].fn) != 0) {
            return -1;
        }
    }
    return 0;
}

static inline void z72_mock_call_record_args(uintptr_t addr, uint8_t argc,
                                             uintptr_t a0, uintptr_t a1,
                                             uintptr_t a2, uintptr_t a3)
{
    z72_mock_calls.total_calls++;
    struct z72_mock_call_entry *e = z72_mock_call_find_or_add_(addr);
    if (e) e->calls++;
    if (z72_mock_calls.log_count < Z72_MOCK_CALL_MAX_LOG) {
        struct z72_mock_call_log_entry *le = &z72_mock_calls.log[z72_mock_calls.log_count++];
        le->addr = addr;
        le->argc = argc > 4u ? 4u : argc;
        le->args[0] = a0;
        le->args[1] = a1;
        le->args[2] = a2;
        le->args[3] = a3;
    } else {
        z72_mock_calls.log_overflow = 1;
    }
}

static inline void z72_mock_call_record(uintptr_t addr)
{
    z72_mock_call_record_args(addr, 0u, 0u, 0u, 0u, 0u);
}

static inline void *z72_mock_call_lookup(uintptr_t addr)
{
    for (uint32_t i = 0u; i < z72_mock_calls.entry_count; ++i) {
        if (z72_mock_calls.entries[i].addr == addr) {
            return z72_mock_calls.entries[i].fn;
        }
    }
    return NULL;
}

static inline void *z72_mock_call_dispatch_(uintptr_t addr)
{
    z72_mock_call_record(addr);
    void *fn = z72_mock_call_lookup(addr);
    if (!fn) {
        z72_mock_calls.unregistered_calls++;
        z72_mock_calls.last_unregistered_addr = addr;
        return (void *)(uintptr_t)z72_mock_call_noop_;
    }
    return fn;
}

static inline uint32_t z72_mock_call_count(uintptr_t addr)
{
    for (uint32_t i = 0u; i < z72_mock_calls.entry_count; ++i) {
        if (z72_mock_calls.entries[i].addr == addr) {
            return z72_mock_calls.entries[i].calls;
        }
    }
    return 0u;
}

static inline uint32_t z72_mock_call_count_by_name(const char *name)
{
    if (!name) return 0u;
    uint32_t total = 0u;
    for (uint32_t i = 0u; i < z72_mock_calls.entry_count; ++i) {
        const char *en = z72_mock_calls.entries[i].name;
        if (en && strcmp(en, name) == 0) {
            total += z72_mock_calls.entries[i].calls;
        }
    }
    return total;
}

static inline uint32_t z72_mock_call_total(void)
{
    return z72_mock_calls.total_calls;
}

#define Z72_MOCK_CALL_ENTRY(guest_addr, stub_fn) \
    { (uintptr_t)(guest_addr), #stub_fn, (void *)(uintptr_t)(stub_fn), 0u }

#define Z72_MOCK_CALL_TABLE(table_name, ...) \
    static const struct z72_mock_call_entry table_name[] = { __VA_ARGS__ }

#define Z72_MOCK_CALL_INSTALL(table_name) \
    z72_mock_call_install_table((table_name), sizeof(table_name) / sizeof((table_name)[0]))

/* Cast through void* to stay clean under -Wall -Wextra -Werror (-Wcast-function-type). */
#define Z72_MOCK_CALL(addr, ret_type, ...) \
    ((ret_type (*)(__VA_ARGS__))(z72_mock_call_dispatch_((uintptr_t)(addr))))

#define Z72_MOCK_REGISTER_STUB(addr, stub_fn) \
    z72_mock_call_register((uintptr_t)(addr), #stub_fn, (void *)(uintptr_t)(stub_fn))

#define Z72_ASSERT_NO_CALL_FAULTS() \
    do { \
        Z72_ASSERT_EQ(z72_mock_calls.unregistered_calls, 0u); \
        Z72_ASSERT_EQ(z72_mock_calls.entry_overflow, 0); \
    } while (0)

/* =========================================================================
 * 3. Deterministic RTOS Tick, Mutex & Event Helpers (compatible w/ z72_test.h)
 * ========================================================================= */

#ifndef Z72_MOCK_RTOS_MAX_MUTEXES
#define Z72_MOCK_RTOS_MAX_MUTEXES 32
#endif

typedef void (*z72_mock_mutex_hook_fn)(int mutex_id, int is_lock, uint32_t depth, void *ctx);

struct z72_mock_rtos_mutex {
    int active;
    int locked;
    uint32_t depth;
    uint32_t lock_calls;
    uint32_t unlock_calls;
    uint32_t timeout_calls;
    int fail_next_lock;
};

struct z72_mock_rtos_mutex_state {
    uint32_t create_calls;
    uint32_t delete_calls;
    uint32_t total_locks;
    uint32_t total_unlocks;
    uint32_t contention_count;
    int fail_create;
    struct z72_mock_rtos_mutex mutexes[Z72_MOCK_RTOS_MAX_MUTEXES];
    z72_mock_mutex_hook_fn on_op;
    void *on_op_ctx;
};

#ifndef Z72_TEST_EXTERN
Z72_TEST_LINK_ struct z72_mock_rtos_mutex_state z72_mock_mutexes = {0};
#else
extern struct z72_mock_rtos_mutex_state z72_mock_mutexes;
#endif

static inline uint32_t z72_mock_rtos_tick_ms(void)
{
    return z72_mock_rtos.now_ms;
}

static inline void z72_mock_rtos_set_tick_ms(uint32_t ms)
{
    z72_mock_rtos.now_ms = ms;
}

static inline void z72_mock_rtos_mutex_reset(void)
{
    memset(&z72_mock_mutexes, 0, sizeof(z72_mock_mutexes));
}

static inline int z72_mock_rtos_mutex_create(void)
{
    z72_mock_mutexes.create_calls++;
    if (z72_mock_mutexes.fail_create) return Z72_MOCK_RTOS_E_LIMIT;
    for (int i = 0; i < Z72_MOCK_RTOS_MAX_MUTEXES; ++i) {
        if (!z72_mock_mutexes.mutexes[i].active) {
            memset(&z72_mock_mutexes.mutexes[i], 0, sizeof(z72_mock_mutexes.mutexes[i]));
            z72_mock_mutexes.mutexes[i].active = 1;
            return i + 1; /* Positive T-Kernel style IDs: 1..N */
        }
    }
    return Z72_MOCK_RTOS_E_LIMIT;
}

static inline int z72_mock_rtos_mutex_delete(int id)
{
    z72_mock_mutexes.delete_calls++;
    if (id < 1 || id > Z72_MOCK_RTOS_MAX_MUTEXES || !z72_mock_mutexes.mutexes[id - 1].active) {
        return Z72_MOCK_RTOS_E_ID;
    }
    memset(&z72_mock_mutexes.mutexes[id - 1], 0, sizeof(z72_mock_mutexes.mutexes[id - 1]));
    return Z72_MOCK_RTOS_E_OK;
}

static inline int z72_mock_rtos_mutex_lock(int id, uint32_t timeout_ms)
{
    if (id < 1 || id > Z72_MOCK_RTOS_MAX_MUTEXES || !z72_mock_mutexes.mutexes[id - 1].active) {
        return Z72_MOCK_RTOS_E_ID;
    }
    struct z72_mock_rtos_mutex *m = &z72_mock_mutexes.mutexes[id - 1];
    m->lock_calls++;
    z72_mock_mutexes.total_locks++;
    if (m->fail_next_lock) {
        m->fail_next_lock = 0;
        m->timeout_calls++;
        z72_mock_mutexes.contention_count++;
        z72_mock_rtos.now_ms += timeout_ms;
        return Z72_MOCK_RTOS_E_TMOUT;
    }
    if (m->locked) {
        z72_mock_mutexes.contention_count++;
    }
    m->locked = 1;
    m->depth++;
    if (z72_mock_mutexes.on_op) {
        z72_mock_mutexes.on_op(id, 1, m->depth, z72_mock_mutexes.on_op_ctx);
    }
    return Z72_MOCK_RTOS_E_OK;
}

static inline int z72_mock_rtos_mutex_unlock(int id)
{
    if (id < 1 || id > Z72_MOCK_RTOS_MAX_MUTEXES || !z72_mock_mutexes.mutexes[id - 1].active) {
        return Z72_MOCK_RTOS_E_ID;
    }
    struct z72_mock_rtos_mutex *m = &z72_mock_mutexes.mutexes[id - 1];
    m->unlock_calls++;
    z72_mock_mutexes.total_unlocks++;
    if (m->depth == 0u) {
        return Z72_MOCK_RTOS_E_ID;
    }
    m->depth--;
    if (m->depth == 0u) {
        m->locked = 0;
    }
    if (z72_mock_mutexes.on_op) {
        z72_mock_mutexes.on_op(id, 0, m->depth, z72_mock_mutexes.on_op_ctx);
    }
    return Z72_MOCK_RTOS_E_OK;
}

static inline int z72_mock_rtos_mutex_is_locked(int id)
{
    if (id < 1 || id > Z72_MOCK_RTOS_MAX_MUTEXES || !z72_mock_mutexes.mutexes[id - 1].active) {
        return 0;
    }
    return z72_mock_mutexes.mutexes[id - 1].locked;
}

static inline uint32_t z72_mock_rtos_mutex_lock_count(int id)
{
    if (id < 1 || id > Z72_MOCK_RTOS_MAX_MUTEXES || !z72_mock_mutexes.mutexes[id - 1].active) {
        return 0u;
    }
    return z72_mock_mutexes.mutexes[id - 1].lock_calls;
}

static inline uint32_t z72_mock_rtos_mutex_unlock_count(int id)
{
    if (id < 1 || id > Z72_MOCK_RTOS_MAX_MUTEXES || !z72_mock_mutexes.mutexes[id - 1].active) {
        return 0u;
    }
    return z72_mock_mutexes.mutexes[id - 1].unlock_calls;
}

static inline int z72_mock_rtos_event_destroy(int id)
{
    if (id < 1 || id > Z72_MOCK_RTOS_MAX_EVENTS || !z72_mock_rtos.events[id - 1].active) {
        return Z72_MOCK_RTOS_E_ID;
    }
    z72_mock_rtos.events[id - 1].active = 0;
    z72_mock_rtos.events[id - 1].bits = 0u;
    return Z72_MOCK_RTOS_E_OK;
}

static inline int z72_mock_rtos_event_wait_and_clear(int id, uint32_t wait_bits,
                                                     uint32_t clear_bits, int wait_forever,
                                                     uint32_t timeout_ms, uint32_t *out_bits)
{
    uint32_t bits = 0u;
    int rc = z72_mock_event_wait(id, wait_bits, wait_forever, timeout_ms, &bits);
    if (rc == Z72_MOCK_RTOS_E_OK) {
        z72_mock_event_clear_bits(id, clear_bits);
    }
    if (out_bits) *out_bits = bits;
    return rc;
}

static inline void z72_mock_mmio_reset_all(void)
{
    z72_mock_mem_reset();
    z72_mock_call_reset();
    z72_mock_cache_reset();
    z72_mock_rtos_reset();
    z72_mock_rtos_mutex_reset();
}

#endif /* Z72_MOCK_MMIO_H */
