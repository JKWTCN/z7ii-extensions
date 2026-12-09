/* SPDX-License-Identifier: MIT */
#ifndef Z72_SLAVE_H
#define Z72_SLAVE_H

typedef unsigned int z72_slave_u32;
#define Z72_SLAVE_ABI 1u
#define Z72_SLAVE_TARGET 0x01700072u

/* Lifetime extends through the loaded module's lifetime. */
struct z72_slave_api {
    z72_slave_u32 abi, size, target;
};

z72_slave_u32 z72_main(const struct z72_slave_api *api);
#endif
