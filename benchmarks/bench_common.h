/* SPDX-License-Identifier: MIT */
/* Portable header-only host C microbenchmark harness.
 *
 * Provides monotonic nanosecond timing (CLOCK_MONOTONIC_RAW on Linux,
 * QueryPerformanceCounter on Windows), warmup + repeated sampling,
 * anti-DCE barriers, IEEE CRC32 (bit-exact with bench_abi.h), quantile
 * statistics (min/median/p95/IQR/max/mean, MB/s), and single-line JSON output.
 */
#ifndef Z72_BENCH_COMMON_H
#define Z72_BENCH_COMMON_H

#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE) && !defined(_GNU_SOURCE)
#define _POSIX_C_SOURCE 199309L
#endif

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <intrin.h>
#elif defined(__APPLE__)
#include <mach/mach_time.h>
#else
#include <time.h>
#endif

#define BENCH_DEFAULT_WARMUP  3
#define BENCH_DEFAULT_SAMPLES 15

#if defined(__GNUC__) || defined(__clang__)
#define BENCH_NOINLINE  __attribute__((noinline))
#define BENCH_CLOBBER() __asm__ volatile("" ::: "memory")
#define BENCH_SINK(x)   __asm__ volatile("" : : "g"(x) : "memory")
#elif defined(_MSC_VER)
#define BENCH_NOINLINE  __declspec(noinline)
#define BENCH_CLOBBER() _ReadWriteBarrier()
static inline void bench_sink_msvc_(const void *p)
{
    volatile const void *volatile sink = p;
    (void)sink;
}
#define BENCH_SINK(x)   bench_sink_msvc_(&(x))
#else
#define BENCH_NOINLINE
#define BENCH_CLOBBER() do { } while (0)
#define BENCH_SINK(x)   do { volatile uintptr_t _bs = (uintptr_t)(x); (void)_bs; } while (0)
#endif

static inline uint64_t bench_now_ns(void)
{
#if defined(_WIN32)
    static LARGE_INTEGER freq = {0};
    LARGE_INTEGER now;
    if (freq.QuadPart == 0) {
        QueryPerformanceFrequency(&freq);
    }
    QueryPerformanceCounter(&now);
    /* Split integer/remainder to avoid overflow on long uptimes. */
    uint64_t q = (uint64_t)now.QuadPart;
    uint64_t f = (uint64_t)freq.QuadPart;
    return (q / f) * 1000000000ULL + ((q % f) * 1000000000ULL) / f;
#elif defined(__APPLE__)
    static mach_timebase_info_data_t tb = {0, 0};
    if (tb.denom == 0) {
        mach_timebase_info(&tb);
    }
    uint64_t t = mach_absolute_time();
    return (t / tb.denom) * tb.numer + ((t % tb.denom) * tb.numer) / tb.denom;
#elif defined(CLOCK_MONOTONIC_RAW)
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
#endif
}

/* Branchless IEEE 802.3 CRC32 (matches bench_abi.h and Python zlib.crc32). */
static inline uint32_t bench_crc32_update(uint32_t prev, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t c = prev ^ 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        c ^= (uint32_t)p[i];
        for (int b = 0; b < 8; ++b) {
            uint32_t mask = 0u - (c & 1u);
            c = (c >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return c ^ 0xFFFFFFFFu;
}

static inline uint32_t bench_crc32(const void *data, size_t len)
{
    return bench_crc32_update(0u, data, len);
}

static inline uint32_t bench_crc32_u32(uint32_t prev, uint32_t value)
{
    uint8_t buf[4];
    buf[0] = (uint8_t)(value & 0xFFu);
    buf[1] = (uint8_t)((value >> 8) & 0xFFu);
    buf[2] = (uint8_t)((value >> 16) & 0xFFu);
    buf[3] = (uint8_t)((value >> 24) & 0xFFu);
    return bench_crc32_update(prev, buf, 4u);
}

typedef struct bench_stats {
    int samples;
    int warmup;
    int iters_per_sample;
    size_t bytes_per_iter;
    double min_ns;
    double median_ns;
    double p95_ns;
    double iqr_ns;
    double max_ns;
    double mean_ns;
    double throughput_mbs; /* decimal MB/s (1e6 bytes/s) computed from median_ns */
    uint32_t crc32;
} bench_stats_t;

static inline int bench_cmp_double_(const void *a, const void *b)
{
    double da = *(const double *)a;
    double db = *(const double *)b;
    return (da > db) - (da < db);
}

static inline double bench_percentile_(const double *sorted, int n, double q)
{
    if (n <= 0) {
        return 0.0;
    }
    if (n == 1) {
        return sorted[0];
    }
    double pos = q * (double)(n - 1);
    int lo = (int)pos;
    int hi = lo + 1 < n ? lo + 1 : lo;
    double frac = pos - (double)lo;
    return sorted[lo] * (1.0 - frac) + sorted[hi] * frac;
}

static inline void bench_compute_stats(
    const double *samples_ns,
    int n,
    int warmup,
    int iters_per_sample,
    size_t bytes_per_iter,
    uint32_t crc32,
    bench_stats_t *out)
{
    memset(out, 0, sizeof(*out));
    out->samples = n;
    out->warmup = warmup;
    out->iters_per_sample = iters_per_sample;
    out->bytes_per_iter = bytes_per_iter;
    out->crc32 = crc32;
    if (n <= 0) {
        return;
    }

    double stack_buf[256];
    double *sorted = n <= 256 ? stack_buf : (double *)malloc((size_t)n * sizeof(double));
    if (!sorted) {
        fprintf(stderr, "bench_common: out of memory\n");
        abort();
    }
    double sum = 0.0;
    for (int i = 0; i < n; ++i) {
        sorted[i] = samples_ns[i];
        sum += samples_ns[i];
    }
    qsort(sorted, (size_t)n, sizeof(double), bench_cmp_double_);

    out->min_ns = sorted[0];
    out->max_ns = sorted[n - 1];
    out->mean_ns = sum / (double)n;
    out->median_ns = bench_percentile_(sorted, n, 0.50);
    out->p95_ns = bench_percentile_(sorted, n, 0.95);
    out->iqr_ns = bench_percentile_(sorted, n, 0.75) - bench_percentile_(sorted, n, 0.25);
    if (bytes_per_iter > 0 && out->median_ns > 0.0) {
        out->throughput_mbs = ((double)bytes_per_iter * 1000.0) / out->median_ns;
    }

    if (sorted != stack_buf) {
        free(sorted);
    }
}

static inline void bench_print_json_str_(FILE *fp, const char *s)
{
    fputc('"', fp);
    for (const unsigned char *p = (const unsigned char *)s; *p; ++p) {
        switch (*p) {
        case '"':  fputs("\\\"", fp); break;
        case '\\': fputs("\\\\", fp); break;
        case '\b': fputs("\\b", fp); break;
        case '\f': fputs("\\f", fp); break;
        case '\n': fputs("\\n", fp); break;
        case '\r': fputs("\\r", fp); break;
        case '\t': fputs("\\t", fp); break;
        default:
            if (*p < 0x20u) {
                fprintf(fp, "\\u%04x", (unsigned)*p);
            } else {
                fputc((int)*p, fp);
            }
            break;
        }
    }
    fputc('"', fp);
}

static inline void bench_emit_json(const char *name, const bench_stats_t *s)
{
    fputs("{\"name\":", stdout);
    bench_print_json_str_(stdout, name ? name : "");
    fprintf(
        stdout,
        ",\"samples\":%d,\"warmup\":%d,\"iters\":%d,\"bytes_per_iter\":%zu"
        ",\"min_ns\":%.3f,\"median_ns\":%.3f,\"p95_ns\":%.3f,\"iqr_ns\":%.3f"
        ",\"max_ns\":%.3f,\"mean_ns\":%.3f,\"throughput_mbs\":%.3f"
        ",\"crc32\":\"0x%08x\"}\n",
        s->samples,
        s->warmup,
        s->iters_per_sample,
        s->bytes_per_iter,
        s->min_ns,
        s->median_ns,
        s->p95_ns,
        s->iqr_ns,
        s->max_ns,
        s->mean_ns,
        s->throughput_mbs,
        s->crc32);
    fflush(stdout);
}

typedef void (*bench_fn_t)(void *ctx);

static inline void bench_run_fn(
    const char *name,
    bench_fn_t fn,
    void *ctx,
    int warmup,
    int samples,
    int iters_per_sample,
    size_t bytes_per_iter,
    uint32_t crc32,
    bench_stats_t *out)
{
    if (warmup < 0) {
        warmup = BENCH_DEFAULT_WARMUP;
    }
    if (samples <= 0) {
        samples = BENCH_DEFAULT_SAMPLES;
    }
    if (iters_per_sample <= 0) {
        iters_per_sample = 1;
    }

    for (int w = 0; w < warmup; ++w) {
        for (int i = 0; i < iters_per_sample; ++i) {
            BENCH_CLOBBER();
            fn(ctx);
            BENCH_CLOBBER();
        }
    }

    double stack_buf[256];
    double *timings = samples <= 256 ? stack_buf : (double *)malloc((size_t)samples * sizeof(double));
    if (!timings) {
        fprintf(stderr, "bench_common: out of memory\n");
        abort();
    }

    for (int s = 0; s < samples; ++s) {
        uint64_t t0 = bench_now_ns();
        for (int i = 0; i < iters_per_sample; ++i) {
            BENCH_CLOBBER();
            fn(ctx);
            BENCH_CLOBBER();
        }
        uint64_t t1 = bench_now_ns();
        timings[s] = (double)(t1 - t0) / (double)iters_per_sample;
    }

    bench_stats_t local;
    bench_stats_t *dst = out ? out : &local;
    bench_compute_stats(timings, samples, warmup, iters_per_sample, bytes_per_iter, crc32, dst);
    if (name) {
        bench_emit_json(name, dst);
    }

    if (timings != stack_buf) {
        free(timings);
    }
}

#endif /* Z72_BENCH_COMMON_H */
