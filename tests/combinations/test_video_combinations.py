# SPDX-License-Identifier: MIT
"""Real-code Host C combination tests for Z 7II video SDK & plugins.

Compiles wrapped real C sources from extensions/ with clang -m32 and verifies:
- Allowed stacks:
  * movie_open_gate (1372P 25p/29.97p/50p High) + movie_bitrate + movie_limit
    + movie_record_countup + movie_rotation + custom_disp movie_time_row
  * movie_raw + movie_limit + movie_record_countup
  * movie_slow_shutter + movie_limit + movie_bitrate
  * movie_nlog + movie_limit + movie_record_countup
- Mutual exclusion & rapid switching:
  * 4x4 z72_movie_mode_claim/available/release matrix
  * 100-cycle rapid OPEN_GATE <-> RAW <-> NLOG <-> SLOW transitions
  * frame_producers zebra lease + firmware slot reset recovery
  * movie_dispatch mux recovery + single movie_ui override rejection
  * Mid-recording stop/error/power-off/card-switch/FAT32-split edge cases
- Verified fixes in extensions/ (all 11 former @unittest.expectedFailure bugs now pass strictly):
  * BUG 1  (movie_limit.c): movie_limit_ui() skips rewriting config+0xd0 when z72_active_movie_timing() is active.
  * BUG 2  (movie_open_gate.c): uninstall() tracks hooks_pending and worker() keeps Z72_MOVIE_OPEN_GATE claimed on failure.
  * BUG 3  (movie_raw_mov_sink.h + movie_raw/record.c): mov_sink_uninstall() checks CAS restores before clearing mov_sink_installed.
  * BUG 4  (movie_slow_shutter.c + frames.h + vfr.h): slow_release_if_clean() verifies ENCODER/GRAPH/codec/VFR hooks are clean.
  * BUG 5  (movie_open_gate.c, movie_slow_shutter/menu.c, c_series/burst.c): z72_open_gate and z72_slow_shutter expose .owns_movie_capture.
  * BUG 6  (movie_slow_shutter.c): z72_slow_shutter_set(1, 1) and manual_movie() check other_movie_capture_owned().
  * BUG 7  (movie_nlog/controls.h): mode_active()/value() report OFF when enable fails, while owns_capture retains mode_claimed safety.
  * BUG 8  (movie_slow_shutter_vfr.h): vfr_prepare() calls z72_movie_mux_ensure().
  * BUG 11 (c_series/burst.c): power-off SAVE teardown still calls z72_og_burst_retire() once.
"""

from __future__ import annotations

import re
import sys
import unittest
from pathlib import Path

TESTS_DIR = Path(__file__).resolve().parents[1]
REPO_ROOT = TESTS_DIR.parent
VP_DIR = TESTS_DIR / "video_pipeline"
HERE = Path(__file__).resolve().parent
for p in (str(TESTS_DIR), str(VP_DIR)):
    if p not in sys.path:
        sys.path.insert(0, p)

import vp_host_util  # noqa: E402

HARNESS = HERE / "video_combo_harness.c"


def _extract_snippet(rel_path: str, start_marker: str, end_marker: str) -> str:
    """Extract an exact verbatim slice from a real repository source file."""
    src = (REPO_ROOT / rel_path).read_text(encoding="utf-8")
    i = src.find(start_marker)
    if i < 0:
        raise AssertionError(f"Start marker not found in {rel_path}: {start_marker!r}")
    j = src.find(end_marker, i)
    if j < 0:
        raise AssertionError(f"End marker not found in {rel_path}: {end_marker!r}")
    return src[i : j + len(end_marker)]


def _movie_capture_spec() -> vp_host_util.WrappedFileSpec:
    return vp_host_util.WrappedFileSpec(
        "extensions/sdk/movie/movie_capture.c",
        "movie_capture_under_test.c",
    )


def _frame_producers_spec() -> vp_host_util.WrappedFileSpec:
    return vp_host_util.WrappedFileSpec(
        "extensions/sdk/display/frame_producers.c",
        "frame_producers_under_test.c",
        transforms=[
            (
                "PRODUCER(standby,__atomic_load_n(&completion[0],__ATOMIC_ACQUIRE))\n"
                "PRODUCER(record,__atomic_load_n(&completion[1],__ATOMIC_ACQUIRE))",
                "PRODUCER(fp_standby,__atomic_load_n(&completion[0],__ATOMIC_ACQUIRE))\n"
                "PRODUCER(fp_record,__atomic_load_n(&completion[1],__ATOMIC_ACQUIRE))",
            ),
            (
                "{STANDBY_SLOT,NATIVE_DONE,standby},{0xb2bd0214u,NATIVE_DONE,done},\n"
                "    {RECORD_SLOT,NATIVE_DONE,record},",
                "{STANDBY_SLOT,NATIVE_DONE,fp_standby},{0xb2bd0214u,NATIVE_DONE,done},\n"
                "    {RECORD_SLOT,NATIVE_DONE,fp_record},",
            ),
            (
                "const u32 handler=(u32)(index ? record : standby);",
                "const u32 handler=(u32)(index ? fp_record : fp_standby);",
            ),
            ("RECORD_SLOT", "FP_RECORD_SLOT"),
            (
                "volatile u32 *slot=(volatile u32 *)producers[i].slot;",
                "volatile u32 *slot=(volatile u32 *)harness_mem(producers[i].slot);",
            ),
            (
                "return (volatile u32 *)slot;",
                "return (volatile u32 *)harness_mem(slot);",
            ),
            (
                "if (!__atomic_compare_exchange_n((volatile u32 *)slot,&current,handler,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)",
                "if (!__atomic_compare_exchange_n((volatile u32 *)harness_mem(slot),&current,handler,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)",
            ),
            (
                "(z72_frame_fn)(target)",
                "(z72_frame_fn)harness_call(target)",
            ),
        ],
    )


def _movie_dispatch_spec() -> vp_host_util.WrappedFileSpec:
    return vp_host_util.WrappedFileSpec(
        "extensions/sdk/movie/movie_dispatch.c",
        "movie_dispatch_under_test.c",
        transforms=[
            (
                "#define WORD(address) (*(volatile z72_u32 *)(address))",
                "#define WORD(address) (*(volatile z72_u32 *)harness_mem((z72_u32)(address)))",
            ),
            (
                "((void (*)(z72_u32))Z72_MOVIE_RECORD_NATIVE)(events);",
                "((void (*)(z72_u32))harness_call(Z72_MOVIE_RECORD_NATIVE))(events);",
            ),
            (
                "z72_movie_finish next=z72_services->movie_track ?\n"
                "        (z72_movie_finish)((z72_u32)movie_rot_header|1u) : (z72_movie_finish)0x10539795u;",
                "z72_movie_finish next=z72_services->movie_track ?\n"
                "        (z72_movie_finish)mock_rot_header_finish : (z72_movie_finish)harness_call(0x10539795u);",
            ),
            (
                "copy_code(movie_rot_header,0x10539794u,MROT_HEADER_SIZE,0x32842c20u)",
                "mock_copy_code(movie_rot_header,0x10539794u,MROT_HEADER_SIZE,0x32842c20u)",
            ),
            (
                "write_call((z72_u32)movie_rot_header+0x01cu,stub,(z72_u32)z72_services->movie_track);",
                "mock_write_call((z72_u32)movie_rot_header+0x01cu,stub,(z72_u32)z72_services->movie_track);",
            ),
            (
                "clean_code(movie_rot_header,sizeof(movie_rot_header));",
                "mock_clean_code(movie_rot_header,sizeof(movie_rot_header));",
            ),
        ],
    )


def _movie_mux_shadows_spec() -> vp_host_util.WrappedFileSpec:
    return vp_host_util.WrappedFileSpec(
        "extensions/sdk/movie/movie_mux_shadows.h",
        "movie_mux_shadows.h",
        transforms=[
            ('#include "code_copy.h"', "/* mocked by video_combo_harness.c */"),
            (
                "write_call((z72_u32)code+calls[i][0],stub,calls[i][1]);",
                "mock_write_call((z72_u32)code+calls[i][0],stub,calls[i][1]);",
            ),
            (
                "if (*(volatile z72_u32 *)Z72_MUX_CONTROL_SLOT!=Z72_MUX_CONTROL || *(volatile z72_u32 *)MUX_TASK_SLOT!=MUX_TASK_NATIVE ||\n"
                "        copy_code(movie_mux_task,MUX_TASK_NATIVE&~1u,MUX_TASK_SIZE,0xae9e7b13u) ||\n"
                "        copy_code(movie_mux_close,0x104deaf0u,MUX_CLOSE_SIZE,0x9832d685u)) return 0;",
                "if (*(volatile z72_u32 *)harness_mem(Z72_MUX_CONTROL_SLOT)!=Z72_MUX_CONTROL || *(volatile z72_u32 *)harness_mem(MUX_TASK_SLOT)!=MUX_TASK_NATIVE ||\n"
                "        mock_copy_code(movie_mux_task,MUX_TASK_NATIVE&~1u,MUX_TASK_SIZE,0xae9e7b13u) ||\n"
                "        mock_copy_code(movie_mux_close,0x104deaf0u,MUX_CLOSE_SIZE,0x9832d685u)) return 0;",
            ),
            (
                "write_call((z72_u32)movie_mux_task+0x04au,stub,open);",
                "mock_write_call((z72_u32)movie_mux_task+0x04au,stub,open);",
            ),
            (
                "write_call((z72_u32)movie_mux_task+0x1c2u,stub+8u,split);",
                "mock_write_call((z72_u32)movie_mux_task+0x1c2u,stub+8u,split);",
            ),
            (
                "write_call((z72_u32)movie_mux_task+0x22cu,stub+16u,(z72_u32)movie_mux_close|1u);",
                "mock_write_call((z72_u32)movie_mux_task+0x22cu,stub+16u,(z72_u32)movie_mux_close|1u);",
            ),
            (
                "write_call((z72_u32)movie_mux_close+0x0beu,stub,header);",
                "mock_write_call((z72_u32)movie_mux_close+0x0beu,stub,header);",
            ),
            (
                "clean_code(movie_mux_task,sizeof(movie_mux_task));\n"
                "    clean_code(movie_mux_close,sizeof(movie_mux_close));\n"
                "    sync_code();\n"
                "    z72_u32 expected=MUX_TASK_NATIVE;\n"
                "    return __atomic_compare_exchange_n((volatile z72_u32 *)MUX_TASK_SLOT,&expected,",
                "mock_clean_code(movie_mux_task,sizeof(movie_mux_task));\n"
                "    mock_clean_code(movie_mux_close,sizeof(movie_mux_close));\n"
                "    mock_sync_code();\n"
                "    z72_u32 expected=MUX_TASK_NATIVE;\n"
                "    return __atomic_compare_exchange_n((volatile z72_u32 *)harness_mem(MUX_TASK_SLOT),&expected,",
            ),
        ],
    )


def _movie_ui_spec() -> vp_host_util.WrappedFileSpec:
    return vp_host_util.WrappedFileSpec(
        "extensions/sdk/movie/movie_ui.c",
        "movie_ui_under_test.c",
        strip_asm=True,
        transforms=[
            (
                "#define UI_SLOT (*(volatile u32 *)0xb2982114u)",
                "#define UI_SLOT (*(volatile u32 *)harness_mem(0xb2982114u))",
            ),
            (
                "((void (*)(u32))UI_NATIVE)(events);",
                "((void (*)(u32))harness_call(UI_NATIVE))(events);",
            ),
        ],
    )


def _bitrate_spec() -> vp_host_util.WrappedFileSpec:
    return vp_host_util.WrappedFileSpec(
        "extensions/plugins/movie_bitrate/bitrate.c",
        "bitrate_under_test.c",
        transforms=[
            lambda s: vp_host_util.rewrite_naked_functions(s, ("copy_profile_hook",)),
            ('#include "settings.h"', "/* mocked by harness */"),
            ('#include "movie_menu.h"', "/* mocked by harness */"),
            ('#include "setup_switch.h"', "/* mocked by harness */"),
            ("#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))", "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))"),
            ("#define WORD(a) (*(const volatile u32 *)(a))", "#define WORD(a) (*(const volatile u32 *)harness_mem((u32)(a)))"),
            ("#define HALF(a) (*(const volatile unsigned short *)(a))", "#define HALF(a) (*(const volatile unsigned short *)harness_mem((u32)(a)))"),
            (
                "const struct video_mode *table=(const struct video_mode *)MODE_TABLE;",
                "const struct video_mode *table=(const struct video_mode *)harness_mem(MODE_TABLE);",
            ),
            (
                "const struct video_mode *mode=(const struct video_mode *)MODE_TABLE+UHD_25_HIGH;",
                "const struct video_mode *mode=(const struct video_mode *)harness_mem(MODE_TABLE)+UHD_25_HIGH;",
            ),
            (".prepare=prepare,", ".prepare=br_prepare,"),
            ("static const struct setup_switch_menu *prepare(", "static const struct setup_switch_menu *br_prepare("),
        ],
    )


def _movie_limit_spec() -> vp_host_util.WrappedFileSpec:
    return vp_host_util.WrappedFileSpec(
        "extensions/plugins/movie_limit/movie_limit.c",
        "movie_limit_under_test.c",
        transforms=[
            ("#define ML_WORD(a) (*(volatile z72_u32 *)(a))", "#define ML_WORD(a) (*(volatile z72_u32 *)harness_mem((z72_u32)(a)))"),
            ("#define ML_BYTE(a) (*(volatile unsigned char *)(a))", "#define ML_BYTE(a) (*(volatile unsigned char *)harness_mem((z72_u32)(a)))"),
            ("#define ML_CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))", "#define ML_CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))"),
            (".register_services=register_services,", ".register_services=ml_register_services,"),
            ("static void register_services(", "static void ml_register_services("),
        ],
    )


def _countup_spec() -> vp_host_util.WrappedFileSpec:
    return vp_host_util.WrappedFileSpec(
        "extensions/plugins/movie_record_countup/countup.c",
        "countup_under_test.c",
        transforms=[
            ('#include "display_state.h"', "/* mocked by harness */"),
            ('#include "movie_menu.h"', "/* mocked by harness */"),
            ('#include "setup_switch.h"', "/* mocked by harness */"),
            (
                "Z72_DISPLAY_BYTE(MOVIE_PHASE)",
                "(*(volatile unsigned char *)harness_mem(MOVIE_PHASE))",
            ),
            (
                "Z72_DISPLAY_WORD(MOVIE_ELAPSED_MS)",
                "(*(volatile u32 *)harness_mem(MOVIE_ELAPSED_MS))",
            ),
            (
                "u32 (*format)(char *,u32,const char *,...)=(void *)0x103fd621u;",
                "u32 (*format)(char *,u32,const char *,...)=(u32 (*)(char *,u32,const char *,...))harness_call(0x103fd621u);",
            ),
            (
                "Z72_SWITCH_CALL(0x10523b8du,void,u32,u32,u32,const char *,u32)",
                "((void (*)(u32,u32,u32,const char *,u32))harness_call(0x10523b8du))",
            ),
            (".prepare=prepare,", ".prepare=cu_prepare,"),
            ("static const struct setup_switch_menu *prepare(", "static const struct setup_switch_menu *cu_prepare("),
        ],
    )


def _rotation_spec() -> vp_host_util.WrappedFileSpec:
    return vp_host_util.WrappedFileSpec(
        "extensions/plugins/movie_rotation/movie_rotation.c",
        "movie_rotation_under_test.c",
        transforms=[
            ("#define MROT_WORD(address) (*(volatile z72_u32 *)(address))", "#define MROT_WORD(address) (*(volatile z72_u32 *)harness_mem((z72_u32)(address)))"),
            ("#define MROT_NATIVE(address, result, ...) ((result (*)(__VA_ARGS__))(address))", "#define MROT_NATIVE(address, result, ...) ((result (*)(__VA_ARGS__))harness_call(address))"),
            (".register_services=register_services,", ".register_services=mrot_register_services,"),
            ("static void register_services(", "static void mrot_register_services("),
        ],
    )


def _og_mux_header_hdr() -> str:
    body = _extract_snippet(
        "extensions/plugins/movie_open_gate/open_gate_live_codec.h",
        "static int live_known_raster(",
        "store(&og_record_trace[OG_REC_MUX_HEADER],1u);\n}",
    )
    return (
        "enum { LIVE_MUX_WORK=0xb1f58dc8u, LIVE_MUX_OFFSET=0x800u, LIVE_W=2058u, LIVE_H=1372u,\n"
        "       LIVE_PITCH=2080u, LIVE_ROWS=1392u, ENC_WIDTH=1920u, ENC_HEIGHT=1080u,\n"
        "       OG_REC_MUX_HEADER=0 };\n"
        "#define OG_WORD(a) (*(volatile u32 *)harness_mem((u32)(a)))\n"
        "#define OG_BYTE(a) (*(volatile u8 *)harness_mem((u32)(a)))\n"
        "static u32 og_record_trace[1];\n"
        "static inline u32 og_load(const u32 *p) { return *p; }\n"
        "static inline void og_store(u32 *p, u32 v) { *p = v; mock_og_mux_header_trace = v; }\n"
        "static inline int live_mux_sps(u32 entry, u32 cap) { return cap >= 0x56u && memcmp((const void *)(entry + 0x52u), \"avcC\", 4) == 0; }\n"
        + body.replace("WORD(", "OG_WORD(")
        .replace("BYTE(", "OG_BYTE(")
        .replace("load(&live_codec_configured)", "og_load(&mock_og_live_configured)")
        .replace("store(&og_record_trace[OG_REC_MUX_HEADER],1u);", "og_store(&og_record_trace[OG_REC_MUX_HEADER],1u);")
        .replace("live_be16(", "og_be16((const u8 *)(")
        .replace("))", "))")
        .replace("live_set_be16(entry+0x20u,LIVE_W);", "og_set_be16((u8 *)(entry+0x20u),LIVE_W);")
        .replace("live_set_be16(entry+0x22u,LIVE_H);", "og_set_be16((u8 *)(entry+0x22u),LIVE_H);")
        .replace("og_be16((const u8 *)(entry+0x20u)", "og_be16((const u8 *)(entry+0x20u))")
        .replace("og_be16((const u8 *)(entry+0x22u)", "og_be16((const u8 *)(entry+0x22u))")
        + "\n"
    )


def _og_mux_header_clean_hdr() -> str:
    body = _extract_snippet(
        "extensions/plugins/movie_open_gate/open_gate_live_codec.h",
        "static int live_known_raster(",
        "store(&og_record_trace[OG_REC_MUX_HEADER],1u);\n}",
    )
    body = body.replace("WORD(", "OG_WORD(").replace("BYTE(", "OG_BYTE(")
    body = body.replace("load(&live_codec_configured)", "og_load(&mock_og_live_configured)")
    body = body.replace("store(&og_record_trace[OG_REC_MUX_HEADER],1u);", "og_store(&og_record_trace[OG_REC_MUX_HEADER],1u);")
    body = re.sub(r"live_be16\(([^)]+)\)", r"og_be16((const u8 *)(\1))", body)
    body = re.sub(r"live_set_be16\(([^,]+),([^)]+)\)", r"og_set_be16((u8 *)(\1),\2)", body)
    return (
        "enum { LIVE_MUX_WORK=0xb1f58dc8u, LIVE_MUX_OFFSET=0x800u, LIVE_W=2058u, LIVE_H=1372u,\n"
        "       LIVE_PITCH=2080u, LIVE_ROWS=1392u, ENC_WIDTH=1920u, ENC_HEIGHT=1080u,\n"
        "       OG_REC_MUX_HEADER=0 };\n"
        "#define OG_WORD(a) (*(volatile u32 *)harness_mem((u32)(a)))\n"
        "#define OG_BYTE(a) (*(volatile u8 *)harness_mem((u32)(a)))\n"
        "static u32 og_record_trace[1];\n"
        "static inline u32 og_load(const u32 *p) { return *p; }\n"
        "static inline void og_store(u32 *p, u32 v) { *p = v; mock_og_mux_header_trace = v; }\n"
        "static inline int live_mux_sps(u32 entry, u32 cap) { return cap >= 0x56u && memcmp((const void *)(entry + 0x52u), \"avcC\", 4) == 0; }\n"
        + body
        + "\n"
    )


def _custom_disp_time_row_hdr() -> str:
    body = _extract_snippet(
        "extensions/plugins/custom_disp/cycle.c",
        "static const struct z72_inline_site movie_time_site={",
        "return 1;\n}",
    )
    body = body.replace("DISP_BYTE(", "(*(volatile u8 *)harness_mem(").replace("DISP_WORD(", "(*(volatile u32 *)harness_mem(")
    # Fix closing paren for the two macros via clean regex
    raw = _extract_snippet(
        "extensions/plugins/custom_disp/cycle.c",
        "static const struct z72_inline_site movie_time_site={",
        "return 1;\n}",
    )
    return (
        "enum { DISP_MOVIE = 2u, DISP_MOVIE_LCD = 2u };\n"
        "static u32 active_target = DISP_MOVIE_LCD;\n"
        "static u32 disp_context(void) { return DISP_MOVIE_LCD; }\n"
        "#define DISP_BYTE(a) (*(volatile u8 *)harness_mem((u32)(a)))\n"
        "#define DISP_WORD(a) (*(volatile u32 *)harness_mem((u32)(a)))\n"
        "#define DISP_CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))\n"
        + raw
        + "\n"
    )


def _raw_tail_hdr() -> str:
    body = _extract_snippet(
        "extensions/plugins/movie_raw/record.c",
        "void raw_movie_ui(u32 events,void (*next)(u32))",
        "failed:\n    if (claimed_now && __atomic_exchange_n(&raw_mode_claimed,0u,__ATOMIC_ACQ_REL))\n"
        "        z72_movie_mode_release(Z72_MOVIE_RAW);\n    return 0;\n}",
    )
    body = body.replace(
        "volatile unsigned char *slot=(volatile unsigned char *)0xb298239cu;",
        "volatile unsigned char *slot=(volatile unsigned char *)harness_mem(0xb298239cu);",
    )
    return body + "\n"


def _og_teardown_hdr() -> str:
    hook_table = _extract_snippet(
        "extensions/plugins/movie_open_gate/movie_open_gate.c",
        "static const struct {u32 slot,native,hook;} hooks[]={",
        "    hooks_pending=remaining;\n    return !remaining;\n}",
    )
    worker_td = _extract_snippet(
        "extensions/plugins/movie_open_gate/movie_open_gate.c",
        "} else if ((stage==RESTORED || stage==DECLINED)",
        "z72_movie_mode_release(Z72_MOVIE_OPEN_GATE);\n            }\n        }",
    )
    og_desc = _extract_snippet(
        "extensions/plugins/movie_open_gate/movie_open_gate.c",
        '__attribute__((visibility("hidden"))) const struct z72_feature z72_open_gate={',
        "};",
    )
    has_owns = 1 if ".owns_movie_capture" in og_desc else 0
    return (
        "enum { IDLE=0, PRIME, STARTING, WIDE, RESTORED, DECLINED, SUSPENDED };\n"
        "enum { META_SLOT=0xb1887e84u, META_NATIVE=0x10327977u, SENSOR_SLOT=0xb23ed64cu, SENSOR_NATIVE=0x1026c66fu,\n"
        "       NOTICE_SLOT=0xb1868534u, NOTICE_NATIVE=0x10394d07u, RAW_IRQ_SLOT=0xb2b5e098u, RAW_IRQ_NATIVE=0x1020a9b3u,\n"
        "       ISP_TASK_SLOT=0xb1864800u, ISP_TASK_NATIVE=0x10260001u, MIPU_SUBMIT_SLOT=0xb1864804u, MIPU_SUBMIT_NATIVE=0x10260003u,\n"
        "       MIPU_WRITER_SLOT=0xb1864808u, MIPU_WRITER_NATIVE=0x10260005u, OG_STANDBY_PLAN_SLOT=0xb186480cu, OG_STANDBY_PLAN_NATIVE=0x10260007u,\n"
        "       OG_STANDBY_WRITER_SLOT=0xb1864810u, OG_STANDBY_SUBMIT_SLOT=0xb1864814u,\n"
        "       OG_STANDBY_COMPLETION_SLOT=0xb2bcf490u, NLOG_DONE_SLOT=0xb2bd0f98u, NLOG_DONE_NATIVE=0x10269d37u,\n"
        "       NATIVE_GRAPH_SLOT=0xb2bd0fa4u, NATIVE_GRAPH=0x10269f0du,\n"
        "       LIVE_CODEC_SLOT=0xb1d41b2cu, LIVE_CODEC_NATIVE=0x1075bb95u,\n"
        "       LIVE_CODEC_CB=0xb1808d50u, LIVE_CODEC_CB_NATIVE=0x104861bbu,\n"
        "       OG_RECORD_TASK_SLOT=0xb1864818u, OG_RECORD_TASK_NATIVE=0x10260009u,\n"
        "       NATIVE_A8_HANDLE=0xb26b4cecu, PENDING_STOP=0xb26b38c8u,\n"
        "       RAW_MOVIE_PHASE=0xb1811788u, RAW_ENCODER_PHASE=0xb181176cu, LIVE_CODEC_STATE=0xb1808d48u };\n"
        "static void capture_notify(void) {}\n"
        "static void sensor_task(void) {}\n"
        "static void sensor_notice(void) {}\n"
        "static void raw_irq(void) {}\n"
        "static void isp_task(void) {}\n"
        "static void mipu_submit(void) {}\n"
        "static void mipu_writer(void) {}\n"
        "static void og_standby_plan(void) {}\n"
        "static void standby_completion(void) {}\n"
        "static void record_completion(void) {}\n"
        "static void native_writer_graph(void) {}\n"
        "static void live_codec_task(void) {}\n"
        "static void live_output(void) {}\n"
        "static void og_record_task(void) {}\n"
        "static u32 state, wide_input, og_record_busy, og_full_showing, live_codec_active, og_i_refresh_pending;\n"
        "static inline u32 load(const u32 *p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }\n"
        "static inline void store(u32 *p, u32 v) { __atomic_store_n(p, v, __ATOMIC_RELEASE); }\n"
        "#define WORD(a) (*(volatile u32 *)harness_mem((u32)(a)))\n"
        "#define BYTE(a) (*(volatile u8 *)harness_mem((u32)(a)))\n"
        "static int nlog_completion_prepare(void (*fn)(u32,u32,u32,u32)) { (void)fn; return 1; }\n"
        "static void capture_completed(u32 a,u32 b,u32 c,u32 d) { (void)a;(void)b;(void)c;(void)d; }\n"
        "static void og_record_discard(void) {}\n"
        + hook_table
        + "\nenum { OG_HOOK_COUNT = sizeof(hooks) / sizeof(hooks[0]) };\n"
        f"static const int og_has_owns_movie_capture = {has_owns};\n"
        "static int og_size_pick_check(void) { return (load(&state)==IDLE && !z72_movie_mode_available(Z72_MOVIE_OPEN_GATE)) ? 1 : 0; }\n"
        "static void worker_teardown_step(void) {\n"
        "    const u32 stage = load(&state);\n"
        "    if (0) {\n"
        + worker_td
        + "\n}\n"
    )


def _slow_teardown_hdr() -> str:
    other_owned_fn = _extract_snippet(
        "extensions/plugins/movie_slow_shutter/movie_slow_shutter.c",
        "static int other_movie_capture_owned(void)",
        "    return 0;\n}",
    )
    release_fn = _extract_snippet(
        "extensions/plugins/movie_slow_shutter/movie_slow_shutter.c",
        "static void slow_release_if_clean(void)\n{",
        "z72_movie_mode_release(Z72_MOVIE_SLOW);\n    }\n}",
    )
    set_fn = _extract_snippet(
        "extensions/plugins/movie_slow_shutter/movie_slow_shutter.c",
        "int z72_slow_shutter_set(u32 on,int persist)",
        "else z72_task_wake_signal(&slow_wake);\n    return 1;\n}",
    )
    owns_fn = _extract_snippet(
        "extensions/plugins/movie_slow_shutter/movie_slow_shutter.c",
        "int z72_slow_shutter_owns_capture(void)",
        "!=CAPTURE_IDLE;\n}",
    )
    vfr_prep = _extract_snippet(
        "extensions/plugins/movie_slow_shutter/movie_slow_shutter_vfr.h",
        "static int vfr_prepare(u32 audio_mode)",
        "vfr_codec_installed=1;\n    return 1;\n}",
    )
    slow_desc = _extract_snippet(
        "extensions/plugins/movie_slow_shutter/menu.c",
        '__attribute__((visibility("hidden"))) const struct z72_feature z72_slow_shutter={',
        "};",
    )
    has_owns = 1 if ".owns_movie_capture" in slow_desc else 0
    return (
        "enum { CAPTURE_IDLE=0, ENCODER_SLOT=0xb1f58dfcu, ENCODER_NATIVE=0x10485e77u,\n"
        "       GRAPH_SLOT=0xb2bd0fa4u, GRAPH_NATIVE=0x10269f0du,\n"
        "       VFR_CODEC_SLOT=0xb1d41b2cu, VFR_CODEC_NATIVE=0x1075bb95u,\n"
        "       RAW_MOVIE_PHASE=0xb1811788u, RAW_ENCODER_PHASE=0xb181176cu };\n"
        "#define WORD(a) (*(volatile u32 *)harness_mem((u32)(a)))\n"
        "#define BYTE(a) (*(volatile u8 *)harness_mem((u32)(a)))\n"
        "static u32 enabled, slow_mode_claimed, preview_rate, stock_count, capture, capture_fault;\n"
        "static u32 worker_running, encoder_task, vfr_codec_task, vfr_aac_trim_installed, vfr_aac_budget_installed, vfr_prepared;\n"
        "static int graph_installed, vfr_codec_installed;\n"
        "static struct { u32 codec_slot; } output;\n"
        "static struct z72_task_wake slow_wake;\n"
        "static u32 z72_slow_shutter_enabled(void) { return __atomic_load_n(&enabled, __ATOMIC_ACQUIRE); }\n"
        "static int vfr_build_dispatch(u32 fn) { (void)fn; return 1; }\n"
        "static void vfr_rec_clock(void) {}\n"
        + owns_fn
        + "\n"
        "static int mock_other_movie_owns(void) { return mock_capture_owned; }\n"
        "static const struct z72_feature z72_slow_shutter = { .owns_movie_capture = z72_slow_shutter_owns_capture };\n"
        "static const struct z72_feature mock_other_feature = { .owns_movie_capture = mock_other_movie_owns };\n"
        "static const struct z72_feature mock_empty_feature = { 0 };\n"
        "const struct z72_feature *z72_feature_registry[Z72_FEATURE_COUNT] = {\n"
        "    &z72_slow_shutter, &mock_other_feature, &mock_empty_feature, &mock_empty_feature\n"
        "};\n"
        + other_owned_fn
        + "\n"
        + release_fn
        + "\n"
        + set_fn
        + "\n"
        + vfr_prep.replace("static int vfr_prepare(", "static int vfr_prepare_check(")
        + f"\nstatic const int slow_has_owns_movie_capture = {has_owns};\n"
    )


def _nlog_teardown_hdr() -> str:
    controls_top = _extract_snippet(
        "extensions/plugins/movie_nlog/controls.h",
        "static int enabled(void)",
        "if (load(&mode_claimed)) {\n        publish(&mode_claimed,0);\n        z72_movie_mode_release(Z72_MOVIE_NLOG);\n    }\n    return 1;\n}",
    )
    fat32_cap = _extract_snippet(
        "extensions/plugins/movie_nlog/record.h",
        "const u32 split=load(&split_choice);",
        "file_cap=0xfffff000ull;\n    }",
    )
    return (
        "enum { IDLE=0, WARM=1, OFF=0 };\n"
        "#define BYTE(a) (*(volatile u8 *)harness_mem((u32)(a)))\n"
        "static inline u32 load(const u32 *p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }\n"
        "static inline void publish(u32 *p, u32 v) { __atomic_store_n(p, v, __ATOMIC_RELEASE); }\n"
        "static u32 nlog_done_enabled, mode_claimed, encoder_pending, split_choice, session, stage;\n"
        "static u32 updates, previous, stable, table_match, wait_count, failed;\n"
        "static struct z72_task_wake capture_wake, card_wake;\n"
        "static struct { int dummy; } producer, writer;\n"
        "static int reap_encoder(void) { return 1; }\n"
        "static enum z72_inline_result z72_raw_input_install(void) { return Z72_INLINE_READY; }\n"
        "void z72_task_wake_init(struct z72_task_wake *w) { memset(w, 0, sizeof(*w)); }\n"
        "static int start_worker(void *t, void (*f)(void *), u32 c) { (void)t;(void)f;(void)c; return 1; }\n"
        "static void capture_worker(void *u) { (void)u; }\n"
        "static void card_worker(void *u) { (void)u; }\n"
        "static int install(void) { return mock_install_ok; }\n"
        "static int uninstall(void) { return mock_uninstall_ok; }\n"
        + controls_top
        + "\nstatic unsigned long long compute_nlog_file_cap(char drive, u32 split_val) {\n"
        "    split_choice = split_val;\n"
        "    unsigned long long file_cap = 0;\n"
        + fat32_cap
        + "\n    return file_cap;\n}\n"
    )


def _c_series_hdr() -> str:
    free_cam = _extract_snippet(
        "extensions/plugins/c_series/burst.c",
        "static int free_camera(void)",
        "return !z72_photo_capture_owned(&z72_c_series) && !z72_movie_capture_owned();\n}",
    )
    movie_h = _extract_snippet(
        "extensions/plugins/c_series/movie.h",
        "static const u32 native_io[]={",
        "__atomic_compare_exchange_n(&table[i],&expected,native_io[i],0,\n"
        "                                               __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);\n    }\n}",
    )
    og_desc = _extract_snippet(
        "extensions/plugins/movie_open_gate/movie_open_gate.c",
        '__attribute__((visibility("hidden"))) const struct z72_feature z72_open_gate={',
        "};",
    )
    slow_desc = _extract_snippet(
        "extensions/plugins/movie_slow_shutter/menu.c",
        '__attribute__((visibility("hidden"))) const struct z72_feature z72_slow_shutter={',
        "};",
    )
    og_has_owns = 1 if ".owns_movie_capture" in og_desc else 0
    slow_has_owns = 1 if ".owns_movie_capture" in slow_desc else 0
    retire_block = _extract_snippet(
        "extensions/plugins/c_series/burst.c",
        "if (mode->fps!=120) {",
        "if (!retired && !z72_photo_powering_off() && !error) error=55;\n            }",
    )
    return (
        "enum { MUX=0xb1f2d598u, DISCARD=0x5a720001u, WAITING=1, OPEN, CLOSED, ARMED=1 };\n"
        "#define LOAD(x) __atomic_load_n(&(x), __ATOMIC_ACQUIRE)\n"
        "#define STORE(x,v) __atomic_store_n(&(x), (v), __ATOMIC_RELEASE)\n"
        "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))\n"
        f"enum {{ OG_HAS_OWNS_MOVIE_CAPTURE = {og_has_owns}, SLOW_HAS_OWNS_MOVIE_CAPTURE = {slow_has_owns} }};\n"
        "static u32 mux, state, error;\n"
        "static const struct z72_feature z72_c_series = {0};\n"
        "static void wake_worker(void) {}\n"
        + free_cam
        + "\n"
        + movie_h.replace("(void *)MUX", "(void *)harness_mem(MUX)")
        + "\nstatic void c_series_save_retire_step(u32 fps) {\n"
        "    struct { u32 fps; } m = { fps }, *cmode = &m;\n"
        + retire_block.replace("mode->fps", "cmode->fps")
        + "\n}\n"
    )


def _common_extra_headers() -> dict[str, str]:
    return {
        "feature_registry.h": "#define Z72_FEATURE_COUNT 4\n",
        "code_copy.h": "/* mocked by video_combo_harness.c */\n",
        "inline_call.h": (
            "#ifndef Z72_INLINE_CALL_H\n#define Z72_INLINE_CALL_H\n"
            "enum z72_inline_result { Z72_INLINE_BUSY, Z72_INLINE_READY, Z72_INLINE_MISMATCH };\n"
            "struct z72_inline_site { z72_u32 site, original, continuation, island; };\n"
            "enum z72_inline_result z72_inline_call_install(const struct z72_inline_site *s, z72_u32 t);\n"
            "#endif\n"
        ),
        "diagnostics.h": (
            "#ifndef Z72_DIAGNOSTICS_H\n#define Z72_DIAGNOSTICS_H\n"
            "struct z72_diagnostic_log { int unused; };\n"
            "struct z72_diagnostics_source { const char *name; void (*collect)(struct z72_diagnostic_log *); };\n"
            "void z72_diagnostics_text(struct z72_diagnostic_log *l, const char *k, const char *v);\n"
            "void z72_diagnostics_u32(struct z72_diagnostic_log *l, const char *k, z72_u32 v);\n"
            "#endif\n"
        ),
        "extension_settings.h": (
            "#ifndef Z72_EXTENSION_SETTINGS_H\n#define Z72_EXTENSION_SETTINGS_H\n"
            "struct extension_settings_file { const char *name; z72_u32 magic; int (*valid)(z72_u32); };\n"
            "struct extension_settings_profile { struct extension_settings_file *file; const z72_u32 *defaults; z72_u32 count; int (*restore)(const z72_u32 *, z72_u32); };\n"
            "#define Z72_EXTENSION_SETTINGS(n,m,v) {n,m,v}\n"
            "int extension_settings_save(struct extension_settings_file *f, z72_u32 v);\n"
            "#endif\n"
        ),
        "task_wake.h": (
            "#ifndef Z72_TASK_WAKE_H\n#define Z72_TASK_WAKE_H\n"
            "enum { Z72_WAKE_FOREVER = 0xffffffffu };\n"
            "struct z72_task_wake { z72_u32 id; };\n"
            "void z72_task_wake_init(struct z72_task_wake *w);\n"
            "void z72_task_wake_signal(struct z72_task_wake *w);\n"
            "int z72_task_wake_wait(struct z72_task_wake *w, z72_u32 timeout_ms);\n"
            "#endif\n"
        ),
        "movie_options.h": "struct z72_movie_option { z72_u32 a,b,c[5]; };\n",
        "setup_switch_stub.h": "",
        "setup_switch.h": (
            "#ifndef Z72_SETUP_SWITCH_H\n#define Z72_SETUP_SWITCH_H\n"
            "struct setup_switch_menu { z72_u32 header[4], callbacks[4], title[2]; };\n"
            "void setup_switch_prepare(struct setup_switch_menu *m, z72_u32 id, const z72_menu_callback *a, void (*init)(const z72_u32 *));\n"
            "void setup_switch_page_init(const z72_u32 *p, z72_u32 t, z72_u32 id);\n"
            "#endif\n"
        ),
        "raw.h": "int raw_enabled(void); int raw_irq_installed(void); void raw_movie_ui(z72_u32, void (*)(z72_u32));\n",
    }


def _run_suite(
    suite: str,
    wrapped: list[vp_host_util.WrappedFileSpec],
    extra_headers: dict[str, str] | None = None,
    extra_defines: tuple[str, ...] = (),
) -> tuple[bool, str]:
    headers = _common_extra_headers()
    if extra_headers:
        headers.update(extra_headers)
    return vp_host_util.run_plugin_harness(
        files_to_copy={},
        wrapped_files=wrapped,
        extra_headers=headers,
        harness_path=HARNESS,
        defines=(suite, *extra_defines),
    )


class TestVideoCombinations(unittest.TestCase):
    # ------------------------------------------------------------------
    # Core SDK: mutual exclusion matrix, rapid switching, zebra leases
    # ------------------------------------------------------------------
    def test_core_sdk_matrix_switching_zebra_dispatch_and_ui(self) -> None:
        ok, out = _run_suite(
            "COMBO_SUITE_CORE_SDK",
            [
                _movie_capture_spec(),
                _frame_producers_spec(),
                _movie_dispatch_spec(),
                _movie_mux_shadows_spec(),
                _movie_ui_spec(),
            ],
        )
        self.assertTrue(ok, f"Core SDK combination suite failed:\n{out}")

    # ------------------------------------------------------------------
    # Allowed stacks
    # ------------------------------------------------------------------
    def test_open_gate_stack_with_bitrate_limit_countup_rotation_and_disp(self) -> None:
        ok, out = _run_suite(
            "COMBO_SUITE_ALLOWED_OG_STACK",
            [
                _movie_capture_spec(),
                _bitrate_spec(),
                _movie_limit_spec(),
                _countup_spec(),
                _rotation_spec(),
            ],
            extra_headers={
                "og_mux_header_under_test.h": _og_mux_header_clean_hdr(),
                "custom_disp_time_row_under_test.h": _custom_disp_time_row_hdr(),
            },
        )
        self.assertTrue(ok, f"Allowed Open Gate stack suite failed:\n{out}")

    def test_limit_interactions_raw_slow_hd_nlog_fat32_and_card_switch(self) -> None:
        ok, out = _run_suite(
            "COMBO_SUITE_LIMIT_INTERACTIONS",
            [
                _movie_capture_spec(),
                _movie_dispatch_spec(),
                _movie_mux_shadows_spec(),
                _movie_ui_spec(),
                _movie_limit_spec(),
                _bitrate_spec(),
                _countup_spec(),
            ],
        )
        self.assertTrue(ok, f"movie_limit interaction suite failed:\n{out}")

    # ------------------------------------------------------------------
    # Plugin teardown / exclusion / recovery suites
    # ------------------------------------------------------------------
    def test_movie_raw_sink_ui_and_claim_lifecycle(self) -> None:
        ok, out = _run_suite(
            "COMBO_SUITE_RAW_TEARDOWN",
            [
                _movie_capture_spec(),
                vp_host_util.WrappedFileSpec(
                    "extensions/plugins/movie_raw/movie_raw_mov_sink.h",
                    "movie_raw_mov_sink.h",
                    transforms=[
                        (
                            "u32 *const slots=(u32 *)MOV_FILE_CALLBACKS;",
                            "u32 *const slots=(u32 *)harness_mem(MOV_FILE_CALLBACKS);",
                        ),
                    ],
                ),
            ],
            extra_headers={"raw_tail_under_test.h": _raw_tail_hdr()},
        )
        self.assertTrue(ok, f"movie_raw teardown suite failed:\n{out}")

    def test_movie_open_gate_rollback_and_exclusion(self) -> None:
        ok, out = _run_suite(
            "COMBO_SUITE_OPEN_GATE_TEARDOWN",
            [_movie_capture_spec()],
            extra_headers={"og_teardown_under_test.h": _og_teardown_hdr()},
        )
        self.assertTrue(ok, f"movie_open_gate teardown suite failed:\n{out}")

    def test_movie_slow_shutter_exclusion_and_poweroff(self) -> None:
        ok, out = _run_suite(
            "COMBO_SUITE_SLOW_SHUTTER_TEARDOWN",
            [_movie_capture_spec()],
            extra_headers={"slow_teardown_under_test.h": _slow_teardown_hdr()},
        )
        self.assertTrue(ok, f"movie_slow_shutter teardown suite failed:\n{out}")

    def test_movie_nlog_exclusion_fat32_and_rollback(self) -> None:
        ok, out = _run_suite(
            "COMBO_SUITE_NLOG_TEARDOWN",
            [_movie_capture_spec()],
            extra_headers={"nlog_teardown_under_test.h": _nlog_teardown_hdr()},
        )
        self.assertTrue(ok, f"movie_nlog teardown suite failed:\n{out}")

    def test_c_series_free_camera_sink_conflict_and_retire(self) -> None:
        ok, out = _run_suite(
            "COMBO_SUITE_C_SERIES",
            [_movie_capture_spec()],
            extra_headers={"c_series_under_test.h": _c_series_hdr()},
        )
        self.assertTrue(ok, f"c_series combination suite failed:\n{out}")

    # ------------------------------------------------------------------
    # Regression checks for previously confirmed video bugs (now fixed)
    # ------------------------------------------------------------------
    def test_bug1_vfr_slow_shutter_movie_limit_ui_mismatch(self) -> None:
        ok, out = _run_suite(
            "COMBO_SUITE_LIMIT_INTERACTIONS",
            [
                _movie_capture_spec(),
                _movie_dispatch_spec(),
                _movie_mux_shadows_spec(),
                _movie_ui_spec(),
                _movie_limit_spec(),
                _bitrate_spec(),
                _countup_spec(),
            ],
            extra_defines=("RUN_BUG_ONLY_VFR_LIMIT_UI",),
        )
        self.assertTrue(ok, out)

    def test_bug2_open_gate_uninstall_ignores_hook_restore_failure(self) -> None:
        ok, out = _run_suite(
            "COMBO_SUITE_OPEN_GATE_TEARDOWN",
            [_movie_capture_spec()],
            extra_headers={"og_teardown_under_test.h": _og_teardown_hdr()},
            extra_defines=("RUN_BUG_ONLY_OG_UNINSTALL",),
        )
        self.assertTrue(ok, out)

    def test_bug3_raw_mov_sink_uninstall_ignores_cas_failure(self) -> None:
        ok, out = _run_suite(
            "COMBO_SUITE_RAW_TEARDOWN",
            [
                _movie_capture_spec(),
                vp_host_util.WrappedFileSpec(
                    "extensions/plugins/movie_raw/movie_raw_mov_sink.h",
                    "movie_raw_mov_sink.h",
                    transforms=[
                        (
                            "u32 *const slots=(u32 *)MOV_FILE_CALLBACKS;",
                            "u32 *const slots=(u32 *)harness_mem(MOV_FILE_CALLBACKS);",
                        ),
                    ],
                ),
            ],
            extra_headers={"raw_tail_under_test.h": _raw_tail_hdr()},
            extra_defines=("RUN_BUG_ONLY_RAW_SINK_UNINSTALL",),
        )
        self.assertTrue(ok, out)

    def test_bug4_slow_shutter_release_ignores_graph_codec_vfr_hooks(self) -> None:
        ok, out = _run_suite(
            "COMBO_SUITE_SLOW_SHUTTER_TEARDOWN",
            [_movie_capture_spec()],
            extra_headers={"slow_teardown_under_test.h": _slow_teardown_hdr()},
            extra_defines=("RUN_BUG_ONLY_SLOW_RELEASE",),
        )
        self.assertTrue(ok, out)

    def test_bug5a_open_gate_missing_owns_movie_capture(self) -> None:
        ok, out = _run_suite(
            "COMBO_SUITE_OPEN_GATE_TEARDOWN",
            [_movie_capture_spec()],
            extra_headers={"og_teardown_under_test.h": _og_teardown_hdr()},
            extra_defines=("RUN_BUG_ONLY_OG_OWNS",),
        )
        self.assertTrue(ok, out)

    def test_bug5b_slow_shutter_missing_owns_movie_capture(self) -> None:
        ok, out = _run_suite(
            "COMBO_SUITE_SLOW_SHUTTER_TEARDOWN",
            [_movie_capture_spec()],
            extra_headers={"slow_teardown_under_test.h": _slow_teardown_hdr()},
            extra_defines=("RUN_BUG_ONLY_SLOW_OWNS",),
        )
        self.assertTrue(ok, out)

    def test_bug5c_c_series_ignores_unowned_open_gate_and_slow_shutter(self) -> None:
        ok, out = _run_suite(
            "COMBO_SUITE_C_SERIES",
            [_movie_capture_spec()],
            extra_headers={"c_series_under_test.h": _c_series_hdr()},
            extra_defines=("RUN_BUG_ONLY_CSERIES_FREE_CAM",),
        )
        self.assertTrue(ok, out)

    def test_bug6_slow_shutter_set_ignores_capture_owned(self) -> None:
        ok, out = _run_suite(
            "COMBO_SUITE_SLOW_SHUTTER_TEARDOWN",
            [_movie_capture_spec()],
            extra_headers={"slow_teardown_under_test.h": _slow_teardown_hdr()},
            extra_defines=("RUN_BUG_ONLY_SLOW_SET_OWNED",),
        )
        self.assertTrue(ok, out)

    def test_bug7_nlog_partial_uninstall_failure_reports_active(self) -> None:
        ok, out = _run_suite(
            "COMBO_SUITE_NLOG_TEARDOWN",
            [_movie_capture_spec()],
            extra_headers={"nlog_teardown_under_test.h": _nlog_teardown_hdr()},
            extra_defines=("RUN_BUG_ONLY_NLOG_PARTIAL",),
        )
        self.assertTrue(ok, out)

    def test_bug8_slow_shutter_vfr_missing_mux_ensure(self) -> None:
        ok, out = _run_suite(
            "COMBO_SUITE_SLOW_SHUTTER_TEARDOWN",
            [_movie_capture_spec()],
            extra_headers={"slow_teardown_under_test.h": _slow_teardown_hdr()},
            extra_defines=("RUN_BUG_ONLY_SLOW_VFR_MUX",),
        )
        self.assertTrue(ok, out)

    def test_bug11_c_series_poweroff_skips_og_burst_retire(self) -> None:
        ok, out = _run_suite(
            "COMBO_SUITE_C_SERIES",
            [_movie_capture_spec()],
            extra_headers={"c_series_under_test.h": _c_series_hdr()},
            extra_defines=("RUN_BUG_ONLY_CSERIES_POWEROFF",),
        )
        self.assertTrue(ok, out)


if __name__ == "__main__":
    unittest.main()
