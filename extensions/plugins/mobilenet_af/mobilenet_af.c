/* SPDX-License-Identifier: MIT */
/* MobileNet AF async fallback worker, box writeback, and PDAF defocus fusion.
 *
 * Implements a pure-integer Q9 MobileNetV2-FPN five-class subject detector
 * (people, pet, bird, vehicle, aircraft) with ARMv7-A USADA8 gradient features
 * and bird_dot4() (smlad) pointwise kernels on Nikon Z 7II C 1.70:
 *   - Off-task inference worker (z72_subject_af_start_task, core 2, 65 ms idle poll).
 *   - Non-queuing snapshot handshake (IDLE -> FILLING -> READY -> BUSY -> IDLE).
 *   - Writes confirmed box back via z72_face_write() + WORD(job+Z72_FACE_COUNT)=1
 *     ONLY when plain Auto-area AF or non-custom Wide-area AF (L) is active and
 *     native subject count is 0.
 *   - Applies 3/4-1/4 integer EMA with 2 px deadband and PDAF hold/recheck gating.
 *   - Zero float, zero libm, zero heap, zero __aeabi_*.
 */
#include "mobilenet_af.h"
#include "subject_af.h"
#include "subject_af_face.h"
#include "diagnostics.h"
#include "../trap_focus/trap.h"
#include "../bird_af/bird_twostage_conv.h"
#include "mobilenet_conv.h"
#include "mobilenet_weights.h"
#define MBNET_C3 16u
#define MBNET_C4 24u
#define MBNET_C5 36u

typedef z72_u32 u32;
#define MBNET_CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))
#define MBNET_WORD(a) (*(volatile u32 *)(a))
#define MBNET_LOAD(a) __atomic_load_n(&(a),__ATOMIC_ACQUIRE)
#define MBNET_STORE(a,v) __atomic_store_n(&(a),(v),__ATOMIC_RELEASE)
#define MBNET_INC(a) __atomic_add_fetch(&(a),1u,__ATOMIC_RELAXED)

enum { MBNET_IDLE=0u, MBNET_FILLING=1u, MBNET_READY=2u, MBNET_BUSY=3u };
enum { MBNET_INTERVAL_MS=65u, MBNET_MAX_AGE_MS=180u };

#define MBNET_IMG_W 384u
#define MBNET_IMG_H 256u
#define MBNET_S8_W   48u
#define MBNET_S8_H   32u
#define MBNET_P4_W   24u
#define MBNET_P4_H   16u
#define MBNET_P5_W   12u
#define MBNET_P5_H    8u
#define MBNET_P6_W    6u
#define MBNET_P6_H    4u

struct mobilenet_sample {
    struct z72_subject_af_roi roi;
    u32 epoch, native_generation, focus, area, tick;
};

struct mobilenet_result {
    struct mobilenet_sample sample;
    struct z72_subject_af_box box;
    struct mobilenet_af_detection det;
    int valid, confirmed;
};

/* Static HWC activation buffers sized strictly for MobileNetV2-FPN (p3=16, p4=24, p5=36, exp=32/48/72). */
static _Alignas(64) unsigned char pixels[MBNET_IMG_W * MBNET_IMG_H];
static _Alignas(4) int16_t buf_s8[MBNET_S8_W * MBNET_S8_H * 8u];
static _Alignas(4) int16_t buf_p3[MBNET_S8_W * MBNET_S8_H * MBNET_C3];
static _Alignas(4) int16_t buf_p4[MBNET_P4_W * MBNET_P4_H * MBNET_C4];
static _Alignas(4) int16_t buf_p5[MBNET_P5_W * MBNET_P5_H * MBNET_C5];
static _Alignas(4) int16_t buf_tmp_a[MBNET_S8_W * MBNET_S8_H * (2u * MBNET_C3)];
static _Alignas(4) int16_t buf_tmp_b[MBNET_P4_W * MBNET_P4_H * (2u * MBNET_C4)];
static _Alignas(4) int16_t buf_head[MBNET_S8_W * MBNET_S8_H * 16u];

/* Concurrency & diagnostics state */
static struct mobilenet_sample snapshot;
static struct mobilenet_result recent;
static struct z72_subject_af_task task;
static struct mobilenet_lock_state lock_state;
static u32 snapshot_state, result_lock, native_generation, last_tick, last_epoch;
static u32 diag_runs, diag_valid, diag_confirmed, diag_applied, diag_held, diag_last_cls;
static u32 diag_mbnet_stem_us_sum, diag_mbnet_enc_us_sum, diag_mbnet_fpn_us_sum;
static u32 diag_mbnet_sat_cnt, diag_mbnet_last_sat;
static int32_t diag_mbnet_score_max_q9 = -32768;

static inline int32_t clamp_i32(int32_t v, int32_t lo, int32_t hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static inline int abs_i32(int v) { return v < 0 ? -v : v; }


/* Single-cycle packed 4-byte SAD via ARMv7-A DSP usada8 (Cortex-A7). */
static inline uint32_t mbnet_sad4_u8(uint32_t a4, uint32_t b4, uint32_t acc)
{
#if defined(__arm__) && (defined(__ARM_FEATURE_DSP) || defined(__ARM_ARCH_7A__))
    __asm__ volatile("usada8 %0, %1, %2, %0" : "+r"(acc) : "r"(a4), "r"(b4));
    return acc;
#else
    for (int k = 0; k < 4; ++k) {
        int d = (int)((a4 >> (k * 8)) & 0xffu) - (int)((b4 >> (k * 8)) & 0xffu);
        acc += (uint32_t)(d < 0 ? -d : d);
    }
    return acc;
#endif
}

static inline uint32_t mbnet_load4_u8(const unsigned char *p)
{
    uint32_t v;
    __builtin_memcpy(&v, p, 4);
    return v;
}

/* Bit-exact 8-channel USADA8 gradient (8ch) extractor matching Python extract_s8_grad_int() in HWC layout:
 *   ch[0..3]: four 4x4 quadrant sums - 512 [-512, 508]
 *   ch[4..6]: Gx, Gy, Gd SAD energies >> 1 [0, 1020]
 *   ch[7]:    local dynamic range 4 * (hi - lo) [0, 1020] */
void mobilenet_grad_input(const unsigned char *gray384x256, int16_t *out_s8_q9)
{
    for (unsigned cy = 0u; cy < MBNET_S8_H; ++cy) {
        unsigned by = cy << 3u;
        for (unsigned cx = 0u; cx < MBNET_S8_W; ++cx) {
            unsigned bx = cx << 3u;
            int32_t qs[4] = {0, 0, 0, 0};
            uint32_t gx = 0u, gy = 0u, gd = 0u;
            int32_t hi = 0, lo = 255;
            for (unsigned y = 0u; y < 8u; ++y) {
                const unsigned char *row = gray384x256 + (by + y) * MBNET_IMG_W + bx;
                unsigned qy = (y >> 2u) << 1u;
                uint32_t l4 = mbnet_load4_u8(row);
                uint32_t r4 = mbnet_load4_u8(row + 4u);
                uint32_t l4_sh = (l4 >> 8) | ((r4 & 0xffu) << 24);
                uint32_t r4_sh = (r4 >> 8) | ((uint32_t)row[7] << 24);
                gx = mbnet_sad4_u8(l4, l4_sh, gx);
                gx = mbnet_sad4_u8(r4, r4_sh, gx);
                if (y < 7u) {
                    const unsigned char *nxt = row + MBNET_IMG_W;
                    uint32_t nl4 = mbnet_load4_u8(nxt);
                    uint32_t nr4 = mbnet_load4_u8(nxt + 4u);
                    gy = mbnet_sad4_u8(l4, nl4, gy);
                    gy = mbnet_sad4_u8(r4, nr4, gy);
                    uint32_t nl4_sh = (nl4 >> 8) | ((nr4 & 0xffu) << 24);
                    uint32_t nr4_sh = (nr4 >> 8) | ((uint32_t)nxt[7] << 24);
                    gd = mbnet_sad4_u8(l4, nl4_sh, gd);
                    gd = mbnet_sad4_u8(r4, nr4_sh, gd);
                }
                for (unsigned x = 0u; x < 8u; ++x) {
                    int32_t p = (int32_t)row[x];
                    qs[qy | (x >> 2u)] += p;
                    if (p > hi) hi = p;
                    if (p < lo) lo = p;
                }
            }
            int16_t *o = out_s8_q9 + (cy * MBNET_S8_W + cx) * 8u;
            o[0] = (int16_t)((qs[0] >> 2) - 512);
            o[1] = (int16_t)((qs[1] >> 2) - 512);
            o[2] = (int16_t)((qs[2] >> 2) - 512);
            o[3] = (int16_t)((qs[3] >> 2) - 512);
            o[4] = (int16_t)clamp_i32((int32_t)(gx >> 1), 0, 1020);
            o[5] = (int16_t)clamp_i32((int32_t)(gy >> 1), 0, 1020);
            o[6] = (int16_t)clamp_i32((int32_t)(gd >> 1), 0, 1020);
            o[7] = (int16_t)clamp_i32(4 * (hi - lo), 0, 1020);
        }
    }
}

/* TSM-Lite on p5 (12x8x40): blend first 20 channels with previous full frame
 * using Q8 residual weight alpha_q8 (64 = 25% diff attention). Zero new weights/MACs.
 * mode: 0 = bypass & invalidate (Zoom/external), 1 = seed only, 2 = blend + seed. */

static inline u32 mbnet_now_us(void);
void mobilenet_forward(const int16_t *s8_q9, int16_t *out_head_q9)
{
    u32 sat = 0u;
    u32 t0 = mbnet_now_us();
    mbnet_conv_pw(s8_q9,     buf_p3,    MBNET_S8_W, MBNET_S8_H, &mbnet_layers[0],  MBNET_ACT_RELU6, &sat);
    mbnet_conv_dw(buf_p3,    buf_tmp_a, MBNET_S8_W, MBNET_S8_H, &mbnet_layers[1],  MBNET_ACT_RELU6, &sat);
    mbnet_conv_pw(buf_tmp_a, buf_p3,    MBNET_S8_W, MBNET_S8_H, &mbnet_layers[2],  MBNET_ACT_RELU6, &sat);
    mbnet_conv_dw(buf_p3,    buf_tmp_a, MBNET_S8_W, MBNET_S8_H, &mbnet_layers[3],  MBNET_ACT_RELU6, &sat);
    mbnet_conv_pw(buf_tmp_a, buf_p3,    MBNET_S8_W, MBNET_S8_H, &mbnet_layers[4],  MBNET_ACT_LINEAR, &sat);
    u32 t1 = mbnet_now_us();
    mbnet_conv_pw(buf_p3,    buf_tmp_a, MBNET_S8_W, MBNET_S8_H, &mbnet_layers[5],  MBNET_ACT_RELU6, &sat);
    mbnet_conv_dw(buf_tmp_a, buf_tmp_b, MBNET_S8_W, MBNET_S8_H, &mbnet_layers[6],  MBNET_ACT_RELU6, &sat);
    mbnet_conv_pw(buf_tmp_b, buf_p4,    MBNET_P4_W, MBNET_P4_H, &mbnet_layers[7],  MBNET_ACT_LINEAR, &sat);
    mbnet_conv_pw(buf_p4,    buf_tmp_a, MBNET_P4_W, MBNET_P4_H, &mbnet_layers[8],  MBNET_ACT_RELU6, &sat);
    mbnet_conv_dw(buf_tmp_a, buf_tmp_b, MBNET_P4_W, MBNET_P4_H, &mbnet_layers[9],  MBNET_ACT_RELU6, &sat);
    mbnet_conv_pw(buf_tmp_b, buf_tmp_a, MBNET_P4_W, MBNET_P4_H, &mbnet_layers[10], MBNET_ACT_LINEAR, &sat);
    mbnet_add_res_hwc(buf_p4, buf_tmp_a, MBNET_P4_W * MBNET_P4_H * MBNET_C4);
    mbnet_conv_pw(buf_p4,    buf_tmp_b, MBNET_P4_W, MBNET_P4_H, &mbnet_layers[11], MBNET_ACT_RELU6, &sat);
    mbnet_conv_dw(buf_tmp_b, buf_tmp_a, MBNET_P4_W, MBNET_P4_H, &mbnet_layers[12], MBNET_ACT_RELU6, &sat);
    mbnet_conv_pw(buf_tmp_a, buf_p5,    MBNET_P5_W, MBNET_P5_H, &mbnet_layers[13], MBNET_ACT_LINEAR, &sat);
    mbnet_conv_pw(buf_p5,    buf_tmp_a, MBNET_P5_W, MBNET_P5_H, &mbnet_layers[14], MBNET_ACT_RELU6, &sat);
    mbnet_conv_dw(buf_tmp_a, buf_tmp_b, MBNET_P5_W, MBNET_P5_H, &mbnet_layers[15], MBNET_ACT_RELU6, &sat);
    mbnet_conv_pw(buf_tmp_b, buf_tmp_a, MBNET_P5_W, MBNET_P5_H, &mbnet_layers[16], MBNET_ACT_LINEAR, &sat);
    mbnet_add_res_hwc(buf_p5, buf_tmp_a, MBNET_P5_W * MBNET_P5_H * MBNET_C5);
    u32 t2 = mbnet_now_us();
    mbnet_conv_pw(buf_p5,    buf_tmp_a, MBNET_P5_W, MBNET_P5_H, &mbnet_layers[17], MBNET_ACT_RELU6, &sat);
    mbnet_up2_add_hwc(buf_p4, buf_tmp_a, MBNET_P5_W, MBNET_P5_H, MBNET_C4);
    mbnet_conv_dw(buf_p4,    buf_tmp_b, MBNET_P4_W, MBNET_P4_H, &mbnet_layers[18], MBNET_ACT_RELU6, &sat);
    mbnet_conv_pw(buf_tmp_b, buf_tmp_a, MBNET_P4_W, MBNET_P4_H, &mbnet_layers[19], MBNET_ACT_RELU6, &sat);
    mbnet_up2_add_hwc(buf_p3, buf_tmp_a, MBNET_P4_W, MBNET_P4_H, MBNET_C3);
    mbnet_conv_dw(buf_p3,    buf_tmp_a, MBNET_S8_W, MBNET_S8_H, &mbnet_layers[20], MBNET_ACT_RELU6, &sat);
    mbnet_conv_pw(buf_tmp_a, out_head_q9, MBNET_S8_W, MBNET_S8_H, &mbnet_layers[21], MBNET_ACT_LINEAR, &sat);
    u32 t3 = mbnet_now_us();
    __atomic_add_fetch(&diag_mbnet_stem_us_sum, t1 - t0, __ATOMIC_RELAXED);
    __atomic_add_fetch(&diag_mbnet_enc_us_sum,  t2 - t1, __ATOMIC_RELAXED);
    __atomic_add_fetch(&diag_mbnet_fpn_us_sum,  t3 - t2, __ATOMIC_RELAXED);
    __atomic_add_fetch(&diag_mbnet_sat_cnt,     sat,     __ATOMIC_RELAXED);
    MBNET_STORE(diag_mbnet_last_sat, sat);
}

int mobilenet_af_detect_frame(const unsigned char *gray384x256,
                            int16_t bio_gate_q9,
                            int16_t rigid_gate_q9,
                            struct mobilenet_af_detection *out)
{
    if (!gray384x256 || !out) return 0;
    out->valid = 0u;
    mobilenet_grad_input(gray384x256, buf_s8);
    mobilenet_forward(buf_s8, buf_head);

    int32_t best_score = -32768;
    int16_t best_coarse = -32768, best_fine = -32768;
    unsigned best_cls = 0u, best_x = 0u, best_y = 0u;
    const int16_t *best_px = (const int16_t *)0;

    for (unsigned y = 0; y < MBNET_S8_H; ++y) {
        for (unsigned x = 0; x < MBNET_S8_W; ++x) {
            const int16_t *p = buf_head + (y * MBNET_S8_W + x) * 16u;
            int16_t bio = p[0], rigid = p[1];
            if (bio >= bio_gate_q9) {
                for (unsigned c = 0u; c < 3u; ++c) {
                    int32_t sc = (int32_t)bio + (int32_t)p[8u + c];
                    if (sc > best_score) {
                        best_score = sc; best_coarse = bio; best_fine = p[8u + c];
                        best_cls = c; best_x = x; best_y = y; best_px = p;
                    }
                }
            }
            if (rigid >= rigid_gate_q9) {
                for (unsigned c = 3u; c < 5u; ++c) {
                    int32_t sc = (int32_t)rigid + (int32_t)p[8u + c];
                    if (sc > best_score) {
                        best_score = sc; best_coarse = rigid; best_fine = p[8u + c];
                        best_cls = c; best_x = x; best_y = y; best_px = p;
                    }
                }
            }
        }
    }

    if (!best_px) return 0;
    out->valid     = 1u;
    out->cls_id    = (uint8_t)best_cls;
    out->grid_x    = (uint8_t)best_x;
    out->grid_y    = (uint8_t)best_y;
    out->coarse_q9 = best_coarse;
    out->fine_q9   = best_fine;
    out->dx_q9     = best_px[2];
    out->dy_q9     = best_px[3];
    out->log_w_q9  = best_px[4];
    out->log_h_q9  = best_px[5];
    return 1;
}

/* Pure-integer exp2-free size approximation from Q9 log_w/log_h for bounding box decode.
 * Maps grid cell [0..47, 0..31] + dx/dy offsets into 384x256 pixels, clamped cleanly. */
static int decode_box_px(const struct mobilenet_af_detection *det, struct z72_subject_af_box *box)
{
    int cx = (int)(det->grid_x * 8u + 4u) + (det->dx_q9 >> 6);
    int cy = (int)(det->grid_y * 8u + 4u) + (det->dy_q9 >> 6);
    /* Linear fallback size clamped into safe [24..192] px using Q9 log_w/log_h shift. */
    int w = clamp_i32(48 + (det->log_w_q9 >> 4), 24, 192);
    int h = clamp_i32(48 + (det->log_h_q9 >> 4), 24, 192);
    if (cx < 0 || cy < 0 || (unsigned)cx >= MBNET_IMG_W || (unsigned)cy >= MBNET_IMG_H) return 0;
    unsigned max_w = 2u * ((unsigned)cx < MBNET_IMG_W - 1u - (unsigned)cx ? (unsigned)cx : MBNET_IMG_W - 1u - (unsigned)cx);
    unsigned max_h = 2u * ((unsigned)cy < MBNET_IMG_H - 1u - (unsigned)cy ? (unsigned)cy : MBNET_IMG_H - 1u - (unsigned)cy);
    if ((unsigned)w > max_w) w = (int)max_w;
    if ((unsigned)h > max_h) h = (int)max_h;
    if (w < 12 || h < 12) return 0;
    box->x = (unsigned)cx;
    box->y = (unsigned)cy;
    box->width = (unsigned)w;
    box->height = (unsigned)h;
    return 1;
}

static int same_view(const struct mobilenet_sample *a, const struct mobilenet_sample *b)
{
    return a->epoch == b->epoch && a->native_generation == b->native_generation &&
           a->focus == b->focus && a->area == b->area &&
           a->roi.left == b->roi.left && a->roi.top == b->roi.top &&
           a->roi.right == b->roi.right && a->roi.bottom == b->roi.bottom;
}

static int nearby(const struct z72_subject_af_box *a, const struct z72_subject_af_box *b)
{
    return abs_i32((int)a->x - (int)b->x) <= (int)(b->width / 3u) &&
           abs_i32((int)a->y - (int)b->y) <= (int)(b->height / 3u) &&
           a->width <= 2u * b->width && b->width <= 2u * a->width &&
           a->height <= 2u * b->height && b->height <= 2u * a->height;
}

/* Read-only C 1.70 primary PDAF 3x3 sampling matching subject_af_meter.h addresses.
 * Zero inline hook collision with main (never writes to MEAS). */
#define MBNET_HALF(a) (*(volatile uint16_t *)(a))
static u32 diag_vetoed, diag_pdaf_sup;

enum {
    MBNET_WORK = 0xb21ade80u, MBNET_MEAS = MBNET_WORK + 0xfb90u,
    MBNET_AF_GLOBAL = 0xb18636a4u, MBNET_GRID_ORIGIN = 0xb21d922cu,
    MBNET_GRID_PITCH = 0xb21d921cu, MBNET_GRID_LIMIT = 0xb21d926cu,
    MBNET_CAND_A = 0xb21d8bdcu, MBNET_CAND_B = 0xb21d8efcu,
    MBNET_MAX_CELLS = 50u, MBNET_FULL_W = 8256u, MBNET_FULL_H = 5504u
};

static int read_pdaf_3x3(const struct z72_subject_af_box *box,
                         struct mobilenet_pdaf_consensus *out_cons,
                         uint32_t *out_band,
                         uint32_t *out_coarse,
                         uint8_t *out_coarse_ok)
{
    out_cons->defocus = MOBILENET_PDAF_INVALID;
    out_cons->support = 0u;
    out_cons->center_ok = 0u;
    out_cons->vetoed = 0u;
    *out_band = 0u;
    *out_coarse = MOBILENET_PDAF_INVALID;
    *out_coarse_ok = 0u;

    u32 table = MBNET_WORD(MBNET_AF_GLOBAL + 0x10u);
    u32 params = MBNET_WORD(MBNET_AF_GLOBAL + 0x24u);
    u32 grid = MBNET_WORD(MBNET_WORK + 0x1acu);
    if (!table || !params || grid > 1u) return 0;
    if (MBNET_WORD(MBNET_MEAS + 0x64u) != 1u || MBNET_WORD(MBNET_MEAS + 0xa4u) != MBNET_CAND_A) return 0;
    u32 band = MBNET_WORD(params + 0x28u);
    if ((int32_t)band <= 0) return 0;
    u32 count = MBNET_HALF(table + 4u);
    if (!count || count > MBNET_MAX_CELLS) return 0;

    /* Map 384x256 recognition coordinates to FX space (exact 43/2 scale). */
    u32 fx_x = (box->x * 43u) >> 1;
    u32 fx_y = (box->y * 43u) >> 1;
    u32 origin = MBNET_GRID_ORIGIN + grid * 8u;
    u32 pitch  = MBNET_GRID_PITCH  + grid * 4u;
    u32 limit  = MBNET_GRID_LIMIT  + grid * 4u;
    u32 ox = MBNET_HALF(origin), oy = MBNET_HALF(origin + 2u);
    u32 dx = MBNET_HALF(pitch),  dy = MBNET_HALF(pitch + 2u);
    u32 cols = MBNET_HALF(limit), rows = MBNET_HALF(limit + 2u);
    if (!dx || !dy || dx > MBNET_FULL_W || dy > MBNET_FULL_H || fx_x < ox || fx_y < oy) return 0;
    u32 col = z72_subject_af_div(fx_x - ox, dx);
    u32 row = z72_subject_af_div(fx_y - oy, dy);
    if (col >= cols || row >= rows) return 0;

    struct mobilenet_pdaf_sample cells[9];
    uint8_t n = 0u;
    for (u32 i = 0u; i < count && n < 9u; ++i) {
        u32 entry = MBNET_CAND_A + i * 16u;
        u32 xy = MBNET_WORD(entry);
        u32 cx = xy & 0xffffu, cy = xy >> 16;
        if (cx + 1u - col > 2u || cy + 1u - row > 2u || cx >= cols || cy >= rows) continue;
        if (MBNET_WORD(entry + 8u)) continue;
        u32 defocus = MBNET_WORD(entry + 4u);
        if (defocus == MOBILENET_PDAF_INVALID || MBNET_WORD(table + 0x1f4u + i * 0x254u) != xy) continue;
        int dcx = (int)cx - (int)col;
        int dcy = (int)cy - (int)row;
        cells[n].defocus = defocus;
        cells[n].dist_sq = (uint8_t)(dcx * dcx + dcy * dcy);
        cells[n].valid = 1u;
        ++n;
    }
    if (!n) return 0;
    *out_cons = mobilenet_pdaf_filter_3x3(cells, n, band);
    *out_band = band;

    /* Optional coarse grid-3 veto sample from CANDIDATE_B (subject_af_meter.h contract). */
    u32 bn = MBNET_HALF(table + 0x7474u);
    if (bn && bn <= 25u && MBNET_WORD(MBNET_WORK + 0x1b0u) == 3u &&
        MBNET_WORD(MBNET_GRID_ORIGIN + 24u) == (1584u | (312u << 16)) &&
        MBNET_WORD(MBNET_GRID_PITCH + 12u) == (1024u | (288u << 16)) &&
        MBNET_WORD(MBNET_GRID_LIMIT + 12u) == (5u | (17u << 16)) &&
        fx_x >= 1584u && fx_y >= 312u) {
        u32 bx = (fx_x - 1584u) >> 10;
        u32 by = z72_subject_af_div(fx_y - 312u, 288u);
        if (bx < 5u && by < 17u) {
            u32 bxy = bx | (by << 16);
            for (u32 i = 0u; i < bn; ++i) {
                u32 b = MBNET_CAND_B + i * 16u;
                if (MBNET_WORD(b) != bxy || MBNET_WORD(b + 8u) || MBNET_WORD(table + 0x7664u + i * 0x254u) != bxy) continue;
                u32 bd = MBNET_WORD(b + 4u);
                if (bd != MOBILENET_PDAF_INVALID) { *out_coarse = bd; *out_coarse_ok = 1u; }
                break;
            }
        }
    }
    return out_cons->support > 0u;
}

static int sample_current(const struct mobilenet_sample *s)
{
    u32 (*prop)(u32) = MBNET_CALL(0x1063c7d5u, u32, u32);
    u32 focus = prop(MOBILENET_AF_PROP_FOCUS);
    u32 area  = prop(MOBILENET_AF_PROP_AREA);
    u32 wsubj = prop(MOBILENET_AF_PROP_WIDE_SUBJECT);
    u32 asubj = prop(MOBILENET_AF_PROP_AUTO_SUBJECT);
    return s->epoch == mobilenet_af_enabled_epoch() &&
           s->native_generation == MBNET_LOAD(native_generation) &&
           s->focus == focus && s->area == area &&
           mobilenet_af_area_allowed(focus, area, wsubj, asubj, z72_subject_af_custom_mode()) &&
           (z72_subject_af_tick() - s->tick <= MBNET_MAX_AGE_MS);
}

/* S2 eye-refinement router (pure integer, reuses buf_tmp_a/buf_tmp_b, zero extra BSS).
 *   - cls 2 (BIRD):     runs verified bird_eye_weights.h (16x16 Q9 CNN, 5.6 KiB source)
 *   - cls 0 (PEOPLE):   routes upper-head eye prior (cy - h/4, clamped inside ROI)
 *   - cls 1 (PET):      routes head-center slot (ready for dedicated pet S2 weights)
 *   - cls 3,4 (RIGID):  bypasses eye S2 completely (0 extra MACs) */
struct bird_fixed_layer {
    const int16_t *weights;
    const int32_t *bias;
    unsigned in, out, kernel, stride, depthwise, weight_shift;
};
#include "../bird_af/bird_eye_weights.h"

static u32 diag_s2_routed, diag_s2_hits;
static u32 diag_valid_cls[MOBILENET_CLS_COUNT];
static u32 diag_applied_cls[MOBILENET_CLS_COUNT];
static u32 diag_skip_other;

static void uni_s2_axis(int center, int side, int extent, int pos[32])
{
    int left = clamp_i32(center - (side >> 1), 0, extent - side);
    for (unsigned i = 0u; i < 32u; ++i)
        pos[i] = left + (((2 * (int)i + 1) * side) >> 6);
}

static void uni_s2_conv_16x16(const int16_t *src, int16_t *dst,
                              const struct bird_fixed_layer *layer, int relu)
{
    unsigned in = layer->in, out = layer->out, k = layer->kernel, shift = layer->weight_shift;
    unsigned dw = layer->depthwise;
    for (unsigned y = 0u; y < 16u; ++y) {
        for (unsigned x = 0u; x < 16u; ++x) {
            int16_t *dp = dst + ((y << 4) + x) * out;
            if (dw) {
                for (unsigned c = 0u; c < in; ++c) {
                    int32_t acc = layer->bias[c];
                    const int16_t *wc = layer->weights + c * k * k;
                    for (unsigned ky = 0u; ky < k; ++ky) {
                        int sy = (int)y + (int)ky - 1;
                        if ((unsigned)sy >= 16u) continue;
                        for (unsigned kx = 0u; kx < k; ++kx) {
                            int sx = (int)x + (int)kx - 1;
                            if ((unsigned)sx >= 16u) continue;
                            acc += (int32_t)src[(((unsigned)sy << 4) + (unsigned)sx) * in + c] *
                                   (int32_t)wc[ky * k + kx];
                        }
                    }
                    dp[c] = bird_ts_act(acc >> shift, relu);
                }
            } else {
                const int16_t *sp = src + ((y << 4) + x) * in;
                for (unsigned o = 0u; o < out; ++o) {
                    int32_t acc = layer->bias[o];
                    const int16_t *wo = layer->weights + o * in;
                    for (unsigned c = 0u; c < in; ++c)
                        acc += (int32_t)sp[c] * (int32_t)wo[c];
                    dp[o] = bird_ts_act(acc >> shift, relu);
                }
            }
        }
    }
}

static int uni_s2_bird_eye_locate(const unsigned char *frame, int cx, int cy, int head_side, int pick[3])
{
    int xs[32], ys[32];
    int side = clamp_i32(head_side + 8, 20, 52);
    uni_s2_axis(cx, side, (int)MBNET_IMG_W, xs);
    uni_s2_axis(cy, side, (int)MBNET_IMG_H, ys);
    int16_t *in_buf = buf_tmp_a, *out_buf = buf_tmp_b;
    int16_t *p = in_buf;
    for (unsigned row = 0u; row < 16u; ++row) {
        const unsigned char *top = frame + (unsigned)ys[2u * row] * MBNET_IMG_W;
        const unsigned char *bot = frame + (unsigned)ys[2u * row + 1u] * MBNET_IMG_W;
        for (unsigned col = 0u; col < 16u; ++col) {
            *p++ = (int16_t)(4 * ((int)top[xs[2u * col]] - 128));
            *p++ = (int16_t)(4 * ((int)top[xs[2u * col + 1u]] - 128));
            *p++ = (int16_t)(4 * ((int)bot[xs[2u * col]] - 128));
            *p++ = (int16_t)(4 * ((int)bot[xs[2u * col + 1u]] - 128));
        }
    }
    unsigned nlayers = (unsigned)(sizeof(bird_eye_layers) / sizeof(bird_eye_layers[0]));
    for (unsigned i = 0u; i < nlayers; ++i) {
        uni_s2_conv_16x16(in_buf, out_buf, &bird_eye_layers[i], i + 1u < nlayers);
        int16_t *tmp = in_buf; in_buf = out_buf; out_buf = tmp;
    }
    unsigned best = 0u;
    for (unsigned i = 1u; i < 256u; ++i)
        if (in_buf[i] > in_buf[best]) best = i;
    pick[0] = xs[2u * (best & 15u) + 1u];
    pick[1] = ys[2u * (best >> 4) + 1u];
    pick[2] = (int)in_buf[best];
    return 1;
}

static void mobilenet_route_eye(const unsigned char *frame,
                                 const struct mobilenet_af_detection *det,
                                 const struct z72_subject_af_roi *roi,
                                 struct z72_subject_af_box *box)
{
    if (det->cls_id == 2u) {
        MBNET_INC(diag_s2_routed);
        int side = (int)(box->width > box->height ? box->width : box->height);
        int eye[3];
        if (uni_s2_bird_eye_locate(frame, (int)box->x, (int)box->y, side, eye)) {
            int limit = side;
            int dx = eye[0] - (int)box->x;
            int dy = eye[1] - (int)box->y;
            if (eye[2] >= BIRD_EYE_GATE &&
                dx >= -limit && dx <= limit && dy >= -limit && dy <= limit &&
                z72_subject_af_contains(roi, (unsigned)eye[0], (unsigned)eye[1])) {
                box->x = (unsigned)eye[0];
                box->y = (unsigned)eye[1];
                MBNET_INC(diag_s2_hits);
            }
        }
    } else if (det->cls_id == 0u) {
        /* People upper-head eye prior (no extra .rodata weights). */
        MBNET_INC(diag_s2_routed);
        int ey = (int)box->y - (int)(box->height >> 2);
        if (ey >= 0 && (unsigned)ey < MBNET_IMG_H &&
            z72_subject_af_contains(roi, box->x, (unsigned)ey)) {
            box->y = (unsigned)ey;
            MBNET_INC(diag_s2_hits);
        }
    } else if (det->cls_id == 1u) {
        /* Pet S2 slot reserved for dedicated head/eye weights (keeps detected head center). */
        MBNET_INC(diag_s2_routed);
    }
}

/* Crop-and-Zoom 2x state machine (zero extra .rodata, zero extra BSS, pure shift back-projection). */
enum { MBNET_SCAN_FULL = 0u, MBNET_SCAN_ZOOM = 1u };
static struct {
    uint8_t  mode;
    uint8_t  cooldown;
    uint16_t crop_x, crop_y;
} zoom_ctx;
static u32 diag_zoom_runs, diag_zoom_hits;

static inline u32 mbnet_now_us(void)
{
    unsigned long long stamp;
    MBNET_CALL(0x103a30f1u, void, unsigned long long *)(&stamp);
    return (u32)stamp;
}
static struct {
    u32 full_runs, full_s8_us_sum, full_nn_us_sum, full_max_us;
} g_mbnet_perf;

/* 2x Zoom 8-channel USADA8 gradient extractor: 192x128 ROI, 4x4 window -> 48x32x8.
 * Aligned to mobilenet_grad_input() Q9 scale (gx/gy/gd << 1 matches 8x8 >> 1). */
static void mbnet_grad_zoom2x(const unsigned char *gray384x256,
                               unsigned crop_x, unsigned crop_y,
                               int16_t *out_s8_q9)
{
    for (unsigned cy = 0u; cy < MBNET_S8_H; ++cy) {
        unsigned by = crop_y + (cy << 2u);
        for (unsigned cx = 0u; cx < MBNET_S8_W; ++cx) {
            unsigned bx = crop_x + (cx << 2u);
            int32_t qs[4] = {0, 0, 0, 0};
            uint32_t gx = 0u, gy = 0u, gd = 0u;
            int32_t hi = 0, lo = 255;
            for (unsigned y = 0u; y < 4u; ++y) {
                const unsigned char *row = gray384x256 + (by + y) * MBNET_IMG_W + bx;
                unsigned qy = (y >> 1u) << 1u;
                uint32_t r4 = mbnet_load4_u8(row);
                uint32_t r4_sh = (r4 >> 8) | (r4 & 0xff000000u);
                gx = mbnet_sad4_u8(r4, r4_sh, gx);
                if (y < 3u) {
                    const unsigned char *nxt = row + MBNET_IMG_W;
                    uint32_t nr4 = mbnet_load4_u8(nxt);
                    gy = mbnet_sad4_u8(r4, nr4, gy);
                    uint32_t nr4_sh = (nr4 >> 8) | (nr4 & 0xff000000u);
                    gd = mbnet_sad4_u8(r4, nr4_sh, gd);
                }
                for (unsigned x = 0u; x < 4u; ++x) {
                    int32_t p = (int32_t)row[x];
                    qs[qy | (x >> 1u)] += p;
                    if (p > hi) hi = p;
                    if (p < lo) lo = p;
                }
            }
            int16_t *o = out_s8_q9 + (cy * MBNET_S8_W + cx) * 8u;
            o[0] = (int16_t)(qs[0] - 512);
            o[1] = (int16_t)(qs[1] - 512);
            o[2] = (int16_t)(qs[2] - 512);
            o[3] = (int16_t)(qs[3] - 512);
            o[4] = (int16_t)clamp_i32((int32_t)(gx << 1), 0, 1020);
            o[5] = (int16_t)clamp_i32((int32_t)(gy << 1), 0, 1020);
            o[6] = (int16_t)clamp_i32((int32_t)(gd << 1), 0, 1020);
            o[7] = (int16_t)clamp_i32(4 * (hi - lo), 0, 1020);
        }
    }
}

static int mobilenet_detect_with_head(int16_t bio_gate_q9, int16_t rigid_gate_q9,
                                    struct mobilenet_af_detection *out,
                                    int16_t *out_gray_score, unsigned *out_gx, unsigned *out_gy)
{
    int32_t best_margin = 0;
    int16_t best_coarse = -32768, best_fine = -32768;
    int16_t gray_best = -32768;
    unsigned gray_x = 0u, gray_y = 0u;
    unsigned best_cls = 0u, best_x = 0u, best_y = 0u;
    const int16_t *best_px = (const int16_t *)0;
    int16_t pre_bio = bio_gate_q9 < -1200 ? bio_gate_q9 : -1200;
    int16_t pre_rig = rigid_gate_q9 < -1200 ? rigid_gate_q9 : -1200;

    for (unsigned y = 0u; y < MBNET_S8_H; ++y) {
        for (unsigned x = 0u; x < MBNET_S8_W; ++x) {
            const int16_t *p = buf_head + (y * MBNET_S8_W + x) * 16u;
            int16_t bio = p[0], rigid = p[1];
            int16_t max_c = bio > rigid ? bio : rigid;
            if (max_c > gray_best) { gray_best = max_c; gray_x = x; gray_y = y; }
            if (bio < pre_bio && rigid < pre_rig) continue;

            int16_t p_bio = mbnet_sigmoid_q9(bio);
            int16_t p_rig = mbnet_sigmoid_q9(rigid);
            int16_t p_sm  = (int16_t)(((int32_t)mbnet_sigmoid_q9(p[6]) * 435) >> 9);
            int16_t g_bio = p_bio > p_sm ? p_bio : p_sm;
            int16_t raw_q9[5];
            for (unsigned c = 0u; c < 5u; ++c) {
                int16_t g = (c < 3u) ? g_bio : p_rig;
                int16_t pf = mbnet_sigmoid_q9(p[8u + c]);
                raw_q9[c] = (int16_t)(((int32_t)g * (int32_t)pf) >> 9);
            }
            const int16_t feats_q9[12] = {
                p[0], p[1], p[6], p[7], p[8], p[9], p[10], p[11], p[12], p[13], p[14], p[15]
            };
            int16_t rr_q9[5];
            mbnet_rerank_scores_q9(raw_q9, feats_q9, rr_q9);
            for (unsigned c = 0u; c < 5u; ++c) {
                int32_t margin = (int32_t)rr_q9[c] - (int32_t)kMbnetRerankThreshQ9[c];
                if (margin > best_margin) {
                    best_margin = margin;
                    best_coarse = (c < 3u) ? bio : rigid;
                    best_fine = rr_q9[c];
                    best_cls = c;
                    best_x = x;
                    best_y = y;
                    best_px = p;
                }
            }
        }
    }
    *out_gray_score = gray_best;
    *out_gx = gray_x;
    *out_gy = gray_y;
    if (!best_px) return 0;
    out->valid     = 1u;
    out->cls_id    = (uint8_t)best_cls;
    out->grid_x    = (uint8_t)best_x;
    out->grid_y    = (uint8_t)best_y;
    out->coarse_q9 = best_coarse;
    out->fine_q9   = best_fine;
    out->dx_q9     = best_px[2];
    out->dy_q9     = best_px[3];
    out->log_w_q9  = best_px[4];
    out->log_h_q9  = best_px[5];
    return 1;
}

static void mobilenet_worker(void *unused)
{
    (void)unused;
    for (;;) {
        u32 state = MBNET_READY;
        if (__atomic_compare_exchange_n(&snapshot_state, &state, MBNET_BUSY, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
            struct mobilenet_result next;
            MBNET_CALL(0x10360f44u, void, void *, const void *, u32)(&next.sample, &snapshot, (u32)sizeof(snapshot));
            next.valid = 0;
            next.confirmed = 0;
            next.det.valid = 0u;
            MBNET_INC(diag_runs);
            int16_t gray_score = -32768;
            unsigned gray_x = 0u, gray_y = 0u;
            int found = 0;
            if (zoom_ctx.mode == MBNET_SCAN_ZOOM) {
                MBNET_INC(diag_zoom_runs);
                mbnet_grad_zoom2x(pixels, (unsigned)zoom_ctx.crop_x, (unsigned)zoom_ctx.crop_y, buf_s8);
                mobilenet_forward(buf_s8, buf_head);
                found = mobilenet_detect_with_head(-709, -850, &next.det, &gray_score, &gray_x, &gray_y);
                if (found && decode_box_px(&next.det, &next.box)) {
                    next.box.x      = (unsigned)zoom_ctx.crop_x + (next.box.x >> 1);
                    next.box.y      = (unsigned)zoom_ctx.crop_y + (next.box.y >> 1);
                    next.box.width  = next.box.width >> 1;
                    next.box.height = next.box.height >> 1;
                    if (next.box.width >= 12u && next.box.height >= 12u &&
                        z72_subject_af_contains(&next.sample.roi, next.box.x, next.box.y)) {
                        mobilenet_route_eye(pixels, &next.det, &next.sample.roi, &next.box);
                        next.valid = 1;
                        MBNET_INC(diag_zoom_hits);
                        MBNET_INC(diag_valid);
                        if (next.det.cls_id < MOBILENET_CLS_COUNT) MBNET_INC(diag_valid_cls[next.det.cls_id]);
                        MBNET_STORE(diag_last_cls, (u32)next.det.cls_id);
                    }
                }
                zoom_ctx.mode = MBNET_SCAN_FULL;
                zoom_ctx.cooldown = 2u;
            } else {
                u32 t0 = mbnet_now_us();
                mobilenet_grad_input(pixels, buf_s8);
                u32 t1 = mbnet_now_us();
                mobilenet_forward(buf_s8, buf_head);
                u32 t2 = mbnet_now_us();
                u32 s8_us = t1 - t0;
                u32 nn_us = t2 - t1;
                u32 tot_us = t2 - t0;
                MBNET_INC(g_mbnet_perf.full_runs);
                __atomic_add_fetch(&g_mbnet_perf.full_s8_us_sum, s8_us, __ATOMIC_RELAXED);
                __atomic_add_fetch(&g_mbnet_perf.full_nn_us_sum, nn_us, __ATOMIC_RELAXED);
                if (tot_us > MBNET_LOAD(g_mbnet_perf.full_max_us)) MBNET_STORE(g_mbnet_perf.full_max_us, tot_us);
                found = mobilenet_detect_with_head(-709, -850, &next.det, &gray_score, &gray_x, &gray_y);
                if (gray_score > MBNET_LOAD(diag_mbnet_score_max_q9)) {
                    MBNET_STORE(diag_mbnet_score_max_q9, (int32_t)gray_score);
                }
                if (found && decode_box_px(&next.det, &next.box) &&
                    z72_subject_af_contains(&next.sample.roi, next.box.x, next.box.y)) {
                    mobilenet_route_eye(pixels, &next.det, &next.sample.roi, &next.box);
                    next.valid = 1;
                    MBNET_INC(diag_valid);
                    if (next.det.cls_id < MOBILENET_CLS_COUNT) MBNET_INC(diag_valid_cls[next.det.cls_id]);
                    MBNET_STORE(diag_last_cls, (u32)next.det.cls_id);
                    if (zoom_ctx.cooldown > 0u) --zoom_ctx.cooldown;
                } else if (zoom_ctx.cooldown == 0u && gray_score >= -1200 && gray_score < -709) {
                    int cx = (int)(gray_x * 8u + 4u);
                    int cy = (int)(gray_y * 8u + 4u);
                    zoom_ctx.crop_x = (uint16_t)(clamp_i32(cx - 96, 0, (int)MBNET_IMG_W - 192) & ~1);
                    zoom_ctx.crop_y = (uint16_t)(clamp_i32(cy - 64, 0, (int)MBNET_IMG_H - 128) & ~1);
                    zoom_ctx.mode = MBNET_SCAN_ZOOM;
                } else if (zoom_ctx.cooldown > 0u) {
                    --zoom_ctx.cooldown;
                }
            }
            if (sample_current(&next.sample) && !__atomic_exchange_n(&result_lock, 1u, __ATOMIC_ACQUIRE)) {
                if (next.valid) {
                    /* Sample native C 1.70 PDAF 3x3 defocus consensus & optional grid-3 veto. */
                    struct mobilenet_pdaf_consensus cons;
                    uint32_t pdaf_band = 0u, coarse_def = MOBILENET_PDAF_INVALID;
                    uint8_t coarse_ok = 0u;
                    int has_pdaf = read_pdaf_3x3(&next.box, &cons, &pdaf_band, &coarse_def, &coarse_ok);
                    if (has_pdaf) {
                        MBNET_STORE(diag_pdaf_sup, (u32)cons.support);
                        (void)mobilenet_pdaf_eye_lock_update(
                            &lock_state, (int32_t)next.det.coarse_q9, cons.defocus,
                            cons.support, pdaf_band, -709, -850, 64, 2u);
                    }
                    int is_near = nearby(&recent.box, &next.box);
                    int vetoed = (recent.valid && !is_near && has_pdaf && lock_state.has_defocus &&
                                  mobilenet_pdaf_veto_switch(coarse_def, coarse_ok,
                                                           lock_state.last_defocus, cons.defocus, pdaf_band));
                    if (vetoed) {
                        MBNET_INC(diag_vetoed);
                        recent.sample.tick = next.sample.tick;
                    } else {
                        next.confirmed = recent.valid && same_view(&recent.sample, &next.sample) &&
                                         (next.sample.tick - recent.sample.tick <= MBNET_MAX_AGE_MS) &&
                                         is_near;
                        if (next.confirmed) {
                            /* Pure-integer EMA (3/4 old + 1/4 new) with 2px deadband to prevent AF jitter. */
                            int dx = (int)next.box.x - (int)recent.box.x;
                            int dy = (int)next.box.y - (int)recent.box.y;
                            int dw = (int)next.box.width - (int)recent.box.width;
                            int dh = (int)next.box.height - (int)recent.box.height;
                            next.box.x      = (dx >= -2 && dx <= 2) ? recent.box.x      : (3u * recent.box.x + next.box.x + 2u) >> 2;
                            next.box.y      = (dy >= -2 && dy <= 2) ? recent.box.y      : (3u * recent.box.y + next.box.y + 2u) >> 2;
                            next.box.width  = (dw >= -2 && dw <= 2) ? recent.box.width  : (3u * recent.box.width + next.box.width + 2u) >> 2;
                            next.box.height = (dh >= -2 && dh <= 2) ? recent.box.height : (3u * recent.box.height + next.box.height + 2u) >> 2;
                            MBNET_INC(diag_confirmed);
                        }
                        lock_state.miss_count = 0u;
                        MBNET_CALL(0x10360f44u, void, void *, const void *, u32)(&recent, &next, (u32)sizeof(next));
                    }
                } else if (recent.valid && same_view(&recent.sample, &next.sample)) {
                    /* Apply mobilenet_pdaf_fuse.h hold/recheck state machine on transient drops. */
                    enum mobilenet_track_action act = mobilenet_pdaf_hold_action(
                        &lock_state, -32768, -709, (int32_t)recent.det.coarse_q9, -850, 0u);
                    if (act == MOBILENET_ACT_HOLD_ROI) {
                        recent.sample.tick = next.sample.tick;
                        MBNET_INC(diag_held);
                    } else {
                        recent.valid = 0;
                        recent.confirmed = 0;
                    }
                }
                MBNET_STORE(result_lock, 0u);
            }
            MBNET_STORE(snapshot_state, MBNET_IDLE);
        }
        MBNET_CALL(0x103dc539u, void, u32)(mobilenet_af_enabled_epoch() ? 5u : 60u);
    }
}

/* Closed-loop AF A/B telemetry observer (read-only, zero control impact, ~140 B BSS).
 * Runs in mobilenet_watch() even when Unified AF is OFF (Condition A: native AF control)
 * and when ON (Condition B: native + MobileNet fallback), logging hardware lock rate,
 * time-to-lock (ms), and PDAF defocus convergence per manual AF-ON / half-press trial. */
#define MBNET_AF_CL_HIST 32u
static struct {
    u32 active, start_tick, locked, lock_ms, applied, native_hit;
    u32 has_init_def, init_abs_def, cur_abs_def, lock_abs_def;
    u32 trials, locked_cnt, applied_trials, applied_locked, native_trials, native_locked;
    u32 lock_ms_sum, lock_ms_max, def_pairs, def_init_sum, def_lock_sum, hist_cnt;
    uint16_t hist_ms[MBNET_AF_CL_HIST];
} g_af_cl;

static void af_cl_step(u32 now_tick, int native_hit, int uni_applied, int has_def, int32_t defocus)
{
    int pressed = trap_manual_input();
    u32 abs_d = has_def ? (u32)(defocus < 0 ? -defocus : defocus) : 0u;
    if (pressed) {
        if (!g_af_cl.active) {
            g_af_cl.active = 1u;
            g_af_cl.start_tick = now_tick;
            g_af_cl.locked = 0u;
            g_af_cl.lock_ms = 0u;
            g_af_cl.applied = 0u;
            g_af_cl.native_hit = 0u;
            g_af_cl.has_init_def = 0u;
            g_af_cl.init_abs_def = 0u;
            g_af_cl.cur_abs_def = 0u;
            g_af_cl.lock_abs_def = 0u;
        }
        if (native_hit) g_af_cl.native_hit = 1u;
        if (uni_applied) g_af_cl.applied = 1u;
        if (has_def) {
            if (!g_af_cl.has_init_def) { g_af_cl.has_init_def = 1u; g_af_cl.init_abs_def = abs_d; }
            g_af_cl.cur_abs_def = abs_d;
        }
        if (!g_af_cl.locked) {
            z72_u32 fwhen = 0u;
            if (trap_focus_report(&fwhen) == TRAP_FOCUS_READY) {
                u32 st30 = g_af_cl.start_tick & 0x3fffffffu;
                u32 dt = (fwhen - st30) & 0x3fffffffu;
                if (dt < 30000u) {
                    g_af_cl.locked = 1u;
                    g_af_cl.lock_ms = (dt == 0u) ? 1u : dt;
                    g_af_cl.lock_abs_def = g_af_cl.cur_abs_def;
                }
            }
        }
    } else if (g_af_cl.active) {
        u32 held_ms = now_tick - g_af_cl.start_tick;
        if (held_ms >= 80u || g_af_cl.locked) {
            MBNET_INC(g_af_cl.trials);
            if (g_af_cl.locked) {
                MBNET_INC(g_af_cl.locked_cnt);
                __atomic_add_fetch(&g_af_cl.lock_ms_sum, g_af_cl.lock_ms, __ATOMIC_RELAXED);
                if (g_af_cl.lock_ms > MBNET_LOAD(g_af_cl.lock_ms_max)) MBNET_STORE(g_af_cl.lock_ms_max, g_af_cl.lock_ms);
            }
            if (g_af_cl.applied) {
                MBNET_INC(g_af_cl.applied_trials);
                if (g_af_cl.locked) MBNET_INC(g_af_cl.applied_locked);
            }
            if (g_af_cl.native_hit) {
                MBNET_INC(g_af_cl.native_trials);
                if (g_af_cl.locked) MBNET_INC(g_af_cl.native_locked);
            }
            if (g_af_cl.locked && g_af_cl.has_init_def) {
                MBNET_INC(g_af_cl.def_pairs);
                __atomic_add_fetch(&g_af_cl.def_init_sum, g_af_cl.init_abs_def, __ATOMIC_RELAXED);
                __atomic_add_fetch(&g_af_cl.def_lock_sum, g_af_cl.lock_abs_def, __ATOMIC_RELAXED);
            }
            u32 idx = MBNET_LOAD(g_af_cl.hist_cnt);
            if (idx < MBNET_AF_CL_HIST) {
                u32 v = g_af_cl.locked ? (g_af_cl.lock_ms > 65535u ? 65535u : g_af_cl.lock_ms) : 0u;
                g_af_cl.hist_ms[idx] = (uint16_t)v;
                MBNET_STORE(g_af_cl.hist_cnt, idx + 1u);
            }
        }
        g_af_cl.active = 0u;
    }
}

static void capture_snapshot(const unsigned char *image, const struct mobilenet_sample *s)
{
    if (last_epoch == s->epoch && s->tick - last_tick < MBNET_INTERVAL_MS) return;
    u32 state = MBNET_IDLE;
    if (!__atomic_compare_exchange_n(&snapshot_state, &state, MBNET_FILLING, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
        return;
    last_epoch = s->epoch;
    last_tick = s->tick;
    MBNET_CALL(0x10360f44u, void, void *, const void *, u32)(&snapshot, s, (u32)sizeof(*s));
    MBNET_CALL(0x10360f44u, void, void *, const void *, u32)(pixels, image, sizeof(pixels));
    MBNET_STORE(snapshot_state, MBNET_READY);
}

static void mobilenet_watch(u32 job)
{
    u32 epoch = mobilenet_af_enabled_epoch();
    if (!epoch) {
        af_cl_step(z72_subject_af_tick(), MBNET_WORD(job + Z72_FACE_COUNT) != 0u, 0, 0, 0);
        return;
    }

    u32 (*prop)(u32) = MBNET_CALL(0x1063c7d5u, u32, u32);
    u32 focus = prop(MOBILENET_AF_PROP_FOCUS);
    u32 area  = prop(MOBILENET_AF_PROP_AREA);
    u32 wsubj = prop(MOBILENET_AF_PROP_WIDE_SUBJECT);
    u32 asubj = prop(MOBILENET_AF_PROP_AUTO_SUBJECT);
    int other_custom = z72_subject_af_custom_mode();
    if (!mobilenet_af_area_allowed(focus, area, wsubj, asubj, other_custom)) {
        if (other_custom ||
            (area == MOBILENET_AF_AREA_AUTO && asubj != MOBILENET_AF_SUBJECT_BACKING) ||
            (area == MOBILENET_AF_AREA_WIDE_L && wsubj != MOBILENET_AF_SUBJECT_BACKING)) {
            MBNET_INC(diag_skip_other);
        }
        return;
    }

    struct mobilenet_sample s;
    s.roi.left = 0u; s.roi.top = 0u; s.roi.right = 0u; s.roi.bottom = 0u;
    s.epoch = epoch; s.native_generation = 0u; s.focus = focus; s.area = area;
    s.tick = z72_subject_af_tick();
    u32 img_h = 0u;
    const unsigned char *image = z72_face_input(job, focus, area, &s.roi, &img_h);
    if (!image || img_h < MBNET_IMG_H) return;

    if (MBNET_WORD(job + Z72_FACE_COUNT)) {
        MBNET_INC(native_generation);
        return;
    }
    s.native_generation = MBNET_LOAD(native_generation);

    /* Publish confirmed MobileNet box into native AF candidate slot. */
    if (!__atomic_exchange_n(&result_lock, 1u, __ATOMIC_ACQUIRE)) {
        if (recent.confirmed && same_view(&recent.sample, &s) &&
            (s.tick - recent.sample.tick <= MBNET_MAX_AGE_MS) && sample_current(&s)) {
            z72_face_write(job, recent.box.x, recent.box.y, recent.box.width, recent.box.height);
            MBNET_WORD(job + Z72_FACE_COUNT) = 1u;
            MBNET_INC(diag_applied);
            if (recent.det.cls_id < MOBILENET_CLS_COUNT) MBNET_INC(diag_applied_cls[recent.det.cls_id]);
        }
        MBNET_STORE(result_lock, 0u);
    }
    capture_snapshot(image, &s);
}

int mobilenet_af_prepare(void)
{
    return 1;
}

void mobilenet_af_install(void)
{
    if (z72_subject_af_start_task(&task, 2u, mobilenet_worker)) {
        (void)z72_subject_af_observe(mobilenet_watch);
    }
}

static void collect_diag(struct z72_diagnostic_log *log)
{
    z72_diagnostics_text(log, "model", "mobilenet_v2_fpn_q9");
    z72_diagnostics_u32(log, "stem_us_sum", MBNET_LOAD(diag_mbnet_stem_us_sum));
    z72_diagnostics_u32(log, "enc_us_sum",  MBNET_LOAD(diag_mbnet_enc_us_sum));
    z72_diagnostics_u32(log, "fpn_us_sum",  MBNET_LOAD(diag_mbnet_fpn_us_sum));
    z72_diagnostics_u32(log, "sat_cnt",     MBNET_LOAD(diag_mbnet_sat_cnt));
    z72_diagnostics_u32(log, "last_sat",    MBNET_LOAD(diag_mbnet_last_sat));
    z72_diagnostics_u32(log, "score_max_q9", (u32)(diag_mbnet_score_max_q9 + 32768));
    z72_diagnostics_text(log, "mode", mobilenet_af_mode() ? "on" : "off");
    z72_diagnostics_u32(log, "worker", MBNET_LOAD(task.started));
    z72_diagnostics_u32(log, "runs", MBNET_LOAD(diag_runs));
    z72_diagnostics_u32(log, "valid", MBNET_LOAD(diag_valid));
    z72_diagnostics_u32(log, "confirmed", MBNET_LOAD(diag_confirmed));
    z72_diagnostics_u32(log, "applied", MBNET_LOAD(diag_applied));
    z72_diagnostics_u32(log, "held", MBNET_LOAD(diag_held));
    z72_diagnostics_u32(log, "vetoed", MBNET_LOAD(diag_vetoed));
    z72_diagnostics_u32(log, "pdaf_sup", MBNET_LOAD(diag_pdaf_sup));
    z72_diagnostics_u32(log, "s2_routed", MBNET_LOAD(diag_s2_routed));
    z72_diagnostics_u32(log, "s2_hits", MBNET_LOAD(diag_s2_hits));
    z72_diagnostics_u32(log, "full_runs", MBNET_LOAD(g_mbnet_perf.full_runs));
    z72_diagnostics_u32(log, "full_s8_us_sum", MBNET_LOAD(g_mbnet_perf.full_s8_us_sum));
    z72_diagnostics_u32(log, "full_nn_us_sum", MBNET_LOAD(g_mbnet_perf.full_nn_us_sum));
    z72_diagnostics_u32(log, "full_max_us", MBNET_LOAD(g_mbnet_perf.full_max_us));
    z72_diagnostics_u32(log, "zoom_runs", MBNET_LOAD(diag_zoom_runs));
    z72_diagnostics_u32(log, "zoom_hits", MBNET_LOAD(diag_zoom_hits));
    z72_diagnostics_u32(log, "skip_other_model", MBNET_LOAD(diag_skip_other));
    z72_diagnostics_u32(log, "hit_people", MBNET_LOAD(diag_valid_cls[MOBILENET_CLS_PEOPLE]));
    z72_diagnostics_u32(log, "hit_pet", MBNET_LOAD(diag_valid_cls[MOBILENET_CLS_PET]));
    z72_diagnostics_u32(log, "hit_bird", MBNET_LOAD(diag_valid_cls[MOBILENET_CLS_BIRD]));
    z72_diagnostics_u32(log, "hit_vehicle", MBNET_LOAD(diag_valid_cls[MOBILENET_CLS_VEHICLE]));
    z72_diagnostics_u32(log, "hit_aircraft", MBNET_LOAD(diag_valid_cls[MOBILENET_CLS_AIRCRAFT]));
    z72_diagnostics_u32(log, "app_people", MBNET_LOAD(diag_applied_cls[MOBILENET_CLS_PEOPLE]));
    z72_diagnostics_u32(log, "app_pet", MBNET_LOAD(diag_applied_cls[MOBILENET_CLS_PET]));
    z72_diagnostics_u32(log, "app_bird", MBNET_LOAD(diag_applied_cls[MOBILENET_CLS_BIRD]));
    z72_diagnostics_u32(log, "app_vehicle", MBNET_LOAD(diag_applied_cls[MOBILENET_CLS_VEHICLE]));
    z72_diagnostics_u32(log, "app_aircraft", MBNET_LOAD(diag_applied_cls[MOBILENET_CLS_AIRCRAFT]));
    {
        static const char *const cls_names[MOBILENET_CLS_COUNT] = {
            "people", "pet", "bird", "vehicle", "aircraft"
        };
        u32 lc = MBNET_LOAD(diag_last_cls);
        z72_diagnostics_u32(log, "last_cls", lc);
        z72_diagnostics_text(log, "last_cls_name",
                             (MBNET_LOAD(diag_valid) && lc < MOBILENET_CLS_COUNT) ? cls_names[lc] : "none");
    }










    {
        char hbuf[224];
        u32 pos = 0u, n = MBNET_LOAD(g_af_cl.hist_cnt);
        if (n > MBNET_AF_CL_HIST) n = MBNET_AF_CL_HIST;
        for (u32 i = 0u; i < n && pos + 8u < (u32)sizeof(hbuf); ++i) {
            if (i > 0u) hbuf[pos++] = ',';
            u32 v = (u32)g_af_cl.hist_ms[i];
            char tmp[8]; u32 len = 0u;
            do { tmp[len++] = (char)('0' + (v % 10u)); v /= 10u; } while (v > 0u);
            while (len > 0u) hbuf[pos++] = tmp[--len];
        }
        hbuf[pos] = 0;
    }
}

const struct z72_diagnostics_source mobilenet_af_diagnostics = { "mobilenet_af", collect_diag };
