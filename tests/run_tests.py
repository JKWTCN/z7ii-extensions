# SPDX-License-Identifier: MIT
"""Unified zero-dependency test runner for Z7II host C, Python, and ARM disassembly tests."""

from __future__ import annotations

import argparse
from dataclasses import dataclass, field
import os
from pathlib import Path
import platform
import re
import shlex
import shutil
import signal
import subprocess
import sys
import tempfile
import time
import uuid

TESTS_DIR = Path(__file__).resolve().parent
REPO_ROOT = TESTS_DIR.parent
SDK_DIR = REPO_ROOT / "extensions" / "sdk"
HOST_DIR = REPO_ROOT / "host"

if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))

import z72_host_harness  # noqa: E402
import z72_test_arm  # noqa: E402

DEFAULT_SDK_INCLUDES = (
    SDK_DIR / "abi",
    SDK_DIR / "core",
    SDK_DIR / "settings",
    SDK_DIR / "menu",
    SDK_DIR / "movie",
    SDK_DIR / "playback",
    SDK_DIR / "display",
    SDK_DIR / "network",
    SDK_DIR / "storage",
    SDK_DIR,
    HOST_DIR,
)

# ---------------------------------------------------------------------------
# Zero-SDK Windows LLVM CRT shim (links directly against system ucrtbase.dll,
# ntdll.dll, and kernel32.dll so host C tests compile & run natively on Windows
# even when Visual Studio / Windows SDK / MinGW are NOT installed).
# ---------------------------------------------------------------------------

_UCRT_EXPORTS = (
    "__stdio_common_vfprintf",
    "__stdio_common_vsprintf",
    "__stdio_common_vsscanf",
    "__acrt_iob_func",
    "_set_abort_behavior",
    "_errno",
    "_time64",
    "fflush",
    "puts",
    "putchar",
    "fputs",
    "fputc",
    "fgets",
    "fgetc",
    "perror",
    "fopen",
    "fclose",
    "fread",
    "fwrite",
    "fseek",
    "ftell",
    "remove",
    "rename",
    "ferror",
    "feof",
    "malloc",
    "calloc",
    "realloc",
    "free",
    "exit",
    "abort",
    "qsort",
    "bsearch",
    "atoi",
    "atol",
    "atoll",
    "strtol",
    "strtoul",
    "strtoll",
    "strtoull",
    "strtod",
    "abs",
    "labs",
    "llabs",
    "rand",
    "srand",
    "getenv",
    "memcpy",
    "memmove",
    "memset",
    "memcmp",
    "memchr",
    "strlen",
    "strnlen",
    "strcmp",
    "strncmp",
    "strcpy",
    "strncpy",
    "strcat",
    "strncat",
    "strchr",
    "strrchr",
    "strstr",
    "strerror",
    "sqrt",
    "fabs",
    "floor",
    "ceil",
    "round",
    "trunc",
    "fmod",
    "ldexp",
    "frexp",
    "sin",
    "cos",
    "tan",
    "atan2",
    "pow",
    "exp",
    "log",
    "log2",
    "fmax",
    "fmin",
    "clock",
)

_NTDLL32_EXPORTS = (
    "_alldiv",
    "_aulldiv",
    "_allrem",
    "_aullrem",
    "_alldvrm",
    "_aulldvrm",
    "_allmul",
    "_allshl",
    "_allshr",
    "_aullshr",
    "_chkstk",
    "_ftol",
    "_ftol2",
    "_ftol2_sse",
)

_NTDLL64_EXPORTS = ("__chkstk",)

_SHIM_HEADERS: dict[str, str] = {
    "stdio.h": r"""#ifndef _Z72_SHIM_STDIO_H
#define _Z72_SHIM_STDIO_H
#include <stdarg.h>
#include <stddef.h>

typedef struct _iobuf FILE;
#ifndef NULL
#define NULL ((void *)0)
#endif
#define EOF (-1)
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

extern FILE *__acrt_iob_func(unsigned index);
#define stdin  (__acrt_iob_func(0u))
#define stdout (__acrt_iob_func(1u))
#define stderr (__acrt_iob_func(2u))

extern int printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
extern int vprintf(const char *fmt, va_list ap);
extern int fprintf(FILE *stream, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
extern int vfprintf(FILE *stream, const char *fmt, va_list ap);
extern int sprintf(char *buf, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
extern int vsprintf(char *buf, const char *fmt, va_list ap);
extern int snprintf(char *buf, size_t n, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
extern int vsnprintf(char *buf, size_t n, const char *fmt, va_list ap);
extern int sscanf(const char *str, const char *fmt, ...);
extern int vsscanf(const char *str, const char *fmt, va_list ap);

extern int fflush(FILE *stream);
extern int puts(const char *s);
extern int putchar(int c);
extern int fputs(const char *s, FILE *stream);
extern int fputc(int c, FILE *stream);
extern char *fgets(char *s, int n, FILE *stream);
extern int fgetc(FILE *stream);
extern void perror(const char *s);
extern FILE *fopen(const char *path, const char *mode);
extern int fclose(FILE *stream);
extern size_t fread(void *ptr, size_t size, size_t nmemb, FILE *stream);
extern size_t fwrite(const void *ptr, size_t size, size_t nmemb, FILE *stream);
extern int fseek(FILE *stream, long offset, int whence);
extern long ftell(FILE *stream);
extern int remove(const char *path);
extern int rename(const char *oldpath, const char *newpath);
extern int ferror(FILE *stream);
extern int feof(FILE *stream);
#endif
""",
    "stdlib.h": r"""#ifndef _Z72_SHIM_STDLIB_H
#define _Z72_SHIM_STDLIB_H
#include <stddef.h>

#ifndef NULL
#define NULL ((void *)0)
#endif
#define EXIT_SUCCESS 0
#define EXIT_FAILURE 1
#define RAND_MAX 0x7fff

extern void *malloc(size_t size);
extern void *calloc(size_t nmemb, size_t size);
extern void *realloc(void *ptr, size_t size);
extern void free(void *ptr);
extern __attribute__((noreturn)) void exit(int status);
extern __attribute__((noreturn)) void abort(void);
extern void qsort(void *base, size_t nmemb, size_t size, int (*compar)(const void *, const void *));
extern void *bsearch(const void *key, const void *base, size_t nmemb, size_t size,
                     int (*compar)(const void *, const void *));
extern int atoi(const char *s);
extern long atol(const char *s);
extern long long atoll(const char *s);
extern long strtol(const char *nptr, char **endptr, int base);
extern unsigned long strtoul(const char *nptr, char **endptr, int base);
extern long long strtoll(const char *nptr, char **endptr, int base);
extern unsigned long long strtoull(const char *nptr, char **endptr, int base);
extern double strtod(const char *nptr, char **endptr);
extern int abs(int x);
extern long labs(long x);
extern long long llabs(long long x);
extern int rand(void);
extern void srand(unsigned int seed);
extern char *getenv(const char *name);
#endif
""",
    "string.h": r"""#ifndef _Z72_SHIM_STRING_H
#define _Z72_SHIM_STRING_H
#include <stddef.h>

#ifndef NULL
#define NULL ((void *)0)
#endif

extern void *memcpy(void *dst, const void *src, size_t n);
extern void *memmove(void *dst, const void *src, size_t n);
extern void *memset(void *dst, int c, size_t n);
extern int memcmp(const void *a, const void *b, size_t n);
extern void *memchr(const void *s, int c, size_t n);
extern size_t strlen(const char *s);
extern size_t strnlen(const char *s, size_t maxlen);
extern int strcmp(const char *a, const char *b);
extern int strncmp(const char *a, const char *b, size_t n);
extern char *strcpy(char *dst, const char *src);
extern char *strncpy(char *dst, const char *src, size_t n);
extern char *strcat(char *dst, const char *src);
extern char *strncat(char *dst, const char *src, size_t n);
extern char *strchr(const char *s, int c);
extern char *strrchr(const char *s, int c);
extern char *strstr(const char *haystack, const char *needle);
extern char *strerror(int errnum);
#endif
""",
    "math.h": r"""#ifndef _Z72_SHIM_MATH_H
#define _Z72_SHIM_MATH_H

#define HUGE_VAL (__builtin_huge_val())
#define INFINITY (__builtin_inff())
#define NAN      (__builtin_nanf(""))
#ifndef M_PI
#define M_PI     3.14159265358979323846
#endif

#define isnan(x)    __builtin_isnan(x)
#define isinf(x)    __builtin_isinf(x)
#define isfinite(x) __builtin_isfinite(x)

extern double sqrt(double x);
extern float sqrtf(float x);
extern double fabs(double x);
extern float fabsf(float x);
extern double floor(double x);
extern float floorf(float x);
extern double ceil(double x);
extern float ceilf(float x);
extern double round(double x);
extern float roundf(float x);
extern double trunc(double x);
extern float truncf(float x);
extern double fmod(double x, double y);
extern float fmodf(float x, float y);
extern double ldexp(double x, int exp);
extern double frexp(double x, int *exp);
extern double sin(double x);
extern float sinf(float x);
extern double cos(double x);
extern float cosf(float x);
extern double tan(double x);
extern float tanf(float x);
extern double atan2(double y, double x);
extern float atan2f(float y, float x);
extern double pow(double x, double y);
extern float powf(float x, float y);
extern double exp(double x);
extern float expf(float x);
extern double log(double x);
extern float logf(float x);
extern double log2(double x);
extern float log2f(float x);
extern double fmax(double x, double y);
extern float fmaxf(float x, float y);
extern double fmin(double x, double y);
extern float fminf(float x, float y);
#endif
""",
    "ctype.h": r"""#ifndef _Z72_SHIM_CTYPE_H
#define _Z72_SHIM_CTYPE_H

static inline int isdigit(int c) { return c >= '0' && c <= '9'; }
static inline int islower(int c) { return c >= 'a' && c <= 'z'; }
static inline int isupper(int c) { return c >= 'A' && c <= 'Z'; }
static inline int isalpha(int c) { return islower(c) || isupper(c); }
static inline int isalnum(int c) { return isalpha(c) || isdigit(c); }
static inline int isxdigit(int c) {
    return isdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}
static inline int isspace(int c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
}
static inline int isprint(int c) { return c >= 0x20 && c <= 0x7e; }
static inline int iscntrl(int c) { return (c >= 0 && c < 0x20) || c == 0x7f; }
static inline int ispunct(int c) { return isprint(c) && !isalnum(c) && c != ' '; }
static inline int tolower(int c) { return isupper(c) ? (c + ('a' - 'A')) : c; }
static inline int toupper(int c) { return islower(c) ? (c - ('a' - 'A')) : c; }
#endif
""",
    "assert.h": r"""#ifndef _Z72_SHIM_ASSERT_H
#define _Z72_SHIM_ASSERT_H
extern __attribute__((noreturn)) void __z72_assert_fail(const char *expr, const char *file,
                                                        int line, const char *func);
#ifdef NDEBUG
#define assert(expr) ((void)0)
#else
#define assert(expr) ((expr) ? (void)0 : __z72_assert_fail(#expr, __FILE__, __LINE__, __func__))
#endif
#endif
""",
    "errno.h": r"""#ifndef _Z72_SHIM_ERRNO_H
#define _Z72_SHIM_ERRNO_H
extern int *_errno(void);
#define errno (*_errno())
#define EPERM     1
#define ENOENT    2
#define EIO       5
#define ENOMEM    12
#define EACCES    13
#define EBUSY     16
#define EEXIST    17
#define EINVAL    22
#define ENOSPC    28
#define ERANGE    34
#define ETIMEDOUT 138
#endif
""",
    "inttypes.h": r"""#ifndef _Z72_SHIM_INTTYPES_H
#define _Z72_SHIM_INTTYPES_H
#include <stdint.h>

#define PRId8  "d"
#define PRId16 "d"
#define PRId32 "d"
#define PRId64 "lld"
#define PRIi8  "i"
#define PRIi16 "i"
#define PRIi32 "i"
#define PRIi64 "lli"
#define PRIu8  "u"
#define PRIu16 "u"
#define PRIu32 "u"
#define PRIu64 "llu"
#define PRIx8  "x"
#define PRIx16 "x"
#define PRIx32 "x"
#define PRIx64 "llx"
#define PRIX8  "X"
#define PRIX16 "X"
#define PRIX32 "X"
#define PRIX64 "llX"
#define PRIo8  "o"
#define PRIo16 "o"
#define PRIo32 "o"
#define PRIo64 "llo"

#if defined(__x86_64__) || defined(_M_X64)
#define PRIuPTR "llu"
#define PRIxPTR "llx"
#define PRIdPTR "lld"
#else
#define PRIuPTR "u"
#define PRIxPTR "x"
#define PRIdPTR "d"
#endif

#define SCNd32 "d"
#define SCNu32 "u"
#define SCNx32 "x"
#define SCNd64 "lld"
#define SCNu64 "llu"
#define SCNx64 "llx"
#endif
""",
    "time.h": r"""#ifndef _Z72_SHIM_TIME_H
#define _Z72_SHIM_TIME_H
#include <stdint.h>

typedef int64_t time_t;
typedef long clock_t;
#define CLOCKS_PER_SEC 1000L

extern clock_t clock(void);
extern time_t _time64(time_t *timer);
static inline time_t time(time_t *timer) { return _time64(timer); }
#endif
""",
}

_CRT_STUB_C = r"""#include <math.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

int _fltused = 1;

extern int __stdio_common_vfprintf(unsigned long long options, FILE *stream, const char *format,
                                   void *locale, va_list arglist);
extern int __stdio_common_vsprintf(unsigned long long options, char *buffer, size_t buffer_count,
                                   const char *format, void *locale, va_list arglist);
extern int __stdio_common_vsscanf(unsigned long long options, const char *buffer, size_t buffer_count,
                                  const char *format, void *locale, va_list arglist);
extern unsigned int _set_abort_behavior(unsigned int flags, unsigned int mask);

#if defined(__i386__) || defined(_M_IX86)
extern __attribute__((stdcall, noreturn)) void ExitProcess(unsigned int code);
#else
extern __attribute__((noreturn)) void ExitProcess(unsigned int code);
#endif

extern int main(int argc, char **argv);

int vfprintf(FILE *stream, const char *fmt, va_list ap) {
    return __stdio_common_vfprintf(0ULL, stream, fmt, (void *)0, ap);
}

int fprintf(FILE *stream, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = vfprintf(stream, fmt, ap);
    va_end(ap);
    return r;
}

int vprintf(const char *fmt, va_list ap) {
    return vfprintf(stdout, fmt, ap);
}

int printf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = vfprintf(stdout, fmt, ap);
    va_end(ap);
    return r;
}

int vsnprintf(char *buf, size_t n, const char *fmt, va_list ap) {
    /* _CRT_INTERNAL_PRINTF_STANDARD_SNPRINTF_BEHAVIOR = 0x2ULL */
    int r = __stdio_common_vsprintf(0x2ULL, buf, n, fmt, (void *)0, ap);
    return r < 0 ? -1 : r;
}

int snprintf(char *buf, size_t n, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(buf, n, fmt, ap);
    va_end(ap);
    return r;
}

int vsprintf(char *buf, const char *fmt, va_list ap) {
    /* _CRT_INTERNAL_PRINTF_LEGACY_VSPRINTF_NULL_TERMINATION = 0x1ULL */
    return __stdio_common_vsprintf(0x1ULL, buf, (size_t)-1, fmt, (void *)0, ap);
}

int sprintf(char *buf, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = vsprintf(buf, fmt, ap);
    va_end(ap);
    return r;
}

int vsscanf(const char *str, const char *fmt, va_list ap) {
    return __stdio_common_vsscanf(0ULL, str, (size_t)-1, fmt, (void *)0, ap);
}

int sscanf(const char *str, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = vsscanf(str, fmt, ap);
    va_end(ap);
    return r;
}

float sqrtf(float x) { return (float)sqrt((double)x); }
float fabsf(float x) { return (float)fabs((double)x); }
float floorf(float x) { return (float)floor((double)x); }
float ceilf(float x) { return (float)ceil((double)x); }
float roundf(float x) { return (float)round((double)x); }
float truncf(float x) { return (float)trunc((double)x); }
float fmodf(float x, float y) { return (float)fmod((double)x, (double)y); }
float sinf(float x) { return (float)sin((double)x); }
float cosf(float x) { return (float)cos((double)x); }
float tanf(float x) { return (float)tan((double)x); }
float atan2f(float y, float x) { return (float)atan2((double)y, (double)x); }
float powf(float x, float y) { return (float)pow((double)x, (double)y); }
float expf(float x) { return (float)exp((double)x); }
float logf(float x) { return (float)log((double)x); }
float log2f(float x) { return (float)log2((double)x); }
float fmaxf(float x, float y) { return (float)fmax((double)x, (double)y); }
float fminf(float x, float y) { return (float)fmin((double)x, (double)y); }

__attribute__((noreturn))
void __z72_assert_fail(const char *expr, const char *file, int line, const char *func) {
    fprintf(stderr, "Assertion failed: %s, file %s, line %d (%s)\n", expr, file, line, func);
    fflush((FILE *)0);
    ExitProcess(134u);
}

__attribute__((noreturn))
void _z72_entry(void) {
    _set_abort_behavior(0u, 3u);
    char arg0[] = "z72_test.exe";
    char *argv[] = { arg0, (char *)0 };
    int rc = main(1, argv);
    fflush((FILE *)0);
    ExitProcess((unsigned int)rc);
}
"""


@dataclass
class WrapSpec:
    repo_rel_path: str
    as_name: str
    strip_asm: bool = False
    guard_macros: tuple[str, ...] = ()
    emit_line_directives: bool = True


@dataclass
class CDirectives:
    extra_srcs: list[Path] = field(default_factory=list)
    includes: list[Path] = field(default_factory=list)
    defines: list[str] = field(default_factory=list)
    flags: list[str] = field(default_factory=list)
    wrap_srcs: list[WrapSpec] = field(default_factory=list)
    arch: str | None = None


_DIRECTIVE_RE = re.compile(r"z72-test\s*:\s*([a-zA-Z0-9_-]+)\s*=\s*(.+?)(?:\*/|$)")


def _parse_bool_flag(raw: str) -> bool:
    return raw.strip().lower() in ("1", "true", "yes", "on")


def _parse_wrap_src_directive(val: str) -> WrapSpec | None:
    tokens = shlex.split(val.replace("\\", "/"))
    if not tokens:
        return None
    repo_rel = tokens[0].strip()
    as_name = Path(repo_rel).name
    strip_asm = False
    guard_macros: list[str] = []
    emit_line_directives = True
    for tok in tokens[1:]:
        if "=" not in tok:
            continue
        k, v = tok.split("=", 1)
        kl = k.strip().lower()
        vs = v.strip()
        if kl == "as" and vs:
            as_name = vs
        elif kl == "strip-asm":
            strip_asm = _parse_bool_flag(vs)
        elif kl == "guard-macros":
            guard_macros.extend(m.strip() for m in vs.split(",") if m.strip())
        elif kl == "emit-line-directives":
            emit_line_directives = _parse_bool_flag(vs)
    return WrapSpec(
        repo_rel_path=repo_rel,
        as_name=as_name,
        strip_asm=strip_asm,
        guard_macros=tuple(guard_macros),
        emit_line_directives=emit_line_directives,
    )


def parse_c_directives(source_path: Path) -> CDirectives:
    """Parse optional `/* z72-test: key=value */` directives in the top 120 lines."""
    directives = CDirectives()
    try:
        lines = source_path.read_text(encoding="utf-8", errors="replace").splitlines()[:120]
    except OSError:
        return directives
    for line in lines:
        match = _DIRECTIVE_RE.search(line)
        if not match:
            continue
        key = match.group(1).strip().lower()
        val = match.group(2).strip()
        if key == "extra-src":
            for token in shlex.split(val.replace("\\", "/")):
                p = Path(token)
                resolved = (REPO_ROOT / p) if (REPO_ROOT / p).exists() else (source_path.parent / p)
                directives.extra_srcs.append(resolved.resolve())
        elif key == "include":
            for token in shlex.split(val.replace("\\", "/")):
                p = Path(token)
                resolved = (REPO_ROOT / p) if (REPO_ROOT / p).exists() else (source_path.parent / p)
                directives.includes.append(resolved.resolve())
        elif key == "define":
            directives.defines.extend(shlex.split(val))
        elif key == "flags":
            directives.flags.extend(shlex.split(val))
        elif key == "wrap-src":
            spec = _parse_wrap_src_directive(val)
            if spec is not None:
                directives.wrap_srcs.append(spec)
        elif key == "arch":
            directives.arch = val.strip().lower()
    return directives


@dataclass
class HostToolchain:
    kind: str  # "llvm-ucrt" | "native-cc"
    cc: Path
    lld_link: Path | None = None
    dlltool: Path | None = None
    default_arch: str = "i686"

    def describe(self) -> str:
        if self.kind == "llvm-ucrt":
            return (
                f"llvm-ucrt (clang={self.cc}, lld-link={self.lld_link}, "
                f"default_arch={self.default_arch} ILP32 via Windows ucrtbase.dll+ntdll.dll+kernel32.dll)"
            )
        return f"native-cc (cc={self.cc}, default_arch={self.default_arch})"


def detect_host_toolchain(default_arch: str = "i686") -> HostToolchain:
    if os.name == "nt":
        try:
            clang = z72_test_arm.find_tool("clang")
            lld_link = z72_test_arm.find_tool("lld-link")
            dlltool = z72_test_arm.find_tool("llvm-dlltool")
            return HostToolchain(
                kind="llvm-ucrt",
                cc=clang,
                lld_link=lld_link,
                dlltool=dlltool,
                default_arch=default_arch,
            )
        except FileNotFoundError:
            pass
    for candidate in ("clang", "gcc", "cc"):
        found = shutil.which(candidate)
        if found:
            return HostToolchain(kind="native-cc", cc=Path(found), default_arch=default_arch)
    raise RuntimeError(
        "No working host C compiler found. On Windows, install LLVM (clang + lld-link + llvm-dlltool) "
        "or set Z72_LLVM_BIN."
    )


class WindowsUcrtShimCache:
    """Builds the zero-SDK UCRT shim headers, import libs, and CRT startup object per arch."""

    def __init__(self, toolchain: HostToolchain, base_dir: Path) -> None:
        self.toolchain = toolchain
        self.base_dir = base_dir
        self.inc_dir = base_dir / "shim_inc"
        self.inc_dir.mkdir(parents=True, exist_ok=True)
        for name, content in _SHIM_HEADERS.items():
            (self.inc_dir / name).write_text(content, encoding="ascii", newline="\n")
        self._arch_artifacts: dict[str, tuple[Path, list[Path]]] = {}

    def _compile_flags(self, arch: str) -> list[str]:
        if arch == "i686":
            target_flags = ["--target=i686-pc-windows-msvc", "-msse2", "-mfpmath=sse"]
        elif arch == "x86_64":
            target_flags = ["--target=x86_64-pc-windows-msvc"]
        else:
            raise ValueError(f"Unsupported Windows arch '{arch}' (use 'i686' or 'x86_64')")
        return [
            *target_flags,
            "-std=gnu11",
            "-ffreestanding",
            "-nostdlibinc",
            "-fno-stack-protector",
            "-O2",
            "-isystem",
            str(self.inc_dir),
            "-DZ72_HOST_TEST=1",
        ]

    def ensure_arch(self, arch: str) -> tuple[Path, list[Path]]:
        if arch in self._arch_artifacts:
            return self._arch_artifacts[arch]
        arch_dir = self.base_dir / f"crt_{arch}"
        arch_dir.mkdir(parents=True, exist_ok=True)

        machine = "i386" if arch == "i686" else "i386:x86-64"
        dlltool = str(self.toolchain.dlltool)

        ucrt_def = arch_dir / "ucrtbase.def"
        ucrt_def.write_text("LIBRARY ucrtbase.dll\nEXPORTS\n" + "\n".join(_UCRT_EXPORTS) + "\n", encoding="ascii")
        ucrt_lib = arch_dir / "ucrtbase.lib"
        subprocess.run([dlltool, "-m", machine, "-d", str(ucrt_def), "-l", str(ucrt_lib)], check=True)

        ntdll_def = arch_dir / "ntdll.def"
        nt_syms = _NTDLL32_EXPORTS if arch == "i686" else _NTDLL64_EXPORTS
        ntdll_def.write_text("LIBRARY ntdll.dll\nEXPORTS\n" + "\n".join(nt_syms) + "\n", encoding="ascii")
        ntdll_lib = arch_dir / "ntdll.lib"
        subprocess.run([dlltool, "-m", machine, "-d", str(ntdll_def), "-l", str(ntdll_lib)], check=True)

        k32_def = arch_dir / "kernel32.def"
        k32_lib = arch_dir / "kernel32.lib"
        if arch == "i686":
            k32_def.write_text("LIBRARY kernel32.dll\nEXPORTS\nExitProcess@4\n", encoding="ascii")
            subprocess.run([dlltool, "-m", machine, "-k", "-d", str(k32_def), "-l", str(k32_lib)], check=True)
        else:
            k32_def.write_text("LIBRARY kernel32.dll\nEXPORTS\nExitProcess\n", encoding="ascii")
            subprocess.run([dlltool, "-m", machine, "-d", str(k32_def), "-l", str(k32_lib)], check=True)

        crt_c = arch_dir / "_z72_crt.c"
        crt_obj = arch_dir / "_z72_crt.obj"
        crt_c.write_text(_CRT_STUB_C, encoding="ascii", newline="\n")
        subprocess.run(
            [str(self.toolchain.cc), *self._compile_flags(arch), "-Wall", "-Wextra", "-Werror",
             "-c", str(crt_c), "-o", str(crt_obj)],
            check=True,
        )

        libs = [ucrt_lib, ntdll_lib, k32_lib]
        self._arch_artifacts[arch] = (crt_obj, libs)
        return crt_obj, libs

    def compile_and_link(
        self,
        test_file: Path,
        directives: CDirectives,
        out_dir: Path,
        arch_override: str | None = None,
        wrap_includes: list[Path] | None = None,
    ) -> tuple[Path | None, str]:
        arch = arch_override or directives.arch or self.toolchain.default_arch
        crt_obj, libs = self.ensure_arch(arch)
        includes = [*(wrap_includes or []), test_file.parent, TESTS_DIR, *directives.includes, *DEFAULT_SDK_INCLUDES]
        sources = [test_file, *directives.extra_srcs]
        base_flags = [
            *self._compile_flags(arch),
            "-Wall",
            "-Wextra",
            "-Werror",
            "-Wno-unused-function",
            *[f"-I{inc}" for inc in includes],
            *[f"-D{d}" for d in directives.defines],
            *directives.flags,
        ]
        objs: list[Path] = [crt_obj]
        logs: list[str] = []
        for idx, src in enumerate(sources):
            obj = out_dir / f"u{idx}_{src.stem}.obj"
            cmd = [str(self.toolchain.cc), *base_flags, "-c", str(src), "-o", str(obj)]
            proc = subprocess.run(cmd, capture_output=True, text=True)
            if proc.stdout or proc.stderr:
                logs.append(proc.stdout + proc.stderr)
            if proc.returncode != 0:
                return None, f"Compile failed ({src.name}):\n" + "".join(logs)
            objs.append(obj)

        exe = out_dir / f"{test_file.stem}.exe"
        link_machine = "/machine:x86" if arch == "i686" else "/machine:x64"
        link_cmd = [
            str(self.toolchain.lld_link),
            "/nologo",
            link_machine,
            "/subsystem:console",
            "/entry:_z72_entry",
            f"/out:{exe}",
            *[str(o) for o in objs],
            *[str(lib) for lib in libs],
        ]
        proc = subprocess.run(link_cmd, capture_output=True, text=True)
        if proc.stdout or proc.stderr:
            logs.append(proc.stdout + proc.stderr)
        if proc.returncode != 0:
            return None, f"Link failed ({test_file.name}):\n" + "".join(logs)
        return exe, "".join(logs)


def _find_coverage_clang(toolchain: HostToolchain) -> Path:
    """Resolve LLVM clang for source-based coverage (-fprofile-instr-generate)."""
    candidates: list[Path] = []
    env_bin = os.environ.get("Z72_LLVM_BIN", "").strip()
    if env_bin:
        candidates.append(Path(env_bin) / ("clang.exe" if os.name == "nt" else "clang"))
    candidates.append(Path("/usr/lib/llvm-20/bin/clang"))
    if "clang" in toolchain.cc.name.lower():
        candidates.append(toolchain.cc)
    found = shutil.which("clang")
    if found:
        candidates.append(Path(found))
    for cand in candidates:
        if cand.is_file():
            return cand
    return toolchain.cc


def _unique_cov_tag(stem: str) -> str:
    return f"{os.getpid()}_{time.monotonic_ns()}_{uuid.uuid4().hex[:8]}_{stem}"


def _materialize_wrap_srcs(
    directives: CDirectives,
    base_dir: Path,
    cov_dir: Path | None,
) -> tuple[list[Path], list[Path]]:
    """Materialize wrap-src directives and return (prefix_includes, fallback_includes)."""
    if not directives.wrap_srcs:
        return [], []
    wrap_dir = base_dir / "wrap"
    wrap_dir.mkdir(parents=True, exist_ok=True)
    prefix_includes: list[Path] = [wrap_dir]
    fallback_includes: list[Path] = []
    for spec in directives.wrap_srcs:
        real_src = Path(spec.repo_rel_path)
        if not real_src.is_absolute():
            real_src = (REPO_ROOT / real_src).resolve()
        else:
            real_src = real_src.resolve()
        out_path = wrap_dir / spec.as_name
        z72_host_harness.write_wrapped_source(
            spec.repo_rel_path,
            out_path,
            coverage_dir=cov_dir,
            strip_asm=spec.strip_asm,
            guard_macros=spec.guard_macros,
            emit_line_directives=spec.emit_line_directives,
        )
        parent = real_src.parent
        if parent not in fallback_includes:
            fallback_includes.append(parent)
    return prefix_includes, fallback_includes


def compile_c_native(
    toolchain: HostToolchain,
    test_file: Path,
    directives: CDirectives,
    out_dir: Path,
    arch_override: str | None = None,
    *,
    coverage_dir: Path | str | None = None,
    wrap_prefix_includes: list[Path] | None = None,
    wrap_fallback_includes: list[Path] | None = None,
) -> tuple[Path | None, str]:
    cov_dir = z72_host_harness.resolve_coverage_dir(coverage_dir)
    arch = arch_override or directives.arch or toolchain.default_arch
    arch_flags: list[str] = []
    machine = platform.machine().lower()
    if machine in ("x86_64", "amd64", "i386", "i686"):
        if arch == "i686":
            arch_flags = ["-m32", "-malign-double", "-msse2", "-mfpmath=sse"]
        elif arch == "x86_64":
            arch_flags = ["-m64"]
    includes = [
        *(wrap_prefix_includes or []),
        test_file.parent,
        TESTS_DIR,
        *directives.includes,
        *(wrap_fallback_includes or []),
        *DEFAULT_SDK_INCLUDES,
    ]
    sources = [test_file, *directives.extra_srcs]
    ext = ".exe" if os.name == "nt" else ""
    if cov_dir is not None:
        cc = _find_coverage_clang(toolchain)
        bin_dir = cov_dir / "bin"
        bin_dir.mkdir(parents=True, exist_ok=True)
        exe = bin_dir / f"{_unique_cov_tag(test_file.stem)}{ext}"
        opt_and_cov_flags = ["-O1", "-g", "-fprofile-instr-generate", "-fcoverage-mapping"]
    else:
        cc = toolchain.cc
        exe = out_dir / (test_file.stem + ext)
        opt_and_cov_flags = ["-O2"]
    # Use -iquote for project/SDK include dirs so project headers like
    # extensions/sdk/core/features.h do not shadow glibc's <features.h>.
    cmd = [
        str(cc),
        *arch_flags,
        "-std=gnu11",
        *opt_and_cov_flags,
        "-Wall",
        "-Wextra",
        "-Werror",
        "-Wno-unused-function",
        "-DZ72_HOST_TEST=1",
        *[f"-iquote{inc}" for inc in includes],
        *[f"-D{d}" for d in directives.defines],
        *directives.flags,
        *[str(s) for s in sources],
        "-lm",
        "-o",
        str(exe),
    ]
    proc = subprocess.run(cmd, capture_output=True, text=True)
    if proc.returncode != 0:
        return None, f"Compile/link failed ({test_file.name}):\n{proc.stdout}{proc.stderr}"
    if cov_dir is not None:
        z72_host_harness.record_binary(exe, cov_dir)
    return exe, proc.stdout + proc.stderr


def discover_tests(filters: list[str], *, c_only: bool, py_only: bool) -> list[Path]:
    found: list[Path] = []
    if not py_only:
        found.extend(TESTS_DIR.rglob("test_*.c"))
    if not c_only:
        found.extend(TESTS_DIR.rglob("test_*.py"))
    found = sorted(set(found), key=lambda p: p.relative_to(REPO_ROOT).as_posix())
    if filters:
        needles = [f.lower().replace("\\", "/") for f in filters]
        found = [
            p for p in found
            if any(n in p.relative_to(REPO_ROOT).as_posix().lower() for n in needles)
        ]
    return found


def run_c_test(
    test_file: Path,
    toolchain: HostToolchain,
    shim_cache: WindowsUcrtShimCache | None,
    work_root: Path,
    timeout: int,
    arch_override: str | None,
    coverage_dir: Path | str | None = None,
) -> tuple[bool, float, str]:
    t0 = time.monotonic()
    cov_dir = z72_host_harness.resolve_coverage_dir(coverage_dir)
    directives = parse_c_directives(test_file)
    case_dir = Path(tempfile.mkdtemp(prefix=f"{test_file.stem}_", dir=work_root))
    wrap_base = (cov_dir / "wrappers" / _unique_cov_tag(test_file.stem)) if cov_dir is not None else case_dir
    try:
        wrap_prefix_incs, wrap_fallback_incs = _materialize_wrap_srcs(directives, wrap_base, cov_dir)
    except (OSError, ValueError, AssertionError) as exc:
        return False, time.monotonic() - t0, f"wrap-src failed ({test_file.name}): {exc}\n"

    if toolchain.kind == "llvm-ucrt":
        assert shim_cache is not None
        win_incs = [*wrap_prefix_incs, *wrap_fallback_incs] if (wrap_prefix_incs or wrap_fallback_incs) else None
        exe, build_log = shim_cache.compile_and_link(test_file, directives, case_dir, arch_override, wrap_includes=win_incs)
    else:
        exe, build_log = compile_c_native(
            toolchain,
            test_file,
            directives,
            case_dir,
            arch_override,
            coverage_dir=cov_dir,
            wrap_prefix_includes=wrap_prefix_incs,
            wrap_fallback_includes=wrap_fallback_incs,
        )
    if exe is None:
        return False, time.monotonic() - t0, build_log

    run_env = None
    if cov_dir is not None:
        profraw_dir = cov_dir / "profraw"
        profraw_dir.mkdir(parents=True, exist_ok=True)
        run_env = dict(os.environ)
        run_env["LLVM_PROFILE_FILE"] = str(profraw_dir / f"{exe.stem}-%m-%p.profraw")

    try:
        proc = subprocess.run(
            [str(exe)],
            cwd=str(REPO_ROOT),
            env=run_env,
            capture_output=True,
            text=True,
            timeout=timeout,
        )
    except subprocess.TimeoutExpired as exc:
        return False, time.monotonic() - t0, f"TIMEOUT after {timeout}s\n{exc.stdout or ''}{exc.stderr or ''}"
    output = build_log + proc.stdout + proc.stderr
    diag = _format_exit_diagnostic(proc.returncode, output)
    if diag:
        output = (output + ("\n" if output and not output.endswith("\n") else "")) + diag
    return proc.returncode == 0, time.monotonic() - t0, output


def _format_exit_diagnostic(returncode: int, output: str) -> str:
    if returncode == 0:
        return ""
    if returncode < 0:
        sig_num = -returncode
        try:
            sig_name = signal.Signals(sig_num).name
        except ValueError:
            sig_name = f"SIG{sig_num}"
        return f"TERMINATED by signal {sig_num} ({sig_name})\n"
    if not output.strip():
        return f"EXITED with non-zero status {returncode} (no output)\n"
    return ""


def _should_trace_py_test(test_file: Path, text: str) -> bool:
    try:
        rel = test_file.resolve().relative_to(REPO_ROOT).as_posix()
    except ValueError:
        rel = test_file.as_posix()
    if rel.startswith("tests/tooling/"):
        return True
    markers = ("extensions.tools", "extensions/tools", "dev_cli", "build_ad_card_host", "coverage_report", "build_modules")
    return any(m in text for m in markers)


def run_py_test(test_file: Path, py_env: dict[str, str], timeout: int) -> tuple[bool, float, str]:
    t0 = time.monotonic()
    try:
        text = test_file.read_text(encoding="utf-8", errors="replace")
    except OSError:
        text = ""
    if "unittest" in text and "__main__" not in text:
        cmd = [
            sys.executable,
            "-B",
            "-m",
            "unittest",
            "discover",
            "-s",
            str(test_file.parent),
            "-p",
            test_file.name,
            "-v",
        ]
    else:
        cmd = [sys.executable, "-B", str(test_file)]

    env = dict(py_env)
    cov_dir = z72_host_harness.resolve_coverage_dir(env.get(z72_host_harness.COVERAGE_ENV_VAR))
    if cov_dir is not None and _should_trace_py_test(test_file, text):
        site_dir = z72_host_harness.write_py_trace_sitecustomize(cov_dir)
        env["Z72_PY_TRACE"] = "1"
        env["Z72_REPO_ROOT"] = str(REPO_ROOT)
        existing_pp = env.get("PYTHONPATH", "")
        env["PYTHONPATH"] = str(site_dir) + (os.pathsep + existing_pp if existing_pp else "")

    try:
        proc = subprocess.run(
            cmd,
            cwd=str(REPO_ROOT),
            env=env,
            capture_output=True,
            text=True,
            timeout=timeout,
        )
    except subprocess.TimeoutExpired as exc:
        return False, time.monotonic() - t0, f"TIMEOUT after {timeout}s\n{exc.stdout or ''}{exc.stderr or ''}"
    output = proc.stdout + proc.stderr
    diag = _format_exit_diagnostic(proc.returncode, output)
    if diag:
        output = (output + ("\n" if output and not output.endswith("\n") else "")) + diag
    return proc.returncode == 0, time.monotonic() - t0, output


def build_py_env(coverage_dir: Path | str | None = None) -> dict[str, str]:
    try:
        env = z72_test_arm.llvm_env()
    except FileNotFoundError:
        env = dict(os.environ)
    env["PYTHONDONTWRITEBYTECODE"] = "1"
    existing = env.get("PYTHONPATH", "")
    extra = os.pathsep.join([str(TESTS_DIR), str(REPO_ROOT)])
    env["PYTHONPATH"] = extra + (os.pathsep + existing if existing else "")
    cov_dir = z72_host_harness.resolve_coverage_dir(coverage_dir)
    if cov_dir is not None:
        env[z72_host_harness.COVERAGE_ENV_VAR] = str(cov_dir)
        profraw_dir = cov_dir / "profraw"
        profraw_dir.mkdir(parents=True, exist_ok=True)
        env["LLVM_PROFILE_FILE"] = str(profraw_dir / "fallback-%m-%p.profraw")
    return env


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--filter",
        action="append",
        default=[],
        help="Substring filter against relative test path (repeatable, e.g. --filter sdk_core)",
    )
    parser.add_argument("--c-only", action="store_true", help="Run only C tests")
    parser.add_argument("--py-only", action="store_true", help="Run only Python tests")
    parser.add_argument(
        "--arch",
        choices=("i686", "x86_64"),
        default=None,
        help="Override Windows host C arch (default: i686 ILP32 matching ARM32)",
    )
    parser.add_argument("-v", "--verbose", action="store_true", help="Show output for passing tests too")
    parser.add_argument("--list", action="store_true", help="List discovered tests and exit")
    parser.add_argument("--show-toolchain", action="store_true", help="Print detected toolchain info")
    parser.add_argument(
        "--timeout",
        type=int,
        default=None,
        help="Per-test timeout in seconds (default: 120, or 180 with --coverage)",
    )
    parser.add_argument(
        "--coverage",
        action="store_true",
        help="Enable LLVM source-based C coverage and Python stdlib trace coverage",
    )
    parser.add_argument(
        "--coverage-dir",
        default="build/coverage",
        help="Directory for coverage profraws, binaries, manifest, and reports (default: build/coverage)",
    )
    args = parser.parse_args(argv)

    if args.c_only and args.py_only:
        parser.error("--c-only and --py-only are mutually exclusive")

    filters: list[str] = []
    for item in args.filter:
        filters.extend(part.strip() for part in item.split(",") if part.strip())

    tests = discover_tests(filters, c_only=args.c_only, py_only=args.py_only)
    has_c = any(t.suffix == ".c" for t in tests)

    toolchain: HostToolchain | None = None
    if has_c or args.show_toolchain or args.list:
        toolchain = detect_host_toolchain(default_arch=args.arch or "i686")

    if args.show_toolchain or args.list:
        if toolchain is not None:
            print(f"Host C toolchain: {toolchain.describe()}")
        try:
            print(f"ARM LLVM bin:     {z72_test_arm.find_llvm_bin()}")
        except FileNotFoundError as exc:
            print(f"ARM LLVM bin:     NOT FOUND ({exc})")
        if args.list:
            for t in tests:
                print(f"  {t.relative_to(REPO_ROOT).as_posix()}")
            print(f"Total: {len(tests)} test(s)")
            return 0
        if not tests:
            return 0

    if not tests:
        print("No matching tests found.", file=sys.stderr)
        return 1

    prev_cov_env = os.environ.get(z72_host_harness.COVERAGE_ENV_VAR)
    cov_dir: Path | None = None
    if args.coverage:
        raw_cov = Path(args.coverage_dir)
        cov_target = raw_cov if raw_cov.is_absolute() else (REPO_ROOT / raw_cov)
        cov_dir = z72_host_harness.init_coverage_dir(cov_target)
        os.environ[z72_host_harness.COVERAGE_ENV_VAR] = str(cov_dir)
    else:
        cov_dir = z72_host_harness.resolve_coverage_dir()

    effective_timeout = args.timeout if args.timeout is not None else (180 if (args.coverage or cov_dir is not None) else 120)

    try:
        py_env = build_py_env(coverage_dir=cov_dir)
        passed = 0
        failed = 0
        t_all = time.monotonic()

        with tempfile.TemporaryDirectory(prefix="z72-tests-") as tmp:
            work_root = Path(tmp)
            shim_cache = (
                WindowsUcrtShimCache(toolchain, work_root)
                if (toolchain is not None and toolchain.kind == "llvm-ucrt")
                else None
            )
            for test_file in tests:
                rel = test_file.relative_to(REPO_ROOT).as_posix()
                if test_file.suffix == ".c":
                    assert toolchain is not None
                    ok, dt, out = run_c_test(
                        test_file, toolchain, shim_cache, work_root, effective_timeout, args.arch, coverage_dir=cov_dir
                    )
                else:
                    ok, dt, out = run_py_test(test_file, py_env, effective_timeout)

                tag = "PASS" if ok else "FAIL"
                print(f"[{tag}] {rel} ({dt:.2f}s)")
                if ok:
                    passed += 1
                    if args.verbose and out.strip():
                        for line in out.rstrip().splitlines():
                            print(f"    {line}")
                else:
                    failed += 1
                    if out.strip():
                        for line in out.rstrip().splitlines():
                            print(f"    {line}")

        total_dt = time.monotonic() - t_all
        print(f"\nSummary: {passed}/{passed + failed} passed, {failed} failed ({total_dt:.2f}s)")
        if cov_dir is not None:
            print(f"Coverage artifacts: {cov_dir}")
        return 0 if failed == 0 else 1
    finally:
        if args.coverage:
            if prev_cov_env is None:
                os.environ.pop(z72_host_harness.COVERAGE_ENV_VAR, None)
            else:
                os.environ[z72_host_harness.COVERAGE_ENV_VAR] = prev_cov_env


if __name__ == "__main__":
    raise SystemExit(main())
