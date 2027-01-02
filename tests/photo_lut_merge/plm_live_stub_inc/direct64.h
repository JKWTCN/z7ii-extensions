/* SPDX-License-Identifier: MIT */
#ifndef PLM_LIVE_STUB_DIRECT64_H
#define PLM_LIVE_STUB_DIRECT64_H
#include <stdint.h>
enum { D64_VA = 0x1a000000u, D64_SECTIONS = 64 };
extern struct plm_d64_loan { uint32_t lease, physical, mapped; } loan;
extern uint32_t direct_state;
extern int plm_d64_ctx_ok;
extern int plm_d64_valid_ok;
extern uint32_t plm_d64_xlate_val;
extern uint32_t plm_d64_begin_calls;
extern uint32_t plm_d64_close_calls;
static inline int direct_context(void) { return plm_d64_ctx_ok; }
static inline int direct_valid(void) { return plm_d64_valid_ok; }
static inline void direct_close(void) { ++plm_d64_close_calls; loan.lease = 0; direct_state = 0; }
static inline uint32_t direct_translation(uint32_t va) {
    return plm_d64_xlate_val ? plm_d64_xlate_val : va;
}
static inline void direct_begin(const uint32_t *t, unsigned b, int (*k)(void)) {
    (void)t; (void)b; (void)k; ++plm_d64_begin_calls; loan.lease = 1; direct_state = 9;
}
static inline void direct_columns(uint32_t *o, const uint32_t *t, unsigned b, unsigned f, unsigned e) {
    (void)o; (void)t; (void)b; (void)f; (void)e;
}
#endif
