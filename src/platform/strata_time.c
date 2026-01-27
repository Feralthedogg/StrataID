/**
 * @file strata_time.c
 * @brief Time helpers (normal wall-clock + fast monotonic-based approximation).
 *
 * This module provides two time sources used by StrataID:
 *
 * 1) Normal time (wall-clock): ::strata__time_now_ms_normal
 *    - Returns Unix time in milliseconds.
 *    - Windows: converts FILETIME (100ns since 1601-01-01) to Unix epoch.
 *    - POSIX  : uses clock_gettime(CLOCK_REALTIME).
 *
 * 2) Fast time (monotonic-derived): fast_init_common / fast_now_ms_common
 *    - Calibrates once by sampling:
 *        base_unix_ms  := wall-clock Unix ms
 *        base_counter  := monotonic counter snapshot
 *        freq (mul_q)  := ticks per second for the monotonic counter
 *    - Subsequent reads compute:
 *        now_ms ≈ base_unix_ms + (counter_now - base_counter) * 1000 / freq
 *
 * Rationale:
 *  - Wall-clock queries can be relatively expensive or subject to adjustments.
 *  - Monotonic counters are cheap and do not go backwards (in principle).
 *  - The mapping from monotonic ticks to Unix ms is approximate and relies on
 *    a calibration snapshot; it may drift and is periodically re-initialized
 *    by higher-level code (e.g., shared fast resync).
 *
 * Safety:
 *  - If fast calibration is invalid or unsupported, functions fall back to
 *    ::strata__time_now_ms_normal.
 */

#include "strata_internal.h"

#include <stdint.h>

#if defined(_WIN32) || defined(_WIN64)
  #define WIN32_LEAN_AND_MEAN
  #include <windows.h>
#else
  #include <time.h>
#endif

/* -------------------------------------------------------------------------- */
/* Normal Unix time in milliseconds                                            */
/* -------------------------------------------------------------------------- */

/**
 * @brief Return current Unix epoch time in milliseconds (wall-clock).
 *
 * Windows implementation:
 *  - Uses GetSystemTimeAsFileTime (FILETIME: 100ns ticks since 1601-01-01).
 *  - Converts to Unix epoch (1970-01-01) and divides by 10,000 to get ms.
 *
 * POSIX implementation:
 *  - Uses clock_gettime(CLOCK_REALTIME).
 *
 * @return Unix epoch time in milliseconds. Returns 0 on Windows if the FILETIME
 *         precedes the Unix epoch (should not happen on sane systems).
 *
 * @note This is a wall-clock source and may jump due to NTP adjustments or
 *       manual clock changes.
 */
uint64_t strata__time_now_ms_normal(void) {
#if defined(_WIN32) || defined(_WIN64)
  FILETIME ft;
  /* GetSystemTimePreciseAsFileTime exists on newer Windows; GetSystemTimeAsFileTime is acceptable here. */
  GetSystemTimeAsFileTime(&ft);

  ULARGE_INTEGER u;
  u.LowPart  = ft.dwLowDateTime;
  u.HighPart = ft.dwHighDateTime;

  /* FILETIME: 100ns since 1601-01-01 */
  const uint64_t EPOCH_DIFF_100NS = 116444736000000000ULL; /* 1970-01-01 */
  uint64_t t100 = (uint64_t)u.QuadPart;
  if (t100 < EPOCH_DIFF_100NS) return 0;
  return (t100 - EPOCH_DIFF_100NS) / 10000ULL;
#else
  struct timespec ts;
  clock_gettime(CLOCK_REALTIME, &ts);
  return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL);
#endif
}

/* -------------------------------------------------------------------------- */
/* Fast monotonic counter calibration + projection                             */
/* -------------------------------------------------------------------------- */

/**
 * @brief Internal counter kinds used by ::strata_fast_calib_t.
 *
 * The calibration stores which counter source is being used so the fast path
 * can validate it before doing math.
 */
enum {
  /** @brief Windows QueryPerformanceCounter/QueryPerformanceFrequency. */
  STRATA_COUNTER_QPC = 1,
  /** @brief POSIX CLOCK_MONOTONIC sampled as nanoseconds. */
  STRATA_COUNTER_MONO_NS = 2
};

/**
 * @brief Initialize a fast clock calibration snapshot.
 *
 * Captures a correspondence between:
 *  - base_unix_ms (wall-clock Unix ms), and
 *  - base_counter (monotonic tick value).
 *
 * Windows:
 *  - base_counter is QPC ticks, mul_q is QPC frequency (ticks/sec).
 *
 * POSIX:
 *  - base_counter is CLOCK_MONOTONIC expressed as ns, mul_q is 1e9 (ns/sec).
 *
 * @param f Calibration output.
 * @return ::STRATA_OK on success.
 * @return ::STRATA_ERR_TIME_INIT if the monotonic source is unavailable/invalid.
 *
 * @note This does not guarantee long-term accuracy; it only establishes an
 *       origin point for fast projections.
 */
static int fast_init_common(strata_fast_calib_t* f) {
#if defined(_WIN32) || defined(_WIN64)
  LARGE_INTEGER freq, now;
  if (!QueryPerformanceFrequency(&freq)) return STRATA_ERR_TIME_INIT;
  if (freq.QuadPart <= 0) return STRATA_ERR_TIME_INIT;
  QueryPerformanceCounter(&now);

  f->base_unix_ms = strata__time_now_ms_normal();
  f->base_counter = (uint64_t)now.QuadPart;

  /* Store frequency in mul_q (Hz). shift is unused in this simple implementation. */
  f->mul_q = (uint64_t)freq.QuadPart;
  f->shift = 0;
  f->counter_kind = STRATA_COUNTER_QPC;
  return STRATA_OK;
#else
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  uint64_t mono_ns = (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;

  f->base_unix_ms = strata__time_now_ms_normal();
  f->base_counter = mono_ns;

  /* "freq" = 1e9 ticks per second (nanoseconds). */
  f->mul_q = 1000000000ULL;
  f->shift = 0;
  f->counter_kind = STRATA_COUNTER_MONO_NS;
  return STRATA_OK;
#endif
}

/**
 * @brief Return fast "now" in Unix milliseconds using a calibration snapshot.
 *
 * Computes:
 *   now_ms ≈ base_unix_ms + (counter_now - base_counter) * 1000 / freq
 *
 * Windows:
 *  - Uses 128-bit intermediate for (delta * 1000) to avoid overflow when delta
 *    becomes large.
 *
 * POSIX:
 *  - Since the counter is ns, conversion is delta_ns / 1e6.
 *
 * @param f Calibration snapshot.
 * @return Approximated Unix time in milliseconds.
 *
 * @note If the calibration is invalid, falls back to ::strata__time_now_ms_normal.
 * @note This method is derived from a monotonic counter, so it will not go
 *       backwards due to wall-clock adjustments, but it can drift relative to
 *       real wall time until re-calibrated.
 */
static uint64_t fast_now_ms_common(const strata_fast_calib_t* f) {
#if defined(_WIN32) || defined(_WIN64)
  if (f->counter_kind != STRATA_COUNTER_QPC || f->mul_q == 0) return strata__time_now_ms_normal();

  LARGE_INTEGER now;
  QueryPerformanceCounter(&now);

  uint64_t cur = (uint64_t)now.QuadPart;
  uint64_t delta = (cur >= f->base_counter) ? (cur - f->base_counter) : 0;

  /* ms = delta * 1000 / freq */
  unsigned __int128 num = (unsigned __int128)delta * 1000u;
  uint64_t ms = (uint64_t)(num / (unsigned __int128)f->mul_q);
  return f->base_unix_ms + ms;
#else
  if (f->counter_kind != STRATA_COUNTER_MONO_NS) return strata__time_now_ms_normal();

  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  uint64_t mono_ns = (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;

  uint64_t delta = (mono_ns >= f->base_counter) ? (mono_ns - f->base_counter) : 0;
  uint64_t ms = delta / 1000000ULL;
  return f->base_unix_ms + ms;
#endif
}

/* -------------------------------------------------------------------------- */
/* Exported internal API (matches declarations in strata_internal.h)          */
/* -------------------------------------------------------------------------- */

/**
 * @brief Initialize FAST time calibration for a per-instance generator.
 *
 * @param g Generator instance.
 * @return ::STRATA_OK on success.
 * @return ::STRATA_ERR_BAD_ARG if @p g is NULL.
 * @return ::STRATA_ERR_TIME_INIT if fast calibration fails.
 */
int strata__time_fast_init_id(strata_gen_t* g) {
  if (!g) return STRATA_ERR_BAD_ARG;
  return fast_init_common(&g->fast);
}

/**
 * @brief Return FAST time in Unix ms for a per-instance generator.
 *
 * @param g Generator instance.
 * @return Approximated Unix time in milliseconds (falls back to normal time if needed).
 */
uint64_t strata__time_now_ms_fast_id(strata_gen_t* g) {
  if (!g) return strata__time_now_ms_normal();
  return fast_now_ms_common(&g->fast);
}

/**
 * @brief Initialize FAST time calibration for a shared generator.
 *
 * @param s Shared generator instance.
 * @return ::STRATA_OK on success.
 * @return ::STRATA_ERR_BAD_ARG if @p s is NULL.
 * @return ::STRATA_ERR_TIME_INIT if fast calibration fails.
 */
int strata__time_fast_init_shared(strata_shared_t* s) {
  if (!s) return STRATA_ERR_BAD_ARG;
  return fast_init_common(&s->fast);
}

/**
 * @brief Return FAST time in Unix ms for a shared generator.
 *
 * @param s Shared generator instance.
 * @return Approximated Unix time in milliseconds (falls back to normal time if needed).
 */
uint64_t strata__time_now_ms_fast_shared(strata_shared_t* s) {
  if (!s) return strata__time_now_ms_normal();
  return fast_now_ms_common(&s->fast);
}
