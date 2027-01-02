/* SPDX-License-Identifier: MIT */
/* Secondary TU compiling the wrapped real extensions/sdk/storage/dcf_jpeg.c. */
#define Z72_TEST_EXTERN
#include "z72_mock_mmio.h"
#include "z72.h"

#define CALL(a, r, ...) Z72_MOCK_CALL(a, r, __VA_ARGS__)
#define Z72_CARD_CALL(a, r, ...) Z72_MOCK_CALL(a, r, __VA_ARGS__)

#include "dcf_jpeg.c"

void plm_dcf_set_notice(u32 id, u32 state)
{
    __atomic_store_n(&notice_id, id, __ATOMIC_RELEASE);
    __atomic_store_n(&notice_state, state, __ATOMIC_RELEASE);
}
u32 plm_dcf_get_notice_state(void)
{
    return __atomic_load_n(&notice_state, __ATOMIC_ACQUIRE);
}
u32 plm_dcf_call_disarm(void)
{
    return dcf_disarm_notice();
}
