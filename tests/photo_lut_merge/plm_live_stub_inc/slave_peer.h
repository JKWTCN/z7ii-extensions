/* SPDX-License-Identifier: MIT */
#ifndef Z72_SLAVE_PEER_H
#define Z72_SLAVE_PEER_H
#include <stdint.h>
enum {
    Z72_SLAVE_RAM = 0xc0000000u, Z72_SLAVE_RAM_BYTES = 0x10000000u,
    Z72_SLAVE_ALIAS = 0x40000000u, Z72_SLAVE_MAX_IMAGE = 12u << 20,
    ISP_PEER_DIRECTORY_MAGIC = 0x49535044u,
    Z72_SLAVE_WAKE_COMMAND = 0x5a373257u,
    Z72_SLAVE_WAKE_LUT = 0x5a373258u,
    Z72_SLAVE_WAKE_MERGE = 0x5a373259u
};
struct z72_slave_peer_header { uint32_t protocol, version, bytes; const void *mailbox; };
struct z72_isp_peer_directory {
    struct z72_slave_peer_header subject_af;
    uint32_t marker;
    struct z72_slave_peer_header isp, jpeg;
    uint32_t exception_magic;
    const void *exception;
    uint32_t wake_command;
};
extern uint32_t plm_peer_clean_calls;
extern uint32_t plm_peer_inv_calls;
extern uint32_t plm_peer_clean_inv_calls;
extern int plm_wake_lut_id;
extern int plm_wake_armed_val;
static inline void z72_slave_peer_clean(const volatile void *d, uint32_t b) {
    (void)d; (void)b; ++plm_peer_clean_calls;
}
static inline void z72_slave_peer_invalidate(const volatile void *d, uint32_t b) {
    (void)d; (void)b; ++plm_peer_inv_calls;
}
static inline void z72_slave_peer_clean_invalidate(const volatile void *d, uint32_t b) {
    (void)d; (void)b; ++plm_peer_clean_inv_calls;
}
static inline void *z72_slave_peer_alias(uint32_t l, uint32_t b) {
    (void)b; return (void *)(uintptr_t)l;
}
static inline const volatile struct z72_slave_peer_header *z72_slave_peer_image(void) { return 0; }
static inline void z72_slave_wake_register_lut(int id) { plm_wake_lut_id = id; }
static inline int z72_slave_wake_armed(void) { return plm_wake_armed_val; }
static inline int z72_slave_peer_notify_command(uint32_t cmd) { (void)cmd; return 1; }
static inline int z72_slave_peer_notify(void) { return 1; }
#endif
