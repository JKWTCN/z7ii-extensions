/* SPDX-License-Identifier: MIT */
#ifndef Z72_MOBILENET_AF_H
#define Z72_MOBILENET_AF_H

#include "z72.h"
#include "mobilenet_af_gate.h"
#include "mobilenet_pdaf_fuse.h"

enum {
    MOBILENET_AF_OFF = 0,
    MOBILENET_AF_ON  = 1
};

enum mobilenet_af_class {
    MOBILENET_CLS_PEOPLE   = 0,
    MOBILENET_CLS_PET      = 1,
    MOBILENET_CLS_BIRD     = 2,
    MOBILENET_CLS_VEHICLE  = 3,
    MOBILENET_CLS_AIRCRAFT = 4,
    MOBILENET_CLS_COUNT    = 5
};

struct mobilenet_af_detection {
    uint8_t  valid;
    uint8_t  cls_id;       /* enum mobilenet_af_class */
    uint8_t  grid_x;       /* [0..47] */
    uint8_t  grid_y;       /* [0..31] */
    int16_t  coarse_q9;    /* Bio_Obj (ch0) or Rigid_Obj (ch1) logit in Q9 */
    int16_t  fine_q9;      /* winning fine class logit (ch8..12) in Q9 */
    int16_t  dx_q9;        /* ch2 */
    int16_t  dy_q9;        /* ch3 */
    int16_t  log_w_q9;     /* ch4 */
    int16_t  log_h_q9;     /* ch5 */
};

extern const struct z72_diagnostics_source mobilenet_af_diagnostics;

z72_u32 mobilenet_af_mode(void);
z72_u32 mobilenet_af_enabled_epoch(void);

int  mobilenet_af_prepare(void);
void mobilenet_af_install(void);

/* Pure-integer MobileNetV2-FPN inference entry (zero float, zero libm, zero heap). */
void mobilenet_grad_input(const unsigned char *gray384x256, int16_t *out_s8_q9);
void mobilenet_forward(const int16_t *s8_q9, int16_t *out_head_q9);
int  mobilenet_af_detect_frame(const unsigned char *gray384x256,
                             int16_t bio_gate_q9,
                             int16_t rigid_gate_q9,
                             struct mobilenet_af_detection *out);

#endif /* Z72_MOBILENET_AF_H */
