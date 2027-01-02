/* SPDX-License-Identifier: MIT */
/* Secondary TU compiling the wrapped real extensions/sdk/core/jpeg_pipeline.c. */
#define Z72_TEST_EXTERN
#include "z72_mock_mmio.h"
#include "z72.h"

#define FN(a, result, ...) Z72_MOCK_CALL(a, result, __VA_ARGS__)
#define WORD(a) z72_mock_word(a)
#define CLOUD_BYTE(a) z72_mock_byte(a)

#include "jpeg_pipeline.c"
