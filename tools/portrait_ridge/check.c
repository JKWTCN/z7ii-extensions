/* SPDX-License-Identifier: MIT */
/* Data-free bounds and arithmetic checks. Compile with ASan and UBSan. */
#include <assert.h>
#include <limits.h>
#include <string.h>
#include "ridge.h"

static uint8_t frame[384 * 256];
static struct ridge_workspace work;
static int8_t table[RIDGE_CELLS][16];
static const struct z72_subject_af_roi full = {0, 0, 384, 256};

int main(void)
{
    struct ridge_peak pair[2];
    assert(!ridge_in_bounds(0, 0, 128, 128));
    assert(!ridge_in_bounds(192, 128, 23, 23));
    assert(!ridge_in_bounds(192, 128, 129, 129));
    assert(!ridge_in_bounds(192, 128, 24, UINT_MAX));
    assert(!ridge_in_bounds(UINT_MAX, 0, 64, 64));
    assert(ridge_pair(frame, 192, 128, 64, 64, &full, table, &work, pair) < 0);

    /* Only the centre tap scores. The 3x3 filter must keep its peak at
     * column 5, row 4, corresponding to (-7, -8) in face coordinates. */
    memset(&work, 0, sizeof(work));
    work.grid.code[4+6][5+6] = 1;
    table[24][1] = 120;
    struct ridge_peak peak = ridge_search(&work, table);
    assert(peak.x == -7 && peak.y == -8 && peak.score == 30);
    memset(table, 127, sizeof(table));
    assert(ridge_search(&work, table).score == 49 * 127);
    memset(table, -128, sizeof(table));
    assert(ridge_search(&work, table).score < 0);
    unsigned state = 72;
    for (unsigned i = 0; i < sizeof(frame); ++i) {
        state = state * 1664525u + 1013904223u;
        frame[i] = state >> 24;
    }
    for (unsigned w = 24; w <= 128; ++w) {
        unsigned r = (19 * w + 31) / 32;
        for (unsigned i = 0; i < 4; ++i) {
            unsigned x = i & 1 ? r : 382-r, y = i & 2 ? r : 254-r;
            assert(ridge_in_bounds(x, y, w, w));
            assert(!ridge_in_bounds(i & 1 ? x-1 : x+1, y, w, w));
            assert(!ridge_in_bounds(x, i & 2 ? y-1 : y+1, w, w));
            /* All-negative scores select a corner, including the outermost tap. */
            assert(ridge_pair(frame, x, y, w, w, &full, table, &work, pair) < 0);
        }
    }
    /* Check that a horizontal edge alone cannot certify an eye. */
    memset(frame, 0, sizeof(frame));
    memset(frame + 128*384, 128, 384);
    assert(!ridge_texture(frame, 192, 128, 64));
    frame[128*384 + 192] = 255;
    assert(ridge_texture(frame, 192, 128, 64));
    return 0;
}
