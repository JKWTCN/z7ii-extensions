/* SPDX-License-Identifier: MIT */
/* Secondary TU compiling the wrapped real extensions/sdk/core/shutter_input.c. */
#define Z72_TEST_EXTERN
#include "z72_mock_mmio.h"
#include "z72.h"

#define WORD(a) z72_mock_word(a)

#include "shutter_input.c"
