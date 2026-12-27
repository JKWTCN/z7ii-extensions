/* SPDX-License-Identifier: MIT */
/* Ultra-low CPU pure-integer PDAF defocus fusion for Unified-S1 / Z 7II C 1.70.
 *
 * Design rules (EXPEED 6 dual Cortex-A7 @ 400 MHz, 32 KiB L1D, no L2):
 *   - Zero float, zero libm, zero heap, zero __aeabi_* division helpers.
 *   - Uses native signed defocus table layout from extensions/sdk/core/subject_af_meter.h
 *     (0x7fffffffu = invalid sample).
 *   - Three fusion hooks:
 *       1) unified_pdaf_filter_3x3()     : reject lone background branch/foliage outliers
 *       2) unified_pdaf_veto_switch()    : coarse grid-3 veto against abrupt AF jumps
 *       3) unified_pdaf_eye_lock_update(): defocus-coupled Schmitt-trigger eye lock
 */
#ifndef Z72_UNIFIED_PDAF_FUSE_H
#define Z72_UNIFIED_PDAF_FUSE_H

#include <stdint.h>

#define UNIFIED_PDAF_INVALID 0x7fffffffu

struct unified_pdaf_sample {
    uint32_t defocus;   /* native signed defocus cast to uint32_t; INVALID = 0x7fffffffu */
    uint8_t  dist_sq;   /* 0 = center cell, 1 = orthogonal, 2 = diagonal */
    uint8_t  valid;     /* 1 if firmware reliability flag == 0 */
};

struct unified_pdaf_consensus {
    uint32_t defocus;       /* winning consensus defocus value */
    uint8_t  support;       /* number of cells agreeing within band */
    uint8_t  center_ok;     /* 1 if center cell participates in consensus */
    uint8_t  vetoed;        /* 1 if switch was blocked by coarse veto */
};

struct unified_lock_state {
    uint32_t last_defocus;      /* previous frame consensus defocus */
    int32_t  last_eye_q9;       /* last smoothed eye score */
    uint8_t  locked;            /* 0 = unlocked, 1 = locked */
    uint8_t  miss_count;        /* consecutive sub-hold frames */
    uint8_t  stable_frames;     /* consecutive frames within defocus stability band */
    uint8_t  has_defocus;       /* 1 if last_defocus is initialized */
};

/* Unsigned delta handles opposite signed defocus values safely without UB. */
static inline uint32_t unified_pdaf_delta(uint32_t a, uint32_t b)
{
    return (int32_t)a > (int32_t)b ? (a - b) : (b - a);
}

/* 1) 3x3 neighborhood defocus consistency filter.
 * Picks the sample with the highest neighbor support within `band`
 * (ties broken by preferring center cell, then smaller dist_sq).
 * Cost: at most 9x9 integer comparisons (~80 cycles on Cortex-A7). */
static inline struct unified_pdaf_consensus unified_pdaf_filter_3x3(
    const struct unified_pdaf_sample *cells,
    uint8_t count,
    uint32_t band)
{
    struct unified_pdaf_consensus out = { UNIFIED_PDAF_INVALID, 0u, 0u, 0u };
    uint8_t best_sup = 0u;
    uint8_t best_dist = 255u;
    uint8_t best_idx = 255u;

    if (count > 9u) count = 9u;
    for (uint8_t i = 0u; i < count; ++i) {
        if (!cells[i].valid || cells[i].defocus == UNIFIED_PDAF_INVALID) continue;
        uint8_t sup = 0u;
        for (uint8_t j = 0u; j < count; ++j) {
            if (!cells[j].valid || cells[j].defocus == UNIFIED_PDAF_INVALID) continue;
            if (unified_pdaf_delta(cells[i].defocus, cells[j].defocus) <= band) {
                ++sup;
            }
        }
        if (sup > best_sup ||
            (sup == best_sup && cells[i].dist_sq < best_dist)) {
            best_sup = sup;
            best_dist = cells[i].dist_sq;
            best_idx = i;
        }
    }

    if (best_idx == 255u) return out;
    /* Reject lone off-center outlier when center cell is invalid or disagrees. */
    if (best_sup == 1u && cells[best_idx].dist_sq != 0u) return out;

    out.defocus = cells[best_idx].defocus;
    out.support = best_sup;
    out.center_ok = (cells[best_idx].dist_sq == 0u) ? 1u : 0u;
    return out;
}

/* 2) Coarse-stream (grid 3) veto against abrupt foreground->background jumps.
 * Returns 1 to veto switching from `cur_defocus` to `prop_defocus`. */
static inline int unified_pdaf_veto_switch(
    uint32_t coarse_defocus,
    uint8_t  coarse_valid,
    uint32_t cur_defocus,
    uint32_t prop_defocus,
    uint32_t band)
{
    if (!coarse_valid || coarse_defocus == UNIFIED_PDAF_INVALID) return 0;
    if (cur_defocus == UNIFIED_PDAF_INVALID || prop_defocus == UNIFIED_PDAF_INVALID) return 0;
    return (unified_pdaf_delta(coarse_defocus, cur_defocus) <= band &&
            unified_pdaf_delta(coarse_defocus, prop_defocus) > band) ? 1 : 0;
}

/* 3) Pure-integer Schmitt-trigger eye_lock coupled with PDAF defocus stability.
 * When defocus stays within `stab_band` for >= 2 consecutive frames, eases
 * `hold_q9` by `stab_bonus_q9` to prevent hunting/flips without relaxing `enter_q9`. */
static inline int unified_pdaf_eye_lock_update(
    struct unified_lock_state *st,
    int32_t eye_score_q9,
    uint32_t frame_defocus,
    uint8_t  frame_support,
    uint32_t stab_band,
    int32_t  enter_q9,
    int32_t  hold_q9,
    int32_t  stab_bonus_q9,
    uint8_t  miss_limit)
{
    if (frame_support > 0u && frame_defocus != UNIFIED_PDAF_INVALID) {
        if (st->has_defocus &&
            unified_pdaf_delta(frame_defocus, st->last_defocus) <= stab_band) {
            if (st->stable_frames < 255u) ++st->stable_frames;
        } else {
            st->stable_frames = 0u;
        }
        st->last_defocus = frame_defocus;
        st->has_defocus = 1u;
    } else {
        st->stable_frames = 0u;
    }

    int32_t eff_hold = hold_q9;
    if (st->stable_frames >= 2u) {
        eff_hold -= stab_bonus_q9;
    }

    if (!st->locked) {
        if (eye_score_q9 >= enter_q9) {
            st->locked = 1u;
            st->miss_count = 0u;
        }
    } else {
        if (eye_score_q9 >= eff_hold) {
            st->miss_count = 0u;
        } else if (st->miss_count < miss_limit) {
            ++st->miss_count;
        } else {
            st->locked = 0u;
            st->miss_count = 0u;
        }
    }

    st->last_eye_q9 = eye_score_q9;
    return (int)st->locked;
}

/* 4) obj_any + PDAF defocus stability state-machine action (for ch[0..4] transient drops).
 *   - UNIFIED_ACT_NORMAL          : main class score passed gate normally
 *   - UNIFIED_ACT_HOLD_ROI        : frames 1..2 of drop with obj_any high & defocus stable (0 extra S2 cost)
 *   - UNIFIED_ACT_RECHECK_S2      : frame 3 of drop -> trigger low-gate S2 re-check on previous class
 *   - UNIFIED_ACT_FALLBACK_OBJANY : S2 failed or obj_any/defocus unstable -> safe coarse box fallback */
enum unified_track_action {
    UNIFIED_ACT_NORMAL = 0,
    UNIFIED_ACT_HOLD_ROI = 1,
    UNIFIED_ACT_RECHECK_S2 = 2,
    UNIFIED_ACT_FALLBACK_OBJANY = 3
};

static inline enum unified_track_action unified_pdaf_hold_action(
    struct unified_lock_state *st,
    int32_t main_cls_q9,
    int32_t main_gate_q9,
    int32_t obj_any_q9,
    int32_t obj_any_gate_q9,
    uint8_t s2_recheck_failed)
{
    if (main_cls_q9 >= main_gate_q9) {
        st->miss_count = 0u;
        return UNIFIED_ACT_NORMAL;
    }
    if (obj_any_q9 >= obj_any_gate_q9 && st->stable_frames >= 2u && !s2_recheck_failed) {
        if (st->miss_count < 2u) {
            ++st->miss_count;
            return UNIFIED_ACT_HOLD_ROI;
        }
        return UNIFIED_ACT_RECHECK_S2;
    }
    st->miss_count = 0u;
    return UNIFIED_ACT_FALLBACK_OBJANY;
}

#endif /* Z72_UNIFIED_PDAF_FUSE_H */
