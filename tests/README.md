# Z7II Automated Test Framework (`tests/`)

Zero-dependency, repo-committed test runner for host C unit tests, Python tests, and ARM Cortex-A7/A9 disassembly / `-fstack-usage` assertions.

## Quick Start

```powershell
# Run all tests under tests/**/test_*.c and tests/**/test_*.py
python -B tests/run_tests.py

# Filter by subdirectory or test name
python -B tests/run_tests.py --filter smoke
python -B tests/run_tests.py --filter sdk_core

# Verbose output (prints stdout/stderr for passing tests too)
python -B tests/run_tests.py -v

# Inspect discovered tests and detected toolchain
python -B tests/run_tests.py --list
python -B tests/run_tests.py --show-toolchain
```

All temporary build artifacts (`.obj`, `.lib`, `.exe`, shim headers) are created inside a temporary directory and automatically deleted when `run_tests.py` exits, keeping `git status` clean.

## Windows Host C Toolchain (Zero MSVC / Windows SDK Needed)

On Windows, `tests/run_tests.py` auto-discovers LLVM (`Z72_LLVM_BIN` -> `PATH` -> `%USERPROFILE%\scoop\apps\llvm\current\bin` -> `%ProgramFiles%\LLVM\bin` -> `C:\LLVM\bin`) and compiles host C tests with:

- **Compiler**: `clang --target=i686-pc-windows-msvc -msse2 -mfpmath=sse -std=gnu11 -ffreestanding -fno-stack-protector -O2 -Wall -Wextra -Werror -Wno-unused-function -DZ72_HOST_TEST=1`
- **Linker**: `lld-link /machine:x86 /subsystem:console /entry:_z72_entry` linked against import libs generated on the fly by `llvm-dlltool` for Windows' built-in `ucrtbase.dll`, `ntdll.dll`, and `kernel32.dll`.
- **Why `i686` (ILP32) by default?** `sizeof(void *) == 4` and `sizeof(size_t) == 4` match Nikon Z7II's 32-bit ARM Cortex-A7/A9 ABI, so firmware structs with `_Static_assert(sizeof(...) == ...)` and pointer-to-`uint32_t` casts compile cleanly without truncation or warnings.
- Need 64-bit host pointers for a specific test? Add `/* z72-test: arch=x86_64 */` at the top of the `.c` file (or pass `--arch x86_64`).

On Linux/macOS (or Windows without `lld-link`), `run_tests.py` falls back to native `clang`/`gcc`/`cc`.

## Writing Host C Tests (`tests/<subdir>/test_*.c`)

Place tests in your assigned subdirectory (e.g. `tests/sdk_core/test_*.c`, `tests/settings_dev/test_*.c`).

Default `-I` include paths are automatically provided for:
- `tests/` (so `#include "z72_test.h"` always works)
- The test file's own directory
- `extensions/sdk/{abi,core,settings,menu,movie,playback,display,network,storage}`, `extensions/sdk/`, and `host/`

Optional per-file directives (in the top 80 lines):
```c
/* z72-test: include=host */                       /* prepended ahead of SDK includes */
/* z72-test: extra-src=extensions/sdk/core/foo.c */ /* compiled & linked alongside test */
/* z72-test: wrap-src=extensions/sdk/core/bar.c [as=bar.c] [strip-asm=1] [guard-macros=CALL,NATIVE,WORD,BYTE,HALF] [emit-line-directives=0|1] */
/* z72-test: define=MY_FLAG=1 */
/* z72-test: flags=-O0 */
/* z72-test: arch=x86_64 */
```

Prefer standalone `tests/<subdir>/test_*.c` unit test files (using `z72_test.h`, `z72_mock_mmio.h`, and `wrap-src`) rather than embedding C test bodies inside Python strings. `wrap-src` wraps a real repository `.c` file (stripping inline ARM assembly when `strip-asm=1`, guarding `#define` macros for host stub overrides when `guard-macros=...`, and putting the wrapper directory ahead of the source's parent `-iquote`), while preserving exact line-mapping back to the original file for LLVM coverage.

### `tests/z72_test.h` API Summary

**Test & Assertion Macros**
- `Z72_TEST(name)` / `Z72_RUN(fn)` / `z72_test_summary()`
- `Z72_ASSERT(cond)`, `Z72_CHECK(cond)`, `Z72_ASSERT_MSG(cond, fmt, ...)`, `Z72_FAIL(fmt, ...)`
- `Z72_ASSERT_EQ(a, b)`, `Z72_ASSERT_NE(a, b)`, `Z72_ASSERT_LT/LE/GT/GE(a, b)` (signed/unsigned safe, zero `-Wsign-compare`)
- `Z72_ASSERT_PTR_EQ(a, b)`, `Z72_ASSERT_PTR_NE(a, b)`, `Z72_ASSERT_STR_EQ(a, b)`, `Z72_ASSERT_MEM_EQ(a, b, n)`, `Z72_ASSERT_NEAR(a, b, tol)`

**Cache-Op Recorder Mock**
- `z72_mock_cache_reset()`, `z72_mock_cache_record(op, mva)`, `z72_mock_cache_count(op_mask)`
- Hook macros: `Z72_MOCK_CACHE_CLEAN(p)`, `Z72_MOCK_CACHE_INVALIDATE(p)`, `Z72_MOCK_CACHE_CLEAN_INVALIDATE(p)`, `Z72_MOCK_CACHE_CLEAN_POU(p)`
- Coverage & neighbor safety:
  - `z72_mock_cache_span_covered(op_mask, addr, bytes, line_bytes)`
  - `z72_mock_cache_hits_range(op_mask, addr, bytes, line_bytes)`
  - `Z72_ASSERT_CACHE_COVERED(op_mask, addr, bytes, line_bytes)`
  - `Z72_ASSERT_CACHE_NO_HIT(op_mask, addr, bytes, line_bytes)`

**RTOS Sleep / Event-Flag / Wakeup Mock**
- `z72_mock_rtos_reset()`, `z72_mock_rtos_advance_ms(ms)`
- `z72_mock_rtos_sleep(ms)`, `z72_mock_rtos_poll_wakeup()`, `z72_mock_rtos_task_spawn()`, `z72_mock_rtos_task_exit()`
- `z72_mock_rtos_wake_task(id)`, `z72_mock_rtos_task_wake_count(id)`
- `z72_mock_event_create(bits)`, `z72_mock_event_set(id, bits)`, `z72_mock_event_clear_mask(id, and_mask)`, `z72_mock_event_clear_bits(id, bits)`, `z72_mock_event_wait(id, bits, wait_forever, timeout_ms, &out)`
- Hooks: `z72_mock_rtos.on_sleep`, `z72_mock_rtos.on_wait_block`, `z72_mock_rtos.fail_event_create`
- Assertion: `Z72_ASSERT_ZERO_IDLE_POLLING()`

### `tests/z72_mock_mmio.h` API Summary

Header-only C11/GNU11 mock layer built on `z72_test.h` for wrapping real firmware C units on the host (`Z72_TEST_LINK_` compatible):

- **MMIO / address-space memory**: `z72_mock_mem_reset()`, `z72_mock_mem_map()`, `z72_mock_mem_unmap()`, `z72_mock_mem_is_mapped()`, `z72_mock_mem_ptr()`, `z72_mock_mem_read8/16/32()`, `z72_mock_mem_write8/16/32()`, `z72_mock_word/half/byte` (volatile lvalues; unmapped accesses increment `unmapped_faults`), `on_read`/`on_write` hooks, `Z72_MOCK_MEM_DEFINE_REGION`, `Z72_ASSERT_NO_MMIO_FAULTS()`.
- **Firmware call stubs & recorder**: `z72_mock_call_reset()`, `z72_mock_call_register()`, `z72_mock_call_install_table()`, `z72_mock_call_record()`, `z72_mock_call_record_args()`, `z72_mock_call_lookup()`, `z72_mock_call_count()`, `z72_mock_call_count_by_name()`, `z72_mock_call_total()`, `Z72_MOCK_CALL_ENTRY`, `Z72_MOCK_CALL_TABLE`, `Z72_MOCK_CALL_INSTALL`, `Z72_MOCK_CALL`, `Z72_MOCK_REGISTER_STUB`, `Z72_ASSERT_NO_CALL_FAULTS()`.
- **RTOS tick / mutex / event helpers**: `z72_mock_rtos_tick_ms()`, `z72_mock_rtos_set_tick_ms()`, `z72_mock_rtos_mutex_{reset,create,delete,lock,unlock,is_locked,lock_count,unlock_count}()`, `z72_mock_rtos_event_{destroy,wait_and_clear}()`, `z72_mock_mmio_reset_all()`.

### `tests/z72_host_harness.py` Helpers

Used internally by `tests/run_tests.py` and Python-driven C harnesses that need custom source wrapping or coverage tracking:
- `write_wrapped_source(repo_rel_path, out_path, transforms=(), coverage_dir=None, *, strip_asm=False, guard_macros=(), emit_line_directives=True)`: emits a line-count-preserving wrapper, guards `#define` macros, and records `line_map` runs in `manifest.json` so Clang 20 `llvm-cov` attributes hits back to real source lines.
- `strip_inline_asm(text)`: lexer-aware inline-asm stripper preserving exact newline counts, string literals, comments, multiline `\` continuations, and `register ... __asm__("r0")` bindings.
- Coverage manifest helpers: `resolve_coverage_dir()`, `init_coverage_dir()`, `record_binary()`, `record_wrapper()`, `merge_py_coverage()`.

## Writing ARM Disassembly / Stack-Usage Python Tests (`tests/<subdir>/test_*.py`)

Import `z72_test_arm` (automatically on `PYTHONPATH` when run via `run_tests.py`):

```python
import unittest
import z72_test_arm

class TestMyArmCode(unittest.TestCase):
    def test_no_dcimvac_and_burst_store(self):
        res = z72_test_arm.compile_arm_object("extensions/sdk/core/runtime.c", target="slave")
        self.assertTrue(res.has_instruction(z72_test_arm.ARM_STMIA_RE, "__aeabi_memclr8"))
        self.assertLessEqual(res.stack_usage["__aeabi_memclr8"].bytes, 64)
```

Available `target` presets: `"main"` (`cortex-a9`), `"slave"` (`cortex-a7` + `-DZ72_SUBJECT_AF_SLAVE`), `"card_host"` (`cortex-a7`), `"card_slave"` (`cortex-a7`), `"aux"` (`arm926ej-s`).

Pre-verified LLVM `objdump` patterns: `ARM_DCIMVAC_RE`, `ARM_DCCMVAC_RE`, `ARM_DCCMVAU_RE`, `ARM_DCCIMVAC_RE`, `ARM_ICIALLU_RE`, `ARM_STMIA_RE`, `ARM_LDMIA_RE`, `ARM_STRB_RE`.

## Coverage & Benchmarks

On Linux/macOS/WSL use `make` (or on Windows PowerShell without GNU make, replace `make <target>` with `python -B tools/dev_cli.py <target>`):

```bash
# Run all tests with LLVM source-based C coverage + Python trace coverage,
# aggregate via tools/coverage_report.py, and enforce PR diff line coverage >= 85%
make coverage LLVM_BIN=/usr/lib/llvm-20/bin
# Optional overrides: OUT_DIR=build COV_BASE_REF=7465934 MIN_DIFF_LINE=85 FILTER=sdk_core

# Direct runner / aggregator invocation
Z72_LLVM_BIN=/usr/lib/llvm-20/bin python3 -B tests/run_tests.py --coverage --coverage-dir build/coverage
python3 -B tools/coverage_report.py --coverage-dir build/coverage --base-ref 7465934 --llvm-bin /usr/lib/llvm-20/bin --min-diff-line 85

# Run full baseline-vs-HEAD benchmark suite (outputs build/bench/results.json + report.md)
make bench LLVM_BIN=/usr/lib/llvm-20/bin
# Optional override: BENCH_BASELINE=7465934

# Run quick deterministic CI benchmark subset with regression gate (< 90s)
make bench-quick LLVM_BIN=/usr/lib/llvm-20/bin

# Zero-dependency fallback without Unicorn (uses llvm-mca + host C + ELF/size counters)
python3 -B benchmarks/run_benchmarks.py --baseline 7465934 --no-unicorn --llvm-bin /usr/lib/llvm-20/bin
```

Coverage outputs live under `<OUT_DIR>/coverage/` (`report.md`, `summary.json`). Benchmark outputs live under `<OUT_DIR>/bench/` (`results.json`/`report.md` or `quick.json`/`quick.md`); checked-in baseline-vs-HEAD results and hot-TU `-O3` tuning decisions are recorded in [`benchmarks/REPORT.md`](../benchmarks/REPORT.md).

## Red -> Green Verification Discipline

1. Write the test reproducing the bug or verifying the performance/power metric on the **unfixed** code.
2. Run `python -B tests/run_tests.py --filter <your_subdir>` and confirm it **FAILS** (Red).
3. Apply the fix and re-run `python -B tests/run_tests.py` to confirm it **PASSES** (Green).
4. Commit the test under `tests/<your_subdir>/` alongside your fix.
