/* SPDX-License-Identifier: MIT */
#ifndef Z72_HOST_LOAD_DIAGNOSTICS_H
#define Z72_HOST_LOAD_DIAGNOSTICS_H

#include "z72.h"

/* Native-endian words read through the host anchor after extension_result. */
struct load_diagnostics {
    z72_u32 version, size, started_ms, elapsed_ms, app_wait_ms, card_wait_ms;
    z72_u32 polls, slot, attempts, read_retries, file_bytes, requested_bytes, actual_bytes;
    z72_u32 read_calls, read_failures, max_request_bytes, open_failures, close_failures;
    z72_u32 open_rc, read_rc, close_rc, failed_read_rc, failed_read_actual;
    z72_u32 open_ms, read_ms, close_ms, allocate_ms, image_ms, crc_ms, bss_ms;
    z72_u32 reloc_ms, cache_ms, entry_ms, module_result, retained_failed_image, status;
};

#endif
