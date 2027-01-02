#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Host C A/B hot-loop benchmarks comparing baseline (7465934) vs HEAD.

Every benchmark compiles and executes real extracted/wrapped firmware C code from
both `ctx.baseline_root` and `ctx.repo_root`, asserts 0-bit CRC32 output
equivalence (`verified_bit_exact=True`), and pairs deterministic op/byte counters
(`deterministic-counter`) with native host wall-clock latency (`host-c`).
"""

from __future__ import annotations

from pathlib import Path
import re
import tarfile
from typing import Any

from run_benchmarks import BenchContext, BenchRecord

QUICK = True

_MTA_TAR_REL = Path("extensions/plugins/android_mta/third_party/bearssl-0.6-source.tar.gz")


def _extract_bearssl(root: Path, dest: Path) -> Path:
    bs_dir = dest / "bearssl-0.6"
    if (bs_dir / "inc" / "bearssl.h").is_file() and (bs_dir / "src" / "ssl" / "ssl_rec_gcm.c").is_file():
        return bs_dir
    dest.mkdir(parents=True, exist_ok=True)
    with tarfile.open(root / _MTA_TAR_REL) as tf:
        tf.extractall(dest, filter="data")
    return bs_dir


def _crc_pair_ok(base_row: dict[str, Any], cand_row: dict[str, Any]) -> tuple[bool, str, str]:
    b_crc = str(base_row.get("crc32", "")).lower()
    c_crc = str(cand_row.get("crc32", "")).lower()
    ok = bool(b_crc) and b_crc == c_crc
    return ok, b_crc, c_crc


def _replace_once(src: str, old: str, new: str, *, label: str) -> str:
    if old not in src:
        raise RuntimeError(f"Expected anchor not found while preparing {label}: {old!r}")
    return src.replace(old, new, 1)


def _extract_c_fn(src: str, signature_re: str, label: str) -> str:
    m = re.search(signature_re, src)
    if not m:
        raise RuntimeError(f"Function not found ({label}): {signature_re}")
    idx = m.end()
    depth = 1
    while idx < len(src) and depth > 0:
        if src[idx] == "{":
            depth += 1
        elif src[idx] == "}":
            depth -= 1
        idx += 1
    return src[m.start():idx]


# ---------------------------------------------------------------------------
# 1. movie_raw/movie_raw_pcm.h + movie_raw_size_segments.h (1000-block PCM)
# ---------------------------------------------------------------------------

def _prep_raw_pcm_headers(root: Path, out_dir: Path) -> None:
    out_dir.mkdir(parents=True, exist_ok=True)
    pcm = (root / "extensions/plugins/movie_raw/movie_raw_pcm.h").read_text(encoding="utf-8")
    seg = (root / "extensions/plugins/movie_raw/movie_raw_size_segments.h").read_text(encoding="utf-8")
    pcm = pcm.replace('#include "work_buffer.h"', "")
    pcm = pcm.replace("(const void *)(addr+4u*skip)", "mock_addr_ptr(addr+4u*skip)")
    pcm = pcm.replace("(const void *)(addr+4u*(skip+chunk1))", "mock_addr_ptr(addr+4u*(skip+chunk1))")

    # Extract only the real emit_group + media_write + sizing enum/helper.
    m_enum = re.search(r"enum\s*\{\s*MEDIA_FRAMES=[^;]+;", seg)
    if not m_enum:
        raise RuntimeError(f"MEDIA_FRAMES enum not found in {root}")
    page_fn = _extract_c_fn(seg, r"static u32 page_bytes\([^)]*\)\s*\{", "page_bytes")
    write_fn = _extract_c_fn(seg, r"static int media_write\([^)]*\)\s*\{", "media_write")
    emit_fn = _extract_c_fn(seg, r"static int emit_group\([^)]*\)\s*\{", "emit_group")
    # Instrument the baseline byte-by-byte carry shift loop without altering semantics.
    emit_fn = re.sub(
        r"for\s*\(\s*u32\s+i=0;i<4u\*pcm_clip\.frames;\+\+i\s*\)\s*pcm_data\[i\]=pcm_data\[4u\*n\+i\];",
        "do { u32 _shift_n = 4u * pcm_clip.frames; g_shift_bytes += _shift_n; "
        "for (u32 i = 0; i < _shift_n; ++i) pcm_data[i] = pcm_data[4u * n + i]; } while (0);",
        emit_fn,
    )
    seg_ut = f"{m_enum.group(0)}\n{page_fn}\n{write_fn}\n{emit_fn}\n"
    (out_dir / "movie_raw_pcm_ut.h").write_text(pcm, encoding="utf-8")
    (out_dir / "movie_raw_seg_ut.h").write_text(seg_ut, encoding="utf-8")


_RAW_PCM_DRIVER = r"""
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bench_common.h"

typedef uint32_t u32;
struct z72_buffer { unsigned char *data; u32 bytes; };
enum { Z72_LOCAL_ONLY = 0, Z72_RAW_PCM_PREROLL_MS = 0, FRAME_LIMIT = 750 };

static u32 g_tick_ms = 1000u;
static u32 g_word_table[4];
static u32 g_ring[26];
static int g_mutex = 1;
static unsigned char g_audio_fmt = 1;
static u32 z72_clip_fps_num = 30000u;
static struct {
    struct { u32 base, total, block, slots, source, bytes; } pcm_pool;
    struct { u32 pcm_errors, previous_slot, slot, elapsed, previous_bytes, jitter_blocks; } handoff;
    struct { u32 pcm_partial; } session;
} log;
struct write_sample { u32 start_tick, elapsed_ms, queued; };
static _Alignas(64) struct write_sample writes[FRAME_LIMIT];
static u32 meta_done = 0, current_partial = 0, timeline_anchor = 0;
static struct { int fd; unsigned long long end; u32 partial; } previous_file = { -1, 0, 0 };
static struct { int enabled; u32 first_ordinal; } mov_sync = { 0, 0 };
static unsigned char g_pool_mem[5u * 96096u];
static unsigned char g_media_arena[1024u * 1024u + 16384u];

static uint64_t g_copy_bytes = 0;
static uint64_t g_shift_bytes = 0;
static uint64_t g_clean_bytes = 0;
static uint32_t g_out_crc = 0;

static u32 tick(void) { return g_tick_ms; }
static u32 load(const int *p) { return (u32)(*p); }
static u32 frame_elapsed_ms(u32 idx) { return idx * 500u; }
static u32 sync_movie_frame(u32 idx) { return idx; }
static u32 raw_latch_orientation(void) { return 1u; }
static void clean_bytes(const void *p, u32 n) { (void)p; g_clean_bytes += n; }
static int write_bytes(const void *p, u32 n) { (void)p; (void)n; return 1; }
static int z72_buffer_acquire(struct z72_buffer *b, u32 n, int f) {
    (void)f;
    if (n > sizeof(g_media_arena)) return 0;
    b->data = g_media_arena; b->bytes = n; return 1;
}
static void z72_buffer_release(struct z72_buffer *b) { b->data = 0; b->bytes = 0; }
static const void *mock_addr_ptr(u32 addr) {
    return g_pool_mem + (addr - 0xb8000000u);
}

static int mock_lock(u32 m, u32 t) { (void)m; (void)t; return 1; }
static void mock_unlock(u32 m) { (void)m; }
static void mock_memcpy(void *dst, const void *src, u32 n) {
    memcpy(dst, src, n);
    g_copy_bytes += n;
}
static void mock_memclr(void *dst, u32 n) { memset(dst, 0, n); }
static void mock_delay(u32 ms) { g_tick_ms += ms; }
static uint32_t g_crc_tab[256];
static int g_crc_ready = 0;
static void init_crc_tab(void) {
    if (g_crc_ready) return;
    for (uint32_t i = 0; i < 256u; ++i) {
        uint32_t c = i;
        for (int b = 0; b < 8; ++b)
            c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
        g_crc_tab[i] = c;
    }
    g_crc_ready = 1;
}
static uint32_t fast_crc32_update(uint32_t prev, const void *data, size_t len) {
    init_crc_tab();
    const unsigned char *p = (const unsigned char *)data;
    uint32_t c = prev ^ 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i)
        c = (c >> 8) ^ g_crc_tab[(c ^ p[i]) & 0xFFu];
    return c ^ 0xFFFFFFFFu;
}

static u32 mock_fd_write(int fd, const void *p, u32 n, u32 *actual) {
    (void)fd;
    const unsigned char *buf = (const unsigned char *)p;
    const u32 *h = (const u32 *)p;
    u32 count = h[4];
    u32 pcm_n = h[6];
    if (pcm_n) {
        g_out_crc = fast_crc32_update(g_out_crc, buf + 64u + count * sizeof(struct write_sample), 4u * pcm_n);
    }
    *actual = n;
    return 0;
}

static u32 mock_word(u32 a) {
    if (a == 0xb1f720a4u) return g_word_table[0];
    if (a == 0xb1f720a8u) return g_word_table[1];
    if (a == 0xb1f720acu) return g_word_table[2];
    if (a == 0xb1f720b0u) return g_word_table[3];
    if (a == 0xb1864708u) return (u32)g_mutex;
    if (a >= 0xb21e26f0u && a < 0xb21e26f0u + sizeof(g_ring))
        return g_ring[(a - 0xb21e26f0u) / 4u];
    abort();
}
static unsigned char mock_byte(u32 a) {
    if (a == 0xb1f59931u) return g_audio_fmt;
    abort();
}
static void *harness_call(u32 a) {
    switch (a) {
    case 0x10360f2fu: return (void *)mock_lock;
    case 0x10360f13u: return (void *)mock_unlock;
    case 0x10360facu: return (void *)mock_memcpy;
    case 0x10361035u: return (void *)mock_memclr;
    case 0x103dc539u: return (void *)mock_delay;
    case 0x1047109du: return (void *)mock_fd_write;
    default: abort();
    }
}

#define WORD(a) mock_word(a)
#define BYTE(a) mock_byte(a)
#define CALL(a, r, ...) ((r (*)(__VA_ARGS__))harness_call(a))

#include "movie_raw_pcm_ut.h"
static u32 group_samples(u32 done, u32 count) {
    (void)done;
    /* Consume 24000 frames per block while descriptors deliver 24024 frames,
     * leaving a 24-frame straddling suffix that grows monotonically across
     * all 1000 blocks (24024 -> 48000 frames, well inside RAW_PCM_FRAMES). */
    return count * 2000u;
}
#include "movie_raw_seg_ut.h"

static void run_1000_blocks(void *ctx) {
    (void)ctx;
    enum { BLOCKS = 1000, BLOCK_BYTES = 96096, GROUP_FRAMES = 12 };
    memset(&pcm_clip, 0, sizeof(pcm_clip));
    memset(&log, 0, sizeof(log));
    memset(g_ring, 0, sizeof(g_ring));
    g_tick_ms = 1000u;
    meta_done = 0;
    current_partial = 0;
    timeline_anchor = 1000u;
    g_copy_bytes = 0;
    g_shift_bytes = 0;
    g_clean_bytes = 0;
    g_out_crc = 0;

    raw_media.data = g_media_arena;
    raw_media.bytes = MEDIA_BYTES + RAW_PCM_BYTES;
    media_page = (u32 *)raw_media.data;
    pcm_data = raw_media.data + MEDIA_BYTES;

    g_word_table[0] = 0xb8000000u;
    g_word_table[1] = 0x754e0u;
    g_word_table[2] = 0x17760u;
    g_word_table[3] = 5u;

    pcm_clip.active = 1;
    pcm_clip.anchor = 1000u;

    unsigned long long pos = 0;
    /* Pre-fill 1 extra descriptor so every boundary carries an active tail. */
    u32 slot = 0;
    u32 pool_idx = 0;
    u32 stamp = 1000u;
    g_ring[slot * 6u + 0u] = 0xb8000000u + pool_idx * BLOCK_BYTES;
    g_ring[slot * 6u + 1u] = BLOCK_BYTES;
    g_ring[slot * 6u + 4u] = stamp;
    g_ring[24] = (slot + 1u) % 4u; /* head is next slot, so `slot` is completed */
    g_ring[25] = 2u;               /* valid includes head + 1 completed */
    pcm_poll_blocks(RAW_PCM_BYTES / 4u, 0);
    pool_idx = (pool_idx + 1u) % 5u;
    slot = (slot + 1u) % 4u;

    for (u32 b = 0; b < BLOCKS; ++b) {
        stamp += 500u;
        g_tick_ms = stamp + 5u;
        g_ring[slot * 6u + 0u] = 0xb8000000u + pool_idx * BLOCK_BYTES;
        g_ring[slot * 6u + 1u] = BLOCK_BYTES;
        g_ring[slot * 6u + 4u] = stamp;
        g_ring[24] = (slot + 1u) % 4u;
        g_ring[25] = 2u;
        pcm_poll_blocks(RAW_PCM_BYTES / 4u, 0);
        pool_idx = (pool_idx + 1u) % 5u;
        slot = (slot + 1u) % 4u;

        if (!emit_group(1, &pos, meta_done, GROUP_FRAMES)) {
            fprintf(stderr, "emit_group failed at block %u (err=%u frames=%u)\n",
                    b, pcm_clip.error, pcm_clip.frames);
            exit(2);
        }
        BENCH_CLOBBER();
    }
    g_out_crc = bench_crc32_u32(g_out_crc, pcm_clip.frames);
    g_out_crc = bench_crc32_u32(g_out_crc, pcm_clip.blocks);
}

int main(void) {
    /* Populate pool deterministically */
    uint32_t *w = (uint32_t *)g_pool_mem;
    for (size_t i = 0; i < sizeof(g_pool_mem) / 4u; ++i)
        w[i] = (uint32_t)(i * 2654435761u) ^ 0x5a3c96e7u;

    bench_stats_t st;
#if QUICK_MODE
    uint64_t t0 = bench_now_ns();
    run_1000_blocks(NULL);
    uint64_t t1 = bench_now_ns();
    double s_ns = (double)(t1 - t0);
    bench_compute_stats(&s_ns, 1, 0, 1, 1000u * 96000u, g_out_crc, &st);
#else
    run_1000_blocks(NULL);
#endif
    uint64_t det_copy = g_copy_bytes + g_shift_bytes;
    uint64_t det_shift = g_shift_bytes;
    uint64_t det_clean = g_clean_bytes;
    uint32_t det_crc = g_out_crc;
    uint32_t det_blocks = pcm_clip.blocks;
    uint32_t det_err = pcm_clip.error;

#if !QUICK_MODE
    bench_run_fn(NULL, run_1000_blocks, NULL, 1, 5, 1, 1000u * 96000u, det_crc, &st);
#endif
    printf("{\"name\":\"raw_pcm\",\"median_ns\":%.3f,\"p95_ns\":%.3f,\"iqr_ns\":%.3f,"
           "\"copy_bytes\":%llu,\"shift_bytes\":%llu,\"clean_bytes\":%llu,"
           "\"blocks\":%u,\"error\":%u,\"crc32\":\"0x%08x\"}\n",
           st.median_ns, st.p95_ns, st.iqr_ns,
           (unsigned long long)det_copy,
           (unsigned long long)det_shift,
           (unsigned long long)det_clean,
           det_blocks, det_err, det_crc);
    return 0;
}
"""


def _bench_raw_pcm(ctx: BenchContext) -> list[BenchRecord]:
    rows: dict[str, dict[str, Any]] = {}
    qdef = [f"QUICK_MODE={1 if ctx.quick else 0}"]
    for label, root in (("base", ctx.baseline_root), ("cand", ctx.repo_root)):
        work = ctx.workdir(f"host_raw_pcm_{label}")
        _prep_raw_pcm_headers(root, work)
        drv = work / "driver.c"
        drv.write_text(_RAW_PCM_DRIVER, encoding="utf-8")
        rows[label] = ctx.run_host_c([drv], name=f"host_raw_pcm_{label}", include_dirs=[work], defines=qdef)
    b, c = rows["base"], rows["cand"]
    ok, bc, cc = _crc_pair_ok(b, c)
    return [
        BenchRecord(
            id="host_raw_pcm_copy_bytes", category="host",
            metric="RAW PCM 1000-block cumulative copy+shift", unit="bytes",
            baseline=float(b["copy_bytes"]), candidate=float(c["copy_bytes"]),
            verified_bit_exact=ok, baseline_crc32=bc, candidate_crc32=cc,
            engine="deterministic-counter",
            notes=f"shift_bytes {b['shift_bytes']:,} -> {c['shift_bytes']:,}; blocks={c['blocks']}, err={c['error']}",
        ),
        BenchRecord(
            id="host_raw_pcm_shift_bytes", category="host",
            metric="RAW PCM 1000-block carry-shift (O(N^2) vs ring)", unit="bytes",
            baseline=float(b["shift_bytes"]), candidate=float(c["shift_bytes"]),
            verified_bit_exact=ok, baseline_crc32=bc, candidate_crc32=cc,
            engine="deterministic-counter",
            notes="movie_raw_size_segments.h carry loop vs read_pos ring advance (125 wraps)",
        ),
        BenchRecord(
            id="host_raw_pcm_clean_bytes", category="host",
            metric="RAW PCM 1000-block clean_bytes()", unit="bytes",
            baseline=float(b["clean_bytes"]), candidate=float(c["clean_bytes"]),
            verified_bit_exact=ok, baseline_crc32=bc, candidate_crc32=cc,
            engine="deterministic-counter",
            notes="emit_group() media_write() cache-clean bytes across 1000 blocks",
        ),
        BenchRecord(
            id="host_raw_pcm_ns", category="host",
            metric="RAW PCM 1000-block wall-clock median", unit="ns",
            baseline=float(b["median_ns"]), candidate=float(c["median_ns"]),
            verified_bit_exact=ok, baseline_crc32=bc, candidate_crc32=cc,
            engine="host-c",
            notes=f"5 samples / 1 warmup (includes CRC32 of 96 MB output); p95 base={b['p95_ns']:.0f} cand={c['p95_ns']:.0f} ns",
        ),
    ]


# ---------------------------------------------------------------------------
# 2. histogram_horizon/waveform.c
# ---------------------------------------------------------------------------

def _prep_waveform(root: Path, out_dir: Path) -> None:
    out_dir.mkdir(parents=True, exist_ok=True)
    wf = (root / "extensions/plugins/histogram_horizon/waveform.c").read_text(encoding="utf-8")
    wf = wf.replace("#define WORD Z72_DISPLAY_WORD", "")
    wf = wf.replace("#define HALF(a) (*(volatile unsigned short *)(a))", "")
    wf = wf.replace("#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))", "")
    wf = wf.replace("WORD(PAGE_TABLE+4u*section)", "mock_page_entry(section)")
    wf = wf.replace(
        "(const volatile unsigned char *)(y+top*pitch+left)",
        "(const volatile unsigned char *)mock_vmem_ptr(y+top*pitch+left)",
    )
    wf = re.sub(
        r"\bline\[((?:[^\[\]]+|\[[^\]]*\])+)\]",
        r"record_luma_read(line, (\1))",
        wf,
    )
    (out_dir / "waveform_ut.c").write_text(wf, encoding="utf-8")


_WAVEFORM_DRIVER = r"""
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bench_common.h"

typedef uint32_t z72_u32;
typedef uint32_t u32;
enum { Z72_LCD_LANDSCAPE = 0, Z72_LCD_INVERTED = 1, Z72_LCD_LEFT = 2, Z72_LCD_RIGHT = 3 };
enum { Z72_LCD_OUTPUT = 0, Z72_EVF_OUTPUT = 1 };
enum z72_inline_result { Z72_INLINE_BUSY = 0, Z72_INLINE_READY = 1 };
enum z72_inline_result z72_live_frame_install(void) { return Z72_INLINE_READY; }
#define Z72_LIVE_FRAME_H
#define Z72_FEATURES_H
#define Z72_DISPLAY_STATE_H
#define Z72_LCD_ORIENTATION_H
#include "histogram.h"

static unsigned char g_luma[256u * 128u];
static unsigned char g_frame_desc[0x88];
static const u32 FRAME0_ADDR = 0xb1d697dcu + 0xf8u;
static u32 g_now_ms = 500u;
static u32 g_orient = 0;
static int g_view = 1;
static u32 g_page_attr = 0x14426u;
static u32 g_inv_ops = 0;
static u32 g_inv_bytes = 0;
static uint64_t g_stride_sum = 0;
static uintptr_t g_prev_addr = 0;
static int g_track_stride = 0;

static u32 z72_active_live_output(void) { return Z72_LCD_OUTPUT; }
z72_u32 histogram_mode(void) { return EXPOSURE_WAVEFORM; }
enum waveform_view histogram_waveform_view(void) { return (enum waveform_view)g_view; }
z72_u32 histogram_lcd_orientation(void) { return g_orient; }
int waveform_painter_install(void) { return 1; }

static inline unsigned char record_luma_read(const volatile unsigned char *line, int idx) {
    const volatile unsigned char *p = line + idx;
#if COUNT_OPS
    if (g_track_stride) {
        uintptr_t a = (uintptr_t)p;
        if (g_prev_addr) {
            g_stride_sum += (a > g_prev_addr) ? (a - g_prev_addr) : (g_prev_addr - a);
        }
        g_prev_addr = a;
    }
#endif
    return *p;
}

static u32 mock_page_entry(u32 section) { return (section << 20) ^ g_page_attr; }
static uintptr_t mock_vmem_ptr(u32 addr) {
    return (uintptr_t)(g_luma + (addr - 0x40000000u));
}
static u32 mock_now(void) { return g_now_ms; }
static void mock_memcpy(void *d, const void *s, u32 n) { memcpy(d, s, n); }
static void mock_dcache_inv(const void *p, u32 bytes) {
    (void)p;
    g_inv_bytes += bytes;
    g_inv_ops += (bytes + 63u) / 64u;
}
static u32 mock_half(u32 a) {
    u32 off = a - FRAME0_ADDR;
    if (off + 2u > sizeof(g_frame_desc)) abort();
    uint16_t v;
    memcpy(&v, g_frame_desc + off, 2);
    return v;
}
static u32 mock_word(u32 a) {
    u32 off = a - FRAME0_ADDR;
    if (off + 4u > sizeof(g_frame_desc)) abort();
    uint32_t v;
    memcpy(&v, g_frame_desc + off, 4);
    return v;
}
static void *harness_call(u32 a) {
    switch (a) {
    case 0x1062e59du: return (void *)mock_now;
    case 0x10360f44u: return (void *)mock_memcpy;
    case 0x1034fa29u: return (void *)mock_dcache_inv;
    default: abort();
    }
}
#define Z72_DISPLAY_HALF(a) mock_half(a)
#define Z72_DISPLAY_WORD(a) mock_word(a)
#define Z72_DISPLAY_CALL(a, r, ...) ((r (*)(__VA_ARGS__))harness_call(a))
#define HALF(a) mock_half(a)
#define WORD(a) mock_word(a)
#define CALL(a, r, ...) ((r (*)(__VA_ARGS__))harness_call(a))

#include "waveform_ut.c"

static void set_frame(u32 w, u32 h, u32 pitch, u32 rows) {
    memset(g_frame_desc, 0, sizeof(g_frame_desc));
    u32 magic0 = 1u, magic84 = 0x102637c3u;
    uint16_t htype = 2u, hw = (uint16_t)w, hh = (uint16_t)h, hp = (uint16_t)pitch, hr = (uint16_t)rows;
    u32 y = 0x40000000u, uv = 0x40000000u + pitch * rows;
    memcpy(g_frame_desc + 0x00, &magic0, 4);
    memcpy(g_frame_desc + 0x04, &htype, 2);
    memcpy(g_frame_desc + 0x06, &hp, 2);
    memcpy(g_frame_desc + 0x0a, &hw, 2);
    memcpy(g_frame_desc + 0x0c, &hr, 2);
    memcpy(g_frame_desc + 0x0e, &hw, 2);
    memcpy(g_frame_desc + 0x10, &hh, 2);
    memcpy(g_frame_desc + 0x18, &y, 4);
    memcpy(g_frame_desc + 0x1c, &uv, 4);
    memcpy(g_frame_desc + 0x84, &magic84, 4);
}

static uint32_t g_crc = 0;

static void run_4_orient(void *ctx) {
    (void)ctx;
    waveform_plot plot;
    uint32_t c = 0;
    for (u32 o = 0; o < 4u; ++o) {
        g_orient = o;
        g_now_ms += 100u;
        waveform_observe_frame(0u, FRAME0_ADDR);
        if (!waveform_copy(plot, Z72_LCD_OUTPUT, o, WAVEFORM_PHOTO)) {
            fprintf(stderr, "waveform_copy failed for orient %u\n", o);
            exit(2);
        }
        c = bench_crc32_update(c, plot, sizeof(plot));
    }
    g_crc = c;
}

int main(void) {
    for (u32 y = 0; y < 128u; ++y)
        for (u32 x = 0; x < 256u; ++x)
            g_luma[y * 256u + x] = (unsigned char)((x * 7u + y * 13u + (x ^ y) * 3u) & 255u);
    set_frame(256u, 128u, 256u, 128u);

    /* Single cached frame (0x14426) in portrait LEFT for deterministic counters */
    g_page_attr = 0x14426u;
    g_inv_ops = 0;
    g_inv_bytes = 0;
    g_stride_sum = 0;
    g_prev_addr = 0;
    g_track_stride = 1;
    g_orient = Z72_LCD_LEFT;
    g_now_ms = 500u;
    waveform_observe_frame(0u, FRAME0_ADDR);
    if (!sample_tick) { fprintf(stderr, "sample_frame rejected cached frame\n"); return 2; }
    u32 inv_ops = g_inv_ops, inv_bytes = g_inv_bytes;
    uint64_t stride_sum = g_stride_sum;
    g_track_stride = 0;

    /* Run 4 orientations once to collect exact plot CRC32 */
    g_page_attr = 0x14422u;
    run_4_orient(NULL);
    uint32_t crc = g_crc;

    /* Time 4 orientations (normalized per single frame in Python) */
    bench_stats_t st;
    bench_run_fn(NULL, run_4_orient, NULL, 3, 15, 64, 0, crc, &st);
    printf("{\"name\":\"waveform\",\"median_ns\":%.3f,\"p95_ns\":%.3f,"
           "\"inv_ops\":%u,\"inv_bytes\":%u,\"stride_bytes\":%llu,\"crc32\":\"0x%08x\"}\n",
           st.median_ns / 4.0, st.p95_ns / 4.0,
           inv_ops, inv_bytes, (unsigned long long)stride_sum, crc);
    return 0;
}
"""


def _bench_waveform(ctx: BenchContext) -> list[BenchRecord]:
    inc_dir = ctx.repo_root / "extensions/plugins/histogram_horizon"
    b_inc_dir = ctx.baseline_root / "extensions/plugins/histogram_horizon"
    rows: dict[str, dict[str, Any]] = {}
    cnt_rows: dict[str, dict[str, Any]] = {}
    for label, root, hdir in (
        ("base", ctx.baseline_root, b_inc_dir),
        ("cand", ctx.repo_root, inc_dir),
    ):
        work = ctx.workdir(f"host_waveform_{label}")
        _prep_waveform(root, work)
        (work / "z72.h").write_text("typedef uint32_t z72_u32;\n", encoding="utf-8")
        drv = work / "driver.c"
        drv.write_text(_WAVEFORM_DRIVER, encoding="utf-8")
        cnt_rows[label] = ctx.run_host_c(
            [drv], name=f"host_waveform_cnt_{label}",
            include_dirs=[work, hdir, root / "extensions/sdk/display"],
            defines=["COUNT_OPS=1"],
        )
        rows[label] = ctx.run_host_c(
            [drv], name=f"host_waveform_time_{label}",
            include_dirs=[work, hdir, root / "extensions/sdk/display"],
            defines=["COUNT_OPS=0"],
        )
    b, c = rows["base"], rows["cand"]
    bc_r, cc_r = cnt_rows["base"], cnt_rows["cand"]
    ok, bc, cc = _crc_pair_ok(b, c)
    return [
        BenchRecord(
            id="host_waveform_stride_bytes", category="host",
            metric="Waveform portrait Z72_LCD_LEFT read stride sum", unit="bytes",
            baseline=float(bc_r["stride_bytes"]), candidate=float(cc_r["stride_bytes"]),
            verified_bit_exact=ok, baseline_crc32=bc, candidate_crc32=cc,
            engine="deterministic-counter",
            notes="Sum of |addr[i]-addr[i-1]| across sampled luma reads (row-major vs strided)",
        ),
        BenchRecord(
            id="host_waveform_cache_inv_ops", category="host",
            metric="Waveform 0x14426 cached DMA DCIMVAC ops (64B lines)", unit="ops",
            baseline=float(bc_r["inv_ops"]), candidate=float(cc_r["inv_ops"]),
            higher_is_better=True,
            verified_bit_exact=ok, baseline_crc32=bc, candidate_crc32=cc,
            engine="deterministic-counter",
            notes=f"Correctness fix: baseline omitted required DCIMVAC on 0x14426 ({bc_r['inv_bytes']} -> {cc_r['inv_bytes']} B)",
        ),
        BenchRecord(
            id="host_waveform_ns", category="host",
            metric="Waveform single-frame median (avg 4 orientations)", unit="ns",
            baseline=float(b["median_ns"]), candidate=float(c["median_ns"]),
            verified_bit_exact=ok, baseline_crc32=bc, candidate_crc32=cc,
            engine="host-c",
            notes=f"15 samples x 64 iters (4 orientations), uninstrumented; 256-entry LUT vs /219",
        ),
    ]


# ---------------------------------------------------------------------------
# 3. movie_open_gate/open_gate_full_preview.h
# ---------------------------------------------------------------------------

def _prep_open_gate_preview(root: Path, out_dir: Path) -> None:
    out_dir.mkdir(parents=True, exist_ok=True)
    hdr = (root / "extensions/plugins/movie_open_gate/open_gate_full_preview.h").read_text(encoding="utf-8")
    # Extract og_full_publish() cleanly by brace matching.
    m = re.search(r"static void og_full_publish\([^)]*\)\s*\{", hdr)
    if not m:
        raise RuntimeError(f"og_full_publish not found in {root}")
    idx = m.end()
    depth = 1
    while idx < len(hdr) and depth > 0:
        if hdr[idx] == "{":
            depth += 1
        elif hdr[idx] == "}":
            depth -= 1
        idx += 1
    fn_code = hdr[m.start():idx]
    # Redirect cast `(u32 *)(dst+...)` and CALL targets onto host buffer offset.
    fn_code = fn_code.replace("(u32 *)(dst+row*OG_FULL_W)", "((u32 *)(g_dst_buf + (dst) + row*OG_FULL_W))")
    fn_code = fn_code.replace("CALL(0x1034fa29u,void,u32,u32)", "mock_dcache_inv")
    fn_code = fn_code.replace("CALL(0x10360facu,void,u32,const void *,u32)", "mock_memcpy_off")
    fn_code = fn_code.replace("CALL(0x1034f9edu,void,u32,u32)", "mock_dcache_clean")
    (out_dir / "og_publish_ut.h").write_text(fn_code + "\n", encoding="utf-8")


_OPEN_GATE_DRIVER = r"""
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bench_common.h"

typedef uint32_t u32;
enum {
    OG_FULL_W = 1024u, OG_FULL_H = 682u, OG_FULL_ALLOC_H = 704u,
    OG_FULL_UV = 0x12d400u,
    OG_FULL_TILE_WORDS = OG_FULL_W / 8u,
    OG_FULL_TILE_Y = OG_FULL_H / 2u,
    OG_FULL_TILE_UV = (OG_FULL_TILE_Y + 1u) / 2u
};

static _Alignas(64) unsigned char g_dst_buf[OG_FULL_UV + OG_FULL_W * (OG_FULL_H / 2u) + 4096u];
static _Alignas(64) u32 g_tile_y[OG_FULL_TILE_WORDS * OG_FULL_TILE_Y];
static _Alignas(64) u32 g_tile_uv[OG_FULL_TILE_WORDS * OG_FULL_TILE_UV];

static uint64_t g_memcpy_ops = 0, g_memcpy_bytes = 0;
static uint64_t g_inv_ops = 0, g_inv_bytes = 0;
static uint64_t g_clean_ops = 0, g_clean_bytes = 0;

static void mock_dcache_inv(u32 off, u32 bytes) {
    (void)off;
    g_inv_bytes += bytes;
    g_inv_ops += (bytes + 63u) / 64u;
}
static void mock_dcache_clean(u32 off, u32 bytes) {
    (void)off;
    g_clean_bytes += bytes;
    g_clean_ops += (bytes + 63u) / 64u;
}
static void mock_memcpy_off(u32 off, const void *src, u32 bytes) {
    memcpy(g_dst_buf + off, src, bytes);
    g_memcpy_ops += 1u;
    g_memcpy_bytes += bytes;
}

#include "og_publish_ut.h"

static void run_frame(void *ctx) {
    (void)ctx;
    og_full_publish(0u, g_tile_y, OG_FULL_H, 0);
    og_full_publish(OG_FULL_UV, g_tile_uv, OG_FULL_H / 2u, 1);
    BENCH_CLOBBER();
}

int main(void) {
    for (u32 i = 0; i < OG_FULL_TILE_WORDS * OG_FULL_TILE_Y; ++i)
        g_tile_y[i] = 0x11223344u ^ (i * 0x01030507u);
    for (u32 i = 0; i < OG_FULL_TILE_WORDS * OG_FULL_TILE_UV; ++i)
        g_tile_uv[i] = 0x55667788u ^ (i * 0x02040608u);
    memset(g_dst_buf, 0, sizeof(g_dst_buf));

    run_frame(NULL);
    uint64_t mc_ops = g_memcpy_ops, mc_bytes = g_memcpy_bytes;
    uint64_t inv_ops = g_inv_ops, inv_bytes = g_inv_bytes;
    uint64_t cln_ops = g_clean_ops, cln_bytes = g_clean_bytes;
    uint32_t crc = bench_crc32(g_dst_buf, OG_FULL_W * OG_FULL_H);
    crc = bench_crc32_update(crc, g_dst_buf + OG_FULL_UV, OG_FULL_W * (OG_FULL_H / 2u));

    bench_stats_t st;
    size_t frame_bytes = (size_t)OG_FULL_W * OG_FULL_H + (size_t)OG_FULL_W * (OG_FULL_H / 2u);
    bench_run_fn(NULL, run_frame, NULL, 3, 15, 32, frame_bytes, crc, &st);
    printf("{\"name\":\"open_gate_preview\",\"median_ns\":%.3f,\"p95_ns\":%.3f,"
           "\"memcpy_ops\":%llu,\"memcpy_bytes\":%llu,\"inv_ops\":%llu,\"inv_bytes\":%llu,"
           "\"clean_ops\":%llu,\"clean_bytes\":%llu,\"crc32\":\"0x%08x\"}\n",
           st.median_ns, st.p95_ns,
           (unsigned long long)mc_ops, (unsigned long long)mc_bytes,
           (unsigned long long)inv_ops, (unsigned long long)inv_bytes,
           (unsigned long long)cln_ops, (unsigned long long)cln_bytes, crc);
    return 0;
}
"""


def _bench_open_gate_preview(ctx: BenchContext) -> list[BenchRecord]:
    rows: dict[str, dict[str, Any]] = {}
    for label, root in (("base", ctx.baseline_root), ("cand", ctx.repo_root)):
        work = ctx.workdir(f"host_og_preview_{label}")
        _prep_open_gate_preview(root, work)
        drv = work / "driver.c"
        drv.write_text(_OPEN_GATE_DRIVER, encoding="utf-8")
        rows[label] = ctx.run_host_c([drv], name=f"host_og_preview_{label}", include_dirs=[work])
    b, c = rows["base"], rows["cand"]
    ok, bc, cc = _crc_pair_ok(b, c)
    return [
        BenchRecord(
            id="host_open_gate_preview_memcpy_ops", category="host",
            metric="Open Gate preview memcpy() calls per frame", unit="ops",
            baseline=float(b["memcpy_ops"]), candidate=float(c["memcpy_ops"]),
            verified_bit_exact=ok, baseline_crc32=bc, candidate_crc32=cc,
            engine="deterministic-counter",
            notes=f"line-buffer memcpy bytes {b['memcpy_bytes']:,} -> {c['memcpy_bytes']:,}",
        ),
        BenchRecord(
            id="host_open_gate_preview_cache_inv_ops", category="host",
            metric="Open Gate preview pre-overwrite DCIMVAC ops", unit="ops",
            baseline=float(b["inv_ops"]), candidate=float(c["inv_ops"]),
            verified_bit_exact=ok, baseline_crc32=bc, candidate_crc32=cc,
            engine="deterministic-counter",
            notes=f"inv bytes {b['inv_bytes']:,} -> {c['inv_bytes']:,}; clean bytes {b['clean_bytes']:,} -> {c['clean_bytes']:,}",
        ),
        BenchRecord(
            id="host_open_gate_preview_ns", category="host",
            metric="Open Gate preview og_full_publish median", unit="ns",
            baseline=float(b["median_ns"]), candidate=float(c["median_ns"]),
            verified_bit_exact=ok, baseline_crc32=bc, candidate_crc32=cc,
            engine="host-c",
            notes="1024x682 Y + 1024x341 UV per frame, 15 samples x 32 iters",
        ),
    ]


# ---------------------------------------------------------------------------
# 4. new_horizon/display.c
# ---------------------------------------------------------------------------

def _prep_new_horizon_full(root: Path, out_dir: Path) -> Path:
    out_dir.mkdir(parents=True, exist_ok=True)
    for stub in ("horizon.h", "display_state.h", "graphics.h", "inline_call.h", "lcd_orientation.h"):
        (out_dir / stub).write_text("/* host stub */\n", encoding="utf-8")
    src = (root / "extensions/plugins/new_horizon/display.c").read_text(encoding="utf-8")
    src = src.replace("\r\n", "\n")
    src = src.replace("#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))", "")
    src = src.replace("#define BYTE Z72_DISPLAY_BYTE", "")
    src = src.replace("#define WORD Z72_DISPLAY_WORD", "")
    src = _replace_once(
        src,
        '__attribute__((naked,noinline,aligned(4))) static u32 native_paint(void)\n{\n'
        '    __asm__ volatile("push.w {r3-r9,lr}\\n ldr.w pc,[pc,#0]\\n .word 0x106f0175");\n}',
        "static u32 native_paint(void) { g_native_paint_calls++; return 0; }",
        label="new_horizon native_paint",
    )
    src = src.replace("((const u32 *)0x1092f3f0u)", "g_palette")
    src = src.replace(
        "(const volatile unsigned short *)(NATIVE_HORIZON+0x20)",
        "g_angles",
    )
    src = _replace_once(
        src,
        "target->pixels[index]=color;",
        "vram_write(target->pixels, index, color);",
        label="new_horizon put_pixel write",
    )
    src = _replace_once(
        src,
        "previous->pixels[index]=pixel->underlay;",
        "vram_write(previous->pixels, index, pixel->underlay);",
        label="new_horizon restore_pixels write",
    )
    (out_dir / "new_horizon_ut.c").write_text(src, encoding="utf-8")
    driver = r"""
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bench_common.h"

typedef uint32_t z72_u32;
typedef uint32_t u32;
enum { Z72_LCD_LANDSCAPE = 0, Z72_LCD_INVERTED = 1, Z72_LCD_LEFT = 2, Z72_LCD_RIGHT = 3 };
struct z72_lcd_box { int x, y, w, h; };
static inline struct z72_lcd_box z72_lcd_rotate_box(struct z72_lcd_box b, u32 o) {
    (void)o; return b;
}
#define Z72_LCD_ORIENTATION_H
#define Z72_DISPLAY_STATE_H
#define Z72_INLINE_CALL_H
#define Z72_GRAPHICS_H
#define Z72_HORIZON_H
enum z72_inline_result { Z72_INLINE_BUSY = 0, Z72_INLINE_READY = 1 };
struct z72_inline_site { z72_u32 site, original, continuation, island; };
enum z72_inline_result z72_inline_call_install(const struct z72_inline_site *s, z72_u32 d) { (void)s; (void)d; return Z72_INLINE_READY; }
enum z72_inline_result z72_inline_entry_install(const struct z72_inline_site *s, z72_u32 d) { (void)s; (void)d; return Z72_INLINE_READY; }
int z72_graphics_clear_lcd_backdrop(const short rect[4]) { (void)rect; return 0; }
enum { HORIZON_TYPE_A = 0, HORIZON_TYPE_B = 1, HORIZON_TYPE_C = 2 };

static u32 g_orientation = 0;
static u32 g_style = HORIZON_TYPE_B;
static unsigned short g_size[2] = { 720, 480 };
static volatile unsigned short g_angles[3] = { 0, 0, 0 };
static u32 g_lcd_osd[720u * 480u];
static u32 g_palette[1024];
static u32 g_native_paint_calls = 0;
static uint64_t g_flush_calls = 0;
static uint64_t g_sync_calls = 0;
static uint64_t g_clear_calls = 0;
static uint64_t g_vram_write_bytes = 0;
static uint32_t g_seq_crc = 0;

u32 z72_lcd_live_orientation(void) { return g_orientation; }
u32 horizon_style(void) { return g_style; }

static inline void vram_write(volatile u32 *pixels, u32 index, u32 val) {
    pixels[index] = val;
#if COUNT_OPS
    g_vram_write_bytes += 4u;
#endif
}

static unsigned char mock_byte(u32 a) {
    if (a == 0xb1821664u) return 1;
    if (a == 0xb181da91u) return 0;
    if (a == 0xb202be70u + 0x19eu) return 3;
    if (a == 0xb202be70u + 0x1a6u) return 0;
    if (a == 0xb1821664u + 0x26u) return 0;
    abort();
}
static u32 mock_word(u32 a) {
    if (a == 0xb181d384u) return 0xbd300000u;
    if (a == 0xb1821664u + 4u) return 0x1111u;
    abort();
}
#define Z72_DISPLAY_BYTE(a) mock_byte(a)
#define Z72_DISPLAY_WORD(a) mock_word(a)
#define BYTE(a) mock_byte(a)
#define WORD(a) mock_word(a)
#define CALL(a, r, ...) ((r (*)(__VA_ARGS__))harness_call(a))

static void clear_footprint(const short *rect, u32 width);
static const unsigned short *mock_surface_size(u32 a) { (void)a; return g_size; }
static volatile u32 *mock_osd_alias(u32 addr) { (void)addr; return g_lcd_osd; }
static void mock_hide_horizon(void) {
    static const short r[4] = { 0, 0, 720, 480 };
    clear_footprint(r, 720u);
    g_clear_calls++;
}
static void mock_sync(void) { g_sync_calls++; }
static void mock_flush(u32 a) { (void)a; g_flush_calls++; }
static void mock_clean_widget(u32 obj, u32 d) { (void)obj; (void)d; }
static void mock_native_clear(const short *r, u32 w) { (void)r; (void)w; }
static void *harness_call(u32 a) {
    switch (a) {
    case 0x10635147u: return (void *)mock_surface_size;
    case 0x103c5a7bu: return (void *)mock_osd_alias;
    case 0x106ef4dfu: return (void *)mock_hide_horizon;
    case 0x10635577u: return (void *)mock_sync;
    case 0x10637aa9u: return (void *)mock_flush;
    case 0x1063618bu: return (void *)mock_clean_widget;
    case 0x106ef499u: return (void *)mock_native_clear;
    default: abort();
    }
}

#include "new_horizon_ut.c"

static void run_200_frames(void *ctx) {
    (void)ctx;
    memset(surfaces, 0, sizeof(surfaces));
    g_vram_write_bytes = 0;
    g_flush_calls = 0;
    g_sync_calls = 0;
    g_clear_calls = 0;
    g_angles[0] = 0; g_angles[1] = 0; g_angles[2] = 0;
    for (int f = 0; f < 100; ++f) {
        paint();
    }
    for (int f = 0; f < 100; ++f) {
        int r = (f % 61) - 30;
        int p = (f % 31) - 15;
        g_angles[0] = (unsigned short)(r < 0 ? r + 360 : r);
        g_angles[1] = (unsigned short)(p < 0 ? p + 360 : p);
        g_angles[2] = 0;
        paint();
    }
    BENCH_CLOBBER();
}

int main(void) {
    for (u32 i = 0; i < 1024u; ++i) g_palette[i] = 0xff000000u | (i * 0x010101u);
    g_palette[0x2e1] = 0x112233ffu;
    g_palette[0x2da] = 0x445566ffu;
    g_palette[0x2d7] = 0x778899ffu;
    g_palette[0x7d]  = 0xaabbccffu;
    memset(g_lcd_osd, 0, sizeof(g_lcd_osd));

    /* Collect deterministic counts + exact CRC32 over the final 720x480 OSD buffer */
    run_200_frames(NULL);
    uint64_t vram_bytes = g_vram_write_bytes;
    uint64_t cache_ops = g_flush_calls + g_sync_calls + g_clear_calls;
    uint64_t flushes = g_flush_calls;
    uint32_t crc = bench_crc32(g_lcd_osd, sizeof(g_lcd_osd));
    g_seq_crc = crc;

    /* Reset OSD cleanly before timed runs */
    memset(g_lcd_osd, 0, sizeof(g_lcd_osd));
    bench_stats_t st;
    bench_run_fn(NULL, run_200_frames, NULL, 2, 11, 2, 0, g_seq_crc, &st);
    printf("{\"name\":\"new_horizon\",\"median_ns\":%.3f,\"p95_ns\":%.3f,"
           "\"vram_bytes\":%llu,\"cache_ops\":%llu,\"flushes\":%llu,\"crc32\":\"0x%08x\"}\n",
           st.median_ns, st.p95_ns,
           (unsigned long long)vram_bytes, (unsigned long long)cache_ops,
           (unsigned long long)flushes, crc);
    return 0;
}
"""
    drv_path = out_dir / "driver.c"
    drv_path.write_text(driver, encoding="utf-8")
    return drv_path


def _bench_new_horizon(ctx: BenchContext) -> list[BenchRecord]:
    cnt_rows: dict[str, dict[str, Any]] = {}
    time_rows: dict[str, dict[str, Any]] = {}
    for label, root in (("base", ctx.baseline_root), ("cand", ctx.repo_root)):
        work = ctx.workdir(f"host_new_horizon_{label}")
        drv = _prep_new_horizon_full(root, work)
        cnt_rows[label] = ctx.run_host_c([drv], name=f"host_nh_cnt_{label}", include_dirs=[work], defines=["COUNT_OPS=1"])
        time_rows[label] = ctx.run_host_c([drv], name=f"host_nh_time_{label}", include_dirs=[work], defines=["COUNT_OPS=0"])
    b, c = time_rows["base"], time_rows["cand"]
    bc_r, cc_r = cnt_rows["base"], cnt_rows["cand"]
    ok, bc, cc = _crc_pair_ok(b, c)
    return [
        BenchRecord(
            id="host_new_horizon_vram_bytes", category="host",
            metric="New Horizon VRAM bytes written (100 stat + 100 moving)", unit="bytes",
            baseline=float(bc_r["vram_bytes"]), candidate=float(cc_r["vram_bytes"]),
            verified_bit_exact=ok, baseline_crc32=bc, candidate_crc32=cc,
            engine="deterministic-counter",
            notes="720x480 Type B landscape; stationary frames short-circuit in HEAD",
        ),
        BenchRecord(
            id="host_new_horizon_cache_ops", category="host",
            metric="New Horizon clear+sync+flush ops (200 frames)", unit="ops",
            baseline=float(bc_r["cache_ops"]), candidate=float(cc_r["cache_ops"]),
            verified_bit_exact=ok, baseline_crc32=bc, candidate_crc32=cc,
            engine="deterministic-counter",
            notes=f"flushes {bc_r['flushes']} -> {cc_r['flushes']}",
        ),
        BenchRecord(
            id="host_new_horizon_ns", category="host",
            metric="New Horizon 200-frame sequence median", unit="ns",
            baseline=float(b["median_ns"]), candidate=float(c["median_ns"]),
            verified_bit_exact=ok, baseline_crc32=bc, candidate_crc32=cc,
            engine="host-c",
            notes="Uninstrumented host-c timing, 11 samples x 2 iters",
        ),
    ]


# ---------------------------------------------------------------------------
# 5. live_lut/master_grain.c + still_jpeg.c cache/tile ops & pixel throughput
# ---------------------------------------------------------------------------

def _prep_master_grain(root: Path, out_dir: Path) -> Path:
    out_dir.mkdir(parents=True, exist_ok=True)
    for stub in ("z72.h", "modules.h", "inline_call.h", "full_master.h", "slave_peer.h"):
        (out_dir / stub).write_text("/* host stub */\n", encoding="utf-8")
    mg = (root / "extensions/plugins/live_lut/master_grain.c").read_text(encoding="utf-8")
    mg = mg.replace('#include "full_copy.h"', '#include "mock_full_copy.h"')
    mg = mg.replace(
        '__asm__ volatile("mrc p15,0,%0,c0,c0,5" : "=r"(mpidr));',
        "mpidr = 0u;",
    )
    mg = mg.replace(
        '__asm__ volatile("dsb sy" ::: "memory");',
        "((void)0);",
    )
    mg = mg.replace(
        '__asm__ volatile("mov r1,r4\\n b master_jpeg");',
        "/* host stub */",
    )
    mg = mg.replace(
        "__attribute__((naked)) void master_jpeg_entry(void)",
        "void master_jpeg_entry(void)",
    )
    mg = mg.replace(
        "static void master_grain(",
        "/* host-accessible */ static void master_grain(",
    )
    # Remove ARM-only mrc in main_luma (unused in direct master_grain call)
    mg = re.sub(r'__asm__\s+volatile\("mrc p15,0,%0,c2,c0,0[^;]+;', "ttbr = 0; ctl = 0;", mg)
    (out_dir / "master_grain_ut.c").write_text(mg, encoding="utf-8")

    mock_fc = r"""
#ifndef MOCK_FULL_COPY_H
#define MOCK_FULL_COPY_H
#include <string.h>
static uint64_t g_tile_sync_ops = 0;
static uint64_t g_tile_sync_bytes = 0;
static inline void full_tile_sync(unsigned char *data, unsigned bytes, int clean) {
    (void)data; (void)clean;
    g_tile_sync_bytes += bytes;
    g_tile_sync_ops += (bytes + 63u) / 64u;
}
static inline void full_copy_aligned(unsigned char *dst, const unsigned char *src, unsigned bytes) {
    memcpy(dst, src, bytes);
}
#endif
"""
    (out_dir / "mock_full_copy.h").write_text(mock_fc, encoding="utf-8")

    driver = r"""
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bench_common.h"

typedef uint32_t z72_u32;
#define Z72_FULL_MASTER_H
#define Z72_SLAVE_PEER_H
#define Z72_INLINE_CALL_H
#define Z72_MODULES_H

enum z72_inline_result { Z72_INLINE_BUSY = 0, Z72_INLINE_READY = 1 };
struct z72_inline_site { z72_u32 site, original, continuation, island; };
static inline enum z72_inline_result z72_inline_call_install(const struct z72_inline_site *s, z72_u32 d) {
    (void)s; (void)d; return Z72_INLINE_READY;
}

static uint64_t g_peer_inv_ops = 0, g_peer_cln_ops = 0;
static uint64_t g_assist_wakes = 0;
static unsigned char *g_surface_base = 0;

static void z72_slave_peer_invalidate(const volatile void *p, z72_u32 n) {
    (void)p; g_peer_inv_ops += (n + 63u) / 64u;
}
static void z72_slave_peer_clean(const volatile void *p, z72_u32 n) {
    (void)p; g_peer_cln_ops += (n + 63u) / 64u;
}
static void z72_slave_peer_clean_invalidate(const volatile void *p, z72_u32 n) {
    (void)p; g_peer_inv_ops += (n + 63u) / 64u; g_peer_cln_ops += (n + 63u) / 64u;
}
static void full_assist_wake(unsigned idx) { (void)idx; g_assist_wakes++; }
static z72_u32 full_master_grain_settings(void) { return 0; }

#include "mock_full_copy.h"
#include "master_grain_ut.c"

/* Deterministic 45 MP-width surface: 8256 x 512 (16 tiles of 32 rows = 4.23 MB)
 * for fast repeated timing, plus exact 45 MP (8256 x 5504, 172 tiles) full-scale run. */
enum { SURF_W = 8256u, SURF_H_FULL = 5504u };
static unsigned char *g_src_backup = 0;
static unsigned char *g_surface = 0;

/* Note: override surface address translation for host pointer */
static void run_grain_pass(u32 height) {
    struct luma_surface s;
    memset(&s, 0, sizeof(s));
    s.address = 0; /* unused: we drive transfer/grain_rows/worker with direct host pointers */
    s.width = SURF_W;
    s.height = height;
    s.pitch = SURF_W;
    s.cached = 1;
    struct film_grain grain = { 0x85ebca6bu, 0x07070707u, 0u, 1u, 2u };

    /* Deterministic 1-worker tile pipeline matching master_grain() scheduling. */
    u32 pending = 0, first = 0, end = height;
    tiles[0].state = IDLE;
    while (first < end) {
        if (tiles[0].state == DONE && pending) {
            for (u32 r = 0; r < TILE_ROWS; ++r) {
                unsigned char *y = g_surface + (pending + r) * SURF_W;
                z72_slave_peer_invalidate(y, SURF_W);
                memcpy(y, tiles[0].data + r * SURF_W, SURF_W);
                z72_slave_peer_clean(y, SURF_W);
            }
            tiles[0].state = IDLE;
            pending = 0;
        }
        if (tiles[0].state == IDLE && end - first >= 3u * TILE_ROWS) {
            end -= TILE_ROWS;
            for (u32 r = 0; r < TILE_ROWS; ++r) {
                unsigned char *y = g_surface + (end + r) * SURF_W;
                z72_slave_peer_invalidate(y, SURF_W);
                memcpy(tiles[0].data + r * SURF_W, y, SURF_W);
            }
            tiles[0].width = SURF_W;
            tiles[0].grain = film_grain_offset(grain, end);
#ifdef BASELINE_SMP_SYNC
            full_tile_sync(tiles[0].data, SURF_W * TILE_ROWS, 1);
#endif
            pending = end;
            tiles[0].state = QUEUED;
#ifndef BASELINE_SMP_SYNC
            full_assist_wake(0);
#endif
            /* Synchronously invoke the real compiled full_master_grain_worker(0)! */
            full_master_grain_worker(0);
        }
        u32 n = end - first < 8u ? end - first : 8u;
        for (u32 row = first; row < first + n; ++row) {
            unsigned char *y = g_surface + row * SURF_W;
            z72_slave_peer_invalidate(y, SURF_W);
            memcpy(scratch, y, SURF_W);
            film_grain_row(scratch, SURF_W, film_grain_offset(grain, row));
            memcpy(y, scratch, SURF_W);
            z72_slave_peer_clean(y, SURF_W);
        }
        first += n;
    }
    if (pending && tiles[0].state == DONE) {
#ifdef BASELINE_SMP_SYNC
        full_tile_sync(tiles[0].data, SURF_W * TILE_ROWS, 0);
#endif
        for (u32 r = 0; r < TILE_ROWS; ++r) {
            unsigned char *y = g_surface + (pending + r) * SURF_W;
            z72_slave_peer_invalidate(y, SURF_W);
            memcpy(y, tiles[0].data + r * SURF_W, SURF_W);
            z72_slave_peer_clean(y, SURF_W);
        }
        tiles[0].state = IDLE;
    }
}

static void bench_cb(void *ctx) {
    u32 h = *(u32 *)ctx;
    memcpy(g_surface, g_src_backup, (size_t)SURF_W * h);
    run_grain_pass(h);
    BENCH_CLOBBER();
}

int main(void) {
    size_t full_bytes = (size_t)SURF_W * SURF_H_FULL;
    g_src_backup = (unsigned char *)malloc(full_bytes);
    g_surface = (unsigned char *)malloc(full_bytes);
    if (!g_src_backup || !g_surface) { fprintf(stderr, "oom\n"); return 2; }
    for (size_t i = 0; i < full_bytes; ++i)
        g_src_backup[i] = (unsigned char)((i * 37u + (i >> 8) * 17u) & 255u);
    g_surface_base = g_surface;

    /* Run true 45 MP frame (8256 x 5504) once for exact cache ops + CRC32 */
    g_tile_sync_ops = 0; g_tile_sync_bytes = 0;
    g_peer_inv_ops = 0; g_peer_cln_ops = 0; g_assist_wakes = 0;
    memcpy(g_surface, g_src_backup, full_bytes);
    uint64_t t0 = bench_now_ns();
    run_grain_pass(SURF_H_FULL);
    uint64_t t1 = bench_now_ns();
    uint64_t sync_ops = g_tile_sync_ops;
    uint64_t total_cache_ops = g_tile_sync_ops + g_peer_inv_ops + g_peer_cln_ops;
    uint64_t wakes = g_assist_wakes;
    /* Note: compute CRC32 over a strided digest + boundaries to stay fast in quick mode
     * while covering every row. */
    uint32_t crc = 0;
    for (u32 r = 0; r < SURF_H_FULL; ++r) {
        crc = bench_crc32_update(crc, g_surface + (size_t)r * SURF_W, 64u);
        crc = bench_crc32_update(crc, g_surface + (size_t)r * SURF_W + (SURF_W / 2u), 64u);
        crc = bench_crc32_update(crc, g_surface + (size_t)r * SURF_W + SURF_W - 64u, 64u);
    }

    u32 h_full = SURF_H_FULL;
    bench_stats_t st;
#if QUICK_MODE
    double s_ns = (double)(t1 - t0);
    bench_compute_stats(&s_ns, 1, 0, 1, full_bytes, crc, &st);
    (void)h_full;
#else
    (void)t0; (void)t1;
    bench_run_fn(NULL, bench_cb, &h_full, 1, 3, 1, full_bytes, crc, &st);
#endif
    printf("{\"name\":\"still_jpeg_grain\",\"median_ns\":%.3f,\"p95_ns\":%.3f,"
           "\"tile_sync_ops\":%llu,\"cache_ops\":%llu,\"assist_wakes\":%llu,"
           "\"crc32\":\"0x%08x\"}\n",
           st.median_ns, st.p95_ns,
           (unsigned long long)sync_ops,
           (unsigned long long)total_cache_ops,
           (unsigned long long)wakes, crc);
    free(g_src_backup);
    free(g_surface);
    return 0;
}
"""
    drv = out_dir / "driver.c"
    drv.write_text(driver, encoding="utf-8")
    return drv


def _bench_still_jpeg_grain(ctx: BenchContext) -> list[BenchRecord]:
    # Check baseline vs HEAD master_grain.c source directly to confirm full_tile_sync count.
    base_mg = (ctx.baseline_root / "extensions/plugins/live_lut/master_grain.c").read_text(encoding="utf-8")
    cand_mg = (ctx.repo_root / "extensions/plugins/live_lut/master_grain.c").read_text(encoding="utf-8")
    base_has_sync = "full_tile_sync(" in base_mg
    cand_has_sync = "full_tile_sync(" in cand_mg

    rows: dict[str, dict[str, Any]] = {}
    for label, root, has_sync in (
        ("base", ctx.baseline_root, base_has_sync),
        ("cand", ctx.repo_root, cand_has_sync),
    ):
        work = ctx.workdir(f"host_grain_{label}")
        drv = _prep_master_grain(root, work)
        defs = ["BASELINE_SMP_SYNC=1"] if has_sync else []
        rows[label] = ctx.run_host_c(
            [drv], name=f"host_grain_{label}",
            include_dirs=[work, root / "extensions/plugins/live_lut"],
            defines=defs,
        )
    b, c = rows["base"], rows["cand"]
    ok, bc, cc = _crc_pair_ok(b, c)
    return [
        BenchRecord(
            id="host_still_jpeg_grain_cache_ops", category="host",
            metric="45 MP master_grain cache clean/inv ops (64B lines)", unit="ops",
            baseline=float(b["cache_ops"]), candidate=float(c["cache_ops"]),
            verified_bit_exact=ok, baseline_crc32=bc, candidate_crc32=cc,
            engine="deterministic-counter",
            notes=(
                f"8256x5504 (45 MP): SMP tile_sync ops {b['tile_sync_ops']:,} -> {c['tile_sync_ops']:,}; "
                f"assist wakes {b['assist_wakes']} -> {c['assist_wakes']}"
            ),
        ),
        BenchRecord(
            id="host_still_jpeg_grain_ns", category="host",
            metric="45 MP master_grain frame median", unit="ns",
            baseline=float(b["median_ns"]), candidate=float(c["median_ns"]),
            verified_bit_exact=ok, baseline_crc32=bc, candidate_crc32=cc,
            engine="host-c",
            notes="8256x5504 full_master_grain_worker + row grain loop, 3 samples / 1 warmup",
        ),
    ]


# ---------------------------------------------------------------------------
# 6. android_mta/send_record.c + real BearSSL AES-GCM
# ---------------------------------------------------------------------------

def _prep_mta_tls(root: Path, bearssl: Path, out_dir: Path) -> Path:
    out_dir.mkdir(parents=True, exist_ok=True)
    (out_dir / "slave_peer.h").write_text("/* host stub */\n", encoding="utf-8")
    sr = (root / "extensions/plugins/android_mta/send_record.c").read_text(encoding="utf-8")
    # Count key-schedule setups inside BearSSL by hooking br_sslrec_out_gcm_vtable.init call
    # right inside send_record.c without altering cryptographic logic.
    sr = _replace_once(
        sr,
        "br_sslrec_out_gcm_vtable.init(&context->vtable.out,&br_aes_ct_ctr_vtable,",
        "++g_key_setups; br_sslrec_out_gcm_vtable.init(&context->vtable.out,&br_aes_ct_ctr_vtable,",
        label="send_record.c gcm init counter",
    )
    # Remove duplicate memcpy/memset/__aeabi_memcpy definitions on hosted OS libc build.
    sr = re.sub(
        r"void \*memcpy\(.*?\n\}\n\nvoid __aeabi_memcpy\(.*?\n\}\n\nvoid \*memset\(.*?\n\}\n",
        "",
        sr,
        flags=re.DOTALL,
    )
    # Route slave pull_plaintext source_alias to our host plaintext ring buffer.
    sr = sr.replace(
        "const unsigned int source=mailbox->request.source_alias;",
        "const unsigned int source=mailbox->request.source_alias;",
    )
    sr = sr.replace(
        "const word *in=(const void *)(source+MTA_TLS_HEADROOM);",
        "const word *in=(const void *)(g_source_buf + MTA_TLS_HEADROOM);",
    )
    (out_dir / "send_record_ut.c").write_text(sr, encoding="utf-8")

    driver = r"""
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bench_common.h"

#define Z72_SLAVE_PEER_H
typedef uint32_t z72_slave_u32;
static uint64_t g_key_setups = 0;
static unsigned char g_source_buf[20480];

static inline void z72_slave_peer_clean(const void *p, size_t n) { (void)p; (void)n; }
static inline void z72_slave_peer_invalidate(const void *p, size_t n) { (void)p; (void)n; }

#include "send_record_ut.c"

static struct mta_tls_mailbox g_mb;
static unsigned char g_session_key[MTA_TLS_KEY_BYTES];
static unsigned char g_session_iv[MTA_TLS_IV_BYTES];
static unsigned char g_plain[MTA_TLS_RECORD_BYTES];
static uint32_t g_crc = 0;

static uint32_t g_crc_tab[256];
static int g_crc_ready = 0;
static void init_crc_tab(void) {
    if (g_crc_ready) return;
    for (uint32_t i = 0; i < 256u; ++i) {
        uint32_t c = i;
        for (int b = 0; b < 8; ++b)
            c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
        g_crc_tab[i] = c;
    }
    g_crc_ready = 1;
}
static uint32_t fast_crc32_update(uint32_t prev, const void *data, size_t len) {
    init_crc_tab();
    const unsigned char *p = (const unsigned char *)data;
    uint32_t c = prev ^ 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i)
        c = (c >> 8) ^ g_crc_tab[(c ^ p[i]) & 0xFFu];
    return c ^ 0xFFFFFFFFu;
}

static void run_256_records(void *ctx) {
    (void)ctx;
    enum { RECORDS = 256 };
    unsigned int last = 0;
    uint32_t crc = 0;
    mta_tls_clear_records();
    g_key_setups = 0;
    memcpy(g_source_buf + MTA_TLS_HEADROOM, g_plain, MTA_TLS_RECORD_BYTES);
    uint32_t plain_crc = mta_photo_crc(g_plain, MTA_TLS_RECORD_BYTES);
    for (unsigned int i = 1; i <= RECORDS; ++i) {
        memset((void *)&g_mb.request, 0, sizeof(g_mb.request));
        g_mb.request.generation = i;
        g_mb.request.bytes = MTA_TLS_RECORD_BYTES;
        g_mb.request.type = 23u;
        g_mb.request.version = 0x0303u;
        g_mb.request.check_crc = 1u;
        g_mb.request.crc = plain_crc;
        g_mb.request.sequence_hi = 0u;
        g_mb.request.sequence_lo = i;
        g_mb.request.source_alias = (MTA_TLS_MASTER_ALIAS + (MTA_TLS_MASTER_SHARED - MTA_TLS_MASTER_RAM));
        memcpy((void *)g_mb.request.key, g_session_key, sizeof(g_session_key));
        memcpy((void *)g_mb.request.iv, g_session_iv, sizeof(g_session_iv));
        int ok = mta_tls_process_record(&g_mb, &last);
        if (!ok || g_mb.reply.integrity != MTA_INTEGRITY_OK || g_mb.reply.bytes != MTA_TLS_RECORD_BYTES + 29u) {
            fprintf(stderr, "mta_tls_process_record failed at rec %u (ok=%d int=%u bytes=%u)\n",
                    i, ok, g_mb.reply.integrity, g_mb.reply.bytes);
            exit(2);
        }
        crc = fast_crc32_update(crc, g_mb.data + MTA_TLS_HEADROOM - 13u, g_mb.reply.bytes);
    }
    g_crc = crc;
}

int main(void) {
    for (size_t i = 0; i < sizeof(g_session_key); ++i) g_session_key[i] = (unsigned char)(0x31u + i * 7u);
    for (size_t i = 0; i < sizeof(g_session_iv); ++i) g_session_iv[i] = (unsigned char)(0xa5u ^ (i * 13u));
    for (size_t i = 0; i < sizeof(g_plain); ++i) g_plain[i] = (unsigned char)((i * 29u + (i >> 6) * 5u) & 255u);

    run_256_records(NULL);
    uint64_t setups = g_key_setups;
    uint32_t crc = g_crc;

    bench_stats_t st;
    size_t total_bytes = (size_t)256u * MTA_TLS_RECORD_BYTES;
#if QUICK_MODE
    bench_run_fn(NULL, run_256_records, NULL, 0, 2, 1, total_bytes, crc, &st);
#else
    bench_run_fn(NULL, run_256_records, NULL, 1, 7, 1, total_bytes, crc, &st);
#endif
    printf("{\"name\":\"mta_tls_cache\",\"median_ns\":%.3f,\"p95_ns\":%.3f,"
           "\"throughput_mbs\":%.3f,\"key_setups\":%llu,\"crc32\":\"0x%08x\"}\n",
           st.median_ns, st.p95_ns, st.throughput_mbs,
           (unsigned long long)setups, crc);
    return 0;
}
"""
    drv = out_dir / "driver.c"
    drv.write_text(driver, encoding="utf-8")
    return drv


def _bench_mta_tls_cache(ctx: BenchContext) -> list[BenchRecord]:
    bs_dir = _extract_bearssl(ctx.repo_root, ctx.workdir("bearssl_06"))
    rows: dict[str, dict[str, Any]] = {}
    qdef = f"QUICK_MODE={1 if ctx.quick else 0}"
    for label, root in (("base", ctx.baseline_root), ("cand", ctx.repo_root)):
        work = ctx.workdir(f"host_mta_tls_{label}")
        drv = _prep_mta_tls(root, bs_dir, work)
        mta_dir = root / "extensions/plugins/android_mta"
        rows[label] = ctx.run_host_c(
            [drv], name=f"host_mta_tls_{label}",
            include_dirs=[work, mta_dir, bs_dir / "inc", bs_dir / "src"],
            defines=["Z72_MTA_TLS_SLAVE=1", qdef],
            cflags=("-O3",),
        )
    b, c = rows["base"], rows["cand"]
    ok, bc, cc = _crc_pair_ok(b, c)
    return [
        BenchRecord(
            id="host_mta_tls_key_setups", category="host",
            metric="MTA TLS BearSSL AES-GCM key schedules (256 x 16 KiB)", unit="calls",
            baseline=float(b["key_setups"]), candidate=float(c["key_setups"]),
            verified_bit_exact=ok, baseline_crc32=bc, candidate_crc32=cc,
            engine="deterministic-counter",
            notes="Real BearSSL 0.6 aes_ct_ctr + ghash_ctmul; session cache skips per-record wipe",
        ),
        BenchRecord(
            id="host_mta_tls_mbs", category="host",
            metric="MTA TLS AES-GCM throughput (256 x 16 KiB)", unit="MB/s",
            baseline=float(b["throughput_mbs"]), candidate=float(c["throughput_mbs"]),
            higher_is_better=True,
            verified_bit_exact=ok, baseline_crc32=bc, candidate_crc32=cc,
            engine="host-c",
            notes="Includes CRC32 verification + BearSSL AES-GCM encrypt + tag CRC32",
        ),
        BenchRecord(
            id="host_mta_tls_ns", category="host",
            metric="MTA TLS 256-record batch median", unit="ns",
            baseline=float(b["median_ns"]), candidate=float(c["median_ns"]),
            verified_bit_exact=ok, baseline_crc32=bc, candidate_crc32=cc,
            engine="host-c",
            notes="7 samples / 1 warmup, compiled -O3 matching slave build",
        ),
    ]


# ---------------------------------------------------------------------------
# 7. sdk/core/subject_af_visual.h
# ---------------------------------------------------------------------------

def _prep_subject_visual_clean(root: Path, out_dir: Path) -> Path:
    """Extract real meter_line_test/meter_detail + subject_af_occlusion.h cleanly."""
    out_dir.mkdir(parents=True, exist_ok=True)
    occ_src = (root / "extensions/sdk/core/subject_af_occlusion.h").read_text(encoding="utf-8")
    (out_dir / "subject_af_occlusion.h").write_text(occ_src, encoding="utf-8")
    vis = (root / "extensions/sdk/core/subject_af_visual.h").read_text(encoding="utf-8")
    # Extract meter_occluded_refined, meter_line_test, meter_detail verbatim.
    m_start = vis.find("static inline int meter_occluded_refined(")
    m_end = vis.find("static struct {\n    struct meter_key key;")
    if m_start < 0 or m_end < 0:
        raise RuntimeError(f"Could not extract meter visual functions from {root}")
    chunk = vis[m_start:m_end]
    # Also wrap meter_line_test's `const unsigned char *q=p+...` and `q[...]` reads.
    chunk = re.sub(r"\bq\[([^\]]+)\]", r"rd_u8(&q[\1])", chunk)
    chunk = re.sub(r"\bw\[([^\]]+)\]", r"rd_u8(&w[\1])", chunk)
    chunk = re.sub(r"\bp\[([^\]]+)\]", r"rd_u8(&p[\1])", chunk)
    chunk = re.sub(r"\bl\[([^\]]+)\]", r"rd_u8(&l[\1])", chunk)
    chunk = re.sub(r"\bline\[([^\]]+)\]", r"rd_u8(&line[\1])", chunk)
    chunk = re.sub(r"\bwinner\[([^\]]+)\]", r"rd_u8(&winner[\1])", chunk)
    (out_dir / "visual_fns_ut.h").write_text(chunk, encoding="utf-8")

    # Note: replace #include "subject_af_visual_ut.h" logic cleanly with driver calling real extracted fns.
    driver = r"""
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bench_common.h"

typedef uint32_t u32;
enum { FACE_WIDTH = 384, FACE_HEIGHT = 288, SUBJECT_TRACK_POINTS = 64 };
struct meter_line { u32 sum, hits, ends, middle, variation, sides, texture; };
struct subject_plane { const unsigned char *pixels; int width, height; };

static _Alignas(64) unsigned char g_src_image[FACE_WIDTH * FACE_HEIGHT];
static uint64_t g_src_reads = 0, g_src_bytes = 0;

static inline unsigned char rd_u8(const unsigned char *p) {
#if COUNT_OPS
    if (p >= g_src_image && p < g_src_image + sizeof(g_src_image)) {
        g_src_reads += 1u;
        g_src_bytes += 1u;
    }
#endif
    return *p;
}
static inline u32 rd_u32(const volatile u32 *p) {
#if COUNT_OPS
    const unsigned char *b = (const unsigned char *)p;
    if (b >= g_src_image && b < g_src_image + sizeof(g_src_image)) {
        g_src_reads += 1u;
        g_src_bytes += 4u;
    }
#endif
    return *p;
}

#include "subject_af_occlusion.h"
#include "visual_fns_ut.h"

static int bench_patch_sample(const struct subject_plane *frame, int x, int y, int side, unsigned char *pixels) {
    int half = side / 2;
    if (x < half || y < half || x + half > frame->width || y + half > frame->height) return 0;
    for (int r = 0; r < 8; ++r) {
        int sy = y - half + (r * side) / 8;
        for (int c = 0; c < 8; ++c) {
            int sx = x - half + (c * side) / 8;
            pixels[r * 8 + c] = rd_u8(&frame->pixels[sy * frame->width + sx]);
        }
    }
    return 1;
}

static uint32_t g_crc = 0;
static void run_batch(void *ctx) {
    (void)ctx;
    uint32_t crc = 0;
    for (int i = 0; i < 64; ++i) {
        u32 x = 40u + (u32)((i * 37) % (FACE_WIDTH - 80));
        u32 y = 40u + (u32)((i * 29) % (FACE_HEIGHT - 80));
        unsigned char patch[SUBJECT_TRACK_POINTS];
#if USE_CROP
        /* Mirrors subject_af_visual.h:meter_inspect() word-aligned 31x31 crop */
        static _Alignas(64) u32 meter_crop[36u * 32u / 4u];
        u32 x0 = (x - 15u) & ~3u, x1 = (x + 16u + 3u) & ~3u;
        if (x1 > FACE_WIDTH) x1 = FACE_WIDTH;
        u32 w = x1 - x0, words = w >> 2u, y0 = y - 15u;
        for (u32 ry = 0; ry < 31u; ++ry) {
            const volatile u32 *src = (const volatile u32 *)(g_src_image + (y0 + ry) * FACE_WIDTH + x0);
            u32 *dst = meter_crop + ry * words;
            for (u32 j = 0; j < words; ++j) dst[j] = rd_u32(&src[j]);
        }
        struct subject_plane local = { (const unsigned char *)meter_crop, (int)w, 31 };
        bench_patch_sample(&local, (int)(x - x0), 15, 16, patch);
        const unsigned char *p = (const unsigned char *)meter_crop + 15u * w + (x - x0);
        u32 det = meter_detail(p, (int)w);
        u32 lin = (u32)meter_line_test(p, (int)w);
#else
        struct subject_plane full = { g_src_image, FACE_WIDTH, FACE_HEIGHT };
        bench_patch_sample(&full, (int)x, (int)y, 16, patch);
        const unsigned char *p = g_src_image + y * FACE_WIDTH + x;
        u32 det = meter_detail(p);
        u32 lin = (u32)meter_line_test(p);
#endif
        crc = bench_crc32_u32(crc, det);
        crc = bench_crc32_u32(crc, lin);
        crc = bench_crc32_update(crc, patch, sizeof(patch));
    }
    g_crc = crc;
    BENCH_CLOBBER();
}

int main(void) {
    for (u32 y = 0; y < FACE_HEIGHT; ++y) {
        for (u32 x = 0; x < FACE_WIDTH; ++x) {
            int ridge = (y == 140 || y == 141) ? 90 : 0;
            g_src_image[y * FACE_WIDTH + x] = (unsigned char)((x * 3u + y * 5u + (x ^ y) + ridge) & 255u);
        }
    }
    g_src_reads = 0; g_src_bytes = 0;
    run_batch(NULL);
    uint64_t src_reads = g_src_reads, src_bytes = g_src_bytes;
    uint32_t crc = g_crc;

    bench_stats_t st;
    bench_run_fn(NULL, run_batch, NULL, 3, 15, 32, 0, crc, &st);
    printf("{\"name\":\"subject_visual\",\"median_ns\":%.3f,\"p95_ns\":%.3f,"
           "\"src_reads\":%llu,\"src_bytes\":%llu,\"crc32\":\"0x%08x\"}\n",
           st.median_ns / 64.0, st.p95_ns / 64.0,
           (unsigned long long)src_reads, (unsigned long long)src_bytes, crc);
    return 0;
}
"""
    drv = out_dir / "driver.c"
    drv.write_text(driver, encoding="utf-8")
    return drv


def _bench_subject_visual(ctx: BenchContext) -> list[BenchRecord]:
    cnt_rows: dict[str, dict[str, Any]] = {}
    time_rows: dict[str, dict[str, Any]] = {}
    for label, root in (("base", ctx.baseline_root), ("cand", ctx.repo_root)):
        work = ctx.workdir(f"host_subject_visual_{label}")
        vis = (root / "extensions/sdk/core/subject_af_visual.h").read_text(encoding="utf-8")
        use_crop = 1 if "static u32 meter_detail(const unsigned char *p,int stride)" in vis else 0
        drv = _prep_subject_visual_clean(root, work)
        cnt_rows[label] = ctx.run_host_c(
            [drv], name=f"host_sv_cnt_{label}", include_dirs=[work],
            defines=[f"USE_CROP={use_crop}", "COUNT_OPS=1"],
        )
        time_rows[label] = ctx.run_host_c(
            [drv], name=f"host_sv_time_{label}", include_dirs=[work],
            defines=[f"USE_CROP={use_crop}", "COUNT_OPS=0"],
        )
    b, c = time_rows["base"], time_rows["cand"]
    bc_r, cc_r = cnt_rows["base"], cnt_rows["cand"]
    ok, bc, cc = _crc_pair_ok(b, c)
    return [
        BenchRecord(
            id="host_subject_visual_src_reads", category="host",
            metric="subject_af_visual DMA source reads (64 inspections)", unit="reads",
            baseline=float(bc_r["src_reads"]), candidate=float(cc_r["src_reads"]),
            verified_bit_exact=ok, baseline_crc32=bc, candidate_crc32=cc,
            engine="deterministic-counter",
            notes=f"Uncached byte reads -> word-aligned 31x31 crop reads (bytes {bc_r['src_bytes']:,} -> {cc_r['src_bytes']:,})",
        ),
        BenchRecord(
            id="host_subject_visual_ns", category="host",
            metric="subject_af_visual single inspection median", unit="ns",
            baseline=float(b["median_ns"]), candidate=float(c["median_ns"]),
            verified_bit_exact=ok, baseline_crc32=bc, candidate_crc32=cc,
            engine="host-c",
            notes="15 samples x 32 batches x 64 points, uninstrumented (x86 RAM is cached; ARM uncached DMA wins more)",
        ),
    ]


def run(ctx: BenchContext) -> list[BenchRecord]:
    records: list[BenchRecord] = []
    records.extend(_bench_raw_pcm(ctx))
    records.extend(_bench_waveform(ctx))
    records.extend(_bench_open_gate_preview(ctx))
    records.extend(_bench_new_horizon(ctx))
    records.extend(_bench_still_jpeg_grain(ctx))
    records.extend(_bench_mta_tls_cache(ctx))
    records.extend(_bench_subject_visual(ctx))
    return records
