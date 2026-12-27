/* SPDX-License-Identifier: MIT */
#ifndef Z72_PEOPLE_RIDGE_H
#define Z72_PEOPLE_RIDGE_H

/* The caller supplies one face without eye points. All coordinates are
 * pixels in the same raw, 384 x 256 luma frame as that face. */
#include <stdint.h>
#include "subject_af_types.h"

enum {
    RIDGE_COLS = 11, RIDGE_ROWS = 13, RIDGE_TAPS = 7,
    RIDGE_GRID_W = RIDGE_COLS + 2 * RIDGE_TAPS,
    RIDGE_GRID_H = RIDGE_ROWS + 2 * RIDGE_TAPS,
    RIDGE_CELLS = RIDGE_TAPS * RIDGE_TAPS,
    PAIR_WIDTH = 29, PAIR_HEIGHT = 17
};
struct ridge_grid {
    uint8_t code[RIDGE_GRID_H - 2][RIDGE_GRID_W - 2];
};
struct ridge_workspace {
    struct ridge_grid grid;
    union {
        uint8_t luma[RIDGE_GRID_H][RIDGE_GRID_W];
        int16_t map[RIDGE_ROWS + 2][RIDGE_COLS + 2];
        uint8_t aligned[PAIR_HEIGHT][PAIR_WIDTH];
    };
};

static inline int ridge_in_bounds(unsigned cx, unsigned cy, unsigned w, unsigned h)
{
    if (w < 24 || w > 128 || h > 192 || h * 5 < 4 * w || h * 5 > 8 * w) return 0;
    /* Both reflected grids run out to 19/32 of the box width.
     * Leave one extra source pixel for the bilinear interpolation. */
    unsigned r = (19 * w + 31) / 32;
    return cx >= r && cx < Z72_SUBJECT_AF_WIDTH - r - 1 &&
           cy >= r && cy < Z72_SUBJECT_AF_HEIGHT - r - 1;
}

/* Use a common, mirrored coordinate system for both eyes. A grid step
 * is w/32, with candidate centres from -12 to -2 in x and -12 to 0 in y. */
static void ridge_encode(const uint8_t *pixels, int cx, int cy, int w, int direction,
                         struct ridge_grid *grid, uint8_t luma[RIDGE_GRID_H][RIDGE_GRID_W])
{
    for (int y = 0; y < RIDGE_GRID_H; ++y) {
        int v = cy * 32 + (y - 19) * w;
        const uint8_t *row = pixels + (v >> 5) * Z72_SUBJECT_AF_WIDTH;
        int fy = v & 31;
        for (int x = 0; x < RIDGE_GRID_W; ++x) {
            int u = cx * 32 + direction * (x - 19) * w;
            const uint8_t *p = row + (u >> 5);
            int fx = u & 31;
            int a = p[0] * (32 - fx) + p[1] * fx;
            int b = p[Z72_SUBJECT_AF_WIDTH] * (32 - fx) + p[Z72_SUBJECT_AF_WIDTH + 1] * fx;
            luma[y][x] = (uint8_t)((a * (32 - fy) + b * fy + 512) >> 10);
        }
    }
    for (int y = 1; y < RIDGE_GRID_H - 1; ++y) {
        for (int x = 1; x < RIDGE_GRID_W - 1; ++x) {
            int c = luma[y][x];
            grid->code[y - 1][x - 1] = (luma[y][x - 1] > c) | ((luma[y][x + 1] > c) << 1)
                | ((luma[y - 1][x] > c) << 2) | ((luma[y + 1][x] > c) << 3);
        }
    }
}

struct ridge_peak { int x, y, score; };

static inline struct ridge_peak ridge_search(struct ridge_workspace *work,
                                             const int8_t table[RIDGE_CELLS][16])
{
    const struct ridge_grid *grid = &work->grid;
    int16_t (*map)[RIDGE_COLS + 2] = work->map;
    for (int x = 0; x < RIDGE_COLS + 2; ++x)
        map[0][x] = map[RIDGE_ROWS + 1][x] = 0;
    for (int y = 0; y < RIDGE_ROWS; ++y) {
        map[y + 1][0] = map[y + 1][RIDGE_COLS + 1] = 0;
        for (int x = 0; x < RIDGE_COLS; ++x) {
            /* Sum 49 one-hot ridge coefficients. |score| <= 49 * 128. */
            int score = 0;
            for (int j = 0; j < RIDGE_TAPS; ++j) {
#ifdef __clang__
#pragma clang loop unroll(full)
#endif
                for (int i = 0; i < RIDGE_TAPS; ++i)
                    score += table[j * RIDGE_TAPS + i][grid->code[y + 2*j][x + 2*i]];
            }
            map[y+1][x+1] = (int16_t)score;
        }
    }
    /* A small binomial filter rewards spatially consistent peaks. The zero
     * border lowers confidence when the peak falls at the search limit. */
    struct ridge_peak best = {0, 0, -32768};
    for (int y = 1; y <= RIDGE_ROWS; ++y) {
        for (int x = 1; x <= RIDGE_COLS; ++x) {
            int score = 0;
            for (int j = -1; j <= 1; ++j) {
                const int16_t *p = &map[y+j][x];
                score += (j ? 1 : 2) * (p[-1] + 2*p[0] + p[1]);
            }
            score /= 16;
            if (score > best.score) best = (struct ridge_peak){x - 13, y - 13, score};
        }
    }
    return best;
}

/* A flat occluder can still score well from the surrounding eyebrow and
 * cheek. Require local detail around the peak and along both axes. */
static inline int ridge_texture(const uint8_t *frame, int x, int y, int w)
{
    int step = (w + 16) / 32;
    int low[4] = {255, 255, 255, 255}, high[4] = {0, 0, 0, 0};
    for (int j = -2; j <= 2; ++j) {
        for (int i = -2; i <= 2; ++i) {
            int v = frame[(y + j*step) * Z72_SUBJECT_AF_WIDTH + x + i*step];
            int zones[4] = {1, i*i+j*j <= 2, i == 0, j == 0};
            for (int k = 0; k < 4; ++k) {
                if (!zones[k]) continue;
                if (v < low[k]) low[k] = v;
                if (v > high[k]) high[k] = v;
            }
        }
    }
    int span = high[0] - low[0];
    return high[1] - low[1] >= 6 && 8*(high[2] - low[2]) >= span && 8*(high[3] - low[3]) >= span;
}

static inline int ridge_candidates(const uint8_t *pixels, unsigned cx, unsigned cy, unsigned w, unsigned h,
                             const struct z72_subject_af_roi *roi, const int8_t table[RIDGE_CELLS][16],
                             struct ridge_workspace *work, struct ridge_peak eyes[2], int keep_single)
{
    if (keep_single) eyes[0].score = eyes[1].score = -32768;
    if (!ridge_in_bounds(cx, cy, w, h) || !z72_subject_af_contains(roi, cx, cy)) return -32768;
    int both = 1;
    for (int i = 0; i < 2; ++i) {
        int direction = i ? -1 : 1;
        ridge_encode(pixels, cx, cy, w, direction, &work->grid, work->luma);
        struct ridge_peak peak = ridge_search(work, table);
        int x = ((int)cx * 32 + direction * peak.x * (int)w + 16) >> 5;
        int y = ((int)cy * 32 + peak.y * (int)w + 16) >> 5;
        if (2 * ((int)cy - y) >= (int)h || !z72_subject_af_contains(roi, x, y) ||
            !ridge_texture(pixels, x, y, w)) {
            if (!keep_single) return -32768;
            both = 0;
            continue;
        }
        eyes[i] = (struct ridge_peak){x, y, peak.score};
    }
    if (!both) return -32768;
    int dx = eyes[1].x - eyes[0].x, dy = eyes[1].y - eyes[0].y;
    if (dx * 4 < (int)w || dx * 5 > 3 * (int)w || 4 * dy * dy > dx * dx) return -32768;
    int a = eyes[0].score, b = eyes[1].score;
    return a + b + 2 * (a < b ? a : b);
}

static inline int ridge_pair(const uint8_t *pixels, unsigned cx, unsigned cy, unsigned w, unsigned h,
                             const struct z72_subject_af_roi *roi, const int8_t table[RIDGE_CELLS][16],
                             struct ridge_workspace *work, struct ridge_peak eyes[2])
{
    return ridge_candidates(pixels, cx, cy, w, h, roi, table, work, eyes, 0);
}
#endif
