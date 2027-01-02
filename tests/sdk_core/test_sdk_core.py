"""Automated unit, ARM-code, and wrapped host-C tests for sdk-core modules and PR #95 fixes.

All host-C test logic lives in proper C files under tests/sdk_core/:
- test_nef_storage.c     (standalone via run_tests.py wrap-src)
- test_work_buffer.c     (full branch coverage via write_wrapped_source)
- test_inline_call_full.c (full branch coverage via write_wrapped_source)
- test_runtime_core.c    (Parts 1..5 via write_wrapped_source)

Run directly:
    python -B tests/sdk_core/test_sdk_core.py
Or via unified runner:
    python -B tests/run_tests.py --filter sdk_core
"""
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

TESTS_DIR = Path(__file__).resolve().parents[1]
ROOT = TESTS_DIR.parent
SDK = ROOT / "extensions" / "sdk"
HOST = ROOT / "host"
HERE = Path(__file__).resolve().parent

if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))

import run_tests  # noqa: E402
import z72_host_harness  # noqa: E402


def find_llvm_bin():
    candidates = []
    for env_var in ("Z72_LLVM_BIN", "LLVM_BIN"):
        val = os.environ.get(env_var)
        if val:
            candidates.append(Path(val))
    candidates.append(Path("/usr/lib/llvm-20/bin"))
    which = shutil.which("clang")
    if which:
        candidates.append(Path(which).parent)
    home = Path.home()
    candidates.extend([
        home / "scoop" / "apps" / "llvm" / "current" / "bin",
        Path(os.environ.get("ProgramFiles", r"C:\Program Files")) / "LLVM" / "bin",
        Path(r"C:\LLVM\bin"),
    ])
    for folder in candidates:
        exe = "clang.exe" if os.name == "nt" else "clang"
        if (folder / exe).is_file():
            return folder
    raise RuntimeError("LLVM clang not found in PATH, Scoop, or Program Files")


LLVM_BIN = find_llvm_bin()
CLANG = str(LLVM_BIN / ("clang.exe" if os.name == "nt" else "clang"))
OBJDUMP = str(LLVM_BIN / ("llvm-objdump.exe" if os.name == "nt" else "llvm-objdump"))
NM = str(LLVM_BIN / ("llvm-nm.exe" if os.name == "nt" else "llvm-nm"))


def _wrapper_dir(tag: str, fallback_tmp: Path) -> Path:
    cov_dir = z72_host_harness.resolve_coverage_dir()
    base = (cov_dir / "wrappers" / f"sdk_core_{tag}_{os.getpid()}") if cov_dir is not None else (fallback_tmp / tag)
    base.mkdir(parents=True, exist_ok=True)
    return base


def _run_wrapped_c_test(
    c_test_path: Path,
    wrap_dir: Path,
    out_dir: Path,
    *,
    defines=(),
    flags=(),
    timeout: int = 60,
):
    cov_dir = z72_host_harness.resolve_coverage_dir()
    toolchain = run_tests.detect_host_toolchain(default_arch="i686")
    directives = run_tests.CDirectives(
        defines=list(defines),
        flags=list(flags),
    )
    if toolchain.kind == "llvm-ucrt":
        shim_cache = run_tests.WindowsUcrtShimCache(toolchain, out_dir)
        exe, build_log = shim_cache.compile_and_link(
            c_test_path,
            directives,
            out_dir,
            arch_override="i686",
            wrap_includes=[wrap_dir],
        )
    else:
        exe, build_log = run_tests.compile_c_native(
            toolchain,
            c_test_path,
            directives,
            out_dir,
            arch_override="i686",
            coverage_dir=cov_dir,
            wrap_prefix_includes=[wrap_dir],
        )
    if exe is None:
        raise AssertionError(f"Wrapped C test build failed ({c_test_path.name}):\n{build_log}")

    run_env = dict(os.environ)
    if cov_dir is not None:
        profraw_dir = cov_dir / "profraw"
        profraw_dir.mkdir(parents=True, exist_ok=True)
        run_env["LLVM_PROFILE_FILE"] = str(profraw_dir / f"{exe.stem}-%m-%p.profraw")
    proc = subprocess.run(
        [str(exe)],
        cwd=str(ROOT),
        env=run_env,
        capture_output=True,
        text=True,
        timeout=timeout,
    )
    if proc.returncode != 0:
        raise AssertionError(
            f"Wrapped C test failed ({c_test_path.name}, rc={proc.returncode}):\n"
            f"{build_log}{proc.stdout}{proc.stderr}"
        )
    return proc.stdout


def _keep_line_range(start_line: int, end_line: int):
    """Return a line-count-preserving transform that blanks lines outside [start_line, end_line]."""
    def _transform(text: str) -> str:
        lines = text.splitlines(keepends=True)
        out = []
        for idx, line in enumerate(lines, start=1):
            if start_line <= idx <= end_line:
                out.append(line)
            else:
                out.append("\n" if line.endswith("\n") else "")
        return "".join(out)
    return _transform


def _keep_from_marker(marker: str):
    """Return a line-count-preserving transform blanking lines prior to the first line containing marker."""
    def _transform(text: str) -> str:
        lines = text.splitlines(keepends=True)
        keep = False
        out = []
        for line in lines:
            if marker in line:
                keep = True
            if keep:
                out.append(line)
            else:
                out.append("\n" if line.endswith("\n") else "")
        if not keep:
            raise ValueError(f"Marker not found: {marker}")
        return "".join(out)
    return _transform


def _replace_mcr_lines(op_map):
    def _transform(text: str) -> str:
        text = re.sub(r'__asm__\s+volatile\("dsb sy"\s*:::\s*"memory"\);', "(void)0;", text)
        def _repl(m):
            op = op_map[m.group(1)]
            expr = m.group(2)
            return f"test_record_mcr({op}, (uint32_t)({expr}));"
        return re.sub(
            r'__asm__\s+volatile\("mcr p15,0,%0,(c7,c(?:10|6|14|11),1)"\s*::\s*"r"\(([^)]+)\)\s*:\s*"memory"\);',
            _repl,
            text,
        )
    return _transform


def compile_arm_obj(source_path, folder, *, slave=False, include_dirs=(), defines=(), extra_flags=()):
    obj = Path(folder) / (Path(source_path).stem + ".o")
    cpu = "cortex-a7" if slave else "cortex-a9"
    cmd = [
        CLANG,
        "--target=arm-none-eabi",
        f"-mcpu={cpu}",
        "-mthumb",
        "-mfloat-abi=soft",
        "-Os",
        "-fPIC",
        "-fvisibility=hidden",
        "-ffreestanding",
        "-fno-builtin",
        "-fno-unwind-tables",
        "-fno-asynchronous-unwind-tables",
        "-fno-stack-protector",
        "-Wall",
        "-Wextra",
        "-Werror",
        *[f"-I{d}" for d in include_dirs],
        *[f"-D{d}" for d in defines],
        *extra_flags,
        "-c",
        str(source_path),
        "-o",
        str(obj),
    ]
    proc = subprocess.run(cmd, capture_output=True, text=True)
    if proc.returncode != 0:
        raise AssertionError(f"ARM compile failed for {source_path}:\nSTDERR:\n{proc.stderr}")
    return obj


def objdump_functions(obj_path):
    proc = subprocess.run([OBJDUMP, "-d", str(obj_path)], capture_output=True, text=True, check=True)
    funcs = {}
    current = None
    for line in proc.stdout.splitlines():
        m = re.match(r"^[0-9a-fA-F]+\s+<([^>]+)>:$", line)
        if m:
            current = m.group(1)
            funcs[current] = []
        elif current is not None:
            funcs[current].append(line)
    return {k: "\n".join(v) for k, v in funcs.items()}


def nm_symbols(obj_path):
    proc = subprocess.run([NM, str(obj_path)], capture_output=True, text=True, check=True)
    syms = {}
    for line in proc.stdout.splitlines():
        parts = line.split()
        if len(parts) == 3:
            syms[parts[2]] = (int(parts[0], 16), parts[1])
        elif len(parts) == 2:
            syms[parts[1]] = (None, parts[0])
    return syms


def has_const32(asm_text, value):
    if f"{value:08x}" in asm_text.lower():
        return True
    lo_regs = {}
    full_regs = {}
    for line in asm_text.splitlines():
        m = re.search(r"movw\s+(r\d+|lr|ip),\s*#0x([0-9a-f]+)\b", line, re.I)
        if m:
            lo_regs[m.group(1).lower()] = int(m.group(2), 16)
        m = re.search(r"movt\s+(r\d+|lr|ip),\s*#0x([0-9a-f]+)\b", line, re.I)
        if m:
            reg = m.group(1).lower()
            if reg in lo_regs:
                val = (int(m.group(2), 16) << 16) | lo_regs[reg]
                full_regs[reg] = val
                if val == value:
                    return True
        m = re.search(r"add(?:\.w|s)?\s+(r\d+|lr|ip),\s*(r\d+|lr|ip),\s*#0x([0-9a-f]+)\b", line, re.I)
        if m:
            src = m.group(2).lower()
            if src in full_regs and ((full_regs[src] + int(m.group(3), 16)) & 0xFFFFFFFF) == value:
                return True
    return False


def has_mcr(asm_text, crm, op2):
    return re.search(
        rf"mcr\s+p15,\s*#(?:0x)?0,\s*r\d+,\s*c7,\s*c{crm},\s*#(?:0x)?{op2}\b",
        asm_text,
        re.I,
    ) is not None


class TestSdkCore(unittest.TestCase):
    # ------------------------------------------------------------------
    # 1. P0 Bug: Destructive DCIMVAC on Z72_SLAVE_STATE in host/card_slave.c
    # ------------------------------------------------------------------
    def test_01a_card_slave_arm_no_dcimvac_on_slave_state(self):
        with tempfile.TemporaryDirectory(prefix="z72-test-card-slave-arm-") as tmp:
            obj = compile_arm_obj(
                HOST / "card_slave.c",
                tmp,
                slave=True,
                include_dirs=(HOST, SDK / "abi", SDK / "core"),
            )
            funcs = objdump_functions(obj)
            self.assertIn("z72_main", funcs)
            self.assertIn("finish", funcs)
            self.assertFalse(
                has_mcr(funcs["z72_main"], 6, 1),
                "z72_main() must NOT execute DCIMVAC on Z72_SLAVE_STATE (shares 64B line with stock .data)",
            )
            finish_poll_prefix = re.split(r"mrc\s+p15,\s*#(?:0x)?0,\s*r\d+,\s*c2,\s*c0", funcs["finish"])[0]
            self.assertFalse(
                has_mcr(finish_poll_prefix, 6, 1),
                "finish() polling loop must NOT execute DCIMVAC on Z72_SLAVE_STATE (shares 64B line with stock .data)",
            )
            self.assertTrue(
                has_mcr(funcs["finish"], 10, 1),
                "finish() must clean Z72_SLAVE_STATE to PoC when publishing status/image",
            )

    def test_01b_card_slave_sim_preserves_dirty_stock_data(self):
        with tempfile.TemporaryDirectory(prefix="z72-test-card-slave-sim-") as tmp:
            tmp_path = Path(tmp)
            wrap_dir = _wrapper_dir("card_slave", tmp_path)
            z72_host_harness.write_wrapped_source(
                "host/card_slave.c",
                wrap_dir / "card_slave_tail_wrapped.c",
                transforms=(
                    _keep_from_marker("static void finish(void)"),
                    ("(u32)&bootstrap", "FAKE_BOOTSTRAP_VA"),
                    ('__asm__ volatile("dmb sy" ::: "memory");', "__atomic_thread_fence(__ATOMIC_SEQ_CST);"),
                    ("NATIVE(0x10036009,void,u32)(5u);", "mock_sleep(5u);"),
                    ("for (;;) NATIVE(0x1003c5b4,void,void)();", "mock_ext_tsk(); return;"),
                    ("NATIVE(0x1003bc3c,int,const void *)(&task)", "mock_cre_tsk(&task)"),
                    ("NATIVE(0x1003c2f0,int,int,u32)(id,0)", "mock_sta_tsk(id,0)"),
                ),
            )
            _run_wrapped_c_test(
                HERE / "test_runtime_core.c",
                wrap_dir,
                tmp_path,
                defines=("Z72_WRAPPED_BUILD=1", "Z72_RT_PART=4"),
            )

    # ------------------------------------------------------------------
    # 2. P0 Bug: Cache maintenance loops + ARM CP15 opcode verification
    # ------------------------------------------------------------------
    def test_02a_runtime_core_part1_slave_cache_peer_and_wake(self):
        with tempfile.TemporaryDirectory(prefix="z72-test-rt-part1-") as tmp:
            tmp_path = Path(tmp)
            wrap_dir = _wrapper_dir("rt_part1", tmp_path)
            op_map = {
                "c7,c10,1": "OP_DCCMVAC",
                "c7,c6,1": "OP_DCIMVAC",
                "c7,c14,1": "OP_DCCIMVAC",
                "c7,c11,1": "OP_DCCMVAU",
            }
            z72_host_harness.write_wrapped_source(
                "extensions/sdk/core/runtime.c",
                wrap_dir / "runtime_slave_wrapped.c",
                transforms=(
                    (
                        '    if (blocks) __asm__ volatile("1: ldmia.w %1!, {r3-r6,r8-r10,r12}\\n stmia.w %0!, {r3-r6,r8-r10,r12}\\n"\n'
                        '                                 " subs %2, #1\\n bne 1b" : "+r"(out),"+r"(in),"+r"(blocks) ::\n'
                        '                                 "r3","r4","r5","r6","r8","r9","r10","r12","cc","memory");',
                        "    while (blocks--) {\n"
                        "        __builtin_memcpy(out, in, 32u);\n"
                        "        out += 32u; in += 32u; }",
                    ),
                    (
                        '        if (blocks) __asm__ volatile(\n'
                        '            "movs r3, #0\\n movs r4, #0\\n movs r5, #0\\n movs r6, #0\\n"\n'
                        '            "mov r8, r3\\n mov r9, r3\\n mov r10, r3\\n mov r12, r3\\n"\n'
                        '            "1: stmia.w %0!, {r3-r6,r8-r10,r12}\\n"\n'
                        '            " subs %1, #1\\n bne 1b" : "+l"(out),"+l"(blocks) ::\n'
                        '            "r3","r4","r5","r6","r8","r9","r10","r12","cc","memory");',
                        "        while (blocks--) {\n"
                        "            for (int _k = 0; _k < 8; ++_k)\n"
                        "                ((z72_u32 *)(void *)out)[_k] = 0u;\n"
                        "            out += 32u;\n"
                        "        }\n"
                        "        (void)0;",
                    ),
                    ("(z72_u32)dst|(z72_u32)src", "(z72_u32)(uintptr_t)dst|(z72_u32)(uintptr_t)src"),
                    ("(z72_u32)out&3u", "(z72_u32)(uintptr_t)out&3u"),
                ),
            )
            z72_host_harness.write_wrapped_source(
                "extensions/sdk/core/code_copy.h",
                wrap_dir / "code_copy_wrapped.h",
                transforms=(
                    ("(z72_u32)bytes", "(z72_u32)(uintptr_t)bytes"),
                    (
                        '        __asm__ volatile("mcr p15,0,%0,c7,c11,1" :: "r"(p) : "memory");',
                        "        test_record_mcr(OP_DCCMVAU, (uint32_t)p);",
                    ),
                    (
                        '    __asm__ volatile("dsb sy\\n mcr p15,0,%0,c7,c1,0\\n dsb sy\\n isb sy"\n'
                        '                     :: "r"(zero) : "memory");',
                        "    (void)zero;\n"
                        "    g_sync_code_calls++;",
                    ),
                ),
            )
            z72_host_harness.write_wrapped_source(
                "extensions/sdk/abi/slave_peer.h",
                wrap_dir / "slave_peer_wrapped.h",
                transforms=(
                    ("(uint32_t)data", "(uint32_t)(uintptr_t)data"),
                    (_replace_mcr_lines(op_map)),
                    (
                        "(const void *)(Z72_SLAVE_ALIAS+Z72_SLAVE_BOOT_STATE-Z72_SLAVE_RAM);",
                        "(const void *)&g_boot_state;",
                    ),
                    (
                        "((int (*)(uint32_t,uint32_t,uint32_t,const void *))0x10388667u)",
                        "mock_notify_ring",
                    ),
                ),
            )
            z72_host_harness.write_wrapped_source(
                "host/dual_host.h",
                wrap_dir / "dual_host_wrapped.h",
                transforms=(
                    ("(unsigned int)data", "(unsigned int)(uintptr_t)data"),
                    (_replace_mcr_lines(op_map)),
                ),
            )
            z72_host_harness.write_wrapped_source(
                "extensions/sdk/core/task_wake.h",
                wrap_dir / "task_wake_wrapped.h",
                transforms=(
                    ("((void (*)(z72_u32 *))0x10361083u)", "mock_cre_flg"),
                    ("((void (*)(z72_u32 *,z72_u32))0x103610cdu)", "mock_set_flg"),
                    ("((void (*)(z72_u32 *,z72_u32))0x103610d3u)", "mock_clr_flg"),
                    ("((void (*)(z72_u32 *,z72_u32,z72_u32 *))0x103610dbu)", "mock_wai_forever"),
                    ("((int (*)(z72_u32 *,z72_u32,z72_u32 *,z72_u32))0x10361117u)", "mock_wai_timeout"),
                    ("((void (*)(z72_u32))0x103dc539u)", "mock_dly_tsk"),
                    ("((void (*)(void))0x101045f1u)()", "mock_ext_tsk()"),
                ),
            )
            _run_wrapped_c_test(
                HERE / "test_runtime_core.c",
                wrap_dir,
                tmp_path,
                defines=("Z72_WRAPPED_BUILD=1", "Z72_RT_PART=1"),
            )

    def test_02b_slave_peer_clean_invalidate_dccimvac(self):
        with tempfile.TemporaryDirectory(prefix="z72-test-cache-dccimvac-") as tmp:
            arm_probe = Path(tmp) / "cache_arm_probe.c"
            arm_probe.write_text(
                '#include "slave_peer.h"\n'
                '#include "dual_host.h"\n'
                '#include "code_copy.h"\n'
                "void probe_clean(const void *p, uint32_t n) { z72_slave_peer_clean(p, n); }\n"
                "void probe_inv(const void *p, uint32_t n) { z72_slave_peer_invalidate(p, n); }\n"
                "void probe_clean_inv(const void *p, uint32_t n) { z72_slave_peer_clean_invalidate(p, n); }\n"
                "void probe_dual_clean(const void *p, unsigned n) { z72_clean_to_poc(p, n); }\n"
                "void probe_dual_inv(const void *p, unsigned n) { z72_invalidate_from_poc(p, n); }\n"
                "void probe_code_clean(unsigned char *p, z72_u32 n) { clean_code(p, n); }\n",
                encoding="utf-8",
            )
            obj = compile_arm_obj(
                arm_probe,
                tmp,
                slave=True,
                include_dirs=(SDK / "abi", SDK / "core", HOST),
                extra_flags=("-Wno-unused-function",),
            )
            funcs = objdump_functions(obj)
            self.assertTrue(has_mcr(funcs["probe_clean"], 10, 1))
            self.assertTrue(has_mcr(funcs["probe_inv"], 6, 1))
            self.assertTrue(has_mcr(funcs["probe_clean_inv"], 14, 1))
            self.assertTrue(has_mcr(funcs["probe_dual_clean"], 10, 1))
            self.assertTrue(has_mcr(funcs["probe_dual_inv"], 6, 1))
            self.assertTrue(has_mcr(funcs["probe_code_clean"], 11, 1))

    # ------------------------------------------------------------------
    # 3. P1 Perf: __aeabi_memclr4 / __aeabi_memclr8 in runtime.c (ARM checks)
    # ------------------------------------------------------------------
    def test_03_runtime_memclr_perf_and_correctness(self):
        with tempfile.TemporaryDirectory(prefix="z72-test-runtime-") as tmp:
            main_obj = compile_arm_obj(
                SDK / "core" / "runtime.c",
                tmp,
                slave=False,
                include_dirs=(SDK / "abi",),
            )
            main_syms = nm_symbols(main_obj)
            self.assertEqual(main_syms["__aeabi_memclr4"][0], main_syms["__aeabi_memclr8"][0])
            main_funcs = objdump_functions(main_obj)
            memclr_main = main_funcs["__aeabi_memclr8"]
            self.assertNotRegex(memclr_main, r"\bstrb\b", "Main __aeabi_memclr8 must not clear byte-by-byte")
            self.assertTrue(
                has_const32(memclr_main, 0x10361035),
                f"Main __aeabi_memclr8 should tail-call native 0x10361035u:\n{memclr_main}",
            )

            slave_dir = Path(tmp) / "slave"
            slave_dir.mkdir()
            slave_obj = compile_arm_obj(
                SDK / "core" / "runtime.c",
                slave_dir,
                slave=True,
                include_dirs=(SDK / "abi",),
                defines=("Z72_SUBJECT_AF_SLAVE",),
            )
            slave_syms = nm_symbols(slave_obj)
            self.assertEqual(slave_syms["__aeabi_memclr4"][0], slave_syms["__aeabi_memclr8"][0])
            slave_funcs = objdump_functions(slave_obj)
            memclr_slave = slave_funcs["__aeabi_memclr8"]
            self.assertRegex(
                memclr_slave,
                r"stm(\.w|ia\.w|ia)?\s+r\d+!,\s*\{r3,\s*r4,\s*r5,\s*r6,\s*r8,\s*r9,\s*r10,\s*r12\}",
                f"Slave __aeabi_memclr8 must emit 8-word stmia.w burst store:\n{memclr_slave}",
            )
            self.assertNotRegex(memclr_slave, r"\bbl\s+.*__aeabi_memclr", "Must not recurse into __aeabi_memclr")

    # ------------------------------------------------------------------
    # 4. P0 Power: extensions/sdk/core/task_wake.h (ARM address check)
    # ------------------------------------------------------------------
    def test_04_task_wake_master_0hz_and_exit(self):
        header = SDK / "core" / "task_wake.h"
        self.assertTrue(header.is_file(), "extensions/sdk/core/task_wake.h must exist")
        with tempfile.TemporaryDirectory(prefix="z72-test-wake-") as tmp:
            arm_probe = Path(tmp) / "wake_arm_probe.c"
            arm_probe.write_text(
                '#include "task_wake.h"\n'
                "static struct z72_task_wake w;\n"
                "int probe_init(void) { return z72_task_wake_init(&w); }\n"
                "void probe_sig(void) { z72_task_wake_signal(&w); }\n"
                "int probe_wait_forever(void) { return z72_task_wake_wait(&w, Z72_WAKE_FOREVER); }\n"
                "int probe_wait_bounded(z72_u32 ms) { return z72_task_wake_wait(&w, ms); }\n"
                "void probe_exit(void) { z72_native_task_exit(); }\n",
                encoding="utf-8",
            )
            obj = compile_arm_obj(arm_probe, tmp, slave=False, include_dirs=(SDK / "abi", SDK / "core"))
            funcs = objdump_functions(obj)
            self.assertTrue(has_const32(funcs["probe_init"], 0x10361083))
            self.assertTrue(has_const32(funcs["probe_sig"], 0x103610CD))
            self.assertTrue(has_const32(funcs["probe_wait_forever"], 0x103610DB))
            self.assertTrue(has_const32(funcs["probe_wait_forever"], 0x103610D3))
            self.assertTrue(has_const32(funcs["probe_wait_bounded"], 0x10361117))
            self.assertTrue(has_const32(funcs["probe_exit"], 0x101045F1))

    # ------------------------------------------------------------------
    # 5. P0 Power: Per-service Slave doorbell wakeup (ARM + wrapped host C)
    # ------------------------------------------------------------------
    def test_05_slave_doorbell_per_service_wake(self):
        with tempfile.TemporaryDirectory(prefix="z72-test-doorbell-") as tmp:
            sp_src = (SDK / "abi" / "slave_peer.h").read_text(encoding="utf-8")
            for sym in (
                "Z72_SLAVE_WAKE_LUT",
                "Z72_SLAVE_WAKE_MERGE",
                "z72_slave_peer_notify_command",
                "z72_slave_wake_register_lut",
                "z72_slave_wake_register_merge",
                "z72_slave_wake_armed",
            ):
                self.assertIn(sym, sp_src)

            obj = compile_arm_obj(
                SDK / "core" / "subject_af_slave.c",
                tmp,
                slave=True,
                include_dirs=(SDK / "abi", SDK / "core"),
                defines=(
                    "Z72_SUBJECT_AF_SLAVE",
                    "Z72_ISP_SLAVE_SERVICE",
                    "Z72_BIRD_S4",
                    "Z72_PIXEL_MERGE_PEER",
                    "Z72_MTA_TLS_SLAVE",
                ),
            )
            syms = nm_symbols(obj)
            for name in ("z72_slave_wake_register_lut", "z72_slave_wake_register_merge", "z72_slave_wake_armed"):
                self.assertIn(name, syms, f"Missing exported slave wake symbol {name}")
                self.assertEqual(syms[name][1], "T")

            tmp_path = Path(tmp)
            wrap_dir = _wrapper_dir("doorbell", tmp_path)
            z72_host_harness.write_wrapped_source(
                "extensions/sdk/core/subject_af_slave.c",
                wrap_dir / "subject_af_slave_wake_wrapped.c",
                transforms=(
                    _keep_line_range(67, 114),
                    ("CALL(0x1003f000u,int,int)", "mock_wup_tsk"),
                    ("CALL(CARD_SERVICE_NATIVE,void,u32,const u32 *)", "mock_native"),
                    ("*(const volatile u32 *)CARD_SERVICE_RING_SLOT", "g_mock_ring_slot"),
                    ("(u32 *)CARD_SERVICE_CALLBACK", "&g_mock_callback_slot"),
                    ("(u32)receive_wake", "MOCK_RECEIVE_WAKE_TAG"),
                ),
            )
            _run_wrapped_c_test(
                HERE / "test_runtime_core.c",
                wrap_dir,
                tmp_path,
                defines=("Z72_WRAPPED_BUILD=1", "Z72_RT_PART=5"),
            )

    # ------------------------------------------------------------------
    # 6. Full wrapped host C suite for extensions/sdk/core/inline_call.c
    # ------------------------------------------------------------------
    def test_06_inline_call_full_suite(self):
        with tempfile.TemporaryDirectory(prefix="z72-test-inline-full-") as tmp:
            tmp_path = Path(tmp)
            wrap_dir = _wrapper_dir("inline_call", tmp_path)
            z72_host_harness.write_wrapped_source(
                "extensions/sdk/core/inline_call.c",
                wrap_dir / "inline_call_wrapped.c",
                guard_macros=("WORD", "HALF"),
                transforms=(
                    (
                        "       TABLE=0xb2b74000u, LOAD_PC=0xf000f8dfu, SPIN_LIMIT=600000u };",
                        "       TABLE=0xb2b74000u, LOAD_PC=0xf000f8dfu, SPIN_LIMIT_ORIG=600000u };",
                    ),
                    (
                        '    __asm__ volatile("mrc p15,0,%0,c0,c0,5" : "=r"(value));',
                        "    value = g_ic_core_id;",
                    ),
                    (
                        '    __asm__ volatile("mrs %0,cpsr\\n cpsid if\\n isb sy" : "=r"(saved) :: "memory");',
                        "    saved = ic_mock_mask_irq();",
                    ),
                    (
                        '    __asm__ volatile("msr cpsr_c,%0\\n isb sy" :: "r"(saved) : "memory");',
                        "    ic_mock_restore_irq(saved);",
                    ),
                    (
                        '    __asm__ volatile("mrc p15,0,%0,c2,c0,0\\n mrc p15,0,%1,c2,c0,2\\n"\n'
                        '                     "mrc p15,0,%2,c1,c0,0\\n mrc p15,0,%3,c3,c0,0"\n'
                        '                     : "=r"(ttbr),"=r"(ttbcr),"=r"(sctlr),"=r"(dacr));',
                        "    ttbr = g_ic_ttbr; ttbcr = g_ic_ttbcr;\n"
                        "    sctlr = g_ic_sctlr; dacr = g_ic_dacr;\n"
                        "    (void)0;",
                    ),
                    (
                        "    const volatile u32 *table=(const volatile u32 *)TABLE;",
                        "    const volatile u32 *table=g_ic_table;",
                    ),
                    (
                        '    __asm__ volatile("dsb sy\\n mcr p15,0,%0,c7,c5,0\\n mcr p15,0,%0,c7,c5,6\\n dsb sy\\n isb sy"\n'
                        '                     :: "r"(zero) : "memory");',
                        "    (void)zero;\n"
                        "    mock_sync_fetch();",
                    ),
                    (
                        '        __asm__ volatile("mcr p15,0,%0,c7,c10,1" :: "r"(line) : "memory");',
                        "        Z72_MOCK_CACHE_CLEAN(line);",
                    ),
                    (
                        "    struct island_pool *pool=(void *)base;",
                        "    struct island_pool *pool=ic_pool_ptr(base);",
                    ),
                    (
                        '    __asm__ volatile("mcr p15,0,%1,c7,c8,0\\n isb sy\\n mrc p15,0,%0,c7,c4,0"\n'
                        '                     : "=r"(physical) : "r"(ISLAND) : "memory");',
                        "    physical = mock_at_translate(ISLAND);\n"
                        "    (void)0;",
                    ),
                    (
                        "    u32 base=((u32)storage+PAGE-1u)&~(PAGE-1u);",
                        "    u32 base=(g_ic_storage_va+PAGE-1u)&~(PAGE-1u);",
                    ),
                    (
                        "    if (!__atomic_compare_exchange_n(&DESCRIPTOR,&previous,(u32)pool->leaves|0x21u,",
                        "    if (!__atomic_compare_exchange_n(&g_ic_table[ISLAND>>20],&previous,ic_pool_leaves_va(pool)|0x21u,",
                    ),
                    (
                        '    __asm__ volatile("mcr p15,0,%0,c7,c10,1\\n dsb sy\\n mcr p15,0,%1,c8,c3,3\\n dsb sy\\n"\n'
                        '                     "mcr p15,0,%2,c7,c1,0\\n dsb sy\\n isb sy"\n'
                        '                     :: "r"(&DESCRIPTOR),"r"(ISLAND),"r"(0u) : "memory");',
                        "    mock_tlb_flush(ISLAND);\n"
                        "    (void)0;\n"
                        "    (void)0;",
                    ),
                    (
                        "    if (core>=2 || ((u32 (*)(void))0x1011ff88u)()!=(1u<<(core^1u))) return 0;",
                        "    if (core>=2 || mock_online_mask()!=(1u<<(core^1u))) return 0;",
                    ),
                    (
                        "    ((void (*)(void (*)(void *),void *,u32,u32))0x1011fec0u)(park_peer,(void *)token,0,0);",
                        "    mock_send_ipi(park_peer,(void *)token,0,0);",
                    ),
                ),
            )
            _run_wrapped_c_test(
                HERE / "test_inline_call_full.c",
                wrap_dir,
                tmp_path,
                defines=("Z72_WRAPPED_BUILD=1",),
                flags=("-pthread",),
            )

    # ------------------------------------------------------------------
    # 7. runtime.c (main), card_peer.c, usb_ptp.c
    # ------------------------------------------------------------------
    def test_07_runtime_main_card_peer_and_usb_ptp(self):
        with tempfile.TemporaryDirectory(prefix="z72-test-rt-part2-") as tmp:
            tmp_path = Path(tmp)
            wrap_dir = _wrapper_dir("rt_part2", tmp_path)
            z72_host_harness.write_wrapped_source(
                "extensions/sdk/core/runtime.c",
                wrap_dir / "runtime_main_wrapped.c",
                transforms=(
                    ("((void *(*)(void *,const void *,z72_u32))0x10360facu)", "mock_rt_memcpy"),
                    ("((void (*)(void *,z72_u32))0x10361035u)", "mock_rt_memclr"),
                ),
            )
            z72_host_harness.write_wrapped_source(
                "extensions/sdk/core/card_peer.c",
                wrap_dir / "card_peer_wrapped.c",
                transforms=(
                    ("(z72_card_peer_handler)CARD_PEER_NATIVE", "mock_cp_native"),
                    ("*(volatile z72_u32 *)CARD_PEER_SLOT", "g_cp_slot"),
                    ("(volatile z72_u32 *)CARD_PEER_SLOT", "&g_cp_slot"),
                ),
            )
            z72_host_harness.write_wrapped_source(
                "extensions/sdk/core/usb_ptp.c",
                wrap_dir / "usb_ptp_wrapped.c",
                guard_macros=("WORD",),
                transforms=(
                    ("((const u32 *(*)(void))0x1063c3c9u)()", "mock_ptp_packet()"),
                    ("((void (*)(void *,u32))COMMAND_NATIVE)", "mock_ptp_native"),
                ),
            )
            _run_wrapped_c_test(
                HERE / "test_runtime_core.c",
                wrap_dir,
                tmp_path,
                defines=("Z72_WRAPPED_BUILD=1", "Z72_RT_PART=2"),
            )

    # ------------------------------------------------------------------
    # 8. extensions/sdk/core/startup.c full lifecycle + failure paths
    # ------------------------------------------------------------------
    def test_08_startup_full_lifecycle(self):
        with tempfile.TemporaryDirectory(prefix="z72-test-startup-") as tmp:
            tmp_path = Path(tmp)
            wrap_dir = _wrapper_dir("startup", tmp_path)
            z72_host_harness.write_wrapped_source(
                "extensions/sdk/core/startup.c",
                wrap_dir / "startup_wrapped.c",
                transforms=(
                    ("((void (*)(z72_u32))0x103dc539u)", "mock_startup_sleep"),
                    ("Z72_DISPLAY_WORD(0xb25519b8u)", "g_st_display_state"),
                ),
            )
            _run_wrapped_c_test(
                HERE / "test_runtime_core.c",
                wrap_dir,
                tmp_path,
                defines=("Z72_WRAPPED_BUILD=1", "Z72_RT_PART=3"),
            )

    # ------------------------------------------------------------------
    # 9. Full wrapped host C suite for extensions/sdk/core/work_buffer.c
    # ------------------------------------------------------------------
    def test_09_work_buffer_full_suite(self):
        with tempfile.TemporaryDirectory(prefix="z72-test-wb-full-") as tmp:
            tmp_path = Path(tmp)
            wrap_dir = _wrapper_dir("work_buffer", tmp_path)
            z72_host_harness.write_wrapped_source(
                "extensions/sdk/core/work_buffer.c",
                wrap_dir / "work_buffer_wrapped.c",
                guard_macros=("CALL",),
                transforms=(
                    ("extern unsigned char __module_base[] __attribute__((visibility(\"hidden\")));", "/* mocked base */"),
                    ("extern unsigned char __memory_end[] __attribute__((visibility(\"hidden\")));", "/* mocked end */"),
                    ("(u32)__module_base", "g_wb_module_base"),
                    ("(u32)__memory_end", "g_wb_memory_end"),
                    ("const volatile u32 *table=(const void *)0xb2b74000u;", "const volatile u32 *table=g_wb_mmu_table;"),
                    ("u32 id=*(volatile u32 *)(0xb1f7cbacu+20u*pool),info[4];", "u32 id=g_wb_pool_ids[5u*pool],info[4];"),
                ),
            )
            _run_wrapped_c_test(
                HERE / "test_work_buffer.c",
                wrap_dir,
                tmp_path,
                defines=("Z72_WRAPPED_BUILD=1",),
                flags=("-pthread",),
            )


if __name__ == "__main__":
    unittest.main(verbosity=2)
