# SPDX-License-Identifier: MIT
"""Red -> Green tests for Item 8a & 8b:
- Item 8a: unified_af/unified_af.c SIMD kernels (usada8, uadd16, usat16, smlad)
           + bit-exact equivalence against original scalar implementations.
- Item 8b: Unify the 5 mutually-exclusive Slave ML activation workspaces
           (~1.0 MiB Slave BSS savings) + busy guard during People Core-1 timeout.
"""

from __future__ import annotations

from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

TESTS_DIR = Path(__file__).resolve().parents[1]
REPO_ROOT = TESTS_DIR.parent
if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))

import run_tests  # noqa: E402
import z72_test_arm  # noqa: E402


def _compile_arm_bss_bytes(source: str, *, target: str = "slave",
                           include_dirs: tuple[Path, ...] = (),
                           defines: tuple[str, ...] = ()) -> int:
    """Compile an ARM object and return its .bss section size in bytes via llvm-objdump -h."""
    clang = z72_test_arm.find_tool("clang")
    objdump = z72_test_arm.find_tool("llvm-objdump")
    preset_cpu, preset_inc, preset_defs, preset_flags = z72_test_arm._default_target_config(target)
    all_inc = list(include_dirs) + list(preset_inc)
    all_defs = [*preset_defs, *defines]
    with tempfile.TemporaryDirectory(prefix="z72-bss-") as tmp:
        obj = Path(tmp) / "unit.o"
        cmd = [
            str(clang), "--target=arm-none-eabi", f"-mcpu={preset_cpu}", "-mthumb",
            "-mfloat-abi=soft", "-Os", *preset_flags, "-fvisibility=hidden",
            "-ffreestanding", "-fno-builtin", "-fno-unwind-tables",
            "-fno-asynchronous-unwind-tables", "-fno-stack-protector",
            "-Wall", "-Wextra", "-Werror",
            *[f"-I{d}" for d in all_inc],
            *[f"-D{d}" for d in all_defs],
            "-c", str((REPO_ROOT / source).resolve()), "-o", str(obj),
        ]
        proc = subprocess.run(cmd, capture_output=True, text=True)
        if proc.returncode != 0:
            raise AssertionError(f"ARM compile failed for {source}:\n{proc.stderr}")
        hdr = subprocess.run([str(objdump), "-h", str(obj)], capture_output=True, text=True, check=True).stdout
        bss = 0
        for line in hdr.splitlines():
            parts = line.split()
            # Format: Idx Name Size VMA Type
            if len(parts) >= 3 and (parts[1] == ".bss" or parts[1].startswith(".bss.")):
                bss += int(parts[2], 16)
        return bss


UNIFIED_BITEXACT_C = r"""
/* SPDX-License-Identifier: MIT */
#include "z72_test.h"
#include "subject_af_types.h"
#include "work_buffer.h"

/* Mock work_buffer so unified_af.c compiles standalone on host. */
static unsigned char g_work_mem[512 * 1024];
int z72_buffer_acquire(struct z72_buffer *b, z72_u32 bytes, unsigned flags)
{
    (void)flags;
    if (bytes > sizeof(g_work_mem)) return 0;
    memset(b, 0, sizeof(*b));
    b->data = g_work_mem;
    return 1;
}
void z72_buffer_release(struct z72_buffer *b) { memset(b, 0, sizeof(*b)); }
int unified_af_enabled(z72_u32 bank) { (void)bank; return 1; }

#include "unified_af.c"

/* Exact original scalar reference implementations (from unfixed 6850b31). */
static void ref_add_relu_hwc(int16_t *dst, const int16_t *src, unsigned n)
{
    for (unsigned i = 0; i < n; ++i) {
        dst[i] = bird_ts_act((int)dst[i] + (int)src[i], 1);
    }
}

static void ref_up2_add_relu_hwc(int16_t *dst, const int16_t *src,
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

static void ref_unified_s8_input(const unsigned char *gray384x256, int16_t *out_s8_q9)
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

static enum z72_subject_af_model ref_class_head(const int16_t *input, enum z72_subject_af_model *verify)
{
    static const enum z72_subject_af_model models[UNI_CLASS_OUTPUTS] = {
        Z72_SUBJECT_AF_PEOPLE, Z72_SUBJECT_AF_PET, Z72_SUBJECT_AF_BIRD,
        Z72_SUBJECT_AF_VEHICLE, Z72_SUBJECT_AF_AIRCRAFT, Z72_SUBJECT_AF_LOCAL
    };
    int16_t hidden[UNI_CLASS_HIDDEN];
    for (unsigned i = 0; i < UNI_CLASS_HIDDEN; ++i) {
        int sum = class_b0[i];
        const int16_t *weights = class_w0 + i * UNI_CLASS_FEATURES;
        for (unsigned j = 0; j < UNI_CLASS_FEATURES; ++j) sum += input[j] * weights[j];
        hidden[i] = bird_ts_act((sum + 128) >> 8, 1);
    }
    int best = INT32_MIN, second = INT32_MIN, aircraft = INT32_MIN;
    unsigned index = 0;
    for (unsigned i = 0; i < UNI_CLASS_OUTPUTS; ++i) {
        int score = class_b1[i];
        const int16_t *weights = class_w1 + i * UNI_CLASS_HIDDEN;
        for (unsigned j = 0; j < UNI_CLASS_HIDDEN; ++j) score += hidden[j] * weights[j];
        if (models[i] == Z72_SUBJECT_AF_AIRCRAFT) aircraft = score;
        if (score > best) {
            second = best;
            best = score;
            index = i;
        } else if (score > second) second = score;
    }
    enum z72_subject_af_model model = models[index];
    if ((model == Z72_SUBJECT_AF_LOCAL || model == Z72_SUBJECT_AF_BIRD) &&
        best - second <= 681574 && best - aircraft <= 1572864) *verify = Z72_SUBJECT_AF_AIRCRAFT;
    return model;
}

/* Exact C simulation of the ARMv7 SIMD instruction semantics (usada8/usub8/sel, uadd16/usat16, smlad)
 * to double-check the exact arithmetic formulas used in our #ifdef __arm__ blocks! */
static uint32_t sim_usat16_13(uint32_t packed)
{
    int16_t lo = (int16_t)(packed & 0xffffu);
    int16_t hi = (int16_t)(packed >> 16);
    uint16_t slo = lo < 0 ? 0u : (lo > 8191 ? 8191u : (uint16_t)lo);
    uint16_t shi = hi < 0 ? 0u : (hi > 8191 ? 8191u : (uint16_t)hi);
    return (uint32_t)slo | ((uint32_t)shi << 16);
}

static uint32_t sim_uadd16(uint32_t a, uint32_t b)
{
    uint16_t lo = (uint16_t)((a & 0xffffu) + (b & 0xffffu));
    uint16_t hi = (uint16_t)((a >> 16) + (b >> 16));
    return (uint32_t)lo | ((uint32_t)hi << 16);
}

static int32_t sim_smlad(uint32_t a, uint32_t b, int32_t acc)
{
    int16_t a0 = (int16_t)(a & 0xffffu), a1 = (int16_t)(a >> 16);
    int16_t b0 = (int16_t)(b & 0xffffu), b1 = (int16_t)(b >> 16);
    return acc + (int32_t)a0 * (int32_t)b0 + (int32_t)a1 * (int32_t)b1;
}

Z72_TEST(test_unified_kernels_bit_exact)
{
    static _Alignas(4) unsigned char gray[UNI_IMG_W * 256u + 4u];
    static _Alignas(4) int16_t s8_ref[UNI_S8_W * UNI_S8_H * 8u];
    static _Alignas(4) int16_t s8_got[UNI_S8_W * UNI_S8_H * 8u];

    uint32_t rng = 0x12345678u;
    for (unsigned i = 0; i < sizeof(gray); ++i) {
        rng = rng * 1664525u + 1013904223u;
        gray[i] = (unsigned char)(rng >> 24);
    }
    /* Edge cells: all-0, all-255, checkerboard 0/255 */
    for (unsigned y = 0; y < 8; ++y)
        for (unsigned x = 0; x < 8; ++x) {
            gray[y * UNI_IMG_W + x] = 0;
            gray[y * UNI_IMG_W + 8 + x] = 255;
            gray[y * UNI_IMG_W + 16 + x] = ((x ^ y) & 1) ? 255 : 0;
        }

    /* Test aligned & unaligned unified_s8_input */
    ref_unified_s8_input(gray, s8_ref);
    unified_s8_input(gray, s8_got);
    Z72_ASSERT_MEM_EQ(s8_got, s8_ref, sizeof(s8_ref));

    ref_unified_s8_input(gray + 1, s8_ref);
    unified_s8_input(gray + 1, s8_got);
    Z72_ASSERT_MEM_EQ(s8_got, s8_ref, sizeof(s8_ref));

    /* Test add_relu_hwc and ARM uadd16+usat16 simulation on ReLU-range inputs [0..8191] */
    static _Alignas(4) int16_t d_ref[UNI_P5_W * UNI_P5_H * 40u];
    static _Alignas(4) int16_t d_got[UNI_P5_W * UNI_P5_H * 40u];
    static _Alignas(4) int16_t d_sim[UNI_P5_W * UNI_P5_H * 40u];
    static _Alignas(4) int16_t s_buf[UNI_P5_W * UNI_P5_H * 40u];
    for (unsigned i = 0; i < UNI_P5_W * UNI_P5_H * 40u; ++i) {
        rng = rng * 1664525u + 1013904223u;
        int16_t a = (int16_t)((rng >> 16) % 8192u);
        rng = rng * 1664525u + 1013904223u;
        int16_t b = (int16_t)((rng >> 16) % 8192u);
        d_ref[i] = d_got[i] = d_sim[i] = a;
        s_buf[i] = b;
    }
    d_ref[0] = d_got[0] = d_sim[0] = 0;    s_buf[0] = 0;
    d_ref[1] = d_got[1] = d_sim[1] = 8191; s_buf[1] = 8191;
    d_ref[2] = d_got[2] = d_sim[2] = 4096; s_buf[2] = 4095;
    d_ref[3] = d_got[3] = d_sim[3] = 4096; s_buf[3] = 4096;

    ref_add_relu_hwc(d_ref, s_buf, UNI_P5_W * UNI_P5_H * 40u);
    add_relu_hwc(d_got, s_buf, UNI_P5_W * UNI_P5_H * 40u);
    for (unsigned i = 0; i < UNI_P5_W * UNI_P5_H * 40u; i += 2u) {
        uint32_t a, b;
        memcpy(&a, s_buf + i, 4);
        memcpy(&b, d_sim + i, 4);
        uint32_t r = sim_usat16_13(sim_uadd16(b, a));
        memcpy(d_sim + i, &r, 4);
    }
    Z72_ASSERT_MEM_EQ(d_got, d_ref, sizeof(d_ref));
    Z72_ASSERT_MEM_EQ(d_sim, d_ref, sizeof(d_ref));

    /* Test up2_add_relu_hwc */
    static _Alignas(4) int16_t up_ref[UNI_P5_W * UNI_P5_H * 40u];
    static _Alignas(4) int16_t up_got[UNI_P5_W * UNI_P5_H * 40u];
    static _Alignas(4) int16_t up_src[UNI_P6_W * UNI_P6_H * 40u];
    for (unsigned i = 0; i < UNI_P5_W * UNI_P5_H * 40u; ++i) {
        rng = rng * 1664525u + 1013904223u;
        up_ref[i] = up_got[i] = (int16_t)((rng >> 16) % 8192u);
    }
    for (unsigned i = 0; i < UNI_P6_W * UNI_P6_H * 40u; ++i) {
        rng = rng * 1664525u + 1013904223u;
        up_src[i] = (int16_t)((rng >> 16) % 8192u);
    }
    ref_up2_add_relu_hwc(up_ref, up_src, UNI_P6_W, UNI_P6_H, 40u);
    up2_add_relu_hwc(up_got, up_src, UNI_P6_W, UNI_P6_H, 40u);
    Z72_ASSERT_MEM_EQ(up_got, up_ref, sizeof(up_ref));

    /* Test class_head + odd-stride (207) word-packed smlad simulation across 16 random feature vectors */
    for (int trial = 0; trial < 16; ++trial) {
        _Alignas(4) int16_t feat[UNI_CLASS_FEATURES + 1];
        for (unsigned j = 0; j < UNI_CLASS_FEATURES; ++j) {
            rng = rng * 1664525u + 1013904223u;
            feat[j] = j < 200u ? (int16_t)((rng >> 19) % 4096u) : (int16_t)(((int32_t)(rng >> 18) % 4096) - 2048);
        }
        feat[UNI_CLASS_FEATURES] = 0;

        enum z72_subject_af_model v_ref = Z72_SUBJECT_AF_LOCAL, v_got = Z72_SUBJECT_AF_LOCAL;
        enum z72_subject_af_model m_ref = ref_class_head(feat, &v_ref);
        enum z72_subject_af_model m_got = class_head(feat, &v_got);
        Z72_ASSERT_EQ((int)m_got, (int)m_ref);
        Z72_ASSERT_EQ((int)v_got, (int)v_ref);

        /* Verify exact smlad word-packed dot product for EVERY hidden row (both even & odd i!) */
        for (unsigned i = 0; i < UNI_CLASS_HIDDEN; ++i) {
            const int16_t *w = class_w0 + i * UNI_CLASS_FEATURES;
            int32_t scalar = class_b0[i];
            for (unsigned j = 0; j < UNI_CLASS_FEATURES; ++j) scalar += feat[j] * w[j];

            int32_t sim = class_b0[i];
            if (!((uintptr_t)w & 3u)) {
                for (unsigned j = 0; j < UNI_CLASS_FEATURES - 1u; j += 2u) {
                    uint32_t iv, wv;
                    memcpy(&iv, feat + j, 4);
                    memcpy(&wv, w + j, 4);
                    sim = sim_smlad(iv, wv, sim);
                }
                sim += feat[UNI_CLASS_FEATURES - 1u] * w[UNI_CLASS_FEATURES - 1u];
            } else {
                uint32_t prev;
                memcpy(&prev, w - 1, 4);
                for (unsigned j = 0; j < UNI_CLASS_FEATURES - 1u; j += 2u) {
                    uint32_t nxt, iv;
                    memcpy(&nxt, w + j + 1u, 4);
                    uint32_t wv = (prev >> 16) | (nxt << 16);
                    memcpy(&iv, feat + j, 4);
                    sim = sim_smlad(iv, wv, sim);
                    prev = nxt;
                }
                sim += feat[UNI_CLASS_FEATURES - 1u] * (int16_t)(prev >> 16);
            }
            Z72_ASSERT_EQ(sim, scalar);
        }
    }
}

int main(void)
{
    Z72_RUN(test_unified_kernels_bit_exact);
    return Z72_TEST_SUMMARY();
}
"""


class TestUnifiedSimdAndSlaveWs(unittest.TestCase):
    def test_item8a_unified_af_arm_simd_instructions(self) -> None:
        """Item 8a: unified_af.c must emit ARMv7 SIMD usada8, uadd16, usat16, and smlad per kernel."""
        res = z72_test_arm.compile_arm_object(
            "extensions/plugins/unified_af/unified_af.c",
            target="main",
            defines=("Z72_BIRD_S4",),
            extra_flags=("-fno-inline",),
            include_dirs=(
                REPO_ROOT / "extensions/plugins/unified_af",
                REPO_ROOT / "extensions/plugins/bird_af",
            ),
        )
        self.assertTrue(
            res.has_instruction(r"\busada8\b", "unified_s8_input"),
            "Item 8a: expected ARM 'usada8' in unified_s8_input()",
        )
        self.assertTrue(
            res.has_instruction(r"\buadd16\b", "add_relu_hwc") and
            res.has_instruction(r"\busat16\b", "add_relu_hwc"),
            "Item 8a: expected ARM 'uadd16' + 'usat16' in add_relu_hwc()",
        )
        self.assertTrue(
            res.has_instruction(r"\buadd16\b", "up2_add_relu_hwc") and
            res.has_instruction(r"\busat16\b", "up2_add_relu_hwc"),
            "Item 8a: expected ARM 'uadd16' + 'usat16' in up2_add_relu_hwc()",
        )
        self.assertTrue(
            res.has_instruction(r"\bsmlad\b", "class_head"),
            "Item 8a: expected ARM 'smlad' in class_head()",
        )

    def test_item8a_unified_af_bit_exact_host(self) -> None:
        """Item 8a: optimized unified_af kernels must be bit-exact with scalar reference."""
        toolchain = run_tests.detect_host_toolchain(default_arch="i686")
        with tempfile.TemporaryDirectory(prefix="z72-unified-exact-") as tmp:
            work = Path(tmp)
            test_c = work / "test_unified_exact.c"
            test_c.write_text(
                "/* z72-test: include=extensions/plugins/unified_af */\n"
                "/* z72-test: include=extensions/plugins/bird_af */\n"
                + UNIFIED_BITEXACT_C,
                encoding="utf-8",
            )
            shim_cache = (
                run_tests.WindowsUcrtShimCache(toolchain, work)
                if toolchain.kind == "llvm-ucrt"
                else None
            )
            ok, _dt, out = run_tests.run_c_test(
                test_c, toolchain, shim_cache, work, timeout=30, arch_override="i686"
            )
            self.assertTrue(ok, f"unified_af bit-exact test failed:\n{out}")

    def test_item8b_slave_ml_workspaces_unified_bss_savings(self) -> None:
        """Item 8b: unifying the 5 mutually-exclusive Slave ML workspaces saves ~1.0 MiB Slave BSS."""
        models = (
            ("extensions/sdk/core/subject_af_slave.c", ()),
            ("extensions/plugins/people_af/slave.c", (REPO_ROOT / "extensions/plugins/people_af", REPO_ROOT / "extensions/plugins/bird_af")),
            ("extensions/plugins/aircraft_af/detector.c", (REPO_ROOT / "extensions/plugins/aircraft_af", REPO_ROOT / "extensions/plugins/bird_af")),
            ("extensions/plugins/vehicle_af/detect.c", (REPO_ROOT / "extensions/plugins/vehicle_af", REPO_ROOT / "extensions/plugins/bird_af")),
            ("extensions/plugins/bird_af/slave.c", (REPO_ROOT / "extensions/plugins/bird_af",)),
            ("extensions/plugins/pet_af/head.c", (REPO_ROOT / "extensions/plugins/pet_af", REPO_ROOT / "extensions/plugins/bird_af")),
        )
        per_unit = {}
        for src, incs in models:
            per_unit[src] = _compile_arm_bss_bytes(
                src, target="slave", include_dirs=incs, defines=("Z72_BIRD_S4",),
            )
        total_bss = sum(per_unit.values())
        # Unfixed: subject_af_slave (~98 KiB mailbox) + people (384 KiB) + aircraft (288 KiB) +
        #          vehicle (288 KiB) + bird (213 KiB) + pet (213 KiB) = ~1,518 KiB (~1,554,000 B)!
        # Fixed:   subject_af_slave (~98 KiB mailbox + 384 KiB shared union) + tiny per-model state (<1 KiB)
        #          = ~493 KiB (~505,000 B) -> saving >= 1,000,000 bytes (~1.0 MiB)!
        self.assertLessEqual(
            total_bss, 550_000,
            f"Item 8b: Slave ML workspace BSS not unified! total={total_bss:,} B; breakdown={per_unit}",
        )
        # None of the 5 individual model objects should allocate a large private workspace in Slave build.
        for src, _ in models[1:]:
            self.assertLessEqual(
                per_unit[src], 4096,
                f"Item 8b: {src} still allocates {per_unit[src]:,} B private BSS on Slave!",
            )

    def test_item8b_slave_ws_busy_guard_protects_shared_union(self) -> None:
        """Item 8b safety: subject_af_slave.c must check z72_subject_af_slave_ws_busy before running any model."""
        src = (REPO_ROOT / "extensions/sdk/core/subject_af_slave.c").read_text(encoding="utf-8")
        self.assertIn(
            "z72_subject_af_slave_ws_busy", src,
            "Item 8b safety: subject_af_slave.c must guard shared workspace against timed-out People Core-1 helper",
        )


if __name__ == "__main__":
    unittest.main()
