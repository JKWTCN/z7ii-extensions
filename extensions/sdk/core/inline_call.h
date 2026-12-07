/* SPDX-License-Identifier: MIT */
#ifndef Z72_INLINE_CALL_H
#define Z72_INLINE_CALL_H

#include "z72.h"

/* One Thumb instruction and an eight-byte caller-owned branch island in the
 * C 1.70 main engine's relocated code. The next four bytes are checked too. */
struct z72_inline_site {
    z72_u32 site, original, continuation, island;
};

enum z72_inline_result { Z72_INLINE_BUSY, Z72_INLINE_READY, Z72_INLINE_MISMATCH };

/* The call form replaces an aligned BL. The entry form replaces a PUSH.W
 * with B.W and leaves LR intact. Its owner provides the original prologue. */
enum z72_inline_result z72_inline_call_install(const struct z72_inline_site *site,z72_u32 target);
enum z72_inline_result z72_inline_call_restore(const struct z72_inline_site *site,z72_u32 target);
enum z72_inline_result z72_inline_entry_install(const struct z72_inline_site *site,z72_u32 target);
enum z72_inline_result z72_inline_entry_restore(const struct z72_inline_site *site,z72_u32 target);

#endif
