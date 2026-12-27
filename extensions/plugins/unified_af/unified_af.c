/* SPDX-License-Identifier: MIT */
/* Unified-S1 v12 async worker, AF box writeback, and PDAF defocus fusion.
 *
 * Mirrors pet_af/pet.c production concurrency & writeback contract on Z 7II C 1.70:
 *   - Off-task inference worker (z72_subject_af_start_task, core 2, 65 ms cadence).
 *   - Pure-integer snapshot handshake (IDLE -> FILLING -> READY -> BUSY -> IDLE).
 *   - Writes confirmed box back via z72_face_write() + WORD(job+Z72_FACE_COUNT)=1
 *     ONLY when plain Auto-area AF (area=6, 0x58b=1) or non-custom Wide-area AF (L)
 *     (area=4, 0x58a=1) is active and native subject count is 0.
 *   - Applies 3/4-1/4 integer EMA with 2px deadband and unified_pdaf_fuse.h
 *     hold/recheck gating to prevent AF box hunting.
 *   - Zero float, zero libm, zero heap, zero __aeabi_*.
 */
#include "unified_af.h"
#include "subject_af.h"
#include "subject_af_face.h"
#include "diagnostics.h"
#include "unified_s1_v12_weights.h"

typedef z72_u32 u32;
#define UNI_CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))
#define UNI_WORD(a) (*(volatile u32 *)(a))
#define UNI_LOAD(a) __atomic_load_n(&(a),__ATOMIC_ACQUIRE)
#define UNI_STORE(a,v) __atomic_store_n(&(a),(v),__ATOMIC_RELEASE)
#define UNI_INC(a) __atomic_add_fetch(&(a),1u,__ATOMIC_RELAXED)

enum { UNI_IDLE=0u, UNI_FILLING=1u, UNI_READY=2u, UNI_BUSY=3u };
enum { UNI_INTERVAL_MS=65u, UNI_MAX_AGE_MS=180u };

#define UNI_IMG_W 384u
#define UNI_IMG_H 256u
#define UNI_S8_W   48u
#define UNI_S8_H   32u
#define UNI_P4_W   24u
#define UNI_P4_H   16u
#define UNI_P5_W   12u
#define UNI_P5_H    8u
#define UNI_P6_W    6u
#define UNI_P6_H    4u

struct unified_sample {
    struct z72_subject_af_roi roi;
    u32 epoch, native_generation, focus, area, tick;
};

struct unified_result {
    struct unified_sample sample;
    struct z72_subject_af_box box;
    struct unified_af_detection det;
    int valid, confirmed;
};

/* Static HWC activation buffers sized strictly for v12 channels (12/24/36/40/48/36). */
static _Alignas(64) unsigned char pixels[UNI_IMG_W * UNI_IMG_H];
static _Alignas(4) int16_t buf_s8[UNI_S8_W * UNI_S8_H * 8u];
static _Alignas(4) int16_t buf_p3[UNI_S8_W * UNI_S8_H * 24u];
static _Alignas(4) int16_t buf_p4[UNI_P4_W * UNI_P4_H * 36u];
static _Alignas(4) int16_t buf_p5[UNI_P5_W * UNI_P5_H * 40u];
static _Alignas(4) int16_t buf_tmp_a[UNI_S8_W * UNI_S8_H * 24u];
static _Alignas(4) int16_t buf_tmp_b[UNI_P4_W * UNI_P4_H * 36u];
static _Alignas(4) int16_t buf_head[UNI_S8_W * UNI_S8_H * 16u];

/* Concurrency & diagnostics state */
static struct unified_sample snapshot;
static struct unified_result recent;
static struct z72_subject_af_task task;
static struct unified_lock_state lock_state;
static u32 snapshot_state, result_lock, native_generation, last_tick, last_epoch;
static u32 diag_runs, diag_valid, diag_confirmed, diag_applied, diag_held, diag_last_cls;

static inline int32_t clamp_i32(int32_t v, int32_t lo, int32_t hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static inline int abs_i32(int v) { return v < 0 ? -v : v; }

static void add_relu_hwc(int16_t *dst, const int16_t *src, unsigned n)
{
    for (unsigned i = 0; i < n; ++i) {
        dst[i] = bird_ts_act((int)dst[i] + (int)src[i], 1);
    }
}

static void up2_add_relu_hwc(int16_t *dst, const int16_t *src,
                             unsigned sw, unsigned sh, unsigned ch)
{
    unsigned dw = sw << 1u;
    for (unsigned sy = 0; sy < sh; ++sy) {
        unsigned dy0 = sy << 1u;
        for (unsigned sx = 0; sx < sw; ++sx) {
            unsigned dx0 = sx << 1u;
            const int16_t *sp = src + (sy * sw + sx) * ch;
            int16_t *d00 = dst + (dy0 * dw + dx0) * ch;
            int16_t *d01 = d00 + ch;
            int16_t *d10 = d00 + dw * ch;
            int16_t *d11 = d10 + ch;
            for (unsigned c = 0; c < ch; ++c) {
                int s = (int)sp[c];
                d00[c] = bird_ts_act((int)d00[c] + s, 1);
                d01[c] = bird_ts_act((int)d01[c] + s, 1);
                d10[c] = bird_ts_act((int)d10[c] + s, 1);
                d11[c] = bird_ts_act((int)d11[c] + s, 1);
            }
        }
    }
}

/* Bit-exact 8ch S8 extractor matching PR #65 extract_s8_features_int() in HWC layout. */
void unified_s8_input(const unsigned char *gray384x256, int16_t *out_s8_q9)
{
    for (unsigned cy = 0; cy < UNI_S8_H; ++cy) {
        unsigned by = cy << 3u;
        for (unsigned cx = 0; cx < UNI_S8_W; ++cx) {
            unsigned bx = cx << 3u;
            int32_t qs[4] = {0, 0, 0, 0};
            int32_t hi = 0, lo = 255;
            for (unsigned y = 0; y < 8u; ++y) {
                const unsigned char *row = gray384x256 + (by + y) * UNI_IMG_W + bx;
                unsigned qy = (y >> 2u) << 1u;
                for (unsigned x = 0; x < 8u; ++x) {
                    int32_t p = (int32_t)row[x];
                    qs[qy | (x >> 2u)] += p;
                    if (p > hi) hi = p;
                    if (p < lo) lo = p;
                }
            }
            int32_t q0 = (qs[0] >> 2) - 512;
            int32_t q1 = (qs[1] >> 2) - 512;
            int32_t q2 = (qs[2] >> 2) - 512;
            int32_t q3 = (qs[3] >> 2) - 512;
            int32_t ch4 = 4 * (hi - lo);
            int32_t ch5 = clamp_i32(((q1 + q3) - (q0 + q2)) >> 1, -512, 511);
            int32_t ch6 = clamp_i32(((q2 + q3) - (q0 + q1)) >> 1, -512, 511);
            int32_t ch7 = clamp_i32(((q0 + q1 + q2 + q3) >> 2) + 512 - 4 * lo, 0, 1020);
            int16_t *o = out_s8_q9 + (cy * UNI_S8_W + cx) * 8u;
            o[0] = (int16_t)q0; o[1] = (int16_t)q1; o[2] = (int16_t)q2; o[3] = (int16_t)q3;
            o[4] = (int16_t)ch4; o[5] = (int16_t)ch5; o[6] = (int16_t)ch6; o[7] = (int16_t)ch7;
        }
    }
}

void unified_s1_forward(const int16_t *s8_q9, int16_t *out_head_q9)
{
    bird_ts_conv_pw(s8_q9,     buf_tmp_a, UNI_S8_W, UNI_S8_H, &unified_s1_layers[0], 1);
    bird_ts_conv_dw(buf_tmp_a, buf_tmp_b, UNI_S8_W, UNI_S8_H, &unified_s1_layers[1]);
    bird_ts_conv_pw(buf_tmp_b, buf_p3,    UNI_S8_W, UNI_S8_H, &unified_s1_layers[2], 1);

    bird_ts_conv_dw(buf_p3,    buf_tmp_b, UNI_S8_W, UNI_S8_H, &unified_s1_layers[3]);
    bird_ts_conv_pw(buf_tmp_b, buf_p4,    UNI_P4_W, UNI_P4_H, &unified_s1_layers[4], 1);

    bird_ts_conv_dw(buf_p4,    buf_tmp_b, UNI_P4_W, UNI_P4_H, &unified_s1_layers[5]);
    bird_ts_conv_pw(buf_tmp_b, buf_p5,    UNI_P5_W, UNI_P5_H, &unified_s1_layers[6], 1);

    bird_ts_conv_dw(buf_p5,    buf_tmp_a, UNI_P5_W, UNI_P5_H, &unified_s1_layers[7]);
    bird_ts_conv_pw(buf_tmp_a, buf_tmp_b, UNI_P5_W, UNI_P5_H, &unified_s1_layers[8], 1);
    bird_ts_conv_pw(buf_tmp_b, buf_tmp_a, UNI_P5_W, UNI_P5_H, &unified_s1_layers[9], 1);
    add_relu_hwc(buf_p5, buf_tmp_a, UNI_P5_W * UNI_P5_H * 40u);

    bird_ts_conv_dw(buf_p5,          buf_tmp_a, UNI_P5_W, UNI_P5_H, &unified_s1_layers[10]);
    bird_ts_conv_pw_tiled(buf_tmp_a, buf_tmp_b, UNI_P6_W, UNI_P6_H, &unified_s1_layers[11], 1);
    bird_ts_conv_pw_tiled(buf_tmp_b, buf_tmp_a, UNI_P6_W, UNI_P6_H, &unified_s1_layers[12], 1);
    bird_ts_conv_pw_tiled(buf_tmp_a, buf_tmp_b, UNI_P6_W, UNI_P6_H, &unified_s1_layers[13], 1);
    up2_add_relu_hwc(buf_p5, buf_tmp_b, UNI_P6_W, UNI_P6_H, 40u);

    bird_ts_conv_pw(buf_p5, buf_tmp_a, UNI_P5_W, UNI_P5_H, &unified_s1_layers[14], 1);
    up2_add_relu_hwc(buf_p4, buf_tmp_a, UNI_P5_W, UNI_P5_H, 36u);
    bird_ts_conv_dw(buf_p4, buf_tmp_b, UNI_P4_W, UNI_P4_H, &unified_s1_layers[15]);

    bird_ts_conv_pw(buf_tmp_b, buf_tmp_a, UNI_P4_W, UNI_P4_H, &unified_s1_layers[16], 1);
    up2_add_relu_hwc(buf_p3, buf_tmp_a, UNI_P4_W, UNI_P4_H, 24u);
    bird_ts_conv_dw(buf_p3, buf_tmp_a, UNI_S8_W, UNI_S8_H, &unified_s1_layers[17]);

    bird_ts_conv_pw(buf_tmp_a, out_head_q9, UNI_S8_W, UNI_S8_H, &unified_s1_layers[18], 0);
}

int unified_af_detect_frame(const unsigned char *gray384x256,
                            int16_t bio_gate_q9,
                            int16_t rigid_gate_q9,
                            struct unified_af_detection *out)
{
    if (!gray384x256 || !out) return 0;
    out->valid = 0u;
    unified_s8_input(gray384x256, buf_s8);
    unified_s1_forward(buf_s8, buf_head);

    int32_t best_score = -32768;
    int16_t best_coarse = -32768, best_fine = -32768;
    unsigned best_cls = 0u, best_x = 0u, best_y = 0u;
    const int16_t *best_px = (const int16_t *)0;

    for (unsigned y = 0; y < UNI_S8_H; ++y) {
        for (unsigned x = 0; x < UNI_S8_W; ++x) {
            const int16_t *p = buf_head + (y * UNI_S8_W + x) * 16u;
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
static int decode_box_px(const struct unified_af_detection *det, struct z72_subject_af_box *box)
{
    int cx = (int)(det->grid_x * 8u + 4u) + (det->dx_q9 >> 6);
    int cy = (int)(det->grid_y * 8u + 4u) + (det->dy_q9 >> 6);
    /* Linear fallback size clamped into safe [24..192] px using Q9 log_w/log_h shift. */
    int w = clamp_i32(48 + (det->log_w_q9 >> 4), 24, 192);
    int h = clamp_i32(48 + (det->log_h_q9 >> 4), 24, 192);
    if (cx < 0 || cy < 0 || (unsigned)cx >= UNI_IMG_W || (unsigned)cy >= UNI_IMG_H) return 0;
    unsigned max_w = 2u * ((unsigned)cx < UNI_IMG_W - 1u - (unsigned)cx ? (unsigned)cx : UNI_IMG_W - 1u - (unsigned)cx);
    unsigned max_h = 2u * ((unsigned)cy < UNI_IMG_H - 1u - (unsigned)cy ? (unsigned)cy : UNI_IMG_H - 1u - (unsigned)cy);
    if ((unsigned)w > max_w) w = (int)max_w;
    if ((unsigned)h > max_h) h = (int)max_h;
    if (w < 12 || h < 12) return 0;
    box->x = (unsigned)cx;
    box->y = (unsigned)cy;
    box->width = (unsigned)w;
    box->height = (unsigned)h;
    return 1;
}

static int same_view(const struct unified_sample *a, const struct unified_sample *b)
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
#define UNI_HALF(a) (*(volatile uint16_t *)(a))
static u32 diag_vetoed, diag_pdaf_sup;

enum {
    UNI_WORK = 0xb21ade80u, UNI_MEAS = UNI_WORK + 0xfb90u,
    UNI_AF_GLOBAL = 0xb18636a4u, UNI_GRID_ORIGIN = 0xb21d922cu,
    UNI_GRID_PITCH = 0xb21d921cu, UNI_GRID_LIMIT = 0xb21d926cu,
    UNI_CAND_A = 0xb21d8bdcu, UNI_CAND_B = 0xb21d8efcu,
    UNI_MAX_CELLS = 50u, UNI_FULL_W = 8256u, UNI_FULL_H = 5504u
};

static int read_pdaf_3x3(const struct z72_subject_af_box *box,
                         struct unified_pdaf_consensus *out_cons,
                         uint32_t *out_band,
                         uint32_t *out_coarse,
                         uint8_t *out_coarse_ok)
{
    out_cons->defocus = UNIFIED_PDAF_INVALID;
    out_cons->support = 0u;
    out_cons->center_ok = 0u;
    out_cons->vetoed = 0u;
    *out_band = 0u;
    *out_coarse = UNIFIED_PDAF_INVALID;
    *out_coarse_ok = 0u;

    u32 table = UNI_WORD(UNI_AF_GLOBAL + 0x10u);
    u32 params = UNI_WORD(UNI_AF_GLOBAL + 0x24u);
    u32 grid = UNI_WORD(UNI_WORK + 0x1acu);
    if (!table || !params || grid > 1u) return 0;
    if (UNI_WORD(UNI_MEAS + 0x64u) != 1u || UNI_WORD(UNI_MEAS + 0xa4u) != UNI_CAND_A) return 0;
    u32 band = UNI_WORD(params + 0x28u);
    if ((int32_t)band <= 0) return 0;
    u32 count = UNI_HALF(table + 4u);
    if (!count || count > UNI_MAX_CELLS) return 0;

    /* Map 384x256 recognition coordinates to FX space (exact 43/2 scale). */
    u32 fx_x = (box->x * 43u) >> 1;
    u32 fx_y = (box->y * 43u) >> 1;
    u32 origin = UNI_GRID_ORIGIN + grid * 8u;
    u32 pitch  = UNI_GRID_PITCH  + grid * 4u;
    u32 limit  = UNI_GRID_LIMIT  + grid * 4u;
    u32 ox = UNI_HALF(origin), oy = UNI_HALF(origin + 2u);
    u32 dx = UNI_HALF(pitch),  dy = UNI_HALF(pitch + 2u);
    u32 cols = UNI_HALF(limit), rows = UNI_HALF(limit + 2u);
    if (!dx || !dy || dx > UNI_FULL_W || dy > UNI_FULL_H || fx_x < ox || fx_y < oy) return 0;
    u32 col = z72_subject_af_div(fx_x - ox, dx);
    u32 row = z72_subject_af_div(fx_y - oy, dy);
    if (col >= cols || row >= rows) return 0;

    struct unified_pdaf_sample cells[9];
    uint8_t n = 0u;
    for (u32 i = 0u; i < count && n < 9u; ++i) {
        u32 entry = UNI_CAND_A + i * 16u;
        u32 xy = UNI_WORD(entry);
        u32 cx = xy & 0xffffu, cy = xy >> 16;
        if (cx + 1u - col > 2u || cy + 1u - row > 2u || cx >= cols || cy >= rows) continue;
        if (UNI_WORD(entry + 8u)) continue;
        u32 defocus = UNI_WORD(entry + 4u);
        if (defocus == UNIFIED_PDAF_INVALID || UNI_WORD(table + 0x1f4u + i * 0x254u) != xy) continue;
        int dcx = (int)cx - (int)col;
        int dcy = (int)cy - (int)row;
        cells[n].defocus = defocus;
        cells[n].dist_sq = (uint8_t)(dcx * dcx + dcy * dcy);
        cells[n].valid = 1u;
        ++n;
    }
    if (!n) return 0;
    *out_cons = unified_pdaf_filter_3x3(cells, n, band);
    *out_band = band;

    /* Optional coarse grid-3 veto sample from CANDIDATE_B (subject_af_meter.h contract). */
    u32 bn = UNI_HALF(table + 0x7474u);
    if (bn && bn <= 25u && UNI_WORD(UNI_WORK + 0x1b0u) == 3u &&
        UNI_WORD(UNI_GRID_ORIGIN + 24u) == (1584u | (312u << 16)) &&
        UNI_WORD(UNI_GRID_PITCH + 12u) == (1024u | (288u << 16)) &&
        UNI_WORD(UNI_GRID_LIMIT + 12u) == (5u | (17u << 16)) &&
        fx_x >= 1584u && fx_y >= 312u) {
        u32 bx = (fx_x - 1584u) >> 10;
        u32 by = z72_subject_af_div(fx_y - 312u, 288u);
        if (bx < 5u && by < 17u) {
            u32 bxy = bx | (by << 16);
            for (u32 i = 0u; i < bn; ++i) {
                u32 b = UNI_CAND_B + i * 16u;
                if (UNI_WORD(b) != bxy || UNI_WORD(b + 8u) || UNI_WORD(table + 0x7664u + i * 0x254u) != bxy) continue;
                u32 bd = UNI_WORD(b + 4u);
                if (bd != UNIFIED_PDAF_INVALID) { *out_coarse = bd; *out_coarse_ok = 1u; }
                break;
            }
        }
    }
    return out_cons->support > 0u;
}

static int sample_current(const struct unified_sample *s)
{
    u32 (*prop)(u32) = UNI_CALL(0x1063c7d5u, u32, u32);
    u32 focus = prop(UNIFIED_AF_PROP_FOCUS);
    u32 area  = prop(UNIFIED_AF_PROP_AREA);
    u32 wsubj = prop(UNIFIED_AF_PROP_WIDE_SUBJECT);
    u32 asubj = prop(UNIFIED_AF_PROP_AUTO_SUBJECT);
    return s->epoch == unified_af_enabled_epoch() &&
           s->native_generation == UNI_LOAD(native_generation) &&
           s->focus == focus && s->area == area &&
           unified_af_area_allowed(focus, area, wsubj, asubj, z72_subject_af_custom_mode()) &&
           (z72_subject_af_tick() - s->tick <= UNI_MAX_AGE_MS);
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
static u32 diag_valid_cls[UNIFIED_CLS_COUNT];
static u32 diag_applied_cls[UNIFIED_CLS_COUNT];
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
    uni_s2_axis(cx, side, (int)UNI_IMG_W, xs);
    uni_s2_axis(cy, side, (int)UNI_IMG_H, ys);
    int16_t *in_buf = buf_tmp_a, *out_buf = buf_tmp_b;
    int16_t *p = in_buf;
    for (unsigned row = 0u; row < 16u; ++row) {
        const unsigned char *top = frame + (unsigned)ys[2u * row] * UNI_IMG_W;
        const unsigned char *bot = frame + (unsigned)ys[2u * row + 1u] * UNI_IMG_W;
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

static void unified_s2_route_eye(const unsigned char *frame,
                                 const struct unified_af_detection *det,
                                 const struct z72_subject_af_roi *roi,
                                 struct z72_subject_af_box *box)
{
    if (det->cls_id == 2u) {
        UNI_INC(diag_s2_routed);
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
                UNI_INC(diag_s2_hits);
            }
        }
    } else if (det->cls_id == 0u) {
        /* People upper-head eye prior (no extra .rodata weights). */
        UNI_INC(diag_s2_routed);
        int ey = (int)box->y - (int)(box->height >> 2);
        if (ey >= 0 && (unsigned)ey < UNI_IMG_H &&
            z72_subject_af_contains(roi, box->x, (unsigned)ey)) {
            box->y = (unsigned)ey;
            UNI_INC(diag_s2_hits);
        }
    } else if (det->cls_id == 1u) {
        /* Pet S2 slot reserved for dedicated head/eye weights (keeps detected head center). */
        UNI_INC(diag_s2_routed);
    }
}

static void unified_worker(void *unused)
{
    (void)unused;
    for (;;) {
        u32 state = UNI_READY;
        if (__atomic_compare_exchange_n(&snapshot_state, &state, UNI_BUSY, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
            struct unified_result next;
            UNI_CALL(0x10360f44u, void, void *, const void *, u32)(&next.sample, &snapshot, (u32)sizeof(snapshot));
            next.valid = 0;
            next.confirmed = 0;
            next.det.valid = 0u;
            UNI_INC(diag_runs);
            /* Calibrated v12 Q9 coarse gates matching val2017 neg_p95 (~0.20 Bio / ~0.16 Rigid). */
            int found = unified_af_detect_frame(pixels, -709, -850, &next.det);
            if (found && decode_box_px(&next.det, &next.box) &&
                z72_subject_af_contains(&next.sample.roi, next.box.x, next.box.y)) {
                unified_s2_route_eye(pixels, &next.det, &next.sample.roi, &next.box);
                next.valid = 1;
                UNI_INC(diag_valid);
                if (next.det.cls_id < UNIFIED_CLS_COUNT) UNI_INC(diag_valid_cls[next.det.cls_id]);
                UNI_STORE(diag_last_cls, (u32)next.det.cls_id);
            }
            if (sample_current(&next.sample) && !__atomic_exchange_n(&result_lock, 1u, __ATOMIC_ACQUIRE)) {
                if (next.valid) {
                    /* Sample native C 1.70 PDAF 3x3 defocus consensus & optional grid-3 veto. */
                    struct unified_pdaf_consensus cons;
                    uint32_t pdaf_band = 0u, coarse_def = UNIFIED_PDAF_INVALID;
                    uint8_t coarse_ok = 0u;
                    int has_pdaf = read_pdaf_3x3(&next.box, &cons, &pdaf_band, &coarse_def, &coarse_ok);
                    if (has_pdaf) {
                        UNI_STORE(diag_pdaf_sup, (u32)cons.support);
                        (void)unified_pdaf_eye_lock_update(
                            &lock_state, (int32_t)next.det.coarse_q9, cons.defocus,
                            cons.support, pdaf_band, -709, -850, 64, 2u);
                    }
                    int is_near = nearby(&recent.box, &next.box);
                    int vetoed = (recent.valid && !is_near && has_pdaf && lock_state.has_defocus &&
                                  unified_pdaf_veto_switch(coarse_def, coarse_ok,
                                                           lock_state.last_defocus, cons.defocus, pdaf_band));
                    if (vetoed) {
                        UNI_INC(diag_vetoed);
                        recent.sample.tick = next.sample.tick;
                    } else {
                        next.confirmed = recent.valid && same_view(&recent.sample, &next.sample) &&
                                         (next.sample.tick - recent.sample.tick <= UNI_MAX_AGE_MS) &&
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
                            UNI_INC(diag_confirmed);
                        }
                        lock_state.miss_count = 0u;
                        UNI_CALL(0x10360f44u, void, void *, const void *, u32)(&recent, &next, (u32)sizeof(next));
                    }
                } else if (recent.valid && same_view(&recent.sample, &next.sample)) {
                    /* Apply unified_pdaf_fuse.h hold/recheck state machine on transient drops. */
                    enum unified_track_action act = unified_pdaf_hold_action(
                        &lock_state, -32768, -709, (int32_t)recent.det.coarse_q9, -850, 0u);
                    if (act == UNIFIED_ACT_HOLD_ROI) {
                        recent.sample.tick = next.sample.tick;
                        UNI_INC(diag_held);
                    } else {
                        recent.valid = 0;
                        recent.confirmed = 0;
                    }
                }
                UNI_STORE(result_lock, 0u);
            }
            UNI_STORE(snapshot_state, UNI_IDLE);
        }
        UNI_CALL(0x103dc539u, void, u32)(unified_af_enabled_epoch() ? 5u : 60u);
    }
}

static void capture_snapshot(const unsigned char *image, const struct unified_sample *s)
{
    if (last_epoch == s->epoch && s->tick - last_tick < UNI_INTERVAL_MS) return;
    u32 state = UNI_IDLE;
    if (!__atomic_compare_exchange_n(&snapshot_state, &state, UNI_FILLING, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
        return;
    last_epoch = s->epoch;
    last_tick = s->tick;
    UNI_CALL(0x10360f44u, void, void *, const void *, u32)(&snapshot, s, (u32)sizeof(*s));
    UNI_CALL(0x10360f44u, void, void *, const void *, u32)(pixels, image, sizeof(pixels));
    UNI_STORE(snapshot_state, UNI_READY);
}

static void unified_watch(u32 job)
{
    u32 epoch = unified_af_enabled_epoch();
    if (!epoch) return;

    u32 (*prop)(u32) = UNI_CALL(0x1063c7d5u, u32, u32);
    u32 focus = prop(UNIFIED_AF_PROP_FOCUS);
    u32 area  = prop(UNIFIED_AF_PROP_AREA);
    u32 wsubj = prop(UNIFIED_AF_PROP_WIDE_SUBJECT);
    u32 asubj = prop(UNIFIED_AF_PROP_AUTO_SUBJECT);
    int other_custom = z72_subject_af_custom_mode();
    if (!unified_af_area_allowed(focus, area, wsubj, asubj, other_custom)) {
        if (other_custom ||
            (area == UNIFIED_AF_AREA_AUTO && asubj != UNIFIED_AF_SUBJECT_BACKING) ||
            (area == UNIFIED_AF_AREA_WIDE_L && wsubj != UNIFIED_AF_SUBJECT_BACKING)) {
            UNI_INC(diag_skip_other);
        }
        return;
    }

    struct unified_sample s;
    s.roi.left = 0u; s.roi.top = 0u; s.roi.right = 0u; s.roi.bottom = 0u;
    s.epoch = epoch; s.native_generation = 0u; s.focus = focus; s.area = area;
    s.tick = z72_subject_af_tick();
    const unsigned char *image = z72_face_input(job, area, &s.roi);
    if (!image) return;

    if (UNI_WORD(job + Z72_FACE_COUNT)) {
        UNI_INC(native_generation);
        return;
    }
    s.native_generation = UNI_LOAD(native_generation);

    /* Publish confirmed Unified-S1 box into native AF candidate slot. */
    if (!__atomic_exchange_n(&result_lock, 1u, __ATOMIC_ACQUIRE)) {
        if (recent.confirmed && same_view(&recent.sample, &s) &&
            (s.tick - recent.sample.tick <= UNI_MAX_AGE_MS) && sample_current(&s)) {
            z72_face_write(job, recent.box.x, recent.box.y, recent.box.width, recent.box.height);
            UNI_WORD(job + Z72_FACE_COUNT) = 1u;
            UNI_INC(diag_applied);
            if (recent.det.cls_id < UNIFIED_CLS_COUNT) UNI_INC(diag_applied_cls[recent.det.cls_id]);
        }
        UNI_STORE(result_lock, 0u);
    }
    capture_snapshot(image, &s);
}

int unified_af_prepare(void)
{
    return 1;
}

void unified_af_install(void)
{
    if (z72_subject_af_start_task(&task, 2u, unified_worker)) {
        (void)z72_subject_af_observe(unified_watch);
    }
}

static void collect_diag(struct z72_diagnostic_log *log)
{
    z72_diagnostics_text(log, "model", "unified_s1_v12_35k");
    z72_diagnostics_text(log, "mode", unified_af_mode() ? "on" : "off");
    z72_diagnostics_u32(log, "worker", UNI_LOAD(task.started));
    z72_diagnostics_u32(log, "runs", UNI_LOAD(diag_runs));
    z72_diagnostics_u32(log, "valid", UNI_LOAD(diag_valid));
    z72_diagnostics_u32(log, "confirmed", UNI_LOAD(diag_confirmed));
    z72_diagnostics_u32(log, "applied", UNI_LOAD(diag_applied));
    z72_diagnostics_u32(log, "held", UNI_LOAD(diag_held));
    z72_diagnostics_u32(log, "vetoed", UNI_LOAD(diag_vetoed));
    z72_diagnostics_u32(log, "pdaf_sup", UNI_LOAD(diag_pdaf_sup));
    z72_diagnostics_u32(log, "s2_routed", UNI_LOAD(diag_s2_routed));
    z72_diagnostics_u32(log, "s2_hits", UNI_LOAD(diag_s2_hits));
    z72_diagnostics_u32(log, "skip_other_model", UNI_LOAD(diag_skip_other));
    z72_diagnostics_u32(log, "hit_people", UNI_LOAD(diag_valid_cls[UNIFIED_CLS_PEOPLE]));
    z72_diagnostics_u32(log, "hit_pet", UNI_LOAD(diag_valid_cls[UNIFIED_CLS_PET]));
    z72_diagnostics_u32(log, "hit_bird", UNI_LOAD(diag_valid_cls[UNIFIED_CLS_BIRD]));
    z72_diagnostics_u32(log, "hit_vehicle", UNI_LOAD(diag_valid_cls[UNIFIED_CLS_VEHICLE]));
    z72_diagnostics_u32(log, "hit_aircraft", UNI_LOAD(diag_valid_cls[UNIFIED_CLS_AIRCRAFT]));
    z72_diagnostics_u32(log, "app_people", UNI_LOAD(diag_applied_cls[UNIFIED_CLS_PEOPLE]));
    z72_diagnostics_u32(log, "app_pet", UNI_LOAD(diag_applied_cls[UNIFIED_CLS_PET]));
    z72_diagnostics_u32(log, "app_bird", UNI_LOAD(diag_applied_cls[UNIFIED_CLS_BIRD]));
    z72_diagnostics_u32(log, "app_vehicle", UNI_LOAD(diag_applied_cls[UNIFIED_CLS_VEHICLE]));
    z72_diagnostics_u32(log, "app_aircraft", UNI_LOAD(diag_applied_cls[UNIFIED_CLS_AIRCRAFT]));
    {
        static const char *const cls_names[UNIFIED_CLS_COUNT] = {
            "people", "pet", "bird", "vehicle", "aircraft"
        };
        u32 lc = UNI_LOAD(diag_last_cls);
        z72_diagnostics_u32(log, "last_cls", lc);
        z72_diagnostics_text(log, "last_cls_name",
                             (UNI_LOAD(diag_valid) && lc < UNIFIED_CLS_COUNT) ? cls_names[lc] : "none");
    }
}

const struct z72_diagnostics_source unified_af_diagnostics = { "unified_af", collect_diag };
