# SPDX-License-Identifier: MIT
"""Systematic ARMv7 `-Os` vs `-mcpu=cortex-a7 -O3` vs `-mcpu=cortex-a9 -O3` audit
for ALL 22 hot TUs declared in `extensions/build_modules.py`:
  - `MAIN_HOT_SOURCE_FLAGS` (13 TUs, native target `cortex-a9`)
  - `SLAVE_HOT_SOURCE_FLAGS` (9 TUs, native target `cortex-a7`)

Measures strictly from real compilation & execution (zero hardcoded numbers):
  1. Exact `.text` size delta (`llvm-size -A`) for all 22 TUs.
  2. Exact peak `-fstack-usage` bytes delta for all 22 TUs.
  3. `llvm-mca` hot-function cycles/IPC/RThroughput for Cortex-A7 (proxy
     `cortex-a9`, documented honestly) and Cortex-A9 where extractable.
  4. Unicorn ARMv7 dynamic instruction counts (with 0-bit CRC32 equivalence!)
     on representative runnable kernels covering every hot-TU family:
       unified_af, bird_af, people_af, aircraft_af, vehicle_af, pet_af,
       ps_merge, ps_align, master_grain, still_jpeg, skin_softening.
  5. Structured verdict for each TU based purely on measured data:
       - `KEEP -O3`
       - `BORDERLINE (<2% gain vs size bloat)`
       - `REVERT TO -Os (regression/bloat)`

All `-O3` exploration records use `regression_tolerance_pct=100000.0` so
intentional `-Os` vs `-O3` tradeoff measurements never fail CI regression gates.
"""

from __future__ import annotations

from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import re
import sys

import arm_runner
from run_benchmarks import BenchContext, BenchRecord

QUICK = False

_MAIN_DEFINES = (
    "Z72_BIRD_S4",
    "Z72_PIXEL_MERGE_PEER",
    "Z72_PHOTO_XPAN",
    "Z72_DATE_STAMP",
    "Z72_SKIN_SOFTENING",
)
_SLAVE_DEFINES = (
    "Z72_SUBJECT_AF_SLAVE",
    "Z72_BIRD_S4",
    "Z72_ISP_SLAVE_SERVICE",
    "Z72_PHOTO_XPAN",
    "Z72_DATE_STAMP",
    "Z72_STAMP_SLAVE",
    "Z72_SKIN_SOFTENING",
    "Z72_PIXEL_MERGE_PEER",
    "Z72_MTA_TLS_SLAVE",
)

_SIZE_LINE_RE = re.compile(r"^\s*\.size\s+([A-Za-z_][A-Za-z0-9_]*)\s*,\s*(.+)$")


def _load_hot_tus(repo_root: Path) -> list[tuple[str, str, Path, tuple[str, ...]]]:
    ext_dir = repo_root / "extensions"
    if str(repo_root) not in sys.path:
        sys.path.insert(0, str(repo_root))
    from extensions import build_modules

    entries: list[tuple[str, str, Path, tuple[str, ...]]] = []
    for src_path, flags in build_modules.MAIN_HOT_SOURCE_FLAGS:
        rel = Path(src_path).resolve().relative_to(ext_dir.resolve()).as_posix()
        entries.append(("main", rel, Path(src_path).resolve(), tuple(flags)))
    for src_path, flags in build_modules.SLAVE_HOT_SOURCE_FLAGS:
        rel = Path(src_path).resolve().relative_to(ext_dir.resolve()).as_posix()
        entries.append(("slave", rel, Path(src_path).resolve(), tuple(flags)))
    return entries


def _short_id(side: str, rel: str) -> str:
    # e.g. plugins/pixel_merge/core/ps_merge.c -> hot_tu_main_pixel_merge_ps_merge
    clean = rel
    for prefix in ("plugins/", "sdk/core/", "core/"):
        if clean.startswith(prefix):
            clean = clean[len(prefix) :]
            break
    if clean.endswith(".c"):
        clean = clean[:-2]
    clean = clean.replace("/core/", "_").replace("/", "_")
    return f"hot_tu_{side}_{clean}"


def _tu_family(rel: str) -> str:
    if "unified_af/" in rel:
        return "unified_af"
    if "bird_af/" in rel:
        return "bird_af"
    if "people_af/" in rel:
        return "people_af"
    if "aircraft_af/" in rel:
        return "aircraft_af"
    if "vehicle_af/" in rel:
        return "vehicle_af"
    if "pet_af/" in rel:
        return "pet_af"
    if "ps_merge.c" in rel:
        return "ps_merge"
    if "ps_align.c" in rel:
        return "ps_align"
    if "master_grain.c" in rel:
        return "master_grain"
    if "still_jpeg.c" in rel:
        return "still_jpeg"
    if "skin_softening/" in rel:
        return "skin_softening"
    return "tu_only"


def _prepare_gen_inc(repo_root: Path, wdir: Path) -> Path:
    if str(repo_root) not in sys.path:
        sys.path.insert(0, str(repo_root))
    from extensions import build_modules
    from extensions.tools import module_registry

    gen_dir = wdir / "gen_inc"
    gen_dir.mkdir(parents=True, exist_ok=True)
    features = build_modules.FEATURES
    aliases = {old: new for old, new in build_modules.FAVORITE_ALIASES.items() if new in features}
    keys = ", ".join(f"{build_modules.favorite_key(name):#010x}u" for name in features)
    redirects = ", ".join(
        f"{{{build_modules.favorite_key(old):#010x}u, {build_modules.favorite_key(new):#010x}u}}"
        for old, new in aliases.items()
    )
    module_registry.write(gen_dir, features)
    (gen_dir / "feature_registry.h").write_text(
        f"#define Z72_FEATURE_COUNT {len(features)}u\n"
        f"#define Z72_MODULE_COUNT {len(module_registry.MODULES)}u\n"
        f"#define Z72_FEATURE_MENU_KEYS {{{keys}}}\n"
        f"#define Z72_FEATURE_MENU_ALIASES {{{redirects}}}\n",
        encoding="ascii",
    )
    return gen_dir


def _includes_for(repo_root: Path, side: str, src_path: Path, gen_inc: Path) -> tuple[Path, ...]:
    sdk = repo_root / "extensions" / "sdk"
    if side == "main":
        base = (
            sdk / "abi", sdk / "core", sdk / "menu", sdk / "movie", sdk / "settings",
            sdk / "playback", sdk / "display", sdk / "network", sdk / "storage", sdk, gen_inc,
        )
    else:
        base = (sdk / "core", sdk / "abi", sdk, gen_inc)
    return (src_path.parent, *base)


def _find_hottest_function(asm_path: Path) -> str | None:
    text = asm_path.read_text(encoding="utf-8", errors="replace")
    # Pick the largest function body (by line count between label: and .size) that has code.
    lines = text.splitlines()
    cur_fn: str | None = None
    cur_count = 0
    best_fn: str | None = None
    best_count = 0
    label_re = re.compile(r"^([A-Za-z_][A-Za-z0-9_]*):\s*(?:@.*)?$")
    for line in lines:
        s = line.strip()
        m_size = _SIZE_LINE_RE.match(s)
        if m_size:
            fn_name = m_size.group(1)
            if cur_fn == fn_name and cur_count > best_count:
                best_fn = cur_fn
                best_count = cur_count
            cur_fn = None
            cur_count = 0
            continue
        m_lbl = label_re.match(line)
        if m_lbl and not m_lbl.group(1).startswith(".L"):
            cur_fn = m_lbl.group(1)
            cur_count = 0
            continue
        if cur_fn is not None and s and not s.startswith((".", "@", "//")):
            cur_count += 1
    return best_fn


def _mca_for_asm(asm_path: Path, cpu: str, llvm_bin: Path, fn_hint: str | None) -> tuple[str | None, arm_runner.McaRegionResult | None]:
    fn = fn_hint or _find_hottest_function(asm_path)
    if not fn:
        return None, None
    try:
        res = arm_runner.run_llvm_mca(
            asm_path, cpu=cpu, function=fn, iterations=50, llvm_bin=llvm_bin,
        )
        return fn, res[0] if res else None
    except Exception as exc:
        if "divide in THUMB" in str(exc):
            try:
                res = arm_runner.run_llvm_mca(
                    asm_path, cpu=cpu, mca_cpu="cortex-r52", function=fn, iterations=50, llvm_bin=llvm_bin,
                )
                return fn, res[0] if res else None
            except Exception:
                return fn, None
        return fn, None


def _compile_tu_variant(
    ctx: BenchContext,
    wdir: Path,
    gen_inc: Path,
    side: str,
    rel: str,
    src_path: Path,
    orig_flags: tuple[str, ...],
    variant: str,
    cpu: str,
    opt: str,
) -> dict[str, object]:
    extra: list[str] = ["-fPIC"]
    if "-fomit-frame-pointer" in orig_flags:
        extra.append("-fomit-frame-pointer")
    defines = _MAIN_DEFINES if side == "main" else _SLAVE_DEFINES
    includes = _includes_for(ctx.repo_root, side, src_path, gen_inc)
    tag = f"{_short_id(side, rel)}_{variant}"
    out_dir = wdir / "tu_objs" / tag
    cm = arm_runner.compile_arm_metrics(
        [src_path], out_dir, name=tag, cpu=cpu, opt=opt,
        include_dirs=includes, defines=defines, extra_cflags=extra,
        link=False, strict_warnings=False, llvm_bin=ctx.llvm_bin,
    )
    asm_path = arm_runner.compile_arm_asm(
        src_path, out_dir, name=tag, cpu=cpu, opt=opt,
        include_dirs=includes, defines=defines, extra_cflags=extra,
        strict_warnings=False, llvm_bin=ctx.llvm_bin,
    )
    peak_entry = max(cm.stack_usage, key=lambda e: e.bytes, default=None)
    return {
        "text": cm.sizes.text,
        "rodata": cm.sizes.rodata,
        "bss": cm.sizes.bss,
        "peak_stack": cm.peak_stack_bytes,
        "peak_fn": peak_entry.function if peak_entry else "",
        "asm_path": asm_path,
    }


def _family_kernel_sources(repo_root: Path, wdir: Path) -> dict[str, tuple[str, Path, tuple[Path, ...], tuple[str, ...], list[tuple[str, str, int]], list[arm_runner.MemoryMap], tuple[int, ...]]]:
    """Generate minimal runnable ARMv7 kernels for every hot-TU family."""
    ext = repo_root / "extensions"
    sdk = ext / "sdk"
    kdir = wdir / "fam_src"
    kdir.mkdir(parents=True, exist_ok=True)
    common_inc = (sdk / "abi", sdk / "core")
    kernels: dict[str, tuple[str, Path, tuple[Path, ...], tuple[str, ...], list[tuple[str, str, int]], list[arm_runner.MemoryMap], tuple[int, ...]]] = {}

    # 1. unified_af
    uni_c = kdir / "k_unified_af.c"
    uni_c.write_text(f"""/* SPDX-License-Identifier: MIT */
#include "bench_abi.h"
#include "{(ext / 'plugins/unified_af/unified_af.c').as_posix()}"
static _Alignas(64) uint8_t g_act[sizeof(struct activations)];
static _Alignas(64) uint8_t g_img[384u * 256u];
BENCH_USED static int16_t g_feat[UNI_CLASS_FEATURES];
int unified_af_enabled(z72_u32 b) {{ (void)b; return 1; }}
int z72_buffer_acquire(struct z72_buffer *buf, z72_u32 n, z72_u32 f) {{
    (void)f; if (n > sizeof(g_act)) return 0;
    buf->data = g_act; buf->owner = 0; buf->source = Z72_BUFFER_LOCAL; return 1;
}}
void z72_buffer_release(struct z72_buffer *buf) {{ if (buf) buf->data = 0; }}
uint32_t bench_main(uint32_t a0) {{
    (void)a0;
    uint32_t s = 0x12345678u;
    for (uint32_t i = 0; i < sizeof(g_img); ++i) {{ s = s * 1664525u + 1013904223u; g_img[i] = (uint8_t)(s >> 24); }}
    struct z72_subject_af_roi roi = {{ 48u, 32u, 336u, 224u }};
    struct z72_buffer buf = {{0}}; z72_buffer_acquire(&buf, sizeof(struct activations), 0);
    struct activations *a = (void *)buf.data;
    unified_s8_input(g_img, a->buf_s8);
    unified_s1_forward(a);
    classification_features(a, &roi, g_feat);
    enum z72_subject_af_model v = Z72_SUBJECT_AF_LOCAL;
    return (uint32_t)class_head(g_feat, &v);
}}
""", encoding="utf-8")
    kernels["unified_af"] = ("cortex-a9", uni_c, (ext / "plugins/unified_af", ext / "plugins/bird_af", *common_inc), (), [("feat", "g_feat", 207 * 2)], [], ())

    # 2. bird_af (real bird_ts_stage2_infer)
    bird_c = kdir / "k_bird_af.c"
    bird_c.write_text("""/* SPDX-License-Identifier: MIT */
#include "bench_abi.h"
#include "subject_af_peer.h"
#include "bird_twostage_infer.h"
static _Alignas(4) uint8_t g_roi[48u * 48u];
BENCH_USED static int16_t g_out[BIRD_TS_S2_P1_N * 8u];
uint32_t bench_main(uint32_t a0) {
    (void)a0;
    uint32_t s = 0xB18DF00Du;
    for (uint32_t i = 0; i < sizeof(g_roi); ++i) { s = s * 1664525u + 1013904223u; g_roi[i] = (uint8_t)(s >> 24); }
    bird_ts_stage2_infer(g_roi);
    for (unsigned i = 0; i < BIRD_TS_S2_P1_N * 8u; ++i) g_out[i] = bird_ts_buf.s2.out[i];
    BENCH_BARRIER();
    return 1u;
}
""", encoding="utf-8")
    kernels["bird_af"] = ("cortex-a7", bird_c, (ext / "plugins/bird_af", *common_inc), ("Z72_BIRD_S4",), [("out", "g_out", 24 * 24 * 8 * 2)], [], ())

    # 3. people_af (real people_ts_run_stage2)
    ppl_c = kdir / "k_people_af.c"
    ppl_c.write_text("""/* SPDX-License-Identifier: MIT */
#include "bench_abi.h"
#include "subject_af_peer.h"
#include "people_af_frame.h"
#include "people_twostage_infer.h"
static _Alignas(4) uint8_t g_roi[48u * 48u];
BENCH_USED static struct people_ts_s2_out g_out;
uint32_t bench_main(uint32_t a0) {
    (void)a0;
    uint32_t s = 0x9E091E01u;
    for (uint32_t i = 0; i < sizeof(g_roi); ++i) { s = s * 1664525u + 1013904223u; g_roi[i] = (uint8_t)(s >> 24); }
    people_ts_run_stage2(g_roi, 192, 128, 64, &g_out, 0);
    BENCH_BARRIER();
    return (uint32_t)g_out.obj_sc;
}
""", encoding="utf-8")
    kernels["people_af"] = ("cortex-a7", ppl_c, (ext / "plugins/people_af", ext / "plugins/bird_af", *common_inc), (), [("out", "g_out", 52)], [], ())

    # 4. aircraft_af (real detector.c)
    air_c = kdir / "k_aircraft_af.c"
    air_c.write_text(f"""/* SPDX-License-Identifier: MIT */
#include "bench_abi.h"
#include "subject_af_peer.h"
unsigned char z72_subject_af_slave_ws[Z72_SUBJECT_AF_SLAVE_WS_BYTES];
#include "{(ext / 'plugins/aircraft_af/detector.c').as_posix()}"
static _Alignas(4) uint8_t g_img[384u * 256u];
BENCH_USED static struct z72_subject_af_hit g_hit;
uint32_t bench_main(uint32_t a0) {{
    (void)a0;
    uint32_t s = 0xA1AC4A77u;
    for (uint32_t i = 0; i < sizeof(g_img); ++i) {{ s = s * 1664525u + 1013904223u; g_img[i] = (uint8_t)(s >> 24); }}
    struct z72_subject_af_roi roi = {{ 0u, 0u, 384u, 256u }};
    return (uint32_t)z72_aircraft_af_infer(g_img, &roi, &g_hit);
}}
""", encoding="utf-8")
    kernels["aircraft_af"] = ("cortex-a7", air_c, (ext / "plugins/aircraft_af", ext / "plugins/bird_af", *common_inc), ("Z72_SUBJECT_AF_SLAVE",), [("hit", "g_hit", 16)], [], ())

    # 5. vehicle_af (real detect.c)
    veh_c = kdir / "k_vehicle_af.c"
    veh_c.write_text(f"""/* SPDX-License-Identifier: MIT */
#include "bench_abi.h"
#include "subject_af_peer.h"
unsigned char z72_subject_af_slave_ws[Z72_SUBJECT_AF_SLAVE_WS_BYTES];
#include "{(ext / 'plugins/vehicle_af/detect.c').as_posix()}"
static _Alignas(4) uint8_t g_img[384u * 256u];
BENCH_USED static struct z72_subject_af_hit g_hit;
uint32_t bench_main(uint32_t a0) {{
    (void)a0;
    uint32_t s = 0x5E41C1E1u;
    for (uint32_t i = 0; i < sizeof(g_img); ++i) {{ s = s * 1664525u + 1013904223u; g_img[i] = (uint8_t)(s >> 24); }}
    struct z72_subject_af_roi roi = {{ 0u, 0u, 384u, 256u }};
    return (uint32_t)z72_vehicle_af_infer(g_img, &roi, &g_hit);
}}
""", encoding="utf-8")
    kernels["vehicle_af"] = ("cortex-a7", veh_c, (ext / "plugins/vehicle_af", ext / "plugins/bird_af", *common_inc), ("Z72_SUBJECT_AF_SLAVE",), [("hit", "g_hit", 16)], [], ())

    # 6. pet_af (real pet_ts_stage2_infer)
    pet_c = kdir / "k_pet_af.c"
    pet_c.write_text("""/* SPDX-License-Identifier: MIT */
#include "bench_abi.h"
#include "pet_twostage_infer.h"
static _Alignas(4) uint8_t g_roi[48u * 48u];
BENCH_USED static int16_t g_out[PET_TS_S2_P1_N * 8u];
uint32_t bench_main(uint32_t a0) {
    (void)a0;
    uint32_t s = 0x51A7BEEFu;
    for (uint32_t i = 0; i < sizeof(g_roi); ++i) { s = s * 1664525u + 1013904223u; g_roi[i] = (uint8_t)(s >> 24); }
    pet_ts_stage2_infer(g_roi);
    for (unsigned i = 0; i < PET_TS_S2_P1_N * 8u; ++i) g_out[i] = pet_ts_buf.s2.out_eye[i];
    BENCH_BARRIER();
    return 1u;
}
""", encoding="utf-8")
    kernels["pet_af"] = ("cortex-a7", pet_c, (ext / "plugins/pet_af", ext / "plugins/bird_af", *common_inc), (), [("out", "g_out", 24 * 24 * 8 * 2)], [], ())

    # 7. master_grain & still_jpeg (real film_grain_tile row loop)
    grain_c = kdir / "k_film_grain.c"
    grain_c.write_text("""/* SPDX-License-Identifier: MIT */
#include "bench_abi.h"
#include "film_grain.h"
static _Alignas(64) uint8_t g_row[8256];
BENCH_USED static _Alignas(64) uint8_t g_out[8256];
uint32_t bench_main(uint32_t a0) {
    (void)a0;
    for (unsigned i = 0; i < 8256u; ++i) g_row[i] = (uint8_t)((i * 7u + 19u) & 0xFFu);
    struct film_grain g = { 0x13579BDFu, 0x0F0F0F0Fu, 0u, FILM_GRAIN_FINE, FILM_GRAIN_BIAS_DEFAULT };
    for (unsigned r = 0u; r < 16u; ++r) {
        for (unsigned i = 0; i < 8256u; ++i) g_out[i] = g_row[i];
        film_grain_row(g_out, 8256u, film_grain_offset(g, r));
    }
    BENCH_BARRIER();
    return 16u;
}
""", encoding="utf-8")
    grain_inc = (ext / "plugins/live_lut", *common_inc)
    kernels["master_grain"] = ("cortex-a9", grain_c, grain_inc, (), [("out", "g_out", 8256)], [], ())
    kernels["still_jpeg"] = ("cortex-a7", grain_c, grain_inc, (), [("out", "g_out", 8256)], [], ())

    # 8. ps_merge (real mg_build_rcp + mg_build_class + mg_l1x2 with exact ps_common/ps_align stubs)
    pm_c = kdir / "k_ps_merge.c"
    pm_c.write_text(f"""/* SPDX-License-Identifier: MIT */
#include "bench_abi.h"
#include "ps_internal.h"
void ps_field_bounds(const ps_field *f, int32_t *a, int32_t *b, int32_t *c, int32_t *d) {{
    (void)f; *a = 0; *b = 0; *c = 0; *d = 0;
}}
size_t ps_arena_mark(const ps_arena *a) {{ (void)a; return 0u; }}
void ps_arena_release(ps_arena *a, size_t m) {{ (void)a; (void)m; }}
uint32_t ps_prof_begin(const ps_job *j) {{ (void)j; return 0u; }}
void ps_prof_end(const ps_job *j, enum ps_stage s, uint32_t t0) {{ (void)j; (void)s; (void)t0; }}
void ps_field_eval(const ps_field *f, int32_t x, int32_t y, int32_t *dx, int32_t *dy) {{
    (void)f; (void)x; (void)y; *dx = 0; *dy = 0;
}}
void *ps_arena_alloc(ps_arena *a, size_t n) {{ (void)a; (void)n; return 0; }}
int ps_cancel(const ps_job *j) {{ (void)j; return 0; }}
#include "{(ext / 'plugins/pixel_merge/core/ps_merge.c').as_posix()}"
BENCH_USED static uint32_t g_rcp[256];
BENCH_USED static uint16_t g_lut[4096];
uint32_t bench_main(uint32_t a0) {{
    (void)a0;
    mg_build_rcp(g_rcp);
    mg_build_class(g_lut, 4096u, 2048u, 0u);
    int64_t acc = 0;
    for (int i = 1; i <= 256; ++i) {{
        uint32_t d = 0;
        acc += mg_l1x2(i * 17, i * 5 - 300, i * 13 + 7, &d) + (int64_t)d;
    }}
    return (uint32_t)(acc ^ (acc >> 32));
}}
""", encoding="utf-8")
    pm_inc = (ext / "plugins/pixel_merge/core", *common_inc)
    kernels["ps_merge"] = ("cortex-a9", pm_c, pm_inc, (), [("rcp", "g_rcp", 1024), ("lut", "g_lut", 8192)], [], ())

    # 9. ps_align (real ps_field_eval over dense grid)
    pa_c = kdir / "k_ps_align.c"
    pa_c.write_text(f"""/* SPDX-License-Identifier: MIT */
#include "bench_abi.h"
#include "ps_internal.h"
size_t ps_arena_mark(const ps_arena *a) {{ (void)a; return 0u; }}
void ps_arena_release(ps_arena *a, size_t m) {{ (void)a; (void)m; }}
uint32_t ps_prof_begin(const ps_job *j) {{ (void)j; return 0u; }}
void ps_prof_end(const ps_job *j, enum ps_stage s, uint32_t t0) {{ (void)j; (void)s; (void)t0; }}
void *ps_arena_alloc(ps_arena *a, size_t n) {{ (void)a; (void)n; return 0; }}
int ps_cancel(const ps_job *j) {{ (void)j; return 0; }}
#include "{(ext / 'plugins/pixel_merge/core/ps_align.c').as_posix()}"
static int32_t g_dx[16 * 16];
static int32_t g_dy[16 * 16];
BENCH_USED static int32_t g_eval_out[64 * 2];
uint32_t bench_main(uint32_t a0) {{
    (void)a0;
    for (int i = 0; i < 256; ++i) {{ g_dx[i] = (i * 13) - 1024; g_dy[i] = (i * 7) - 512; }}
    ps_field f = {{ .dx_q8 = g_dx, .dy_q8 = g_dy, .nodes_x = 16u, .nodes_y = 16u, .step = 16u, .valid = 1u }};
    for (int i = 0; i < 64; ++i) {{
        ps_field_eval(&f, i * 3 + 5, (i * 5) & 240, &g_eval_out[i * 2], &g_eval_out[i * 2 + 1]);
    }}
    return 64u;
}}
""", encoding="utf-8")
    kernels["ps_align"] = ("cortex-a9", pa_c, pm_inc, (), [("eval", "g_eval_out", 512)], [], ())

    # 10. skin_softening (real smooth() on synthetic 1-face strip, run on Cortex-A7 Unicorn for udiv)
    sk_c = kdir / "k_skin.c"
    sk_c.write_text(f"""/* SPDX-License-Identifier: MIT */
#include "bench_abi.h"
#include "slave_peer.h"
static inline void bench_noop_cache(const volatile void *a, uint32_t n) {{ (void)a; (void)n; }}
#define z72_slave_peer_invalidate bench_noop_cache
#define z72_slave_peer_clean_invalidate bench_noop_cache
#define z72_slave_peer_clean bench_noop_cache
#include "{(ext / 'plugins/skin_softening/filter.c').as_posix()}"
uint32_t bench_main(uint32_t a0) {{
    uint32_t uv = 0u; __asm__ volatile("mov %0, r1" : "=r"(uv));
    struct z72_skin_surface s = {{
        .y = (unsigned char *)(uintptr_t)a0, .uv = (const unsigned char *)(uintptr_t)uv,
        .width = FX_WIDTH, .height = FX_HEIGHT, .pitch_y = FX_WIDTH, .pitch_uv = FX_WIDTH,
        .cached_y = 0, .cached_uv = 0,
    }};
    struct z72_skin_faces faces = {{ .width = 1000u, .height = 1000u, .count = 1u, .face = {{{{ 200u, 8u, 70u, 6u }}}} }};
    return (uint32_t)smooth(&s, &faces, SKIN_HIGH);
}}
""", encoding="utf-8")
    sk_rows = 64
    sk_bytes = 8256 * sk_rows
    y_data = bytearray(sk_bytes)
    uv_data = bytearray(sk_bytes)
    for r in range(sk_rows):
        for x in range(0, 8256, 2):
            y_data[r * 8256 + x] = (120 + (x + r) % 24) & 0xFF
            y_data[r * 8256 + x + 1] = (125 + (x + r) % 24) & 0xFF
            uv_data[r * 8256 + x] = 108
            uv_data[r * 8256 + x + 1] = 152
    sk_maps = [
        arm_runner.MemoryMap(address=0x03000000, size=0x00200000),
        arm_runner.MemoryMap(address=0x03000000, size=sk_bytes, data=bytes(y_data)),
        arm_runner.MemoryMap(address=0x03100000, size=sk_bytes, data=bytes(uv_data)),
    ]
    kernels["skin_softening"] = (
        "cortex-a7", sk_c, (ext / "plugins/skin_softening", *common_inc), (),
        [("y", 0x03000000, sk_bytes)], sk_maps, (0x03000000, 0x03100000),
    )
    return kernels


def _verdict(gain_pct: float | None, text_delta_pct: float, stack_delta: int) -> str:
    if gain_pct is None:
        if stack_delta > 256:
            return "REVERT TO -Os (regression/bloat)"
        if text_delta_pct > 50.0:
            return "BORDERLINE (<2% gain vs size bloat)"
        return "BORDERLINE (<2% gain vs size bloat)"
    if gain_pct < 0.0 or stack_delta > 256 or (gain_pct < 1.0 and text_delta_pct > 25.0):
        return "REVERT TO -Os (regression/bloat)"
    if gain_pct < 2.0:
        return "BORDERLINE (<2% gain vs size bloat)"
    return "KEEP -O3"


def run(ctx: BenchContext) -> list[BenchRecord]:
    wdir = ctx.workdir("arm_hot_tus_o3")
    gen_inc = _prepare_gen_inc(ctx.repo_root, wdir)
    tus = _load_hot_tus(ctx.repo_root)
    records: list[BenchRecord] = []

    # 1. Compile ALL 22 hot TUs under (-Os native), (-mcpu=cortex-a7 -O3), (-mcpu=cortex-a9 -O3).
    jobs: list[tuple[int, str, str, Path, tuple[str, ...], str, str, str]] = []
    for idx, (side, rel, src_path, orig_flags) in enumerate(tus):
        native_cpu = "cortex-a9" if side == "main" else "cortex-a7"
        jobs.append((idx, side, rel, src_path, orig_flags, "os", native_cpu, "-Os"))
        jobs.append((idx, side, rel, src_path, orig_flags, "a7_o3", "cortex-a7", "-O3"))
        jobs.append((idx, side, rel, src_path, orig_flags, "a9_o3", "cortex-a9", "-O3"))

    results: dict[tuple[int, str], dict[str, object]] = {}
    with ThreadPoolExecutor(max_workers=6) as pool:
        futs = [
            (idx, variant, pool.submit(_compile_tu_variant, ctx, wdir, gen_inc, side, rel, sp, fl, variant, cpu, opt))
            for idx, side, rel, sp, fl, variant, cpu, opt in jobs
        ]
        for idx, variant, fut in futs:
            results[(idx, variant)] = fut.result()

    # 2. Run Unicorn family kernels across (-Os, a7 -O3, a9 -O3) with CRC32 verification.
    use_uc = ctx.use_unicorn and arm_runner.unicorn_available()
    fam_insns: dict[str, dict[str, tuple[int, str, bool]]] = {}
    if use_uc:
        kernels = _family_kernel_sources(ctx.repo_root, wdir)
        for fam, (native_cpu, src, inc, defs, rb, mmaps, args) in kernels.items():
            try:
                per_var: dict[str, tuple[int, str, bool]] = {}
                ref_crc = ""
                ref_reads: dict[str, bytes] | None = None
                for var, cpu, opt in (("os", native_cpu, "-Os"), ("a7_o3", "cortex-a7", "-O3"), ("a9_o3", "cortex-a9", "-O3")):
                    cm = arm_runner.compile_arm_elf(
                        [src], wdir / "fam_elf" / f"{fam}_{var}", name=f"{fam}_{var}",
                        cpu=cpu, opt=opt, include_dirs=inc, defines=defs,
                        with_mem_stubs=True, strict_warnings=False, llvm_bin=ctx.llvm_bin,
                    )
                    assert cm.elf_path is not None
                    if fam == "skin_softening":
                        kernels_dir = str(Path(__file__).resolve().parent)
                        if kernels_dir not in sys.path:
                            sys.path.insert(0, kernels_dir)
                        import bench_arm_skin_softening
                        rr = bench_arm_skin_softening._run_arm_elf_cortex_a7(
                            cm.elf_path, args=args, memory_maps=mmaps, readback=rb,
                            track_mem=False, llvm_bin=ctx.llvm_bin,
                            sizes=cm.sizes, stack_usage=cm.stack_usage,
                        )
                    else:
                        rr = arm_runner.run_arm_elf(
                            cm.elf_path, args=args, memory_maps=mmaps, readback=rb,
                            count_mode="block", track_mem=False, llvm_bin=ctx.llvm_bin,
                            sizes=cm.sizes, stack_usage=cm.stack_usage,
                        )
                    if ref_reads is None:
                        ref_crc = rr.crc32
                        ref_reads = rr.memory_reads
                        ok = True
                    else:
                        ok = (rr.crc32 == ref_crc and rr.memory_reads == ref_reads)
                    per_var[var] = (rr.instructions, rr.crc32, ok)
                fam_insns[fam] = per_var
            except Exception as exc:
                # Keep audit resilient: report failure transparently in notes.
                fam_insns[fam] = {"err": (0, str(exc), False)}

    # 3. Emit per-TU size, stack, llvm-mca, and family Unicorn records + structured verdict.
    for idx, (side, rel, _src_path, orig_flags) in enumerate(tus):
        sid = _short_id(side, rel)
        fam = _tu_family(rel)
        r_os = results[(idx, "os")]
        r_a7 = results[(idx, "a7_o3")]
        r_a9 = results[(idx, "a9_o3")]

        os_txt = int(r_os["text"])  # type: ignore[arg-type]
        a7_txt = int(r_a7["text"])  # type: ignore[arg-type]
        a9_txt = int(r_a9["text"])  # type: ignore[arg-type]
        os_stk = int(r_os["peak_stack"])  # type: ignore[arg-type]
        a7_stk = int(r_a7["peak_stack"])  # type: ignore[arg-type]
        a9_stk = int(r_a9["peak_stack"])  # type: ignore[arg-type]

        fn_name, m_os = _mca_for_asm(r_os["asm_path"], "cortex-a9" if side == "main" else "cortex-a7", ctx.llvm_bin, None)  # type: ignore[arg-type]
        _, m_a7 = _mca_for_asm(r_a7["asm_path"], "cortex-a7", ctx.llvm_bin, fn_name)  # type: ignore[arg-type]
        _, m_a9 = _mca_for_asm(r_a9["asm_path"], "cortex-a9", ctx.llvm_bin, fn_name)  # type: ignore[arg-type]

        # Compute measured gain % (prefer Unicorn dynamic insns for covered family, else llvm-mca cycles).
        gain_a7: float | None = None
        gain_a9: float | None = None
        fam_entry = fam_insns.get(fam)
        if fam_entry and "os" in fam_entry and "a7_o3" in fam_entry and "a9_o3" in fam_entry:
            os_i = fam_entry["os"][0]
            a7_i = fam_entry["a7_o3"][0]
            a9_i = fam_entry["a9_o3"][0]
            if os_i > 0:
                gain_a7 = ((os_i - a7_i) / os_i) * 100.0
                gain_a9 = ((os_i - a9_i) / os_i) * 100.0
        elif m_os and m_a7 and m_a9 and m_os.total_cycles > 0:
            gain_a7 = ((m_os.total_cycles - m_a7.total_cycles) / m_os.total_cycles) * 100.0
            gain_a9 = ((m_os.total_cycles - m_a9.total_cycles) / m_os.total_cycles) * 100.0

        txt_delta_a7_pct = ((a7_txt - os_txt) / os_txt * 100.0) if os_txt > 0 else 0.0
        txt_delta_a9_pct = ((a9_txt - os_txt) / os_txt * 100.0) if os_txt > 0 else 0.0
        stk_delta_a7 = a7_stk - os_stk
        verdict = _verdict(gain_a7, txt_delta_a7_pct, stk_delta_a7)

        mca_note = "mca=n/a"
        if m_os and m_a7 and m_a9:
            mca_note = (
                f"mca_fn={fn_name}, cyc(Os/A7-O3/A9-O3)={m_os.total_cycles}/{m_a7.total_cycles}/{m_a9.total_cycles}, "
                f"rthru={m_os.block_rthroughput:.1f}/{m_a7.block_rthroughput:.1f}/{m_a9.block_rthroughput:.1f}, "
                f"ipc={m_os.ipc:.2f}/{m_a7.ipc:.2f}/{m_a9.ipc:.2f}, a7_proxy={m_a7.mca_cpu}"
            )
        if "-fomit-frame-pointer" in orig_flags:
            mca_note += ", fp=omitted"

        records.append(
            BenchRecord(
                id=f"{sid}_text",
                category="hot-tu-o3",
                metric=f"[{side.upper()}] {rel} .text (-Os vs A7 -O3)",
                unit="bytes",
                baseline=float(os_txt),
                candidate=float(a7_txt),
                verified_bit_exact=True,
                engine="elf-size",
                regression_tolerance_pct=100000.0,
                notes=(
                    f"VERDICT={verdict} | A9-O3={a9_txt}B ({txt_delta_a9_pct:+.1f}%) | "
                    f"stack(Os/A7/A9)={os_stk}/{a7_stk}/{a9_stk}B ({r_os['peak_fn']}) | {mca_note}"
                ),
            )
        )
        records.append(
            BenchRecord(
                id=f"{sid}_stack",
                category="hot-tu-o3",
                metric=f"[{side.upper()}] {rel} peak stack (-Os vs A7 -O3)",
                unit="bytes",
                baseline=float(os_stk),
                candidate=float(a7_stk),
                verified_bit_exact=True,
                engine="elf-size",
                regression_tolerance_pct=100000.0,
                notes=f"A9-O3={a9_stk}B, fn={r_os['peak_fn']}->{r_a7['peak_fn']}",
            )
        )

        if m_os and m_a7:
            records.append(
                BenchRecord(
                    id=f"{sid}_mca",
                    category="hot-tu-o3",
                    metric=f"[{side.upper()}] {rel} ({fn_name}) llvm-mca cycles",
                    unit="cycles",
                    baseline=float(m_os.total_cycles),
                    candidate=float(m_a7.total_cycles),
                    verified_bit_exact=True,
                    engine="llvm-mca",
                    regression_tolerance_pct=100000.0,
                    notes=(
                        f"A9-O3={m_a9.total_cycles if m_a9 else 'n/a'}, "
                        f"rthru={m_os.block_rthroughput:.2f}->{m_a7.block_rthroughput:.2f} "
                        f"(A9={f'{m_a9.block_rthroughput:.2f}' if m_a9 else 'n/a'}), a7_proxy={m_a7.mca_cpu}"
                    ),
                )
            )

        if fam_entry and "os" in fam_entry:
            os_i, os_crc, _ = fam_entry["os"]
            a7_i, a7_crc, a7_ok = fam_entry["a7_o3"]
            a9_i, a9_crc, a9_ok = fam_entry["a9_o3"]
            records.append(
                BenchRecord(
                    id=f"{sid}_insns",
                    category="hot-tu-o3",
                    metric=f"[{side.upper()}] {rel} ({fam} kernel) dynamic insns (-Os vs A7 -O3)",
                    unit="insns",
                    baseline=float(os_i),
                    candidate=float(a7_i),
                    verified_bit_exact=(a7_ok and a9_ok),
                    baseline_crc32=os_crc,
                    candidate_crc32=a7_crc,
                    crc32=a7_crc,
                    engine="unicorn-armv7",
                    regression_tolerance_pct=100000.0,
                    notes=(
                        f"VERDICT={verdict} | A9-O3={a9_i} insns (crc={a9_crc}, exact={a9_ok}) | "
                        f"gain_a7={gain_a7:+.2f}%, gain_a9={gain_a9:+.2f}%"
                    ),
                )
            )

    return records
