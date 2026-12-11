/* SPDX-License-Identifier: MIT */
#ifndef Z72_INLINE_CALL_H
#define Z72_INLINE_CALL_H

#include "z72.h"

/* Four Thumb instruction bytes and an eight-byte caller-owned branch island in the
 * C 1.70 main engine's relocated code. The next four bytes are checked too. */
struct z72_inline_site {
    z72_u32 site, original, continuation, island;
};

enum z72_inline_result { Z72_INLINE_BUSY, Z72_INLINE_READY, Z72_INLINE_MISMATCH };

/* The call form replaces a Thumb BL. The entry form redirects PUSH.W or
 * PUSH followed by register MOV, preserving LR. Its owner replays the original instructions. */
enum z72_inline_result z72_inline_call_install(const struct z72_inline_site *site,z72_u32 target);
enum z72_inline_result z72_inline_call_restore(const struct z72_inline_site *site,z72_u32 target);
enum z72_inline_result z72_inline_entry_install(const struct z72_inline_site *site,z72_u32 target);
enum z72_inline_result z72_inline_entry_restore(const struct z72_inline_site *site,z72_u32 target);
/* Replaces one aligned literal-pool word holding expected; ready if it already holds value. */
enum z72_inline_result z72_inline_literal_install(z72_u32 address,z72_u32 expected,z72_u32 value);
/* Replaces four instruction bytes holding expected, with the other core parked;
 * ready if they already hold value. Swap expected and value to restore. */
enum z72_inline_result z72_inline_code_install(z72_u32 address,z72_u32 expected,z72_u32 value);

#endif
