# SPDX-License-Identifier: MIT
"""Shared host-C and ARM test helpers for tests/display_osd/."""

from __future__ import annotations

from pathlib import Path
import re
import sys
import tempfile

TESTS_DIR = Path(__file__).resolve().parents[1]
REPO_ROOT = TESTS_DIR.parent
if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))

import run_tests  # noqa: E402
import z72_host_harness  # noqa: E402
import z72_test_arm  # noqa: E402

VMEM_HEADER = r"""/* Host-test virtual memory & firmware call dispatcher for Z7II display/OSD tests. */
#ifndef Z72_DISPLAY_TEST_VMEM_H
#define Z72_DISPLAY_TEST_VMEM_H

#include "z72_test.h"
#include "z72.h"
#include "feature_registry.h"

typedef z72_u32 u32;
typedef z72_u32 z72_addr_t;

/* Small sparse page-table virtual memory covering Z7II ROM/RAM/MMIO addresses
 * while transparently passing through real i686 host stack/heap/static pointers. */
enum { VMEM_PAGE_SHIFT = 12, VMEM_PAGE_SIZE = 1u << VMEM_PAGE_SHIFT, VMEM_MAX_PAGES = 256, VMEM_MAX_REGIONS = 32 };

struct vmem_page {
    uint32_t tag;
    int used;
    unsigned char data[VMEM_PAGE_SIZE];
};

struct vmem_region {
    uint32_t vbase;
    uint32_t vsize;
    unsigned char *host;
};

static struct vmem_page g_vmem_pages[VMEM_MAX_PAGES];
static struct vmem_region g_vmem_regions[VMEM_MAX_REGIONS];
static uint32_t g_vmem_region_count;

static inline void vmem_reset(void)
{
    memset(g_vmem_pages, 0, sizeof(g_vmem_pages));
    memset(g_vmem_regions, 0, sizeof(g_vmem_regions));
    g_vmem_region_count = 0;
}

static inline void vmem_map_region(uint32_t vbase, uint32_t vsize, void *host_ptr)
{
    if (g_vmem_region_count < VMEM_MAX_REGIONS) {
        g_vmem_regions[g_vmem_region_count].vbase = vbase;
        g_vmem_regions[g_vmem_region_count].vsize = vsize;
        g_vmem_regions[g_vmem_region_count].host = (unsigned char *)host_ptr;
        g_vmem_region_count++;
    }
}

static inline int vmem_is_z72_addr(uint32_t addr)
{
    if (addr >= 0xb0000000u && addr <= 0xcfffffffu) return 1;
    if (addr >= 0x10000000u && addr <= 0x13ffffffu) return 1;
    if (addr >= 0x20000000u && addr <= 0x20ffffffu) return 1;
    if (addr >= 0x40000000u && addr <= 0x5fffffffu) return 1;
    return 0;
}

static inline void *vmem_ptr(uint32_t addr)
{
    for (uint32_t i = 0; i < g_vmem_region_count; ++i) {
        uint32_t base = g_vmem_regions[i].vbase;
        uint32_t size = g_vmem_regions[i].vsize;
        if (addr >= base && (addr - base) < size) {
            return g_vmem_regions[i].host + (addr - base);
        }
    }
    if (!vmem_is_z72_addr(addr)) {
        return (void *)(uintptr_t)addr;
    }
    uint32_t tag = addr >> VMEM_PAGE_SHIFT;
    uint32_t off = addr & (VMEM_PAGE_SIZE - 1u);
    for (uint32_t i = 0; i < VMEM_MAX_PAGES; ++i) {
        if (g_vmem_pages[i].used && g_vmem_pages[i].tag == tag) {
            return g_vmem_pages[i].data + off;
        }
    }
    for (uint32_t i = 0; i < VMEM_MAX_PAGES; ++i) {
        if (!g_vmem_pages[i].used) {
            g_vmem_pages[i].used = 1;
            g_vmem_pages[i].tag = tag;
            memset(g_vmem_pages[i].data, 0, VMEM_PAGE_SIZE);
            return g_vmem_pages[i].data + off;
        }
    }
    fprintf(stderr, "FATAL: vmem page table exhausted for 0x%08x\n", addr);
    abort();
    return 0;
}

static inline volatile uint32_t *vmem_u32(uint32_t addr) { return (volatile uint32_t *)vmem_ptr(addr); }
static inline volatile uint16_t *vmem_u16(uint32_t addr) { return (volatile uint16_t *)vmem_ptr(addr); }
static inline volatile int16_t  *vmem_s16(uint32_t addr) { return (volatile int16_t *)vmem_ptr(addr); }
static inline volatile uint8_t  *vmem_u8(uint32_t addr)  { return (volatile uint8_t *)vmem_ptr(addr); }

#define VMEM_WORD(a)  (*vmem_u32((uint32_t)(a)))
#define VMEM_HALF(a)  (*vmem_u16((uint32_t)(a)))
#define VMEM_SHALF(a) (*vmem_s16((uint32_t)(a)))
#define VMEM_BYTE(a)  (*vmem_u8((uint32_t)(a)))

/* Hookable firmware function table. */
static void *harness_call(uint32_t addr);

#endif
"""


def strip_arm_isms(src: str) -> str:
    """Remove Cortex-A9/Thumb-only attributes and inline barrier asm for i686 host compilation."""
    src = src.replace('__attribute__((target("hwdiv")))', "")
    src = re.sub(r'__asm__\s+volatile\s*\(\s*"(?:dsb|dmb|isb)[^"]*"\s*:::\s*"memory"\s*\)\s*;',
                 "__atomic_thread_fence(__ATOMIC_SEQ_CST);", src)
    return src


def redirect_raw_calls(src: str) -> str:
    """Redirect literal firmware function casts `((ret (*)(args))0x10xxxxxxu)` through harness_call()."""
    return re.sub(
        r"\(\(([^()]+?\(\*\)\([^()]*\))\)(0x10[0-9a-fA-F]{6}u?)\)",
        r"((\1)harness_call(\2))",
        src,
    )


def redirect_macros(src: str) -> str:
    """Redirect CALL/WORD/BYTE/HALF macros to host harness vmem/call dispatchers."""
    src = src.replace(
        "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))",
        "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call((z72_u32)(a)))",
    )
    src = src.replace(
        "#define CALL(a, result, ...) ((result (*)(__VA_ARGS__))(a))",
        "#define CALL(a, result, ...) ((result (*)(__VA_ARGS__))harness_call((z72_u32)(a)))",
    )
    src = src.replace(
        "#define DISP_CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))",
        "#define DISP_CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call((z72_u32)(a)))",
    )
    src = src.replace(
        "#define Z72_TASK_CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))",
        "#define Z72_TASK_CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call((z72_u32)(a)))",
    )
    src = src.replace("#define WORD(a) (*(volatile u32 *)(a))", "#define WORD(a) VMEM_WORD(a)")
    src = src.replace("#define WORD(a) (*(const volatile u32 *)(a))", "#define WORD(a) VMEM_WORD(a)")
    src = src.replace("#define WORD(a) (*(volatile z72_u32 *)(a))", "#define WORD(a) VMEM_WORD(a)")
    src = src.replace("#define DISP_WORD(a) (*(volatile z72_u32 *)(a))", "#define DISP_WORD(a) VMEM_WORD(a)")
    src = src.replace("#define Z72_DISPLAY_WORD(a) (*(volatile z72_u32 *)(a))", "#define Z72_DISPLAY_WORD(a) VMEM_WORD(a)")
    src = src.replace("#define BYTE(a) (*(volatile u8 *)(a))", "#define BYTE(a) VMEM_BYTE(a)")
    src = src.replace("#define BYTE(a) (*(volatile unsigned char *)(a))", "#define BYTE(a) VMEM_BYTE(a)")
    src = src.replace("#define DISP_BYTE(a) (*(volatile unsigned char *)(a))", "#define DISP_BYTE(a) VMEM_BYTE(a)")
    src = src.replace("#define Z72_DISPLAY_BYTE(a) (*(volatile unsigned char *)(a))", "#define Z72_DISPLAY_BYTE(a) VMEM_BYTE(a)")
    src = src.replace("#define HALF(a) (*(const volatile unsigned short *)(a))", "#define HALF(a) VMEM_HALF(a)")
    src = src.replace("#define HALF(a) (*(volatile unsigned short *)(a))", "#define HALF(a) VMEM_HALF(a)")
    src = src.replace("#define HALF(a) (*(volatile u16 *)(a))", "#define HALF(a) VMEM_HALF(a)")
    src = src.replace("#define HALF(a) (*(volatile short *)(a))", "#define HALF(a) VMEM_SHALF(a)")
    src = re.sub(
        r"\*\(\s*(?:const\s+)?volatile\s+unsigned\s+short\s*\*\s*\)\s*(\([^)]+\)|0x[0-9a-fA-F]+u?|[A-Za-z_][A-Za-z0-9_]*)",
        r"VMEM_HALF(\1)",
        src,
    )
    return src


def default_transforms() -> tuple[z72_host_harness.TransformItem, ...]:
    """Return the standard line-count-preserving display_osd host transforms."""
    return (strip_arm_isms, redirect_macros, redirect_raw_calls)


def prepare_header(rel_path: str, dest: Path, extra_transform=None) -> None:
    """Write a wrapped repo header via z72_host_harness so llvm-cov maps back to real source."""
    transforms: list[z72_host_harness.TransformItem] = list(default_transforms())
    if extra_transform is not None:
        if isinstance(extra_transform, (list, tuple)):
            transforms.extend(extra_transform)
        else:
            transforms.append(extra_transform)
    z72_host_harness.write_wrapped_source(rel_path, dest, transforms=transforms)


_DEFAULT_SDK_HEADERS: tuple[tuple[str, str], ...] = (
    ("display_state.h", "extensions/sdk/display/display_state.h"),
    ("photo_status.h", "extensions/sdk/display/photo_status.h"),
    ("task_wake.h", "extensions/sdk/core/task_wake.h"),
    ("native_task.h", "extensions/sdk/core/native_task.h"),
    ("photo_capture_state.h", "extensions/sdk/core/photo_capture_state.h"),
    ("lcd_orientation.h", "extensions/sdk/display/lcd_orientation.h"),
)


def run_host_harness(
    harness_c: str,
    files: dict[str, str] | None = None,
    *,
    wrapped_files: dict[str, str | tuple[str, tuple[z72_host_harness.TransformItem, ...] | list[z72_host_harness.TransformItem]]] | None = None,
    extra_includes: tuple[Path, ...] = (),
    timeout: int = 30,
) -> tuple[bool, str]:
    """Compile and run an i686 host C test harness with wrapped firmware files in a temp dir."""
    toolchain = run_tests.detect_host_toolchain(default_arch="i686")
    with tempfile.TemporaryDirectory(prefix="z72-disp-test-") as tmp:
        work = Path(tmp)
        (work / "vmem_harness.h").write_text(VMEM_HEADER, encoding="utf-8")
        (work / "feature_registry.h").write_text(
            "#define Z72_FEATURE_COUNT 4u\n#define Z72_MODULE_COUNT 1u\n",
            encoding="ascii",
        )
        override_names = set(wrapped_files or ())
        # Prepare wrapped copies of common SDK headers that embed raw firmware pointers.
        for dest_name, rel_path in _DEFAULT_SDK_HEADERS:
            if dest_name not in override_names:
                prepare_header(rel_path, work / dest_name)
        if wrapped_files:
            for dest_name, spec in wrapped_files.items():
                out = work / dest_name
                if isinstance(spec, str):
                    prepare_header(spec, out)
                else:
                    rel_path, extra = spec
                    prepare_header(rel_path, out, extra_transform=extra)
        if files:
            for name, content in files.items():
                out = work / name
                out.parent.mkdir(parents=True, exist_ok=True)
                out.write_text(content, encoding="utf-8")

        header_lines = [
            f"/* z72-test: include={work} */",
            "/* z72-test: flags=-Wno-sign-compare -Wno-missing-field-initializers -Wno-shift-negative-value */",
        ]
        for inc in extra_includes:
            header_lines.append(f"/* z72-test: include={inc} */")
        test_file = work / "test_generated.c"
        test_file.write_text("\n".join(header_lines) + "\n" + harness_c, encoding="utf-8")

        shim_cache = (
            run_tests.WindowsUcrtShimCache(toolchain, work)
            if toolchain.kind == "llvm-ucrt"
            else None
        )
        ok, _dt, out = run_tests.run_c_test(
            test_file, toolchain, shim_cache, work, timeout=timeout, arch_override="i686"
        )
        return ok, out


def compile_arm(rel_path: str, *, extra_includes: tuple[Path, ...] = (), defines: tuple[str, ...] = ()) -> z72_test_arm.ArmCompileResult:
    with tempfile.TemporaryDirectory(prefix="z72-disp-arm-") as tmp:
        inc = Path(tmp)
        (inc / "feature_registry.h").write_text(
            "#define Z72_FEATURE_COUNT 4u\n#define Z72_MODULE_COUNT 1u\n",
            encoding="ascii",
        )
        return z72_test_arm.compile_arm_object(
            rel_path,
            target="main",
            include_dirs=(inc, *extra_includes),
            defines=defines,
        )
