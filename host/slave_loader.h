/* SPDX-License-Identifier: MIT */
#ifndef Z72_SLAVE_LOADER_H
#define Z72_SLAVE_LOADER_H

#include "slave.h"
#include "dual_host.h"

#define Z72_SLAVE_MAX_FILE Z72_HOST_MAX_FILE
#define Z72_SLAVE_MAX_MEMORY Z72_HOST_MAX_MEMORY

enum z72_slave_status {
    Z72_SLAVE_LOADED,
    Z72_SLAVE_BAD_HEADER,
    Z72_SLAVE_BAD_CRC,
    Z72_SLAVE_BAD_RELOC,
    Z72_SLAVE_BAD_MEMORY,
    Z72_SLAVE_ENTRY_FAILED,
    Z72_SLAVE_TRANSFER_FAILED
};

/* Read the memory requirement from a complete 64-byte header. */
z72_slave_u32 z72_slave_image_memory(const void *header, z72_slave_u32 file_size);

/* The caller supplies an immutable, trusted file and exclusive 64-byte-aligned
 * executable storage, or reuses the file body itself as executable storage.
 * The platform publishes the prepared image to its CPUs.
 * Keep storage resident after either result that called the module entry. */
enum z72_slave_status z72_slave_load(const void *file, z72_slave_u32 file_size,
                                   void *image, z72_slave_u32 capacity,
                                   void (*publish)(void *, z72_slave_u32));
#endif
