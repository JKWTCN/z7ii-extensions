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
/* z72-test: define=MY_FLAG=1 */
/* z72-test: flags=-O0 */
/* z72-test: arch=x86_64 */
```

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

## Red -> Green Verification Discipline

1. Write the test reproducing the bug or verifying the performance/power metric on the **unfixed** code.
2. Run `python -B tests/run_tests.py --filter <your_subdir>` and confirm it **FAILS** (Red).
3. Apply the fix and re-run `python -B tests/run_tests.py` to confirm it **PASSES** (Green).
4. Commit the test under `tests/<your_subdir>/` alongside your fix.
