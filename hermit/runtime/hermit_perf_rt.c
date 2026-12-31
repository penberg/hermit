/*
 * Benchmarking runtime for `hermit perf`.
 *
 * Linked only into ephemeral benchmark binaries compiled by `hermit perf`;
 * normal `hermit build` binaries never link this file.
 *
 * Architecture:
 *   - Phase 0 (PROBE): runs 1 iteration with allocation tracking enabled so
 *     exact `allocs/op` and `bytes/op` are captured without polluting timed
 *     samples, and produces an initial timing estimate.
 *   - Phase 1 (WARMUP): ramps batch size toward ~200 us per batch to amortize
 *     clock/counter reads to <0.1% while warming CPU frequency and caches.
 *   - Phase 2 (MEASURE): collects up to 200 batches (recording picoseconds/op
 *     per batch plus optional Linux perf_event hardware instruction/cycle
 *     counters) and emits structured `@HERMIT_PERF_*` records on stdout.
 */

#if defined(__linux__)
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#endif

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#if defined(__linux__)
#include <linux/perf_event.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#endif

#define PERF_MAX_SAMPLES 200
#define PERF_MIN_SAMPLES 20
#define PERF_TARGET_BATCH_NS 200000ULL
#define PERF_PAUSE_TARGET_NS 500000ULL
#define PERF_MAX_BATCH_ITERS 10000000ULL
#define PERF_HIST_BINS 7
#define PERF_EXPORT_SAMPLES 64

typedef enum {
  PERF_PHASE_IDLE = 0,
  PERF_PHASE_PROBE = 1,
  PERF_PHASE_WARMUP = 2,
  PERF_PHASE_MEASURE = 3,
  PERF_PHASE_DONE = 4,
} perf_phase_t;

/* Allocation tracking (enabled only during the 1-iteration probe pass). */
static int g_track_allocs = 0;
static int g_saved_track_allocs = 0;
static uint64_t g_alloc_count = 0;
static uint64_t g_alloc_bytes = 0;

/* Current benchmark state. */
static perf_phase_t g_phase = PERF_PHASE_IDLE;
static uint64_t g_warmup_ns = 100000000ULL;
static uint64_t g_measure_ns = 400000000ULL;
static uint64_t g_phase_start_ns = 0;
static uint64_t g_batch_start_ns = 0;
static uint64_t g_batch_iters = 1;
static uint64_t g_warmup_batches = 0;

static int g_paused = 0;
static int g_used_pause = 0;
static uint64_t g_pause_start_ns = 0;
static uint64_t g_batch_paused_ns = 0;

static uint64_t g_probe_allocs = 0;
static uint64_t g_probe_bytes = 0;
static uint64_t g_user_bytes = 0;
static uint64_t g_user_items = 0;

static uint64_t g_samples_ps[PERF_MAX_SAMPLES];
static size_t g_sample_count = 0;
static uint64_t g_total_iters = 0;
static uint64_t g_total_insns = 0;
static uint64_t g_total_cycles = 0;

/* Hardware performance counters (Linux perf_event_open). */
static int g_hw_init = 0;
static int g_hw_avail = 0;
static int g_fd_insns = -1;
static int g_fd_cycles = -1;

static uint64_t perf_now_ns(void) {
  struct timespec ts;
#if defined(__linux__) && defined(CLOCK_MONOTONIC_RAW)
  if (clock_gettime(CLOCK_MONOTONIC_RAW, &ts) == 0) {
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
  }
#elif defined(__APPLE__) && defined(CLOCK_UPTIME_RAW)
  if (clock_gettime(CLOCK_UPTIME_RAW, &ts) == 0) {
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
  }
#endif
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void perf_hw_init_once(void) {
  if (g_hw_init) {
    return;
  }
  g_hw_init = 1;
#if defined(__linux__) && defined(SYS_perf_event_open)
  struct perf_event_attr pe;
  memset(&pe, 0, sizeof(pe));
  pe.type = PERF_TYPE_HARDWARE;
  pe.size = sizeof(pe);
  pe.disabled = 1;
  pe.exclude_kernel = 1;
  pe.exclude_hv = 1;

  pe.config = PERF_COUNT_HW_INSTRUCTIONS;
  g_fd_insns = (int)syscall(SYS_perf_event_open, &pe, 0, -1, -1, 0);

  pe.config = PERF_COUNT_HW_CPU_CYCLES;
  g_fd_cycles = (int)syscall(SYS_perf_event_open, &pe, 0, -1, -1, 0);

  if (g_fd_insns >= 0) {
    g_hw_avail = 1;
  } else if (g_fd_cycles >= 0) {
    close(g_fd_cycles);
    g_fd_cycles = -1;
  }
#endif
}

static void perf_hw_start(void) {
#if defined(__linux__)
  if (!g_hw_avail) {
    return;
  }
  if (g_fd_insns >= 0) {
    ioctl(g_fd_insns, PERF_EVENT_IOC_RESET, 0);
    ioctl(g_fd_insns, PERF_EVENT_IOC_ENABLE, 0);
  }
  if (g_fd_cycles >= 0) {
    ioctl(g_fd_cycles, PERF_EVENT_IOC_RESET, 0);
    ioctl(g_fd_cycles, PERF_EVENT_IOC_ENABLE, 0);
  }
#endif
}

static void perf_hw_pause(void) {
#if defined(__linux__)
  if (!g_hw_avail) {
    return;
  }
  if (g_fd_insns >= 0) {
    ioctl(g_fd_insns, PERF_EVENT_IOC_DISABLE, 0);
  }
  if (g_fd_cycles >= 0) {
    ioctl(g_fd_cycles, PERF_EVENT_IOC_DISABLE, 0);
  }
#endif
}

static void perf_hw_resume(void) {
#if defined(__linux__)
  if (!g_hw_avail) {
    return;
  }
  if (g_fd_insns >= 0) {
    ioctl(g_fd_insns, PERF_EVENT_IOC_ENABLE, 0);
  }
  if (g_fd_cycles >= 0) {
    ioctl(g_fd_cycles, PERF_EVENT_IOC_ENABLE, 0);
  }
#endif
}

static void perf_hw_stop(uint64_t *insns_out, uint64_t *cycles_out) {
  *insns_out = 0;
  *cycles_out = 0;
#if defined(__linux__)
  if (!g_hw_avail) {
    return;
  }
  if (g_fd_insns >= 0) {
    ioctl(g_fd_insns, PERF_EVENT_IOC_DISABLE, 0);
    uint64_t v = 0;
    if (read(g_fd_insns, &v, sizeof(v)) == (ssize_t)sizeof(v)) {
      *insns_out = v;
    }
  }
  if (g_fd_cycles >= 0) {
    ioctl(g_fd_cycles, PERF_EVENT_IOC_DISABLE, 0);
    uint64_t v = 0;
    if (read(g_fd_cycles, &v, sizeof(v)) == (ssize_t)sizeof(v)) {
      *cycles_out = v;
    }
  }
#endif
}

/* Instrumented allocator wrappers used in perf LLVM codegen mode. */
void *hermit_perf_malloc(size_t n) {
  if (__builtin_expect(g_track_allocs, 0)) {
    g_alloc_count += 1;
    g_alloc_bytes += (uint64_t)n;
  }
  return malloc(n);
}

void *hermit_perf_aligned_alloc(size_t align, size_t n) {
  if (__builtin_expect(g_track_allocs, 0)) {
    g_alloc_count += 1;
    g_alloc_bytes += (uint64_t)n;
  }
  return aligned_alloc(align, n);
}

void *hermit_perf_realloc(void *ptr, size_t n) {
  if (__builtin_expect(g_track_allocs, 0) && n > 0) {
    g_alloc_count += 1;
    g_alloc_bytes += (uint64_t)n;
  }
  return realloc(ptr, n);
}

void hermit_perf_free(void *ptr) {
  free(ptr);
}

void hermit_perf_set_bytes(uint64_t n) {
  g_user_bytes = n;
}

void hermit_perf_set_items(uint64_t n) {
  g_user_items = n;
}

uint64_t hermit_perf_pause_begin(void) {
  if (g_paused) {
    return 0;
  }
  if (g_phase == PERF_PHASE_MEASURE) {
    perf_hw_pause();
  }
  g_pause_start_ns = perf_now_ns();
  g_saved_track_allocs = g_track_allocs;
  g_track_allocs = 0;
  g_paused = 1;
  g_used_pause = 1;
  return 1;
}

void hermit_perf_pause_end(uint64_t token) {
  (void)token;
  if (!g_paused) {
    return;
  }
  uint64_t now = perf_now_ns();
  if (now > g_pause_start_ns) {
    g_batch_paused_ns += (now - g_pause_start_ns);
  }
  g_track_allocs = g_saved_track_allocs;
  g_paused = 0;
  if (g_phase == PERF_PHASE_MEASURE) {
    perf_hw_resume();
  }
}

static uint64_t clamp_batch(uint64_t k) {
  uint64_t cap = g_used_pause ? 64ULL : PERF_MAX_BATCH_ITERS;
  if (k < 1) {
    return 1;
  }
  if (k > cap) {
    return cap;
  }
  return k;
}

uint64_t hermit_perf_next_batch(void) {
  if (g_phase == PERF_PHASE_IDLE) {
    /* Start 1-iteration allocation + rough timing probe. */
    g_phase = PERF_PHASE_PROBE;
    g_alloc_count = 0;
    g_alloc_bytes = 0;
    g_track_allocs = 1;
    g_paused = 0;
    g_used_pause = 0;
    g_batch_paused_ns = 0;
    g_batch_iters = 1;
    g_batch_start_ns = perf_now_ns();
    return 1;
  }

  if (g_phase == PERF_PHASE_PROBE) {
    uint64_t now = perf_now_ns();
    g_track_allocs = 0;
    g_probe_allocs = g_alloc_count;
    g_probe_bytes = g_alloc_bytes;

    uint64_t elapsed = (now > g_batch_start_ns) ? (now - g_batch_start_ns) : 0;
    uint64_t eff = (elapsed > g_batch_paused_ns) ? (elapsed - g_batch_paused_ns) : 1;
    uint64_t target = g_used_pause ? PERF_PAUSE_TARGET_NS : PERF_TARGET_BATCH_NS;
    uint64_t next_k = clamp_batch(target / eff);

    g_warmup_batches = 0;
    g_batch_iters = next_k;
    g_batch_paused_ns = 0;

    if (g_warmup_ns == 0) {
      g_phase = PERF_PHASE_MEASURE;
      g_phase_start_ns = perf_now_ns();
      perf_hw_start();
      g_batch_start_ns = perf_now_ns();
      return g_batch_iters;
    }

    g_phase = PERF_PHASE_WARMUP;
    g_phase_start_ns = perf_now_ns();
    g_batch_start_ns = g_phase_start_ns;
    return g_batch_iters;
  }

  if (g_phase == PERF_PHASE_WARMUP) {
    uint64_t now = perf_now_ns();
    uint64_t elapsed = (now > g_batch_start_ns) ? (now - g_batch_start_ns) : 0;
    uint64_t eff = (elapsed > g_batch_paused_ns) ? (elapsed - g_batch_paused_ns) : 0;
    g_warmup_batches += 1;

    uint64_t target = g_used_pause ? PERF_PAUSE_TARGET_NS : PERF_TARGET_BATCH_NS;
    if (eff == 0) {
      g_batch_iters = clamp_batch(g_batch_iters * 8);
    } else if (eff < target / 2) {
      uint64_t scaled = (uint64_t)(((__uint128_t)g_batch_iters * target) / eff);
      if (scaled <= g_batch_iters) {
        scaled = g_batch_iters * 2;
      }
      g_batch_iters = clamp_batch(scaled);
    } else if (eff > target * 4 && g_batch_iters > 1) {
      g_batch_iters = clamp_batch(g_batch_iters / 2);
    }

    uint64_t w_elapsed = (now > g_phase_start_ns) ? (now - g_phase_start_ns) : 0;
    if (w_elapsed >= g_warmup_ns && (g_warmup_batches >= 2 || eff >= g_warmup_ns)) {
      g_phase = PERF_PHASE_MEASURE;
      g_sample_count = 0;
      g_total_iters = 0;
      g_total_insns = 0;
      g_total_cycles = 0;
      g_batch_paused_ns = 0;
      g_phase_start_ns = perf_now_ns();
      perf_hw_start();
      g_batch_start_ns = perf_now_ns();
      return g_batch_iters;
    }

    g_batch_paused_ns = 0;
    g_batch_start_ns = perf_now_ns();
    return g_batch_iters;
  }

  if (g_phase == PERF_PHASE_MEASURE) {
    uint64_t d_insns = 0;
    uint64_t d_cycles = 0;
    perf_hw_stop(&d_insns, &d_cycles);
    uint64_t now = perf_now_ns();

    uint64_t elapsed = (now > g_batch_start_ns) ? (now - g_batch_start_ns) : 0;
    uint64_t eff = (elapsed > g_batch_paused_ns) ? (elapsed - g_batch_paused_ns) : 0;
    uint64_t ps_per_op = (uint64_t)(((__uint128_t)eff * 1000ULL) / g_batch_iters);

    if (g_sample_count < PERF_MAX_SAMPLES) {
      g_samples_ps[g_sample_count++] = ps_per_op;
    }
    g_total_iters += g_batch_iters;
    g_total_insns += d_insns;
    g_total_cycles += d_cycles;

    uint64_t m_elapsed = (now > g_phase_start_ns) ? (now - g_phase_start_ns) : 0;
    int done = 0;
    if (g_sample_count >= PERF_MAX_SAMPLES) {
      done = 1;
    } else if (g_sample_count >= PERF_MIN_SAMPLES && m_elapsed >= g_measure_ns) {
      done = 1;
    } else if (g_sample_count >= 3 && m_elapsed >= g_measure_ns * 2) {
      done = 1;
    }

    if (done) {
      g_phase = PERF_PHASE_DONE;
      return 0;
    }

    g_batch_paused_ns = 0;
    perf_hw_start();
    g_batch_start_ns = perf_now_ns();
    return g_batch_iters;
  }

  return 0;
}

static int cmp_u64(const void *a, const void *b) {
  uint64_t va = *(const uint64_t *)a;
  uint64_t vb = *(const uint64_t *)b;
  if (va < vb) return -1;
  if (va > vb) return 1;
  return 0;
}

static uint64_t percentile_sorted(const uint64_t *arr, size_t n, size_t num, size_t den) {
  if (n == 0) return 0;
  if (n == 1) return arr[0];
  size_t idx = ((n - 1) * num + (den / 2)) / den;
  if (idx >= n) idx = n - 1;
  return arr[idx];
}

void hermit_perf_emit_meta(void) {
  perf_hw_init_once();
  const char *os = "other";
#if defined(__linux__)
  os = "linux";
#elif defined(__APPLE__)
  os = "darwin";
#endif
  const char *arch = "unknown";
#if defined(__x86_64__) || defined(_M_X64)
  arch = "x86_64";
#elif defined(__aarch64__) || defined(_M_ARM64)
  arch = "aarch64";
#elif defined(__riscv)
  arch = "riscv64";
#endif
  printf("@HERMIT_PERF_META\t%s\t%s\t%d\n", os, arch, g_hw_avail);
  fflush(stdout);
}

void hermit_perf_run(
  const uint8_t *suite_ptr, uint64_t suite_len,
  const uint8_t *name_ptr, uint64_t name_len,
  void (*bench_fn)(void),
  uint64_t warmup_ms,
  uint64_t measure_ms
) {
  perf_hw_init_once();

  g_phase = PERF_PHASE_IDLE;
  g_warmup_ns = warmup_ms * 1000000ULL;
  g_measure_ns = measure_ms * 1000000ULL;
  g_batch_iters = 1;
  g_warmup_batches = 0;
  g_paused = 0;
  g_used_pause = 0;
  g_batch_paused_ns = 0;
  g_probe_allocs = 0;
  g_probe_bytes = 0;
  g_user_bytes = 0;
  g_user_items = 0;
  g_sample_count = 0;
  g_total_iters = 0;
  g_total_insns = 0;
  g_total_cycles = 0;
  g_track_allocs = 0;

  bench_fn();
  g_track_allocs = 0;

  if (g_sample_count == 0) {
    /* Benchmark finished without calling b.step() or stopped during probe. */
    g_samples_ps[0] = 0;
    g_sample_count = 1;
  }

  qsort(g_samples_ps, g_sample_count, sizeof(uint64_t), cmp_u64);

  uint64_t min_ps = g_samples_ps[0];
  uint64_t max_ps = g_samples_ps[g_sample_count - 1];
  uint64_t p50_ps = percentile_sorted(g_samples_ps, g_sample_count, 50, 100);
  uint64_t p75_ps = percentile_sorted(g_samples_ps, g_sample_count, 75, 100);
  uint64_t p99_ps = percentile_sorted(g_samples_ps, g_sample_count, 99, 100);

  __uint128_t sum = 0;
  for (size_t i = 0; i < g_sample_count; i++) {
    sum += g_samples_ps[i];
  }
  uint64_t mean_ps = (uint64_t)(sum / g_sample_count);

  /* Build 7-bin distribution histogram over [min_ps, p99_ps]. */
  uint32_t hist[PERF_HIST_BINS];
  memset(hist, 0, sizeof(hist));
  uint64_t span = (p99_ps > min_ps) ? (p99_ps - min_ps) : 0;
  for (size_t i = 0; i < g_sample_count; i++) {
    uint64_t v = g_samples_ps[i];
    if (v > p99_ps) {
      continue;
    }
    size_t bin = PERF_HIST_BINS / 2;
    if (span > 0) {
      bin = (size_t)(((__uint128_t)(v - min_ps) * (PERF_HIST_BINS - 1)) / span);
      if (bin >= PERF_HIST_BINS) {
        bin = PERF_HIST_BINS - 1;
      }
    }
    hist[bin] += 1;
  }

  uint64_t insns_x100 = 0;
  uint64_t cycles_x100 = 0;
  if (g_hw_avail && g_total_iters > 0) {
    insns_x100 = (uint64_t)(((__uint128_t)g_total_insns * 100ULL) / g_total_iters);
    cycles_x100 = (uint64_t)(((__uint128_t)g_total_cycles * 100ULL) / g_total_iters);
  }

  int warn_dce = 0;
  if (g_total_iters > 0 && p50_ps < 350) {
    if (!g_hw_avail || insns_x100 <= 400) {
      warn_dce = 1;
    }
  }

  fputs("@HERMIT_PERF_RESULT\t", stdout);
  if (suite_len > 0 && suite_ptr != NULL) {
    fwrite(suite_ptr, 1, (size_t)suite_len, stdout);
  }
  fputc('\t', stdout);
  if (name_len > 0 && name_ptr != NULL) {
    fwrite(name_ptr, 1, (size_t)name_len, stdout);
  }
  printf(
    "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64
    "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64
    "\t%d\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%zu"
    "\t%" PRIu32 ",%" PRIu32 ",%" PRIu32 ",%" PRIu32 ",%" PRIu32 ",%" PRIu32 ",%" PRIu32
    "\t%d\n",
    p50_ps, p75_ps, p99_ps, min_ps, max_ps, mean_ps,
    g_user_bytes, g_user_items, g_probe_allocs, g_probe_bytes,
    g_hw_avail, insns_x100, cycles_x100, g_total_iters, g_sample_count,
    hist[0], hist[1], hist[2], hist[3], hist[4], hist[5], hist[6],
    warn_dce
  );

  /* Emit up to PERF_EXPORT_SAMPLES evenly-spaced sorted samples for comparison stats. */
  fputs("@HERMIT_PERF_SAMPLES\t", stdout);
  size_t out_n = g_sample_count < PERF_EXPORT_SAMPLES ? g_sample_count : PERF_EXPORT_SAMPLES;
  for (size_t i = 0; i < out_n; i++) {
    size_t idx = (out_n <= 1) ? 0 : (i * (g_sample_count - 1)) / (out_n - 1);
    if (i > 0) fputc(',', stdout);
    printf("%" PRIu64, g_samples_ps[idx]);
  }
  fputc('\n', stdout);
  fflush(stdout);
}
