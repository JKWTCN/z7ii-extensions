/* SPDX-License-Identifier: MIT */
/* Secondary TU compiling the wrapped real extensions/sdk/core/photo_capture_hooks.c. */
#define Z72_TEST_EXTERN
#include "z72_mock_mmio.h"
#include "z72.h"

#define WORD(a) z72_mock_word(a)
#define CALL(a, r, ...) Z72_MOCK_CALL(a, r, __VA_ARGS__)

#include "photo_capture_hooks.c"
