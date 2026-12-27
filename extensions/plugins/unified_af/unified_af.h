/* SPDX-License-Identifier: MIT */
#ifndef Z72_UNIFIED_AF_H
#define Z72_UNIFIED_AF_H

#include "z72.h"
#include "unified_af_gate.h"
#include "unified_pdaf_fuse.h"

enum {
    UNIFIED_AF_OFF = 0,
    UNIFIED_AF_ON  = 1
};

enum unified_af_class {
    UNIFIED_CLS_PEOPLE   = 0,
    UNIFIED_CLS_PET      = 1,
    UNIFIED_CLS_BIRD     = 2,
    UNIFIED_CLS_VEHICLE  = 3,
    UNIFIED_CLS_AIRCRAFT = 4,
    UNIFIED_CLS_COUNT    = 5
};

struct unified_af_detection {
    uint8_t  valid;
    uint8_t  cls_id;       /* enum unified_af_class */
    uint8_t  grid_x;       /* [0..47] */
    uint8_t  grid_y;       /* [0..31] */
    int16_t  coarse_q9;    /* Bio_Obj (ch0) or Rigid_Obj (ch1) logit in Q9 */
    int16_t  fine_q9;      /* winning fine class logit (ch8..12) in Q9 */
    int16_t  dx_q9;        /* ch2 */
    int16_t  dy_q9;        /* ch3 */
    int16_t  log_w_q9;     /* ch4 */
    int16_t  log_h_q9;     /* ch5 */
};

extern const struct z72_diagnostics_source unified_af_diagnostics;

z72_u32 unified_af_mode(void);
z72_u32 unified_af_enabled_epoch(void);

int  unified_af_prepare(void);
void unified_af_install(void);

/* Pure-integer S1 inference entry (zero float, zero libm, zero heap). */
void unified_s8_input(const unsigned char *gray384x256, int16_t *out_s8_q9);
void unified_s1_forward(const int16_t *s8_q9, int16_t *out_head_q9);
int  unified_af_detect_frame(const unsigned char *gray384x256,
                             int16_t bio_gate_q9,
                             int16_t rigid_gate_q9,
                             struct unified_af_detection *out);

#endif /* Z72_UNIFIED_AF_H */
