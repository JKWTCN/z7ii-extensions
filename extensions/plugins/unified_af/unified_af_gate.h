/* SPDX-License-Identifier: MIT */
/* Unified-S1 v12 activation gate for Nikon Z 7II firmware C 1.70.
 *
 * Activates ONLY when:
 *   1) AF focus mode is supported (AF-S / AF-C via z72_subject_af_focus_supported).
 *   2) AF area is plain Auto-area AF (6) OR plain Wide-area AF (L) (4).
 *   3) The area's native subject-detection option is BACKING (1) — i.e.,
 *      NO extra Nikon built-in People/Animal subject-detection marker is enabled.
 *   4) Not in Wide-area custom mode (for WIDE-L).
 *
 * Constants verified verbatim from extensions/sdk/core/subject_af.h & subject_af.c.
 */
#ifndef Z72_UNIFIED_AF_GATE_H
#define Z72_UNIFIED_AF_GATE_H

#include <stdint.h>

enum {
    UNIFIED_AF_PROP_FOCUS        = 0x56bu, /* Z72_SUBJECT_AF_FOCUS */
    UNIFIED_AF_PROP_AREA         = 0x56cu, /* Z72_SUBJECT_AF_AREA */
    UNIFIED_AF_PROP_WIDE_SUBJECT = 0x58au, /* Z72_SUBJECT_AF_WIDE_SUBJECT */
    UNIFIED_AF_PROP_AUTO_SUBJECT = 0x58bu, /* Z72_SUBJECT_AF_AUTO_SUBJECT */

    UNIFIED_AF_AREA_WIDE_L       = 4u,     /* Z72_SUBJECT_AF_WIDE */
    UNIFIED_AF_AREA_AUTO         = 6u,     /* Z72_SUBJECT_AF_AUTO */
    UNIFIED_AF_SUBJECT_BACKING   = 1u      /* Z72_SUBJECT_AF_BACKING (no extra marker) */
};

static inline int unified_af_area_allowed(
    uint32_t focus_mode,
    uint32_t af_area,
    uint32_t wide_subject,
    uint32_t auto_subject,
    int      is_custom_area)
{
    if (focus_mode != 1u && focus_mode != 2u) return 0; /* AF-S (1) / AF-C (2) only */
    if (is_custom_area) return 0; /* Auto-yield whenever any other custom AF model is active */

    if (af_area == UNIFIED_AF_AREA_AUTO) {
        return (auto_subject == UNIFIED_AF_SUBJECT_BACKING) ? 1 : 0;
    }
    if (af_area == UNIFIED_AF_AREA_WIDE_L) {
        return (wide_subject == UNIFIED_AF_SUBJECT_BACKING) ? 1 : 0;
    }
    return 0;
}

#endif /* Z72_UNIFIED_AF_GATE_H */
