"""Automated unit and ARM-code tests for Phase 1 sdk-core fixes and wake APIs.

Run directly:
    python -B tests/sdk_core/test_sdk_core.py
Or via unified runner:
    python -B tests/run_tests.py --filter sdk_core
"""
import ctypes
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import threading
import unittest

ROOT = Path(__file__).resolve().parents[2]
SDK = ROOT / "extensions" / "sdk"
HOST = ROOT / "host"


def find_llvm_bin():
    candidates = []
    for env_var in ("Z72_LLVM_BIN", "LLVM_BIN"):
        val = os.environ.get(env_var)
        if val:
            candidates.append(Path(val))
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


def _free_dll(dll):
    if os.name == "nt":
        kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
        kernel32.FreeLibrary.argtypes = [ctypes.c_void_p]
        kernel32.FreeLibrary.restype = ctypes.c_int
        kernel32.FreeLibrary(dll._handle)


class LoadedDll:
    def __init__(self, path):
        self.path = path
        self.dll = None

    def __enter__(self):
        self.dll = ctypes.CDLL(str(self.path))
        return self.dll

    def __exit__(self, exc_type, exc, tb):
        if self.dll is not None:
            _free_dll(self.dll)
            self.dll = None


def compile_host_dll(c_source, folder, name="harness", include_dirs=(), defines=()):
    src = Path(folder) / f"{name}.c"
    dll = Path(folder) / (f"{name}.dll" if os.name == "nt" else f"{name}.so")
    src.write_text(c_source, encoding="utf-8")
    if os.name == "nt":
        cmd = [
            CLANG,
            "--target=x86_64-pc-windows-msvc",
            "-ffreestanding",
            "-nostdlibinc",
            "-fno-builtin",
            "-O2",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-Wno-unused-function",
            "-fuse-ld=lld",
            "-nostdlib",
            "-Wl,/dll,/noentry",
            *[f"-I{d}" for d in include_dirs],
            *[f"-D{d}" for d in defines],
            str(src),
            "-o",
            str(dll),
        ]
    else:
        cmd = [
            CLANG,
            "-ffreestanding",
            "-fno-builtin",
            "-O2",
            "-fPIC",
            "-shared",
            "-nostdlib",
            "-D__declspec(x)=__attribute__((visibility(\"default\")))",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-Wno-unused-function",
            *[f"-iquote{d}" for d in include_dirs],
            *[f"-D{d}" for d in defines],
            str(src),
            "-o",
            str(dll),
        ]
    proc = subprocess.run(cmd, capture_output=True, text=True)
    if proc.returncode != 0:
        raise AssertionError(f"Host DLL compile failed:\nCMD: {cmd}\nSTDERR:\n{proc.stderr}")
    return dll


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


def instrument_cache_header(text):
    """Rewrite ONLY CP15 inline asm and pointer-to-u32 casts in a real header so
    the exact loop logic compiles and executes on a 64-bit host DLL."""
    # Replace pointer casts (uint32_t)data / (unsigned int)data / (z72_u32)bytes
    text = re.sub(r"\((uint32_t|unsigned int|z72_u32)\)data\b", r"(\1)(uintptr_t)data", text)
    text = re.sub(r"\(z72_u32\)bytes\b", r"(z72_u32)(uintptr_t)bytes", text)
    # Replace dsb sy barriers with no-ops
    text = re.sub(r'__asm__\s+volatile\("dsb sy"\s*:::\s*"memory"\);', "(void)0;", text)
    # Replace CP15 mcr instructions with calls to test_record_mcr(op, addr)
    op_map = {
        "c7,c10,1": "OP_DCCMVAC",
        "c7,c6,1": "OP_DCIMVAC",
        "c7,c14,1": "OP_DCCIMVAC",
        "c7,c11,1": "OP_DCCMVAU",
    }
    def repl_mcr(m):
        op = op_map[m.group(1)]
        expr = m.group(2)
        return f"test_record_mcr({op}, (uint32_t)({expr}));"
    text = re.sub(
        r'__asm__\s+volatile\("mcr p15,0,%0,(c7,c(?:10|6|14|11),1)"\s*::\s*"r"\(([^)]+)\)\s*:\s*"memory"\);',
        repl_mcr,
        text,
    )
    # Remove any other ARM-only functions not under test (like sync_code)
    text = re.sub(
        r'__asm__\s+volatile\("dsb sy\\n mcr p15,0,%0,c7,c1,0\\n dsb sy\\n isb sy"[^;]*;',
        "(void)zero;",
        text,
    )
    return text


def has_const32(asm_text, value):
    lo = value & 0xFFFF
    hi = (value >> 16) & 0xFFFF
    if f"{value:08x}" in asm_text.lower():
        return True
    # Track movw/movt register materialization and small constant offsets (e.g. 0x103610d3 + 8 = 0x103610db)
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
            # z72_main must never issue DCIMVAC (c7, c6, #1) on Z72_SLAVE_STATE
            self.assertFalse(
                has_mcr(funcs["z72_main"], 6, 1),
                "z72_main() must NOT execute DCIMVAC on Z72_SLAVE_STATE (shares 64B line with stock .data)",
            )
            # finish()'s state-polling prefix (before inlined load_private's TTBR mrc c2,c0)
            # must NOT execute DCIMVAC on Z72_SLAVE_STATE!
            finish_poll_prefix = re.split(r"mrc\s+p15,\s*#(?:0x)?0,\s*r\d+,\s*c2,\s*c0", funcs["finish"])[0]
            self.assertFalse(
                has_mcr(finish_poll_prefix, 6, 1),
                "finish() polling loop must NOT execute DCIMVAC on Z72_SLAVE_STATE (shares 64B line with stock .data)",
            )
            # finish() MUST still clean state to PoC (DCCMVAC: c7, c10, #1) to publish to master.
            self.assertTrue(
                has_mcr(funcs["finish"], 10, 1),
                "finish() must clean Z72_SLAVE_STATE to PoC when publishing status/image",
            )

    def test_01b_card_slave_sim_preserves_dirty_stock_data(self):
        with tempfile.TemporaryDirectory(prefix="z72-test-card-slave-sim-") as tmp:
            # Behavioral simulation on actual host/card_slave.c source
            card_src = (HOST / "card_slave.c").read_text(encoding="utf-8")
            # Strip includes/macros we mock and execute the real z72_main & finish bodies
            body = re.sub(r'#include\s+"[^"]+"\r?\n', "", card_src)
            body = re.sub(r"static struct z72_slave_state \*const state=\(void \*\)Z72_SLAVE_STATE;",
                          "static struct z72_slave_state *state;", body)
            body = re.sub(r'__attribute__\(\(used,section\("\.z72_peer"\),aligned\(64\)\)\)', "", body)
            # Replace address casts of &bootstrap with a 32-bit fake slave VA
            body = body.replace("(u32)&bootstrap", "FAKE_BOOTSTRAP_VA")
            body = re.sub(r'__asm__\s+volatile\("dmb sy"\s*:::\s*"memory"\);',
                          "__atomic_thread_fence(__ATOMIC_SEQ_CST);", body)
            # Replace NATIVE(...) calls with test hooks and stop finish() exit loop cleanly
            body = body.replace("NATIVE(0x10036009,void,u32)(5u);", "mock_sleep(5u);")
            body = body.replace("for (;;) NATIVE(0x1003c5b4,void,void)();", "mock_ext_tsk(); return;")
            body = body.replace("NATIVE(0x1003bc3c,int,const void *)(&task)", "mock_cre_tsk(&task)")
            body = body.replace("NATIVE(0x1003c2f0,int,int,u32)(id,0)", "mock_sta_tsk(id,0)")
            # Replace load_private and earlier helper functions with mock_load_private
            start_idx = body.index("static void finish(void)")
            tail_body = body[start_idx:]
            harness = r'''
#include <stdint.h>
typedef unsigned int z72_slave_u32;
typedef z72_slave_u32 u32;
#define Z72_SLAVE_ABI 1u
#define Z72_SLAVE_TARGET 0x01700072u
#define Z72_HOST_HEADER 64u
#define Z72_PEER_BASE 0x40000000u
#define Z72_PEER_SIZE 0x10000000u
#define Z72_SLAVE_RECEIVING (-2)
#define Z72_SLAVE_PRIVATE_BASE 0xc0100000u
#define FAKE_BOOTSTRAP_VA 0xc1200040u
enum z72_slave_status { Z72_SLAVE_LOADED = 0, Z72_SLAVE_ENTRY_FAILED = 5 };
struct z72_slave_api { u32 abi, size, target; };
struct z72_slave_state { volatile unsigned int request; volatile int status; volatile unsigned int image; };

/* Model the 64B cache line [0xc1017d40..0xc1017d7f] containing live stock .data
 * in bytes 0..31 and Z72_SLAVE_STATE in bytes 32..43. */
struct shared_cache_line {
    uint32_t stock_data[8];   /* 0xc1017d40..0xc1017d5f (dirty in slave D-cache) */
    struct z72_slave_state state; /* 0xc1017d60..0xc1017d6b */
    uint32_t pad[5];
};
static struct shared_cache_line line_cache;
static uint32_t line_dram_stock[8];
static struct z72_slave_state *state = &line_cache.state;
static u32 request;
static int dcimvac_on_state_line, dccmvac_on_state_line, ext_called, task_started;

__attribute__((unused))
static void z72_invalidate_from_poc(const volatile void *data, unsigned int size)
{
    (void)size;
    if ((const volatile char *)data >= (const volatile char *)&line_cache &&
        (const volatile char *)data < (const volatile char *)(&line_cache + 1)) {
        ++dcimvac_on_state_line;
        /* Hardware DCIMVAC discards dirty neighbor words back to stale DRAM! */
        for (int i = 0; i < 8; ++i) line_cache.stock_data[i] = line_dram_stock[i];
    }
}
static inline void z72_clean_to_poc(const volatile void *data, unsigned int size)
{
    (void)size;
    if ((const volatile char *)data >= (const volatile char *)&line_cache &&
        (const volatile char *)data < (const volatile char *)(&line_cache + 1)) {
        ++dccmvac_on_state_line;
        for (int i = 0; i < 8; ++i) line_dram_stock[i] = line_cache.stock_data[i];
    }
}
static enum z72_slave_status load_private(void) { return Z72_SLAVE_LOADED; }
static void mock_sleep(u32 ms) { (void)ms; }
static void mock_ext_tsk(void) { ++ext_called; }
static int mock_cre_tsk(const void *t) { (void)t; return 7; }
static int mock_sta_tsk(int id, u32 a) { (void)a; if (id == 7) task_started = 1; return 0; }
''' + tail_body + r'''
__declspec(dllexport) int run_test(uint32_t *out_stock0, int *out_dcimvac, int *out_dccmvac,
                                   uint32_t *out_image, int *out_status)
{
    for (int i = 0; i < 8; ++i) {
        line_dram_stock[i] = 0xDEAD0000u + (uint32_t)i; /* stale DRAM */
        line_cache.stock_data[i] = 0xCAFE0000u + (uint32_t)i; /* live dirty stock .data */
    }
    dcimvac_on_state_line = dccmvac_on_state_line = ext_called = task_started = 0;
    state->request = 0x42000000u;
    state->status = Z72_SLAVE_RECEIVING;
    state->image = FAKE_BOOTSTRAP_VA - Z72_HOST_HEADER;
    struct z72_slave_api api = {Z72_SLAVE_ABI, sizeof(api), Z72_SLAVE_TARGET};
    u32 rc = z72_main(&api);
    if (rc != 1u || !task_started) return -1;
    /* Simulate host/slave_startup.c finalizing Z72_SLAVE_ENTRY_FAILED handoff */
    state->image = FAKE_BOOTSTRAP_VA;
    state->status = Z72_SLAVE_ENTRY_FAILED;
    finish();
    *out_stock0 = line_cache.stock_data[0];
    *out_dcimvac = dcimvac_on_state_line;
    *out_dccmvac = dccmvac_on_state_line;
    *out_image = state->image;
    *out_status = state->status;
    return ext_called == 1 ? 0 : -2;
}
'''
            dll_path = compile_host_dll(harness, tmp, "card_slave_sim")
            with LoadedDll(dll_path) as dll:
                stock0 = ctypes.c_uint32()
                dcimvac = ctypes.c_int()
                dccmvac = ctypes.c_int()
                image = ctypes.c_uint32()
                status = ctypes.c_int()
                rc = dll.run_test(
                    ctypes.byref(stock0),
                    ctypes.byref(dcimvac),
                    ctypes.byref(dccmvac),
                    ctypes.byref(image),
                    ctypes.byref(status),
                )
                self.assertEqual(rc, 0)
                self.assertEqual(dcimvac.value, 0, "DCIMVAC must never hit Z72_SLAVE_STATE cache line")
                self.assertEqual(stock0.value, 0xCAFE0000, "Dirty stock .data in shared 64B line was corrupted!")
                self.assertGreaterEqual(dccmvac.value, 2, "finish() must clean state to PoC")
                self.assertEqual(image.value, 0xC0100000)
                self.assertEqual(status.value, 0)

    # ------------------------------------------------------------------
    # 2. P0 Bug: Unaligned / cross-line cache maintenance truncation + DCCIMVAC
    # ------------------------------------------------------------------
    def _assert_cache_loop_vectors(self, dll, fn_specs, vectors):
        ops_buf = (ctypes.c_int * 256)()
        addrs_buf = (ctypes.c_uint32 * 256)()
        for which, name, expected_op in fn_specs:
            with self.subTest(func=name):
                for addr, size in vectors:
                    count = dll.run_cache_fn(which, addr, size, ops_buf, addrs_buf, 256)
                    if size == 0:
                        self.assertEqual(count, 0, f"{name}({addr:#x}, 0) must emit 0 ops")
                        continue
                    self.assertGreater(count, 0, f"{name}({addr:#x}, {size}) emitted no ops")
                    self.assertLess(count, 256, f"{name}({addr:#x}, {size}) loop runaway")
                    ops = [ops_buf[i] for i in range(count)]
                    addrs = [addrs_buf[i] for i in range(count)]
                    self.assertTrue(all(o == expected_op for o in ops), f"{name} wrong CP15 op")
                    last = min(addr + size - 1, 0xFFFFFFFF)
                    # Check EVERY 32B block AND EVERY 64B block intersecting [addr..last] is covered
                    expected_32 = set(range(addr & ~31, (last & ~31) + 1, 32))
                    hit_32 = {a & ~31 for a in addrs}
                    self.assertEqual(
                        hit_32,
                        expected_32,
                        f"{name}({addr:#x}, {size}) missed/overshot 32B lines: got {[hex(x) for x in sorted(hit_32)]} vs expected {[hex(x) for x in sorted(expected_32)]}",
                    )
                    expected_64 = set(range(addr & ~63, (last & ~63) + 1, 64))
                    hit_64 = {a & ~63 for a in addrs}
                    self.assertEqual(hit_64, expected_64, f"{name}({addr:#x}, {size}) missed 64B lines")

    def test_02a_cache_alignment_covers_trailing_lines(self):
        with tempfile.TemporaryDirectory(prefix="z72-test-cache-align-") as tmp:
            # Behavioral execution of the REAL headers' existing 5 cache loops
            slave_peer_src = instrument_cache_header((SDK / "abi" / "slave_peer.h").read_text(encoding="utf-8"))
            slave_peer_src = re.sub(r"_Static_assert\([^;]+;\r?\n?", "", slave_peer_src)
            slave_peer_src = slave_peer_src.split("static inline void *z72_slave_peer_alias")[0] + "\n#endif\n"
            dual_host_src = instrument_cache_header((HOST / "dual_host.h").read_text(encoding="utf-8"))
            code_copy_src = instrument_cache_header((SDK / "core" / "code_copy.h").read_text(encoding="utf-8"))
            code_copy_src = "static void clean_code" + code_copy_src.split("static void clean_code")[1]
            code_copy_src = code_copy_src.split("static void sync_code")[0] + "\n"

            harness = (
                """
#include <stdint.h>
typedef unsigned int z72_u32;
enum { OP_DCCMVAC = 1, OP_DCIMVAC = 2, OP_DCCIMVAC = 3, OP_DCCMVAU = 4 };
static int rec_ops[1024];
static uint32_t rec_addrs[1024];
static int rec_count;
static void test_record_mcr(int op, uint32_t addr)
{
    if (rec_count < 1024) {
        rec_ops[rec_count] = op;
        rec_addrs[rec_count] = addr;
    }
    ++rec_count;
}
"""
                + slave_peer_src
                + "\n"
                + dual_host_src
                + "\n"
                + code_copy_src
                + """
__declspec(dllexport) int run_cache_fn(int which, uint32_t addr, uint32_t size,
                                       int *out_ops, uint32_t *out_addrs, int cap)
{
    rec_count = 0;
    void *ptr = (void *)(uintptr_t)addr;
    switch (which) {
    case 0: z72_slave_peer_clean(ptr, size); break;
    case 1: z72_slave_peer_invalidate(ptr, size); break;
    case 3: z72_clean_to_poc(ptr, size); break;
    case 4: z72_invalidate_from_poc(ptr, size); break;
    case 5: clean_code((unsigned char *)ptr, size); break;
    default: return -1;
    }
    int n = rec_count < cap ? rec_count : cap;
    for (int i = 0; i < n; ++i) {
        out_ops[i] = rec_ops[i];
        out_addrs[i] = rec_addrs[i];
    }
    return rec_count;
}
"""
            )
            dll_path = compile_host_dll(harness, tmp, "cache_loops_existing")
            with LoadedDll(dll_path) as dll:
                fn_specs = [
                    (0, "z72_slave_peer_clean", 1),
                    (1, "z72_slave_peer_invalidate", 2),
                    (3, "z72_clean_to_poc", 1),
                    (4, "z72_invalidate_from_poc", 2),
                    (5, "clean_code", 4),
                ]
                vectors = [
                    (0x42C00000, 0),      # empty
                    (0x42C00000, 4),      # aligned 4B
                    (0x42C00000, 32),     # exact 32B line
                    (0x42C00000, 64),     # exact 64B line
                    (0x42C0001C, 8),      # unaligned crossing 32B boundary
                    (0x42C0003C, 8),      # unaligned crossing 64B boundary
                    (0x42C00014, 244),    # exact card_slave.c staged_file() cross-line case
                    (0xAC20001E, 6),      # halfword-aligned Thumb code straddling 32B line
                    (0xFFFFFFE0, 32),     # end of 32-bit address space (wrap check)
                    (0xFFFFFFC4, 0x100),  # wrapping past 0xFFFFFFFF (wrap check)
                ]
                self._assert_cache_loop_vectors(dll, fn_specs, vectors)

    def test_02b_slave_peer_clean_invalidate_dccimvac(self):
        with tempfile.TemporaryDirectory(prefix="z72-test-cache-dccimvac-") as tmp:
            # Real ARM compilation + CP15 opcode verification for all 6 functions incl. DCCIMVAC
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

            # Behavioral test of z72_slave_peer_clean_invalidate loop coverage & wrap safety
            slave_peer_src = instrument_cache_header((SDK / "abi" / "slave_peer.h").read_text(encoding="utf-8"))
            slave_peer_src = re.sub(r"_Static_assert\([^;]+;\r?\n?", "", slave_peer_src)
            slave_peer_src = slave_peer_src.split("static inline void *z72_slave_peer_alias")[0] + "\n#endif\n"
            harness = (
                """
#include <stdint.h>
enum { OP_DCCMVAC = 1, OP_DCIMVAC = 2, OP_DCCIMVAC = 3, OP_DCCMVAU = 4 };
static int rec_ops[1024];
static uint32_t rec_addrs[1024];
static int rec_count;
static void test_record_mcr(int op, uint32_t addr)
{
    if (rec_count < 1024) {
        rec_ops[rec_count] = op;
        rec_addrs[rec_count] = addr;
    }
    ++rec_count;
}
"""
                + slave_peer_src
                + """
__declspec(dllexport) int run_cache_fn(int which, uint32_t addr, uint32_t size,
                                       int *out_ops, uint32_t *out_addrs, int cap)
{
    (void)which;
    rec_count = 0;
    z72_slave_peer_clean_invalidate((void *)(uintptr_t)addr, size);
    int n = rec_count < cap ? rec_count : cap;
    for (int i = 0; i < n; ++i) {
        out_ops[i] = rec_ops[i];
        out_addrs[i] = rec_addrs[i];
    }
    return rec_count;
}
"""
            )
            dll_path = compile_host_dll(harness, tmp, "cache_dccimvac")
            with LoadedDll(dll_path) as dll:
                vectors = [
                    (0x42C00000, 0),
                    (0x42C00000, 4),
                    (0x42C0001C, 8),
                    (0x42C0003C, 8),
                    (0x42C00014, 244),
                    (0xFFFFFFE0, 32),
                    (0xFFFFFFC4, 0x100),
                ]
                self._assert_cache_loop_vectors(dll, [(2, "z72_slave_peer_clean_invalidate", 3)], vectors)

    # ------------------------------------------------------------------
    # 3. P1 Perf: __aeabi_memclr4 / __aeabi_memclr8 in runtime.c
    # ------------------------------------------------------------------
    def test_03_runtime_memclr_perf_and_correctness(self):
        with tempfile.TemporaryDirectory(prefix="z72-test-runtime-") as tmp:
            # 3a. Main build: must delegate to native 0x10361035u (no volatile byte-by-byte strb loop)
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
            self.assertTrue(has_const32(memclr_main, 0x10361035),
                            f"Main __aeabi_memclr8 should tail-call native 0x10361035u:\n{memclr_main}")

            # 3b. Slave build: must use 32-byte stmia.w / stm.w burst zero-store loop, no recursive memclr call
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

            # 3c. Behavioral correctness across alignments and sizes on actual runtime.c Slave logic
            rt_src = (SDK / "core" / "runtime.c").read_text(encoding="utf-8")
            # Extract __aeabi_memclr8 body and replace only the ARM stmia.w asm block with exact 32B zero store
            memclr_src = "void __aeabi_memclr8" + rt_src.split("void __aeabi_memclr8")[1]
            memclr_src = memclr_src.split("void __aeabi_memclr4")[0]
            memclr_src = memclr_src.replace("(z72_u32)out", "(uintptr_t)out")
            memclr_src = re.sub(
                r'__asm__\s+volatile\([^;]*stmia\.w[^;]*\);',
                'while (blocks--) { for (int k = 0; k < 8; ++k) ((uint32_t *)(void *)out)[k] = 0; out += 32u; }',
                memclr_src,
                flags=re.S,
            )
            harness = (
                """
#include <stdint.h>
typedef unsigned int z72_u32;
#define Z72_SUBJECT_AF_SLAVE 1
"""
                + memclr_src
                + """
__declspec(dllexport) void run_memclr(void *p, uint32_t n) { __aeabi_memclr8(p, n); }
"""
            )
            dll_path = compile_host_dll(harness, tmp, "memclr_sim")
            with LoadedDll(dll_path) as dll:
                dll.run_memclr.argtypes = [ctypes.c_void_p, ctypes.c_uint32]
                sizes = [0, 1, 2, 3, 4, 5, 7, 8, 15, 16, 28, 31, 32, 33, 63, 64, 65, 99, 128, 255, 256, 4096, 4099]
                for align_off in (0, 1, 2, 3):
                    for sz in sizes:
                        guard = 64
                        total = guard + align_off + sz + guard
                        buf = (ctypes.c_ubyte * total)(*([0xA5] * total))
                        base_addr = ctypes.addressof(buf) + guard + align_off
                        dll.run_memclr(base_addr, sz)
                        raw = bytes(buf)
                        self.assertEqual(raw[: guard + align_off], b"\xA5" * (guard + align_off))
                        self.assertEqual(raw[guard + align_off : guard + align_off + sz], b"\x00" * sz)
                        self.assertEqual(raw[guard + align_off + sz :], b"\xA5" * guard)

    # ------------------------------------------------------------------
    # 4. P0 Power: extensions/sdk/core/task_wake.h
    # ------------------------------------------------------------------
    def test_04_task_wake_master_0hz_and_exit(self):
        header = SDK / "core" / "task_wake.h"
        self.assertTrue(header.is_file(), "extensions/sdk/core/task_wake.h must exist")
        with tempfile.TemporaryDirectory(prefix="z72-test-wake-") as tmp:
            # 4a. Real ARM compilation check with -Wall -Wextra -Werror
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

            # 4b. Behavioral execution of the REAL task_wake.h source
            src = header.read_text(encoding="utf-8")
            src = src.replace('#include "z72.h"', "")
            src = src.replace("((void (*)(z72_u32 *))0x10361083u)", "mock_cre_flg")
            src = src.replace("((void (*)(z72_u32 *,z72_u32))0x103610cdu)", "mock_set_flg")
            src = src.replace("((void (*)(z72_u32 *,z72_u32))0x103610d3u)", "mock_clr_flg")
            src = src.replace("((void (*)(z72_u32 *,z72_u32,z72_u32 *))0x103610dbu)", "mock_wai_forever")
            src = src.replace("((int (*)(z72_u32 *,z72_u32,z72_u32 *,z72_u32))0x10361117u)", "mock_wai_timeout")
            src = src.replace("((void (*)(z72_u32))0x103dc539u)", "mock_dly_tsk")
            # Exclude noreturn loop in DLL harness; exit verified in ARM objdump above
            src = src.split("static inline __attribute__((noreturn)) void z72_native_task_exit")[0] + "\n#endif\n"

            harness = (
                """
#include <stdint.h>
typedef unsigned int z72_u32;
static int fail_create, next_id = 42;
static z72_u32 flag_bits;
static int cre_calls, set_calls, clr_calls, wai_forever_calls, wai_timeout_calls, dly_calls;
static z72_u32 last_timeout, last_dly;

static void mock_cre_flg(z72_u32 *ev)
{
    ++cre_calls;
    *ev = fail_create ? 0u : (z72_u32)(next_id++);
}
static void mock_set_flg(z72_u32 *ev, z72_u32 bits)
{
    (void)ev;
    ++set_calls;
    flag_bits |= bits;
}
static void mock_clr_flg(z72_u32 *ev, z72_u32 bits)
{
    (void)ev;
    ++clr_calls;
    flag_bits &= ~bits;
}
static void mock_wai_forever(z72_u32 *ev, z72_u32 pattern, z72_u32 *out)
{
    (void)ev;
    ++wai_forever_calls;
    if (out) *out = flag_bits & pattern;
}
static int mock_wai_timeout(z72_u32 *ev, z72_u32 pattern, z72_u32 *out, z72_u32 tmo)
{
    (void)ev;
    ++wai_timeout_calls;
    last_timeout = tmo;
    z72_u32 hit = flag_bits & pattern;
    if (out) *out = hit;
    return hit != 0;
}
static void mock_dly_tsk(z72_u32 ms)
{
    ++dly_calls;
    last_dly = ms;
}
"""
                + src
                + """
__declspec(dllexport) int run_wake_tests(void)
{
    struct z72_task_wake w = {0};
    fail_create = 0; flag_bits = 0;
    cre_calls = set_calls = clr_calls = wai_forever_calls = wai_timeout_calls = dly_calls = 0;

    /* 1. Init is idempotent */
    if (!z72_task_wake_init(&w) || w.event != 42u || cre_calls != 1) return 1;
    if (!z72_task_wake_init(&w) || cre_calls != 1) return 2;

    /* 2. Signal + Z72_WAKE_FOREVER wait: 0 dly_tsk calls, clears bit on wake */
    z72_task_wake_signal(&w);
    if (set_calls != 1 || flag_bits != 1u) return 3;
    if (!z72_task_wake_wait(&w, Z72_WAKE_FOREVER)) return 4;
    if (wai_forever_calls != 1 || clr_calls != 1 || flag_bits != 0u || dly_calls != 0) return 5;

    /* 3. Bounded wait timeout: returns 0, does not clear, 0 dly_tsk calls */
    if (z72_task_wake_wait(&w, 100u) != 0) return 6;
    if (wai_timeout_calls != 1 || last_timeout != 100u || clr_calls != 1 || dly_calls != 0) return 7;

    /* 4. Bounded wait signaled: returns 1, clears bit, 0 dly_tsk calls */
    z72_task_wake_signal(&w);
    if (z72_task_wake_wait(&w, 250u) != 1) return 8;
    if (wai_timeout_calls != 2 || last_timeout != 250u || clr_calls != 2 || flag_bits != 0u || dly_calls != 0) return 9;

    /* 5. Fallback ONLY when w.event <= 0: bounded sleep (never 0xffffffff ms!) */
    struct z72_task_wake bad = {0};
    fail_create = 1;
    if (z72_task_wake_init(&bad) != 0) return 10;
    z72_task_wake_signal(&bad);
    if (set_calls != 2) return 11; /* signal on uninitialized wake must be no-op */
    if (z72_task_wake_wait(&bad, Z72_WAKE_FOREVER) != 0) return 12;
    if (dly_calls != 1 || last_dly == 0u || last_dly > 50u) return 13;
    if (z72_task_wake_wait(&bad, 0u) != 0 || dly_calls != 1) return 14;
    if (z72_task_wake_wait(&bad, 15u) != 0 || dly_calls != 2 || last_dly != 15u) return 15;
    return 0;
}
"""
            )
            dll_path = compile_host_dll(harness, tmp, "task_wake_sim")
            with LoadedDll(dll_path) as dll:
                self.assertEqual(dll.run_wake_tests(), 0)

    # ------------------------------------------------------------------
    # 5. P0 Power: Per-service Slave doorbell wakeup
    # ------------------------------------------------------------------
    def test_05_slave_doorbell_per_service_wake(self):
        with tempfile.TemporaryDirectory(prefix="z72-test-doorbell-") as tmp:
            # 5a. Check slave_peer.h exposes new commands and notify helper
            sp_src = (SDK / "abi" / "slave_peer.h").read_text(encoding="utf-8")
            self.assertIn("Z72_SLAVE_WAKE_LUT", sp_src)
            self.assertIn("Z72_SLAVE_WAKE_MERGE", sp_src)
            self.assertIn("z72_slave_peer_notify_command", sp_src)
            self.assertIn("z72_slave_wake_register_lut", sp_src)
            self.assertIn("z72_slave_wake_register_merge", sp_src)
            self.assertIn("z72_slave_wake_armed", sp_src)

            # 5b. Real ARM compilation of subject_af_slave.c verifying symbols exist
            obj = compile_arm_obj(
                SDK / "core" / "subject_af_slave.c",
                tmp,
                slave=True,
                include_dirs=(SDK / "abi", SDK / "core"),
                defines=("Z72_SUBJECT_AF_SLAVE", "Z72_ISP_SLAVE_SERVICE", "Z72_BIRD_S4",
                         "Z72_PIXEL_MERGE_PEER", "Z72_MTA_TLS_SLAVE"),
            )
            syms = nm_symbols(obj)
            for name in ("z72_slave_wake_register_lut", "z72_slave_wake_register_merge", "z72_slave_wake_armed"):
                self.assertIn(name, syms, f"Missing exported slave wake symbol {name}")
                self.assertEqual(syms[name][1], "T")

            # 5c. Behavioral execution of real receive_wake + registration + notify_command
            slv_src = (SDK / "core" / "subject_af_slave.c").read_text(encoding="utf-8")
            # Extract the wake block between PEER_PACKET_EVENT and #else
            m = re.search(
                r"(static int worker_id.*?static void install_wake\(int id\)\s*\{.*?\n\})",
                slv_src,
                flags=re.S,
            )
            self.assertIsNotNone(m, "Could not locate wake implementation in subject_af_slave.c")
            wake_block = m.group(1)
            wake_block = wake_block.replace("CALL(0x1003f000u,int,int)", "mock_wup_tsk")
            wake_block = wake_block.replace("CALL(CARD_SERVICE_NATIVE,void,u32,const u32 *)", "mock_native")
            wake_block = wake_block.replace("*(const volatile u32 *)CARD_SERVICE_RING_SLOT", "mock_ring_slot")
            wake_block = wake_block.replace("(u32 *)CARD_SERVICE_CALLBACK", "&mock_callback_slot")
            wake_block = wake_block.replace("(u32)receive_wake", "MOCK_RECEIVE_WAKE_TAG")

            notify_m = re.search(
                r"(static inline int z72_slave_peer_notify_command.*?static inline int z72_slave_peer_notify\(void\)\s*\{.*?\n\})",
                sp_src,
                flags=re.S,
            )
            self.assertIsNotNone(notify_m, "Missing z72_slave_peer_notify_command in slave_peer.h")
            notify_block = notify_m.group(1).replace(
                "((int (*)(uint32_t,uint32_t,uint32_t,const void *))0x10388667u)", "mock_notify_ring"
            )

            harness = (
                """
#include <stdint.h>
typedef uint32_t u32;
#define Z72_SLAVE_WAKE_COMMAND 0x5a373257u
#define Z72_SLAVE_WAKE_LUT     0x5a373258u
#define Z72_SLAVE_WAKE_MERGE   0x5a373259u
#define PEER_PACKET_EVENT      0x42070001u
#define CARD_SERVICE_RING      0xc14873d8u
#define CARD_SERVICE_NATIVE    0x100b5d23u
#define MOCK_RECEIVE_WAKE_TAG  0x12345678u
static struct { struct { u32 wake_command; } base; } peer;
static u32 mock_ring_slot = CARD_SERVICE_RING;
static u32 mock_callback_slot = CARD_SERVICE_NATIVE;
static int wup_ids[16], wup_count, native_count;
static u32 notify_res, notify_cmd;

static int mock_wup_tsk(int id)
{
    if (wup_count < 16) wup_ids[wup_count] = id;
    ++wup_count;
    return id > 0 ? 0 : -1;
}
static void mock_native(u32 event, const u32 *packet) { (void)event; (void)packet; ++native_count; }
static int mock_notify_ring(uint32_t res, uint32_t cmd, uint32_t a, const void *b)
{
    (void)a; (void)b;
    notify_res = res; notify_cmd = cmd;
    return 1;
}
"""
                + wake_block
                + "\n"
                + notify_block
                + """
__declspec(dllexport) int run_doorbell_tests(void)
{
    /* Master notify helpers */
    if (!z72_slave_peer_notify() || notify_res != 8u || notify_cmd != Z72_SLAVE_WAKE_COMMAND) return 1;
    if (!z72_slave_peer_notify_command(Z72_SLAVE_WAKE_LUT) || notify_res != 8u || notify_cmd != Z72_SLAVE_WAKE_LUT) return 2;
    if (!z72_slave_peer_notify_command(Z72_SLAVE_WAKE_MERGE) || notify_res != 8u || notify_cmd != Z72_SLAVE_WAKE_MERGE) return 3;

    /* Slave install & arming */
    install_wake(101);
    if (peer.base.wake_command != Z72_SLAVE_WAKE_COMMAND || mock_callback_slot != MOCK_RECEIVE_WAKE_TAG) return 4;
    if (z72_slave_wake_armed() != 0) return 5;

    /* Unregistered LUT doorbell must NOT call tk_wup_tsk(0) and must NOT forward to native */
    u32 pkt_lut[2] = { Z72_SLAVE_WAKE_LUT, 8u };
    receive_wake(PEER_PACKET_EVENT, pkt_lut);
    if (wup_count != 0 || native_count != 0) return 6;

    /* Register LUT (202) and Merge (303) */
    z72_slave_wake_register_lut(202);
    z72_slave_wake_register_merge(303);

    /* AF command wakes ONLY 101 and arms wake_enabled */
    u32 pkt_af[2] = { Z72_SLAVE_WAKE_COMMAND, 0x00000008u };
    receive_wake(PEER_PACKET_EVENT, pkt_af);
    if (wup_count != 1 || wup_ids[0] != 101 || native_count != 0 || !z72_slave_wake_armed()) return 7;

    /* LUT command wakes ONLY 202 (no cross-wake of 101 or 303) */
    receive_wake(PEER_PACKET_EVENT, pkt_lut);
    if (wup_count != 2 || wup_ids[1] != 202 || native_count != 0) return 8;

    /* Merge command wakes ONLY 303 (no cross-wake of 101 or 202) */
    u32 pkt_merge[2] = { Z72_SLAVE_WAKE_MERGE, 0x0000ff08u };
    receive_wake(PEER_PACKET_EVENT, pkt_merge);
    if (wup_count != 3 || wup_ids[2] != 303 || native_count != 0) return 9;

    /* Unknown command forwards to native */
    u32 pkt_other[2] = { 0x11223344u, 8u };
    receive_wake(PEER_PACKET_EVENT, pkt_other);
    if (wup_count != 3 || native_count != 1) return 10;

    /* Wrong packet[1] forwards to native */
    u32 pkt_badlen[2] = { Z72_SLAVE_WAKE_LUT, 0x00010008u };
    receive_wake(PEER_PACKET_EVENT, pkt_badlen);
    if (wup_count != 3 || native_count != 2) return 11;

    return 0;
}
"""
            )
            dll_path = compile_host_dll(harness, tmp, "doorbell_sim")
            with LoadedDll(dll_path) as dll:
                self.assertEqual(dll.run_doorbell_tests(), 0)

    # ------------------------------------------------------------------
    # 6a. P1 Bug: inline_call.c late timed-out park_peer clobbers peer_ready
    # ------------------------------------------------------------------
    def test_06_inline_call_late_park_peer_race(self):
        with tempfile.TemporaryDirectory(prefix="z72-test-inline-") as tmp:
            ic_src = (SDK / "core" / "inline_call.c").read_text(encoding="utf-8")
            # Extract enum/state + change + park_peer + park directly from real inline_call.c
            m_enum = re.search(r"(enum\s*\{\s*WAITING=1.*?static u32 busy,sequence,state,peer_ready;)", ic_src, re.S)
            m_park = re.search(r"(static int change\(u32 previous,u32 next\).*?return !change\(token\|WAITING,0\);\s*\})", ic_src, re.S)
            self.assertIsNotNone(m_enum)
            self.assertIsNotNone(m_park)
            park_code = m_park.group(1)
            park_code = park_code.replace("(u32)argument", "(u32)(uintptr_t)argument")
            park_code = park_code.replace("(void *)token", "(void *)(uintptr_t)token")
            park_code = park_code.replace("((u32 (*)(void))0x1011ff88u)()", "mock_online_mask()")
            park_code = park_code.replace(
                "((void (*)(void (*)(void *),void *,u32,u32))0x1011fec0u)",
                "mock_send_ipi",
            )
            # Also extract the modify() check block after if (park(token))
            m_mod = re.search(r"if \(park\(token\)\) \{(.*?)result=Z72_INLINE_MISMATCH;\s*if \(([^&]+)&&", ic_src, re.S)
            self.assertIsNotNone(m_mod)
            wait_snippet = m_mod.group(1)
            cond_expr = m_mod.group(2).strip()

            harness = (
                """
#include <stdint.h>
typedef unsigned int u32;
static u32 spin_limit = 100000u;
#define SPIN_LIMIT spin_limit
"""
                + m_enum.group(1)
                + """
static u32 mock_pool = 0xac201000u;
static int mock_code_table_ok = 1;
static void (*pending_ipi_fn)(void *);
static void *pending_ipi_arg;
static int deliver_immediately;

static u32 core_id(void) { return 0; }
static u32 mock_online_mask(void) { return 2u; }
static u32 mask_interrupts(void) { return 0; }
static void restore_interrupts(u32 s) { (void)s; }
static int code_table(void) { return mock_code_table_ok; }
static uintptr_t active_pool(void) { return (uintptr_t)mock_pool; }
static void sync_fetch(void) {}
static void mock_send_ipi(void (*fn)(void *), void *arg, u32 a, u32 b)
{
    (void)a; (void)b;
    pending_ipi_fn = fn;
    pending_ipi_arg = arg;
    (void)deliver_immediately;
}
"""
                + park_code
                + f"""
__declspec(dllexport) int test_late_timeout_clobber(void)
{{
    (void)busy; (void)sequence;
    spin_limit = 10000u;
    /* Tx1 times out: park() resets state from (token1|WAITING) -> 0 */
    u32 token1 = 1u << 3;
    mock_code_table_ok = 1;
    if (park(token1) != 0) return 1; /* must time out when IPI wasn't delivered */

    /* Tx2 is active and has established a valid peer_ready == 0xac201000 */
    u32 token2 = 2u << 3;
    __atomic_store_n(&state, token2 | PARKED, __ATOMIC_RELEASE);
    __atomic_store_n(&peer_ready, 0xac201000u, __ATOMIC_RELEASE);

    /* Late Tx1 park_peer arrives now when code_table() returns 0! */
    mock_code_table_ok = 0;
    pending_ipi_fn(pending_ipi_arg);

    /* peer_ready MUST NOT have been clobbered to 0 by the timed-out Tx1 callback! */
    u32 observed = __atomic_load_n(&peer_ready, __ATOMIC_ACQUIRE);
    return observed == 0xac201000u ? 0 : 2;
}}

__declspec(dllexport) void run_peer_callback(u32 token)
{{
    mock_code_table_ok = 1;
    mock_pool = 0xac201000u;
    park_peer((void *)(uintptr_t)token);
}}

__declspec(dllexport) void wait_until_waiting(u32 token)
{{
    while (__atomic_load_n(&state, __ATOMIC_ACQUIRE) != (token | WAITING)) {{}}
}}

__declspec(dllexport) int run_writer_handshake(u32 token)
{{
    spin_limit = 50000000u;
    uintptr_t pool = 0xac201000u;
    int ok = 0;
    if (park(token)) {{
        {wait_snippet}
        ok = ({cond_expr}) ? 1 : 0;
        __atomic_store_n(&state, token | RELEASE, __ATOMIC_RELEASE);
        while (__atomic_load_n(&state, __ATOMIC_ACQUIRE) != (token | FINISHED)) {{}}
    }}
    return ok;
}}
"""
            )
            dll_path = compile_host_dll(harness, tmp, "inline_call_sim")
            with LoadedDll(dll_path) as dll:
                # 1. Deterministic reproduction of the P1 late park_peer clobber bug
                self.assertEqual(
                    dll.test_late_timeout_clobber(),
                    0,
                    "Timed-out late park_peer clobbered peer_ready of the next modify()!",
                )
                # 2. Real two-thread concurrent park() + park_peer() handshake
                token = 3 << 3
                ready_ev = threading.Event()
                def peer_thread():
                    ready_ev.set()
                    dll.wait_until_waiting(token)
                    dll.run_peer_callback(token)
                t = threading.Thread(target=peer_thread)
                t.start()
                ready_ev.wait(timeout=5.0)
                ok = dll.run_writer_handshake(token)
                t.join(timeout=5.0)
                self.assertFalse(t.is_alive(), "Peer thread deadlocked in park_peer")
                self.assertEqual(ok, 1, "Concurrent park() + park_peer() handshake failed peer_ready check")

    # ------------------------------------------------------------------
    # 6b. P1 Bug: usb_ptp.c missing slot bounds check
    # ------------------------------------------------------------------
    def test_07_usb_ptp_register_bounds_check(self):
        with tempfile.TemporaryDirectory(prefix="z72-test-ptp-") as tmp:
            ptp_src = (SDK / "core" / "usb_ptp.c").read_text(encoding="utf-8")
            # Redirect COMMAND_SLOT to a local mock slot and add an explicit OOB canary after clients
            ptp_mod = ptp_src.replace('#include "usb_ptp.h"', "")
            ptp_mod = ptp_mod.replace("WORD(COMMAND_SLOT)", "mock_command_slot")
            ptp_mod = ptp_mod.replace("(u32)command", "MOCK_CMD_TAG")
            # Drop command() body (which calls firmware pointers) and keep real clients + z72_ptp_register
            ptp_mod = "int z72_ptp_register" + ptp_mod.split("int z72_ptp_register")[1]
            harness = (
                """
#include <stdint.h>
typedef unsigned int z72_u32;
typedef z72_u32 u32;
struct z72_ptp_operation { z72_u32 opcode; };
enum { Z72_PTP_AF, Z72_PTP_LOG, Z72_PTP_CLIENTS };
enum { COMMAND_NATIVE = 0x10463a41u, MOCK_CMD_TAG = 0x22222222u };
static u32 mock_command_slot = COMMAND_NATIVE;
/* Place clients in a struct immediately followed by a canary so OOB slot==Z72_PTP_CLIENTS
 * deterministically corrupts the canary without crashing the test runner. */
static struct {
    const struct z72_ptp_operation *slots[Z72_PTP_CLIENTS];
    const struct z72_ptp_operation *canary;
} table;
#define clients (table.slots)
"""
                + ptp_mod
                + """
__declspec(dllexport) int run_ptp_bounds_test(void)
{
    static const struct z72_ptp_operation op0 = {0x9001u}, op1 = {0x9002u}, op_bad = {0x9999u};
    static const struct z72_ptp_operation sentinel = {0xCAFEBABEu};
    table.slots[0] = 0; table.slots[1] = 0;
    table.canary = &sentinel;
    mock_command_slot = COMMAND_NATIVE;

    /* Out-of-bounds slot == Z72_PTP_CLIENTS must fail (0) and leave canary & hook untouched! */
    if (z72_ptp_register(Z72_PTP_CLIENTS, &op_bad) != 0) return 1;
    if (table.canary != &sentinel) return 2;
    if (mock_command_slot != COMMAND_NATIVE) return 3;

    /* Extreme OOB slot must also fail safely */
    if (z72_ptp_register(0xffffffffu, &op_bad) != 0) return 4;

    /* Valid slots 0 and 1 must still register and install the command hook */
    if (z72_ptp_register(Z72_PTP_AF, &op0) != 1) return 5;
    if (z72_ptp_register(Z72_PTP_LOG, &op1) != 1) return 6;
    if (table.slots[0] != &op0 || table.slots[1] != &op1 || table.canary != &sentinel) return 7;
    if (mock_command_slot != MOCK_CMD_TAG) return 8;
    /* Re-registering identical op succeeds idempotently */
    if (z72_ptp_register(Z72_PTP_AF, &op0) != 1) return 9;
    return 0;
}
"""
            )
            dll_path = compile_host_dll(harness, tmp, "usb_ptp_sim")
            with LoadedDll(dll_path) as dll:
                self.assertEqual(dll.run_ptp_bounds_test(), 0)

    # ------------------------------------------------------------------
    # 6c. P1 Bug: card_peer.c duplicate route_card_peer skips hook install
    # ------------------------------------------------------------------
    def test_08_card_peer_duplicate_router_installs_hook(self):
        with tempfile.TemporaryDirectory(prefix="z72-test-cardpeer-") as tmp:
            cp_src = (SDK / "core" / "card_peer.c").read_text(encoding="utf-8")
            cp_mod = cp_src.replace('#include "features.h"', "")
            cp_mod = cp_mod.replace("*(volatile z72_u32 *)CARD_PEER_SLOT", "mock_slot")
            cp_mod = cp_mod.replace("(volatile z72_u32 *)CARD_PEER_SLOT", "&mock_slot")
            cp_mod = cp_mod.replace("(z72_card_peer_handler)CARD_PEER_NATIVE", "mock_native")
            cp_mod = cp_mod.replace("(z72_u32)card_peer_dispatch", "MOCK_DISPATCH_TAG")

            harness = (
                """
#include <stdint.h>
typedef unsigned int z72_u32;
typedef void (*z72_card_peer_handler)(z72_u32 event, z72_u32 packet);
struct z72_feature {
    void (*before_card_peer)(z72_u32 event, z72_u32 packet);
    void (*route_card_peer)(z72_u32 event, z72_u32 packet, z72_card_peer_handler native);
};
#define Z72_FEATURE_COUNT 3u
static z72_u32 mock_slot = 0x104eea89u;
enum { MOCK_DISPATCH_TAG = 0x33333333u };
static int observer_calls, router1_calls, router2_calls, native_calls;

static void mock_native(z72_u32 e, z72_u32 p) { (void)e; (void)p; ++native_calls; }
static void obs_fn(z72_u32 e, z72_u32 p) { (void)e; (void)p; ++observer_calls; }
static void r1_fn(z72_u32 e, z72_u32 p, z72_card_peer_handler nat) { ++router1_calls; nat(e, p); }
static void r2_fn(z72_u32 e, z72_u32 p, z72_card_peer_handler nat) { ++router2_calls; nat(e, p); }

static const struct z72_feature f_obs = { obs_fn, 0 };
static const struct z72_feature f_r1  = { 0, r1_fn };
static const struct z72_feature f_r2  = { 0, r2_fn };
static const struct z72_feature *const z72_feature_registry[Z72_FEATURE_COUNT] = { &f_obs, &f_r1, &f_r2 };
"""
                + cp_mod
                + """
__declspec(dllexport) int run_card_peer_test(void)
{
    router = 0;
    mock_slot = CARD_PEER_NATIVE;
    observer_calls = router1_calls = router2_calls = native_calls = 0;

    z72_card_peer_install();
    if (!z72_card_peer_active()) return 1;

    card_peer_dispatch(0x1111u, 0x2222u);
    if (observer_calls != 1) return 2;
    if (router1_calls != 1) return 3;
    if (router2_calls != 0) return 4;
    if (native_calls != 1) return 5;
    return 0;
}
"""
            )
            dll_path = compile_host_dll(harness, tmp, "card_peer_sim")
            with LoadedDll(dll_path) as dll:
                self.assertEqual(dll.run_card_peer_test(), 0)


if __name__ == "__main__":
    unittest.main(verbosity=2)
