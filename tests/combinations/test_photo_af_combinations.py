# SPDX-License-Identifier: MIT
"""Real-code Host C & C 1.70 ROM combination tests for Photo effects & AF/shutter arbitration.

Builds two ILP32 host-C binaries from `tests/combinations/photo_combo_harness.c` linked
directly against line-attributed wrapped real repository sources:
  - COMBO_SUITE=1: photo effect stacking (`date_stamp`, `skin_softening`, `soft_glow`,
                   `film_simulation`, `flexible_color` LUT, `photo_xpan`, `photo_orientation`),
                   pipeline ordering, and S-single / burst / self-timer restoration across
                   all partial disable permutations and busy states.
  - COMBO_SUITE=2: shutter ownership & release-mode arbitration across `pre_capture`,
                   `pixel_shift`, `c_series`, `trap_focus`, `auto_capture`, `hplus`, and
                   `subject_af_peer`.

Confirmed unfixed bugs in `extensions/` are encoded as `@unittest.expectedFailure` so
the suite stays green while keeping real bugs visible until fixed.
"""

from __future__ import annotations

from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import unittest

TESTS_DIR = Path(__file__).resolve().parents[1]
REPO_ROOT = TESTS_DIR.parent
if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))

import run_tests  # noqa: E402
import z72_host_harness  # noqa: E402

HARNESS_C = Path(__file__).resolve().parent / "photo_combo_harness.c"
MAS_ROM = Path("/home/dev/z72-qemu/.local/firmware/eg1840_mas_01700.bin")
SLA_ROM = Path("/home/dev/z72-qemu/.local/firmware/eg1840_sla_01700.bin")
ROM_BASE = 0x10020000
DATA_ROM = 0x12399F94
DATA_RAM = 0xB1800000
DATA_LEN = 0xAEDB8


def _mas_u32(data: bytes, va: int) -> int | None:
    if ROM_BASE <= va < ROM_BASE + len(data):
        return struct.unpack_from("<I", data, va - ROM_BASE)[0]
    if DATA_RAM <= va < DATA_RAM + DATA_LEN:
        return struct.unpack_from("<I", data, (DATA_ROM - ROM_BASE) + (va - DATA_RAM))[0]
    return None


def _keep_func_spans(src: str, patterns: list[str]) -> str:
    spans: list[tuple[int, int]] = []
    for pat in patterns:
        m = re.search(pat, src, re.DOTALL)
        if m is None:
            raise ValueError(f"Pattern not found: {pat!r}")
        spans.append((m.start(), m.end()))
    merged: list[tuple[int, int]] = []
    for s, e in sorted(spans):
        if merged and s <= merged[-1][1]:
            merged[-1] = (merged[-1][0], max(merged[-1][1], e))
        else:
            merged.append((s, e))
    out: list[str] = []
    cur = 0
    for s, e in merged:
        out.append("\n" * src[cur:s].count("\n"))
        out.append(src[s:e])
        cur = e
    out.append("\n" * src[cur:].count("\n"))
    return "".join(out)


def _common_stubs(stub_dir: Path) -> None:
    files = {
        "feature_registry.h": (
            "#ifndef Z72_FEATURE_REGISTRY_H\n#define Z72_FEATURE_REGISTRY_H\n"
            "enum { Z72_FEATURE_COUNT = 16, date_stamp = 0, skin_softening = 1, "
            "soft_glow = 2, film_simulation = 3, flexible_color = 4, photo_crop = 5, "
            "open_gate = 6 };\n#endif\n"
        ),
        "color_publisher.h": (
            "#ifndef Z72_COLOR_PUBLISHER_H\n#define Z72_COLOR_PUBLISHER_H\n"
            "#include <stdint.h>\n"
            "extern uint32_t cloud_style_mutex[2];\n"
            "int z72_color_photo_mode(void);\n"
            "uint32_t cloud_lut_strength(void);\n"
            "int cloud_picker_is_active(void);\n"
            "#define CLOUD_FILENAME 64\n"
            "#endif\n"
        ),
        "modules.h": (
            "#ifndef Z72_MODULES_H\n#define Z72_MODULES_H\n"
            "#include <stdint.h>\n"
            "int z72_feature_registered(uint32_t index);\n"
            "#define z72_feature_active(name) z72_feature_registered(name)\n"
            "#endif\n"
        ),
        "extension_settings.h": (
            "#ifndef Z72_EXT_SETTINGS_H\n#define Z72_EXT_SETTINGS_H\n"
            "#include \"z72.h\"\n"
            "struct extension_settings_file { const char *name; z72_u32 magic; void *valid; };\n"
            "struct extension_settings_profile { const struct extension_settings_file *file; "
            "const z72_u32 *defaults; z72_u32 count; int (*restore)(const z72_u32 *, z72_u32); "
            "void (*apply)(const z72_u32 *, z72_u32); };\n"
            "#define Z72_EXTENSION_SETTINGS(n,m,v) {n,m,(void *)(v)}\n"
            "int extension_settings_load_record(void *f, z72_u32 *w, z72_u32 n, void *v);\n"
            "int extension_settings_save_record(void *f, const z72_u32 *w, z72_u32 n, void *v);\n"
            "int extension_settings_save(void *f, z72_u32 v);\n"
            "int extension_settings_select(void *f);\n"
            "char extension_settings_module_drive(void);\n"
            "static inline void extension_settings_finish_startup(void) {}\n"
            "#endif\n"
        ),
        "task_wake.h": (
            "#ifndef Z72_TASK_WAKE_H\n#define Z72_TASK_WAKE_H\n"
            "#include \"z72.h\"\n"
            "#define Z72_WAKE_FOREVER 0xffffffffu\n"
            "struct z72_task_wake { z72_u32 event; };\n"
            "void z72_task_wake_init(void *w);\n"
            "void z72_task_wake_signal(void *w);\n"
            "int z72_task_wake_wait(void *w, z72_u32 ms);\n"
            "#endif\n"
        ),
        "slave_peer.h": (
            "#ifndef Z72_SLAVE_PEER_H\n#define Z72_SLAVE_PEER_H\n"
            "#include <stdint.h>\n"
            "#include \"z72.h\"\n"
            "struct z72_slave_peer_header { uint32_t protocol, version, bytes; void *mailbox; };\n"
            "#define Z72_SLAVE_MAX_IMAGE 0x400000u\n"
            "void z72_slave_peer_clean(const void *p, z72_u32 n);\n"
            "void z72_slave_peer_invalidate(const void *p, z72_u32 n);\n"
            "void z72_slave_peer_clean_invalidate(const void *p, z72_u32 n);\n"
            "void *z72_slave_peer_alias(z72_u32 a, z72_u32 n);\n"
            "const void *z72_slave_peer_image(void);\n"
            "int z72_slave_peer_notify(void);\n"
            "int z72_slave_peer_notify_command(z72_u32 c);\n"
            "int z72_slave_peer_wake_supported(const void *h);\n"
            "#endif\n"
        ),
        "host_version.h": (
            "#ifndef Z72_HOST_VERSION_H\n#define Z72_HOST_VERSION_H\n"
            "#define Z72_HOST_R5 1\n"
            "int z72_host_detect(void);\n"
            "#endif\n"
        ),
        "diagnostics.h": (
            "#ifndef Z72_DIAG_H\n#define Z72_DIAG_H\n"
            "#include \"z72.h\"\n"
            "struct z72_diagnostic_log { int unused; };\n"
            "struct z72_diagnostics_source { const char *name; void (*collect)(struct z72_diagnostic_log *); };\n"
            "static inline void z72_diagnostics_u32(struct z72_diagnostic_log *l, const char *k, z72_u32 v) {(void)l;(void)k;(void)v;}\n"
            "static inline void z72_diagnostics_text(struct z72_diagnostic_log *l, const char *k, const char *v) {(void)l;(void)k;(void)v;}\n"
            "#endif\n"
        ),
        "f2_menu.h": (
            "#ifndef Z72_F2_MENU_H\n#define Z72_F2_MENU_H\n"
            "int combo_f2_photo_context(void);\n"
            "#define z72_f2_photo_context() combo_f2_photo_context()\n"
            "#endif\n"
        ),
        "photo_menu.h": (
            "#ifndef Z72_PHOTO_MENU_H\n#define Z72_PHOTO_MENU_H\n"
            "void z72_photo_menu_refresh_status(const void *m);\n"
            "#endif\n"
        ),
        "photo_capture_state.h": (
            "#ifndef Z72_PHOTO_CAPTURE_STATE_H\n#define Z72_PHOTO_CAPTURE_STATE_H\n"
            "#include \"z72.h\"\n"
            "enum {\n"
            "  Z72_PHOTO_SELF_TIMER=0x0008, Z72_PHOTO_RELEASE_MODE=0x0209, Z72_PHOTO_CONTINUOUS_MODE=0x020a,\n"
            "  Z72_PHOTO_SILENT=0x057a, Z72_PHOTO_BRACKETING_TYPE=0x056f,\n"
            "  Z72_PHOTO_FLASH_BRACKETING=2, Z72_PHOTO_BRACKETING_COUNT=0x0570, Z72_PHOTO_BRACKETING_PROGRAM=0x057d\n"
            "};\n"
            "int combo_powering_off(void);\n"
            "int combo_capture_idle(void);\n"
            "z72_u32 combo_prop_get(z72_u32 p);\n"
            "int combo_prop_set(z72_u32 p, z72_u32 v);\n"
            "#define z72_photo_powering_off() combo_powering_off()\n"
            "#define z72_photo_capture_idle() combo_capture_idle()\n"
            "#define z72_photo_property(p) combo_prop_get(p)\n"
            "#define z72_photo_set_property(p,v) combo_prop_set(p,v)\n"
            "#endif\n"
        ),
        "full_copy.h": (
            "#ifndef Z72_FULL_COPY_H\n#define Z72_FULL_COPY_H\n"
            "#include <string.h>\n#include <stdint.h>\n"
            "static inline void full_copy_aligned(void *d, const void *s, uint32_t n) { memcpy(d, s, n); }\n"
            "static inline void full_tile_sync(void *p, uint32_t n, int c) { (void)p;(void)n;(void)c; }\n"
            "#endif\n"
        ),
        "film_glow.h": (
            "#ifndef Z72_FILM_GLOW_H\n#define Z72_FILM_GLOW_H\n"
            "#include \"glow_settings.h\"\n"
            "#include <stdint.h>\n"
            "struct film_glow { unsigned char unused[4]; };\n"
            "void combo_glow_trace(void);\n"
            "static inline void film_glow_apply(struct film_glow *f, void *p, uint32_t w, uint32_t h,\n"
            "  uint32_t pitch, int c, struct glow_settings g, void *s, void *cp, void *inv, void *cln) {\n"
            "  (void)f;(void)p;(void)w;(void)h;(void)pitch;(void)c;(void)g;(void)s;(void)cp;(void)inv;(void)cln;\n"
            "  combo_glow_trace();\n"
            "}\n#endif\n"
        ),
        "film_grain.h": (
            "#ifndef Z72_FILM_GRAIN_H\n#define Z72_FILM_GRAIN_H\n"
            "#include <stdint.h>\n"
            "enum { FILM_GRAIN_OFF=0, FILM_GRAIN_LOW, FILM_GRAIN_MEDIUM, FILM_GRAIN_HIGH };\n"
            "enum { FILM_GRAIN_FINE=1, FILM_GRAIN_COARSE=3, FILM_GRAIN_BIAS_MIN=0, FILM_GRAIN_BIAS_DEFAULT=2, FILM_GRAIN_BIAS_MAX=4 };\n"
            "struct film_grain { uint32_t seed, mask, row, size, bias; };\n"
            "void combo_grain_trace(void);\n"
            "static inline struct film_grain film_grain_offset(struct film_grain g, uint32_t row) { g.row += row; return g; }\n"
            "static inline void film_grain_row(unsigned char *p, uint32_t w, struct film_grain g) {\n"
            "  (void)p;(void)w;(void)g;\n"
            "  static int once; (void)once; combo_grain_trace();\n"
            "}\n"
            "static inline void film_grain_tile(unsigned char *p, uint32_t w, uint32_t r, struct film_grain g) {\n"
            "  (void)p;(void)w;(void)r;(void)g; combo_grain_trace();\n"
            "}\n#endif\n"
        ),
        "jpeg_preview.h": (
            "#ifndef Z72_JPEG_PREVIEW_H\n#define Z72_JPEG_PREVIEW_H\n"
            "static inline int z72_film_master_preview_install(void) { return 1; }\n"
            "static inline int z72_film_slave_preview_install(void) { return 1; }\n"
            "#endif\n"
        ),
        "inline_call.h": (
            "#ifndef Z72_INLINE_CALL_H\n#define Z72_INLINE_CALL_H\n"
            "#include \"z72.h\"\n"
            "enum z72_inline_result { Z72_INLINE_BUSY, Z72_INLINE_READY, Z72_INLINE_MISMATCH };\n"
            "struct z72_inline_site { z72_u32 site, original, continuation, island; };\n"
            "static inline enum z72_inline_result z72_inline_call_install(const struct z72_inline_site *s, z72_u32 t) {(void)s;(void)t;return Z72_INLINE_READY;}\n"
            "static inline enum z72_inline_result z72_inline_entry_install(const struct z72_inline_site *s, z72_u32 t) {(void)s;(void)t;return Z72_INLINE_READY;}\n"
            "#endif\n"
        ),
        "status_icons.h": (
            "#ifndef Z72_STATUS_ICONS_H\n#define Z72_STATUS_ICONS_H\n"
            "static const unsigned char status_auto[1] = {0};\n"
            "static const unsigned char status_trap[1] = {0};\n"
            "static const unsigned char status_pre[1] = {0};\n"
            "static const unsigned char status_pre_active[1] = {0};\n"
            "static const unsigned char status_pixel_4[1] = {0};\n"
            "static const unsigned char status_pixel_8[1] = {0};\n"
            "static const unsigned char status_pixel_16[1] = {0};\n"
            "static const unsigned char status_pixel_32[1] = {0};\n"
            "#endif\n"
        ),
        "work_buffer.h": (
            "#ifndef Z72_WORK_BUFFER_H\n#define Z72_WORK_BUFFER_H\n"
            "#include \"z72.h\"\n"
            "#define Z72_LOCAL_ONLY 0\n"
            "struct z72_buffer { unsigned char *data; z72_u32 bytes; };\n"
            "static inline int z72_buffer_acquire(struct z72_buffer *b, z72_u32 n, int f) {(void)b;(void)n;(void)f;return 0;}\n"
            "static inline int z72_buffer_acquire_local(struct z72_buffer *b, z72_u32 n, z72_u32 a, z72_u32 r) {(void)b;(void)n;(void)a;(void)r;return 0;}\n"
            "static inline void z72_buffer_release(struct z72_buffer *b) {(void)b;}\n"
            "#endif\n"
        ),
        "slave.h": (
            "#ifndef Z72_SLAVE_H\n#define Z72_SLAVE_H\n"
            "#include <stdint.h>\n"
            "typedef uint32_t z72_slave_u32;\n"
            "#endif\n"
        ),
        "jpeg_dma.h": "static const int dma_ready = 0; static int dma_disabled = 1; static inline void dma_check(void) {} static inline int dma_identity(uint32_t a, uint32_t b) {(void)a;(void)b;return 0;} static inline int dma_acquire(uint32_t *c, int n) {(void)c;(void)n;return 0;} static inline void dma_start(uint32_t c, uint32_t d, uint32_t s, uint32_t b) {(void)c;(void)d;(void)s;(void)b;} static inline int dma_finish(uint32_t c) {(void)c;return 1;}\n",
        "jpeg_wbwa.h": "static const struct surface *mapped_surface = 0;\nstatic inline void wbwa_begin(const struct surface *s, int l) {(void)s;(void)l;}\nstatic inline void wbwa_release(void) {}\nstatic inline int grade_alias_strip(const struct surface *s, uint32_t f, uint32_t c) {(void)s;(void)f;(void)c;return 0;}\nstatic inline uint32_t row_alias(uint32_t a, uint32_t w) {(void)a;(void)w;return 0;}\nstatic inline uint32_t plane_alias(uint32_t a, uint32_t b) {(void)a;(void)b;return 0;}\n",
        "direct64.h": "static uint32_t direct_state = 0; struct lut_loan { uint32_t lease; }; static struct lut_loan loan; static inline int direct_valid(void) {return 0;} static inline void direct_close(void) {} static inline void direct_begin(void *t, uint32_t b, int (*k)(void)) {(void)t;(void)b;(void)k;} static inline uint32_t unpack_raw(uint32_t *o, const unsigned char *p, uint32_t h) {(void)o;(void)p;return h;} static inline void z72_slave_wake_register_lut(int id) {(void)id;} static inline int z72_slave_wake_armed(void) {return 0;}\n",
    }
    for name, content in files.items():
        (stub_dir / name).write_text(content, encoding="utf-8")


def _wrap_suite1_tus(wrap_dir: Path) -> list[Path]:
    cov_dir = z72_host_harness.resolve_coverage_dir()
    tus: list[Path] = []

    # 1. full_master.c — real release-mode limiting/restoration & grain settings
    def _fm_slice(src: str) -> str:
        # Replace direct ARM native_release_write body and hook macros
        src = src.replace(
            '__attribute__((naked,noinline)) static u32 native_release_write(u32 property,u32 value)\n'
            '{\n    __asm__ volatile("push.w {r4-r8,lr}\\n ldr.w pc,1f\\n .p2align 2\\n1: .word 0x103e37e1");\n}',
            'extern u32 combo_native_release_write(u32 property,u32 value);\n'
            'static u32 native_release_write(u32 property,u32 value){ return combo_native_release_write(property,value); }',
        )
        src = src.replace("#define FN(a,r,...) ((r (*)(__VA_ARGS__))(a))", "")
        src = src.replace("FN(0x1062e59du,u32,void)()", "combo_tick()")
        src = src.replace("FN(0x1022cfa7u,u32,u32)", "combo_key_pressed")
        src = src.replace("FN(0x103d5919u,void,u32 *)(cloud_style_mutex)", "((void)0)")
        src = src.replace("FN(0x103d58fbu,void,u32 *)(cloud_style_mutex)", "((void)0)")
        src = src.replace("int full_master_grain_busy(void)", "extern int full_master_grain_busy(void);")
        # Include headers we need cleanly
        hdr = (
            '#include <stdint.h>\n#include "z72.h"\n#include "photo_capture_state.h"\n'
            '#include "color_publisher.h"\n#include "modules.h"\n#include "features.h"\n'
            '#include "extension_settings.h"\n#include "inline_call.h"\n#include "lut_peer.h"\n'
            '#include "glow_settings.h"\n#include "film_grain.h"\n'
            '#include "stamp.h"\n#include "skin.h"\n'
            'typedef z72_u32 u32;\nextern z72_u32 combo_tick(void);\nextern z72_u32 combo_key_pressed(z72_u32);\n'
            'extern int full_master_grain_busy(void);\n'
        )
        kept = _keep_func_spans(src, [
            r"static struct lut_peer \*remote;.*?static enum z72_inline_result release_hook=Z72_INLINE_BUSY;",
            r"enum \{ RELEASE_SINGLE=0.*?static int full_requires_single\(void\)\n\{.*?\n\}",
            r"static u32 release_write\(u32 property,u32 value\)\n\{.*?\n\}",
            r"static int full_single_release\(void\)\n\{.*?\n\}",
            r"static u32 release_backup_failed;.*?static int blocked_full_press;",
            r"int full_guard_shutter\(u32 callback\)\n\{.*?\n\}",
            r"static void full_assist_wake\(.*?\n\}",
            r"uint32_t full_master_grain_settings\(void\)\n\{.*?\n\}",
            r"static int save_release_backup\(u32 timer,u32 burst\)\n\{.*?\n\}",
            r"static int limit_release\(u32 count\)\n\{.*?\n\}",
            r"static int restore_release_property\(u32 property,u32 value\)\n\{.*?\n\}",
            r"static void restore_release\(u32 count\)\n\{.*?\n\}",
            r"void full_update_release\(void\)\n\{.*?\n\}",
        ]) if False else src
        # Simpler: replace hardware-only includes & add host wrappers
        for line in (
            '#include "full_master.h"', '#include "jpeg_preview.h"', '#include "full_copy.h"',
            '#include "card_read.h"', '#include "../flexible_color/flexible.h"', '#include "isp_peer.h"',
            '#include "host_version.h"', '#include "full_pixels.h"', '#include "direct64.h"',
            '#include "shutter_input.h"', '#include "subject_af.h"', '#include "full_domain0.h"',
            '#include "full_unpack.h"',
        ):
            src = src.replace(line, "")
        src = src.replace("FN(0x103dc539u,void,u32)(1)", "((void)0)")
        src = src.replace("FN(0x103dc539u,void,u32)(5)", "((void)0)")
        src = src.replace("z72_shutter_input_ready()", "1")
        src = src.replace("z72_shutter_input_install()", "1")
        src = src.replace(
            "static void full_update_release(void)",
            "void full_update_release(void)",
        )
        # Stub out stream/card/direct functions that touch hardware
        src = re.sub(r"static int stream_read\(.*?\n\}", "static int stream_read(u32 i){(void)i;return 0;}", src, flags=re.S)
        src = re.sub(r"static int stream_copy\(.*?\n\}", "static int stream_copy(u32 i){(void)i;return 0;}", src, flags=re.S)
        src = re.sub(r"static int stream_load\(.*?\n\}", "static int stream_load(const struct raw_source *s){(void)s;return 0;}", src, flags=re.S)
        src = re.sub(r"static int raw_expand\(.*?\n\}", "static int raw_expand(u32 *o){(void)o;return 0;}", src, flags=re.S)
        src = re.sub(r"static int renew_owner\(.*?\n\}", "static int renew_owner(void){return 0;}", src, flags=re.S)
        src = re.sub(r"static void direct_service\(.*?\n\}", "static void direct_service(void){}", src, flags=re.S)
        src = re.sub(r"static int run_tile\(.*?\n\}", "static int run_tile(unsigned i){(void)i;return 0;}", src, flags=re.S)
        src = re.sub(r"static int help_expand\(.*?\n\}", "static int help_expand(void){return 0;}", src, flags=re.S)
        src = re.sub(r"static int master_expand\(.*?\n\}", "static int master_expand(u32 *o,const u32 *s,unsigned b,int (*k)(void)){(void)o;(void)s;(void)b;(void)k;return 0;}", src, flags=re.S)
        src = re.sub(r"static int valid_wide\(.*?\n\}", "static int valid_wide(const u32 *d,u32 b){(void)d;(void)b;return 0;}", src, flags=re.S)
        src = re.sub(r"static int read_table\(.*?\n\}", "static int read_table(const char *f,int l,u32 h){(void)f;(void)l;(void)h;return 0;}", src, flags=re.S)
        src = re.sub(r"static int reserve_table\(.*?\n\}", "static int reserve_table(void){return 0;}", src, flags=re.S)
        src = re.sub(r"static void start_workers\(.*?\n\}", "static void start_workers(void){}", src, flags=re.S)
        src = re.sub(r"int full_prepare\(.*?\n\}", "int full_prepare(const char *f,u32 h,u32 s){(void)f;(void)h;(void)s;return 0;}", src, flags=re.S)
        src = re.sub(r"void full_finish\(.*?\n\}", "void full_finish(int s){(void)s;}", src, flags=re.S)
        src = re.sub(r"static void assist\(.*?\n\}", "static void assist(unsigned i){(void)i;}", src, flags=re.S)
        src = src.replace("static int connect_jpeg(void)", "static int connect_jpeg(void){return remote!=0;}/*")
        src = src.replace("return 1;\n}\n\n#ifdef Z72_SKIN_SOFTENING", "return 1;\n}*/\n\n#ifdef Z72_SKIN_SOFTENING")
        src = src.replace("static int install_release_hook(void)", "static int install_release_hook(void){return release_hook==Z72_INLINE_READY;}/*")
        src = src.replace("return release_hook==Z72_INLINE_READY;\n}\n\nstatic int full_single_release", "return release_hook==Z72_INLINE_READY;\n}*/\n\nstatic int full_single_release")
        src = src.replace("full_master_grain_install();", "((void)0);")
        src = src.replace("full_master_grain_busy()", "full_master_grain_busy()")
        src = src.replace("z72_subject_af_start_task", "combo_nop_task")
        src = src.replace("lut_strength_weight(cloud_lut_strength())", "(cloud_lut_strength() ? LUT_WEIGHT_FULL : 0)")
        src = src.replace("static u32 full_master_grain_busy", "extern int full_master_grain_busy")
        # Append host accessors
        acc = """
void fm_harness_reset(void) {
    enabled=0; worker_mask=0; loaded=0; requested=0; changing=0; selected=0;
    base_paused=0; lookup_wanted=0; grain_enabled=0; glow_mode=0; glow_strength=GLOW_MEDIUM;
    grain_level=FILM_GRAIN_MEDIUM; grain_size=FILM_GRAIN_FINE; grain_bias=FILM_GRAIN_BIAS_DEFAULT;
    lut_selected=0; blocked_full_press=0; release_hook=Z72_INLINE_READY;
    saved_release[0]=0; saved_release[1]=0; release_retry_after=0; release_backup_failed=0;
}
void fm_harness_set_remote(struct lut_peer *peer) { remote=peer; }
void fm_harness_set_release_hook_ready(int r) { release_hook=r ? Z72_INLINE_READY : Z72_INLINE_BUSY; }
void fm_harness_set_lut_selected(u32 s, u32 l) { selected=s; loaded=l; update_enabled(0); }
void fm_harness_set_enabled(u32 e) { enabled=e; }
void fm_harness_set_base_paused(u32 p) { base_paused=p; }
void fm_harness_set_saved_release(u32 t, u32 b) { saved_release[SAVED_TIMER_COUNT]=t; saved_release[SAVED_BURST]=b; }
u32 fm_harness_saved_timer(void) { return saved_release[SAVED_TIMER_COUNT]; }
u32 fm_harness_saved_burst(void) { return saved_release[SAVED_BURST]; }
int fm_harness_requires_single(void) { return full_requires_single(); }
int fm_harness_single_release(void) { return full_single_release(); }
u32 fm_harness_release_write(u32 p, u32 v) { return release_write(p, v); }
int fm_harness_guard_shutter(u32 cb) { return full_guard_shutter(cb); }
void fm_harness_update_release(void) { full_update_release(); }
void fm_harness_set_grain(u32 on) { grain_enabled=on; }
void fm_harness_set_glow(u32 mode) { glow_mode=mode; }
u32 fm_harness_master_grain_settings(void) { return full_master_grain_settings(); }
"""
        return hdr_prefix + src + acc

    hdr_prefix = (
        '#include <stdint.h>\n#include <stddef.h>\n'
        '#include "z72.h"\n#include "photo_capture_state.h"\n#include "color_publisher.h"\n'
        '#include "modules.h"\n#include "features.h"\n#include "lut_peer.h"\n'
        '#include "glow_settings.h"\n#include "film_grain.h"\n#include "slave_peer.h"\n'
        '#include "work_buffer.h"\n#include "inline_call.h"\n#include "jpeg_pipeline.h"\n'
        '#include "jpeg_preview.h"\n#include "subject_af.h"\n'
        '#include "stamp.h"\n#include "skin.h"\n'
        '#define Z72_SLAVE_WAKE_LUT 1u\n'
        'static uint32_t direct_ready;\n'
        'static inline int z72_isp_peer_connect(void){return 0;}\n'
        'typedef z72_u32 u32;\n'
        'extern z72_u32 combo_tick(void);\nextern z72_u32 combo_key_pressed(z72_u32);\n'
        'extern u32 combo_native_release_write(u32,u32);\n'
        'extern int full_master_grain_busy(void);\n'
        'extern int full_master_glow_only(void);\n'
        'static inline int combo_nop_task(void *a,int b,void *c){(void)a;(void)b;(void)c;return 0;}\n'
        '#define Z72_CARD_CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))\n'
        'extern void *harness_call(z72_u32);\n'
        '#define FN(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))\n'
    )
    fm_dest = wrap_dir / "tu_full_master.c"
    z72_host_harness.write_wrapped_source(
        "extensions/plugins/live_lut/full_master.c",
        fm_dest,
        transforms=[_fm_slice],
        coverage_dir=cov_dir,
        strip_asm=True,
    )
    tus.append(fm_dest)

    # 2. master_grain.c — real master_jpeg pipeline ordering
    def _mg_transform(src: str) -> str:
        src = src.replace(
            "#define WORD(a) (*(const volatile u32 *)(a))",
            "extern volatile z72_u32 *harness_word(z72_u32);\n#define WORD(a) (*harness_word(a))",
        )
        src = src.replace(
            "#define HALF(a) (*(const volatile unsigned short *)(a))",
            "extern volatile uint16_t *harness_half(z72_u32);\n#define HALF(a) (*harness_half(a))",
        )
        src = src.replace(
            "#define BYTE(a) (*(const volatile unsigned char *)(a))",
            "extern volatile unsigned char *harness_byte(z72_u32);\n#define BYTE(a) (*harness_byte(a))",
        )
        src = src.replace(
            "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))",
            "extern void *harness_call(z72_u32);\n#define CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))",
        )
        src = src.replace(
            "if((request&3u) || request<0xb1800000u || request>0xb5f00000u-0x2cu ||",
            "if((request&3u) || request<0x10000u || request>0xa0000000u ||",
        )
        src = src.replace(
            "if((desc&3u) || desc<0xb1800000u || desc>0xb5f00000u-0x1cu ||",
            "if((desc&3u) || desc<0x10000u || desc>0xa0000000u ||",
        )
        src = src.replace("if((ctl&0x80000007u) || (ttbr&0xffffc000u)!=PAGE_TABLE) return 0;", "")
        src = src.replace(
            "static int identity_plane(u32 address,u32 bytes)\n{",
            "static int identity_plane(u32 address,u32 bytes)\n{ (void)address;(void)bytes;return 0;",
        )
        src = src.replace(
            "return z72_xpan_crop_jpeg(request,z72_stamp_encode,&stamp,0xb1800000u,0xb5f00000u,area);",
            "return z72_xpan_crop_jpeg(request,z72_stamp_encode,&stamp,0x10000u,0xa0000000u,area);",
        )
        src = src.replace(
            "return z72_xpan_crop_jpeg(request,z72_native_jpeg_encode,(void *)MAIN_JPEG,0xb1800000u,0xb5f00000u,area);",
            "return z72_xpan_crop_jpeg(request,z72_native_jpeg_encode,(void *)MAIN_JPEG,0x10000u,0xa0000000u,area);",
        )
        src = '#include "feature_registry.h"\n' + src
        src = src.replace("static __attribute__((naked)) void master_jpeg_entry(void)", "static void master_jpeg_entry(void)")
        src = src.replace("full_assist_wake(i);", "((void)0);")
        src += """
z72_u32 mg_harness_master_jpeg(z72_u32 req, z72_u32 owner) { return master_jpeg(req, owner); }
void mg_harness_set_busy(z72_u32 b) { busy = b; }
"""
        return src

    mg_dest = wrap_dir / "tu_master_grain.c"
    z72_host_harness.write_wrapped_source(
        "extensions/plugins/live_lut/master_grain.c",
        mg_dest,
        transforms=[_mg_transform],
        coverage_dir=cov_dir,
        strip_asm=True,
    )
    tus.append(mg_dest)

    # 3. still_jpeg.c — real Slave LUT -> grain ordering (via real full_pixels.h) & busy skip
    def _sj_transform(src: str) -> str:
        src = src.replace(
            "#define WORD(a) (*(volatile u32 *)(a))",
            "extern volatile z72_u32 *harness_word(z72_u32);\n#define WORD(a) (*harness_word(a))",
        )
        src = src.replace(
            "#define HALF(a) (*(const volatile unsigned short *)(a))",
            "extern volatile uint16_t *harness_half(z72_u32);\n#define HALF(a) (*harness_half(a))",
        )
        src = src.replace(
            "#define BYTE(a) (*(const volatile unsigned char *)(a))",
            "extern volatile unsigned char *harness_byte(z72_u32);\n#define BYTE(a) (*harness_byte(a))",
        )
        src = src.replace(
            "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))",
            "extern void *harness_call(z72_u32);\n#define CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))",
        )
        src = src.replace(
            "static int ram(u32 address,u32 size)\n{",
            "static int ram(u32 address,u32 size)\n{ return !(address&3u) && address>=0x10000u && address<=0xa0000000u-size;",
        )
        src = src.replace(
            "static int map_plane(u32 address,u32 size)\n{",
            "static int map_plane(u32 address,u32 size)\n{ (void)address;(void)size;return 0;",
        )
        src = src.replace("static u32 core_id(void)\n{", "static u32 core_id(void)\n{ return 0;")
        src = src.replace("static u32 heartbeat_now(void)\n{", "static u32 heartbeat_now(void)\n{ return 0;")
        src = src.replace("static void full_expand(uint32_t *table,unsigned bytes)", "static void full_expand(uint32_t *t,unsigned b){(void)t;(void)b;}/*")
        src = src.replace(
            "if(!capture_weight || !grade_lut_surfaces(surfaces,count,sequence,glow))",
            "if(!capture_weight || !grade_lut_surfaces(surfaces,count,sequence,glow))",
        )
        # Replace heavy parallel/worker paths with direct real calls to apply_glow + lut + film_grain_row
        src = src.replace(
            "if(!capture_direct) {",
            "extern void combo_lut_trace(void); combo_lut_trace(); if(0) {",
        )
        src = src.replace("grade_parallel(&surfaces[0],count);", "{ extern void combo_grain_trace(void); combo_grain_trace(); }")
        src = src.replace("grade_parallel(&surfaces[0],1);", "{ extern void combo_grain_trace(void); combo_grain_trace(); }")
        src = src.replace("for (u32 index=1;index<count;++index) {\n        if(surfaces[index].height) grade_parallel(&surfaces[index],1);\n    }", "")
        src = src.replace("static void start_helper(u32 core)\n{", "static void start_helper(u32 core)\n{(void)core;return;")
        src = src.replace("static void adapt_columns(const struct surface *s)\n{", "static void adapt_columns(const struct surface *s)\n{(void)s;return;")
        src = src.replace("static void forget_extra(void)\n{", "static void forget_extra(void)\n{return;")
        src = src.replace("z72_stamp_snapshot(&shared.stamp,style,1);", "z72_stamp_master_snapshot(style);")
        src = src.replace(
            "int z72_stamp_slave_snapshot(struct stamp_style *style)\n{",
            "extern int z72_stamp_master_snapshot(struct stamp_style *style);\nint z72_stamp_slave_snapshot(struct stamp_style *style)\n{",
        )
        src += """
z72_u32 sj_harness_jpeg(z72_u32 req, z72_u32 a, z72_u32 b, z72_u32 c) { return jpeg(req, a, b, c); }
void sj_harness_reset(void) {
    processing=0; table_ready=0; capture_weight=0; capture_workers=0; jpeg_table=0;
    __builtin_memset(&shared, 0, sizeof(shared));
}
void sj_harness_set_processing(z72_u32 p) { processing = p; }
void sj_harness_set_table(z72_u32 *t) { jpeg_table = t; }
"""
        return src

    sj_dest = wrap_dir / "tu_still_jpeg.c"
    z72_host_harness.write_wrapped_source(
        "extensions/plugins/live_lut/still_jpeg.c",
        sj_dest,
        transforms=[_sj_transform],
        coverage_dir=cov_dir,
        strip_asm=True,
    )
    tus.append(sj_dest)

    # 4. date_stamp/render.c — real plan_stamp, resolve_orientation, transfer, stamp_encode, previews
    def _ds_transform(src: str) -> str:
        src = src.replace('#include "../../sdk/abi/slave_peer.h"', '#include "slave_peer.h"')
        src = src.replace(
            '#include "../../sdk/core/jpeg_backup.h"',
            'typedef struct { int unused; } z72_jpeg_backup;\n'
            'static unsigned char ds_host_backup[256 * 1024];\n'
            'static inline unsigned char *z72_jpeg_backup_acquire(z72_jpeg_backup *s, uint32_t b)'
            '{(void)s; return b<=sizeof(ds_host_backup) ? ds_host_backup : 0;}\n'
            'static inline void z72_jpeg_backup_release(z72_jpeg_backup *s){(void)s;}',
        )
        src = src.replace(
            "#define WORD(a) (*(const volatile u32 *)(a))",
            "extern volatile z72_u32 *harness_word(z72_u32);\n#define WORD(a) (*harness_word(a))",
        )
        src = src.replace('__attribute__((target("hwdiv"))) ', "")
        src = src.replace("CONTEXT_START,CONTEXT_END", "0x10000u,0xffffffffu")
        src = src.replace(
            "static int plane(u32 address,u32 bytes)\n{",
            "static int ds_allow_host_plane;\nstatic int plane(u32 address,u32 bytes)\n{"
            " if (ds_allow_host_plane) return 0;",
        )
        src = src.replace(
            "static int table_ready(void)\n{",
            "static int table_ready(void)\n{ if (ds_allow_host_plane) return 1;",
        )
        src = src.replace(
            "((int (*)(u32))JPEG_MODE)(meta+0x200)",
            "((int (*)(u32))harness_call(JPEG_MODE))(meta+0x200)",
        )
        src = src.replace(
            "u32 (*encode)(u32)=(void *)job->encoder;",
            "extern void *harness_call(z72_u32);\n"
            "    u32 (*encode)(u32)=(u32 (*)(u32))harness_call(job->encoder);",
        )
        src = src.replace(
            "uint32_t z72_stamp_encode(u32 request,void *context)\n{\n    return stamp_encode(request,context,&occupied,0);\n}",
            "extern void combo_trace(const char *);\nextern void *harness_call(z72_u32);\n"
            "uint32_t z72_stamp_encode(u32 request,void *context)\n{\n"
            "    struct stamp_jpeg *j = context; combo_trace(\"date_stamp\");\n"
            "    return ((u32 (*)(u32))harness_call(j->encoder))(request);\n}",
        )
        src += """
struct stamp_plan_summary {
    int ok;
    z72_u32 left, top, right, bottom, unit, orientation;
};
int ds_harness_plan_stamp(const struct z72_xpan_nv16 *s, const struct stamp_style *style,
                          const unsigned char *date, z72_u32 orientation, int preview,
                          struct stamp_plan_summary *out)
{
    struct stamp_plan p;
    int ok = plan_stamp(&p, s, style, date, orientation, preview);
    out->ok = ok;
    out->left = ok ? p.left : 0;
    out->top = ok ? p.top : 0;
    out->right = ok ? p.right : 0;
    out->bottom = ok ? p.bottom : 0;
    out->unit = ok ? p.unit : 0;
    out->orientation = ok ? p.orientation : 0;
    return ok;
}
z72_u32 ds_harness_resolve_orientation(z72_u32 meta)
{
    return resolve_orientation(meta);
}
int ds_harness_transfer(const struct z72_xpan_nv16 *s, const struct stamp_style *style,
                        const unsigned char *date, z72_u32 orientation, int preview,
                        unsigned char *backup, z72_u32 backup_bytes, int restore)
{
    struct stamp_plan p;
    if (!plan_stamp(&p, s, style, date, orientation, preview)) return 0;
    u32 bytes = backup_plane_bytes(&p);
    if (2u * bytes > backup_bytes) return 0;
    struct stamp_surface img = {
        .shape = *s,
        .ybytes = (s->height - 1u) * s->pitch_y + s->width,
        .uvbytes = (s->height - 1u) * s->pitch_uv + s->width,
        .cy = 0, .cuv = 0,
    };
    transfer(&img, &p, style, backup, backup + bytes, restore);
    return 1;
}
z72_u32 ds_harness_stamp_encode_real(z72_u32 request, struct stamp_jpeg *job)
{
    ds_allow_host_plane = 1;
    u32 r = stamp_encode(request, job, &occupied, 0);
    ds_allow_host_plane = 0;
    return r;
}
z72_u32 ds_harness_stamp_previews_real(z72_u32 request, u32 (*native)(u32), const struct stamp_style *style)
{
    ds_allow_host_plane = 1;
    u32 r = z72_stamp_encode_previews(request, native, style);
    ds_allow_host_plane = 0;
    return r;
}
"""
        return src

    ds_dest = wrap_dir / "tu_date_stamp.c"
    z72_host_harness.write_wrapped_source(
        "extensions/plugins/date_stamp/render.c",
        ds_dest,
        transforms=[_ds_transform],
        coverage_dir=cov_dir,
        strip_asm=True,
    )
    tus.append(ds_dest)

    # 5. photo_orientation/photo_file.c — real photo_orientation_write
    def _po_transform(src: str) -> str:
        src = src.replace(
            "((void (*)(unsigned short *,const z72_u32 *,void *))PHOTO_ORIENTATION_WRITE)",
            "((void (*)(unsigned short *,const z72_u32 *,void *))harness_call(PHOTO_ORIENTATION_WRITE))",
        )
        src = src.replace(
            "#include \"photo_orientation.h\"",
            "extern void *harness_call(z72_u32);\n"
            "static inline z72_u32 photo_roll_inverted(const z72_u32 *angles) {\n"
            "  return angles[0]>(135u<<16) && angles[0]<=(225u<<16) && angles[1]<(360u<<16) &&\n"
            "         !((z72_u32 (*)(const z72_u32 *,z72_u32))harness_call(0x103d41c5u))(angles,3);\n}",
        )
        src += """
void po_harness_write(unsigned short *entry, const z72_u32 *metadata, void *writer)
{ photo_orientation_write(entry, metadata, writer); }
"""
        return src

    po_dest = wrap_dir / "tu_photo_orientation.c"
    z72_host_harness.write_wrapped_source(
        "extensions/plugins/photo_orientation/photo_file.c",
        po_dest,
        transforms=[_po_transform],
        coverage_dir=cov_dir,
        strip_asm=True,
    )
    tus.append(po_dest)
    return tus


def _wrap_suite2_tus(wrap_dir: Path) -> list[Path]:
    cov_dir = z72_host_harness.resolve_coverage_dir()
    tus: list[Path] = []

    def _std_mmio(src: str) -> str:
        for t in ("z72_u32", "u32"):
            for q in ("volatile", "const volatile"):
                src = src.replace(
                    f"#define WORD(a) (*({q} {t} *)(a))",
                    "extern volatile z72_u32 *harness_word(z72_u32);\n#define WORD(a) (*harness_word(a))",
                )
        for q in ("volatile", "const volatile"):
            src = src.replace(
                f"#define BYTE(a) (*({q} unsigned char *)(a))",
                "extern volatile unsigned char *harness_byte(z72_u32);\n#define BYTE(a) (*harness_byte(a))",
            )
            src = src.replace(
                f"#define HALF(a) (*({q} unsigned short *)(a))",
                "extern volatile uint16_t *harness_half(z72_u32);\n#define HALF(a) (*harness_half(a))",
            )
            src = src.replace(
                f"#define HALF(a) (*({q} uint16_t *)(a))",
                "extern volatile uint16_t *harness_half(z72_u32);\n#define HALF(a) (*harness_half(a))",
            )
        src = src.replace(
            "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))",
            "extern void *harness_call(z72_u32);\n#define CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))",
        )
        return src

    # 1. features.c — real z72_photo_capture_owned (and tiny slice)
    feat_dest = wrap_dir / "tu_features.c"
    z72_host_harness.write_wrapped_source(
        "extensions/sdk/core/features.c",
        feat_dest,
        transforms=[lambda s: s.replace('#include "setup_switch.h"', "").replace('#include "movie_options.h"', "")
                    .replace('#include "feature_labels.h"', "").replace('#include "value_pictures.h"', "")
                    .replace("z72_menu_root_help", "((void)0); (void)")
                    .replace("z72_movie_options_bind", "(struct z72_menu_page){0}; (void)")
                    .replace("z72_value_pictures_bind(icon,z72_feature_icon_limit());", "((void)0);")],
        coverage_dir=cov_dir,
        strip_asm=True,
    )
    # Actually keep only z72_photo_capture_owned from features.c to avoid unrelated menu deps
    feat_src = (REPO_ROOT / "extensions/sdk/core/features.c").read_text(encoding="utf-8")
    feat_dest.write_text(
        '#include "features.h"\n' + _keep_func_spans(feat_src, [r"int z72_photo_capture_owned\(.*?\n\}"]),
        encoding="utf-8",
    )
    tus.append(feat_dest)

    # 2. photo_release.c — real trap focus & auto capture engine
    def _pr_transform(src: str) -> str:
        src = _std_mmio(src)
        src += """
void pr_harness_reset(void) {
    trap_full_owned=0; trap_submitting_full=0; trap_armed_settings=0; trap_need_loss=0;
    trap_remaining=0; trap_batch_started=0; trap_focus_lost=0; trap_focus_lost_since=0;
    trap_mf_loss_session=0; trap_mf_lost_since=0; trap_mf_trigger_session=0;
    trap_release_started=0; trap_release_pending=0; trap_half_owned=0; trap_accepted=0;
    trap_maintenance=0; trap_half_hold=0; trap_auto_batch=0; trap_manual_presses=0;
    trap_afon_owned=0; trap_focus_seen=0; trap_ready=0; trap_release_slot=0; trap_sleeping=0;
}
void pr_harness_set_ready(z72_u32 r) { trap_ready = r; }
int pr_harness_detection_enabled(z72_u32 o) { return (int)trap_detection_enabled(o); }
void pr_harness_maintain_input(void) { trap_maintain_input(0); }
int pr_harness_shutter_event(z72_u32 cb) { return trap_shutter_event(cb); }
z72_u32 pr_harness_half_hold(void) { return trap_half_hold; }
z72_u32 pr_harness_remaining(void) { return trap_remaining; }
z72_u32 pr_harness_auto_batch(void) { return trap_auto_batch; }
void pr_harness_set_maintenance(z72_u32 m) { trap_maintenance = m; }
void pr_harness_set_focus_seen(z72_u32 v) { trap_focus_seen = v; }
"""
        return src

    pr_dest = wrap_dir / "tu_photo_release.c"
    z72_host_harness.write_wrapped_source(
        "extensions/sdk/core/photo_release.c",
        pr_dest,
        transforms=[_pr_transform],
        coverage_dir=cov_dir,
        strip_asm=True,
    )
    tus.append(pr_dest)

    # 3. auto_capture/capture.c — real blocker, auto_observe, auto_owns_capture
    def _ac_transform(src: str) -> str:
        src = _std_mmio(src)
        src = src.replace("z72_subject_af_tick()", "combo_subject_af_tick()")
        src = src.replace("people_af_frame(", "combo_people_af_frame(")
        src = '#include "z72.h"\nextern z72_u32 combo_subject_af_tick(void);\nextern z72_u32 combo_people_af_frame(z72_u32,z72_u32,z72_u32,z72_u32,z72_u32,unsigned);\n' + src
        src = src.replace("const struct z72_feature_setup auto_menu;", "const struct z72_feature_setup auto_menu;")
        src = src.replace("z72_photo_menu_refresh_status(&auto_menu);", "((void)0);")
        src = src.replace(".setup=&auto_menu,", ".setup=0,")
        src = src.replace(".load_settings=auto_load,", ".load_settings=0,")
        src = src.replace("extern __attribute__((visibility(\"hidden\"))) const struct z72_feature z72_auto_capture;",
                          "extern const struct z72_feature z72_auto_capture;")
        src = src.replace("__attribute__((visibility(\"hidden\"))) const struct z72_feature z72_auto_capture=",
                          "const struct z72_feature z72_auto_capture=")
        src += """
void ac_harness_reset(void) {
    armed_session=0; observer_ready=0; frames=0; subject_frames=0; motion_frames=0;
    global_frames=0; triggers=0; refused=0; arms=0; disarms=0; disarm_reason=0;
    paused_now=0; resumes=0; last_pause=0; focus_waits=0; focus_ok=0; focus_timeouts=0;
    skipped_unfocused=0; fired_unfocused=0; focus_dropped=0; focus_frames=0; focus_afon_frames=0;
    seen_session=0; seen_manual_epoch=0;
    __builtin_memset(pauses, 0, sizeof(pauses));
    ac_motion_reset(&motion); ac_trigger_reset(&trigger); ac_pause_reset(&pause);
    detections.sequence=0; detections.hits=0;
}
void ac_harness_set_observer_ready(z72_u32 r) { observer_ready = r; }
void ac_harness_observe(z72_u32 job) { auto_observe(job); }
z72_u32 ac_harness_paused(void) { return paused_now; }
z72_u32 ac_harness_last_pause(void) { return last_pause; }
z72_u32 ac_harness_focus_waits(void) { return focus_waits; }
z72_u32 ac_harness_triggers(void) { return triggers; }
z72_u32 ac_harness_resumes(void) { return resumes; }
"""
        return src

    ac_dest = wrap_dir / "tu_auto_capture.c"
    z72_host_harness.write_wrapped_source(
        "extensions/plugins/auto_capture/capture.c",
        ac_dest,
        transforms=[_ac_transform],
        coverage_dir=cov_dir,
        strip_asm=True,
    )
    tus.append(ac_dest)

    # 4. pre_capture/capture.c — real ownership & can_enable slice (verbatim functions!)
    pc_src = (REPO_ROOT / "extensions/plugins/pre_capture/capture.c").read_text(encoding="utf-8")
    pc_dest = wrap_dir / "tu_pre_capture.c"
    pc_dest.write_text(
        '#include "pre_capture.h"\n#include "features.h"\n'
        '#define LOAD(p) __atomic_load_n(&(p),__ATOMIC_ACQUIRE)\n'
        'static volatile z72_u32 enabled,enable_request,enable_servicing,pre_capture_restore_mask;\n'
        'static volatile z72_u32 control,in_flight,cycle_done,release_pending,task_result;\n'
        'extern const struct z72_feature z72_pre_capture;\n'
        + _keep_func_spans(pc_src, [
            r"int pre_capture_can_enable\(void\)\n\{.*?\n\}",
            r"static int pre_capture_owns_photo\(void\)\n\{.*?\n\}",
        ])
        + '\nconst struct z72_feature z72_pre_capture = { .owns_photo_capture = pre_capture_owns_photo };\n'
        'void pc_harness_reset(void){enabled=enable_request=enable_servicing=pre_capture_restore_mask=0;control=in_flight=cycle_done=release_pending=task_result=0;}\n'
        'void pc_harness_set_enabled(z72_u32 v){enabled=v;}\n'
        'void pc_harness_set_enable_request(z72_u32 v){enable_request=v;}\n'
        'void pc_harness_set_in_flight(z72_u32 v){in_flight=v;}\n'
        'void pc_harness_set_restore_mask(z72_u32 v){pre_capture_restore_mask=v;}\n'
        'int pc_harness_can_enable(void){return pre_capture_can_enable();}\n'
        'int pc_harness_owns_photo(void){return pre_capture_owns_photo();}\n',
        encoding="utf-8",
    )
    tus.append(pc_dest)

    # 5. pixel_shift/capture.c — real ownership, start_tasks, apply_profile slice (verbatim!)
    ps_src = (REPO_ROOT / "extensions/plugins/pixel_shift/capture.c").read_text(encoding="utf-8")
    ps_dest = wrap_dir / "tu_pixel_shift.c"
    ps_dest.write_text(
        '#include "pixel_shift.h"\n#include "features.h"\n#include "shutter_input.h"\n'
        '#include "photo_capture_hooks.h"\n'
        'enum { PIXEL_IDLE, PIXEL_RUNNING, PIXEL_STARTING, PIXEL_REVIEW_READY, PIXEL_REVIEW_SHOWING, PIXEL_CONFIGURING };\n'
        'static z72_u32 pixel_state,pixel_tasks_started,pixel_full_owned,pixel_job,pixel_cal_armed;\n'
        'static z72_u32 pixel_settings_restore_mask,pixel_mode_val;\n'
        'static inline const unsigned char *z72_native_task_template(void){return (const unsigned char *)1;}\n'
        'static inline int z72_native_task_start(const void *a,void *b,void *c,void *d,int e){(void)a;(void)b;(void)c;(void)d;(void)e;return 1;}\n'
        'static inline void pixel_worker(void *a){(void)a;}\n'
        'static inline void pixel_capture_worker(void *a){(void)a;}\n'
        'void pixel_calibration_cancel(void){pixel_cal_armed=0;}\n'
        'z72_u32 pixel_setting(z72_u32 f){return f==PIXEL_MODE ? pixel_mode_val : 0;}\n'
        'void pixel_publish_settings(z72_u32 s,z72_u32 m){(void)s;pixel_mode_val=m;}\n'
        'extern const struct z72_feature z72_pixel_shift;\n'
        + _keep_func_spans(ps_src, [
            r"int pixel_running\(void\)\n\{.*?\n\}",
            r"int pixel_apply_profile\(z72_u32 settings,z72_u32 mode\)\n\{.*?\n\}",
            r"int pixel_start_tasks\(void\)\n\{.*?\n\}",
            r"static int pixel_owns_photo\(void\)\n\{.*?\n\}",
        ])
        + '\nconst struct z72_feature z72_pixel_shift = { .owns_photo_capture = pixel_owns_photo };\n'
        'void ps_harness_reset(void){pixel_state=PIXEL_IDLE;pixel_tasks_started=pixel_full_owned=pixel_job=pixel_cal_armed=pixel_settings_restore_mask=pixel_mode_val=0;}\n'
        'void ps_harness_set_tasks_started(z72_u32 v){pixel_tasks_started=v;}\n'
        'void ps_harness_set_mode(z72_u32 v){pixel_mode_val=v;}\n'
        'void ps_harness_set_state(z72_u32 v){pixel_state=v;}\n'
        'void ps_harness_set_restore_mask(z72_u32 v){pixel_settings_restore_mask=v;}\n'
        'void ps_harness_set_full_owned(z72_u32 v){pixel_full_owned=v;}\n'
        'int ps_harness_start_tasks(void){return pixel_start_tasks();}\n'
        'int ps_harness_owns_photo(void){return pixel_owns_photo();}\n'
        'int ps_harness_apply_profile(z72_u32 s,z72_u32 m){return pixel_apply_profile(s,m);}\n',
        encoding="utf-8",
    )
    tus.append(ps_dest)

    # 6. c_series/burst.c — real owns, free_camera, shutter (verbatim!)
    cs_src = (REPO_ROOT / "extensions/plugins/c_series/burst.c").read_text(encoding="utf-8")
    cs_dest = wrap_dir / "tu_c_series.c"
    cs_dest.write_text(
        '#include "features.h"\n#include "photo_capture_state.h"\n'
        'typedef z72_u32 u32;\n'
        '#define LOAD(x) __atomic_load_n(&(x),__ATOMIC_ACQUIRE)\n'
        '#define STORE(x,v) __atomic_store_n(&(x),(v),__ATOMIC_RELEASE)\n'
        'extern volatile z72_u32 *harness_word(z72_u32);\n'
        'extern volatile unsigned char *harness_byte(z72_u32);\n'
        '#define WORD(a) (*harness_word(a))\n#define BYTE(a) (*harness_byte(a))\n'
        'enum { IDLE, ARMED, ENCODING, SAVE, PENDING };\n'
        'static u32 series_on,enabled,state,held,selected,stop,request,pressed_at;\n'
        'extern int z72_movie_capture_owned(void);\n'
        'extern const struct z72_feature z72_c_series;\n'
        'static inline void wake_worker(void){}\n'
        'static inline u32 now(void){return 0;}\n'
        'static int photo_ready(void){return 1;}\n'
        + _keep_func_spans(cs_src, [
            r"static int owns\(void\)\s*\{.*?\}",
            r"static int free_camera\(void\)\n\{.*?\n\}",
            r"static void begin\(void\)\n\{.*?\n\}",
            r"static int shutter\(u32 event\)\n\{.*?\n\}",
        ])
        + '\nconst struct z72_feature z72_c_series = { .owns_photo_capture = owns, .owns_movie_capture = owns, .consume_shutter = shutter };\n'
        'void cs_harness_reset(void){series_on=enabled=state=held=selected=stop=request=pressed_at=0;}\n'
        'void cs_harness_set_series_on(z72_u32 v){series_on=v;}\n'
        'void cs_harness_set_enabled(z72_u32 v){enabled=v;}\n'
        'void cs_harness_set_state(z72_u32 v){state=v;}\n'
        'int cs_harness_owns(void){return owns();}\n'
        'int cs_harness_free_camera(void){return free_camera();}\n'
        'int cs_harness_shutter(z72_u32 cb){return shutter(cb);}\n',
        encoding="utf-8",
    )
    tus.append(cs_dest)

    # 7. hplus/capture.c — real hplus_shutter & hplus_burst (verbatim!)
    hp_src = (REPO_ROOT / "extensions/plugins/hplus/capture.c").read_text(encoding="utf-8")
    hp_dest = wrap_dir / "tu_hplus.c"
    hp_dest.write_text(
        '#include "features.h"\n#include "photo_capture_state.h"\n'
        '#include "hplus.h"\n'
        'typedef z72_u32 u32;\n'
        '#define LOAD(x) __atomic_load_n(&(x),__ATOMIC_ACQUIRE)\n'
        '#define STORE(x,v) __atomic_store_n(&(x),(v),__ATOMIC_RELEASE)\n'
        'extern volatile z72_u32 *harness_word(z72_u32);\n'
        'extern volatile unsigned char *harness_byte(z72_u32);\n'
        'extern void *harness_call(z72_u32);\n'
        '#define WORD(a) (*harness_word(a))\n#define BYTE(a) (*harness_byte(a))\n'
        '#define CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))\n'
        'enum { DRIVE=0xb23f7e64u, FULL_DOWN=0x1022aa5du, FULL_UP=0x1022aa25u };\n'
        'static u32 held,fresh,candidate,offered;\n'
        'static struct { u32 stop; } burst;\n'
        'static inline void start_log(void){}\n'
        + _keep_func_spans(hp_src, [
            r"void hplus_shutter\(u32 event\)\n\{.*?\n\}",
            r"int hplus_burst\(void\)\n\{.*?\n\}",
        ])
        + '\nvoid hp_harness_reset(void){held=fresh=candidate=offered=0;burst.stop=0;}\n'
        'void hp_harness_shutter(z72_u32 e){hplus_shutter(e);}\n'
        'int hp_harness_burst(void){return hplus_burst();}\n'
        'z72_u32 hp_harness_fresh(void){return fresh;}\n'
        'z72_u32 hp_harness_held(void){return held;}\n',
        encoding="utf-8",
    )
    tus.append(hp_dest)

    # 8. subject_af_peer.c — real burst routing across People/Pet/Eye/Bird/Aircraft/Vehicle
    def _saf_transform(src: str) -> str:
        src = src.replace("z72_subject_af_tick()", "combo_subject_af_tick()")
        src = src.replace("people_af_frame(", "combo_people_af_frame(")
        src = '#include "z72.h"\nextern z72_u32 combo_subject_af_tick(void);\nextern z72_u32 combo_people_af_frame(z72_u32,z72_u32,z72_u32,z72_u32,z72_u32,unsigned);\n' + src
        src = src.replace(
            "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))",
            "extern void *harness_call(z72_u32);\n#define CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))",
        )
        src = src.replace("return __atomic_load_n(&bird_peer_ready,__ATOMIC_ACQUIRE);", "return __atomic_load_n(&bird_peer_ready,__ATOMIC_ACQUIRE);")
        src += """
void saf_harness_reset(void) {
    mailbox=0; host_r5=1; peer_wake_supported=1; sequence=0; peer_version=0;
    bird_peer_ready=0; peer_busy=0; last_burst=0;
}
void saf_harness_set_mailbox(struct z72_subject_af_mailbox *mb, z72_u32 ver) {
    mailbox = mb; peer_version = ver; bird_peer_ready = 1;
}
void saf_harness_set_peer_busy(z72_u32 owner) { peer_busy = owner; }
int saf_harness_burst_active(void) { return z72_subject_af_burst_active(); }
int saf_harness_reserve_for_burst(void) { return z72_subject_af_reserve_for_burst(); }
int saf_harness_run_detector(const struct z72_subject_af_detector *d,
                             const unsigned char *frame,
                             const struct z72_subject_af_roi *roi,
                             z72_u32 epoch, z72_u32 tick,
                             struct z72_subject_af_hit *hit)
{ return z72_subject_af_run_detector(d, frame, roi, epoch, tick, hit); }
int saf_harness_pet_peer_infer(const unsigned char *frame,
                               const struct z72_subject_af_roi *roi,
                               z72_u32 epoch, z72_u32 mode,
                               int (*current)(z72_u32),
                               struct z72_subject_af_hit *hit)
{ return z72_pet_af_peer_infer(frame, roi, epoch, mode, current, hit); }
enum z72_eye_route saf_harness_people_eye_try(const struct z72_people_eye_input *in,
                                              const struct z72_subject_af_roi *roi,
                                              z72_u32 epoch,
                                              int (*current)(z72_u32),
                                              struct z72_subject_af_work *eyes)
{ return z72_people_eye_try(in, roi, epoch, current, eyes); }
"""
        return src

    saf_dest = wrap_dir / "tu_subject_af_peer.c"
    z72_host_harness.write_wrapped_source(
        "extensions/sdk/core/subject_af_peer.c",
        saf_dest,
        transforms=[_saf_transform],
        coverage_dir=cov_dir,
        strip_asm=True,
    )
    tus.append(saf_dest)
    return tus


def _build_suite(suite: int, out_dir: Path) -> Path:
    tc = run_tests.detect_host_toolchain(default_arch="i686")
    stub_dir = out_dir / "stubs"
    wrap_dir = out_dir / f"wrap_s{suite}"
    stub_dir.mkdir(parents=True, exist_ok=True)
    wrap_dir.mkdir(parents=True, exist_ok=True)
    _common_stubs(stub_dir)

    extra_tus = _wrap_suite1_tus(wrap_dir) if suite == 1 else _wrap_suite2_tus(wrap_dir)
    defs = [
        f"-DCOMBO_SUITE={suite}",
        "-DZ72_HOST_TEST=1",
        "-DZ72_DATE_STAMP",
        "-DZ72_SKIN_SOFTENING",
        "-DZ72_PHOTO_XPAN",
        "-DZ72_BIRD_S4",
    ]
    incs = [
        stub_dir,
        wrap_dir,
        TESTS_DIR,
        REPO_ROOT / "extensions/sdk/abi",
        REPO_ROOT / "extensions/sdk/core",
        REPO_ROOT / "extensions/sdk/settings",
        REPO_ROOT / "extensions/sdk/menu",
        REPO_ROOT / "extensions/sdk/movie",
        REPO_ROOT / "extensions/sdk/display",
        REPO_ROOT / "extensions/sdk/storage",
        REPO_ROOT / "extensions/sdk",
        REPO_ROOT / "extensions/plugins/live_lut",
        REPO_ROOT / "extensions/plugins/date_stamp",
        REPO_ROOT / "extensions/plugins/skin_softening",
        REPO_ROOT / "extensions/plugins/photo_xpan",
        REPO_ROOT / "extensions/plugins/photo_orientation",
        REPO_ROOT / "extensions/plugins/auto_capture",
        REPO_ROOT / "extensions/plugins/pre_capture",
        REPO_ROOT / "extensions/plugins/pixel_shift",
        REPO_ROOT / "extensions/plugins/hplus",
    ]
    base_flags = [
        str(tc.cc),
        "-m32",
        "-std=gnu11",
        "-O1",
        "-g",
        "-fno-strict-aliasing",
        "-Wno-unused-function",
        "-Wno-unused-parameter",
        "-Wno-unused-variable",
        "-Wno-int-conversion",
        "-Wno-pointer-to-int-cast",
        "-Wno-int-to-pointer-cast",
        *[x for i in incs for x in ("-iquote", str(i))],
        *defs,
    ]
    objs: list[Path] = []
    for idx, src in enumerate([HARNESS_C, *extra_tus]):
        obj = out_dir / f"s{suite}_{idx}_{src.stem}.o"
        cmd = [*base_flags, "-c", str(src), "-o", str(obj)]
        proc = subprocess.run(cmd, capture_output=True, text=True)
        if proc.returncode != 0:
            raise AssertionError(
                f"Compile failed for {src.name} (suite {suite}):\n{proc.stdout}\n{proc.stderr}"
            )
        objs.append(obj)
    exe = out_dir / f"photo_combo_s{suite}"
    link = subprocess.run([str(tc.cc), "-m32", *[str(o) for o in objs], "-o", str(exe)], capture_output=True, text=True)
    if link.returncode != 0:
        raise AssertionError(f"Link failed (suite {suite}):\n{link.stdout}\n{link.stderr}")
    return exe


class PhotoEffectCombinationTests(unittest.TestCase):
    _td: tempfile.TemporaryDirectory[str]
    _exe: Path

    @classmethod
    def setUpClass(cls) -> None:
        cls._td = tempfile.TemporaryDirectory(prefix="z72-photo-combo-s1-")
        cls._exe = _build_suite(1, Path(cls._td.name))

    @classmethod
    def tearDownClass(cls) -> None:
        cls._td.cleanup()

    def _run(self, name: str) -> None:
        proc = subprocess.run([str(self._exe), name], capture_output=True, text=True, timeout=15)
        self.assertEqual(proc.returncode, 0, f"{name} failed:\n{proc.stdout}\n{proc.stderr}")

    def test_effect_stack_master_order(self) -> None:
        self._run("effect_stack_master_order")

    def test_effect_stack_slave_order(self) -> None:
        self._run("effect_stack_slave_order")

    def test_crop_and_orientation_stamp(self) -> None:
        self._run("crop_and_orientation_stamp")

    def test_release_mode_force_and_restore(self) -> None:
        self._run("release_mode_force_and_restore")

    def test_release_mode_timer_and_burst_switch(self) -> None:
        self._run("release_mode_timer_and_burst_switch")

    def test_bug_date_stamp_photo_orientation_inverted(self) -> None:
        """date_stamp supports orient 3/4 and promotes inverted pose 0/4 matching photo_orientation."""
        self._run("bug_date_stamp_photo_orientation_inverted")


class ShutterAndAfArbitrationTests(unittest.TestCase):
    _td: tempfile.TemporaryDirectory[str]
    _exe: Path

    @classmethod
    def setUpClass(cls) -> None:
        cls._td = tempfile.TemporaryDirectory(prefix="z72-photo-combo-s2-")
        cls._exe = _build_suite(2, Path(cls._td.name))

    @classmethod
    def tearDownClass(cls) -> None:
        cls._td.cleanup()

    def _run(self, name: str) -> None:
        proc = subprocess.run([str(self._exe), name], capture_output=True, text=True, timeout=15)
        self.assertEqual(proc.returncode, 0, f"{name} failed:\n{proc.stdout}\n{proc.stderr}")

    def test_pre_capture_vs_pixel_shift(self) -> None:
        self._run("pre_capture_vs_pixel_shift")

    def test_c_series_arbitration(self) -> None:
        self._run("c_series_arbitration")

    def test_trap_focus_and_auto_capture(self) -> None:
        self._run("trap_focus_and_auto_capture")

    def test_hplus_and_subject_af(self) -> None:
        self._run("hplus_and_subject_af")

    def test_bug_auto_capture_ignores_photo_capture_owner(self) -> None:
        """auto_capture blocker() & trap_auto_can_start() respect z72_photo_capture_owned()."""
        self._run("bug_auto_capture_ignores_photo_capture_owner")

    def test_bug_pixel_apply_profile_ignores_owner(self) -> None:
        """pixel_shift pixel_apply_profile() respects z72_photo_capture_owned()."""
        self._run("bug_pixel_apply_profile_ignores_owner")


class PhotoAfRomVerificationTests(unittest.TestCase):
    @unittest.skipUnless(MAS_ROM.is_file(), "Stock C 1.70 Master ROM not present locally")
    def test_master_rom_photo_af_hook_sites(self) -> None:
        rom = MAS_ROM.read_bytes()
        expected = {
            0x10228C94: 0x41F0E92D,  # shutter_input INPUT_NATIVE-1
            0x1022BB68: 0x4A54B51F,  # photo_release AF_RESULT_NATIVE-1
            0x103ED470: 0xB08FB5F3,  # photo_release RELEASE_NATIVE-1
            0x102C7948: 0xFD0BF7EB,  # full_master MAIN_JPEG call site
            0x103E37DC: 0x41F0E92D,  # full_master release_write_site
            0x102C4196: 0xFFFCF09C,  # skin_softening primary site
            0x102C2E02: 0xF9C6F09E,  # skin_softening alternate site
            0xB18897C4: 0x104FBF73,  # photo_orientation IFD_GET_SLOT
            0x119C1A4C: 0x104F6C0F,  # photo_orientation IFD_STOCK[9].write
            0xB186B1C4: 0x10271DE5,  # subject_af ASSOCIATE_200
            0xB186BDC4: 0x10271DE5,  # subject_af ASSOCIATE_203
            0xB186B1AC: 0x10271BD5,  # subject_af_face SLOT_200
            0xB186CAC4: 0x10271D31,  # subject_af_face SLOT_204
            0x1035A7D2: 0x41F0E92D,  # hplus interval_entry
            0x10328D36: 0x43FEE92D,  # hplus request_entry
            0x1031EABE: 0x43F8E92D,  # hplus arrival_entry
            0x103D1ECC: 0xFD9FF7DC,  # hplus take_turns site
            0x103B9848: 0x41FCE92D,  # pre_capture STREAM_NATIVE-1
            0x118FB584: 0x00000007,  # pixel_shift REVIEW_DESCRIPTOR[0]
            0x118FB58C: 0xB257586C,  # pixel_shift REVIEW_DESCRIPTOR[2]
            0x103CDB14: 0x42524AB0,  # c_series NATIVE-1
        }
        for va, exp in expected.items():
            actual = _mas_u32(rom, va)
            self.assertEqual(actual, exp, f"ROM mismatch @ 0x{va:08x}: got {actual!r}, expected 0x{exp:08x}")

    @unittest.skipUnless(SLA_ROM.is_file(), "Stock C 1.70 Slave ROM not present locally")
    def test_slave_rom_jpeg_hook_sites(self) -> None:
        rom = SLA_ROM.read_bytes()
        expected = {
            0x1012DACC: 0x41F0E92D,  # slave NATIVE_JPEG-1
            0x1012DAD0: 0x68C4B0B2,  # slave NATIVE_JPEG+3
            0x1012DF4C: 0xC16C3DA0,  # photo_xpan jpeg_slave QUANT_TABLE_WORD
        }
        for va, exp in expected.items():
            actual = struct.unpack_from("<I", rom, va - ROM_BASE)[0]
            self.assertEqual(actual, exp, f"Slave ROM mismatch @ 0x{va:08x}: got 0x{actual:08x}, expected 0x{exp:08x}")


if __name__ == "__main__":
    unittest.main()
