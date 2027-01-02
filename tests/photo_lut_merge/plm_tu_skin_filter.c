/* SPDX-License-Identifier: MIT */
/* Secondary TU compiling the wrapped real extensions/plugins/skin_softening/filter.c. */
#define Z72_TEST_EXTERN
#include "z72_mock_mmio.h"
#include "z72.h"

#define WORD(a) z72_mock_word(a)
#define HALF(a) z72_mock_half(a)

#include "filter.c"

void plm_skin_set_busy(u32 v) { __atomic_store_n(&filter_busy, v, __ATOMIC_RELEASE); }
unsigned plm_skin_merge_span(unsigned lefts[4], unsigned rights[4], unsigned count, unsigned nl, unsigned nr)
{
    struct span s[4];
    for (unsigned i = 0; i < count; ++i) s[i] = (struct span){lefts[i], rights[i]};
    unsigned nc = merge_span(s, count, (struct span){nl, nr});
    for (unsigned i = 0; i < nc && i < 4; ++i) { lefts[i] = s[i].left; rights[i] = s[i].right; }
    return nc;
}
void plm_skin_copy_span(unsigned char *dst, const unsigned char *src, unsigned n)
{
    copy_span(dst, src, n);
}
