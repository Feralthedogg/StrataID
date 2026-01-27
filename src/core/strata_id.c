/**
 * @file strata_id.c
 * @brief Per-instance (single-generator) implementation.
 *
 * This translation unit implements the "single generator" API:
 *  - ::strata_init
 *  - ::strata_next
 *  - ::strata_destroy
 *
 * It also contains an optional internal MT wrapper (spinlock-protected)
 * for legacy/testing use:
 *  - ::strata_init_mt
 *  - ::strata_next_mt
 *
 * High-level behavior (single generator):
 *  - Maintains a last-observed millisecond timestamp (base time).
 *  - Emits a per-millisecond sequence counter to guarantee uniqueness within
 *    the same millisecond.
 *  - If time goes backwards, clamps to the last timestamp.
 *  - If the 16-bit sequence overflows within the same millisecond, advances
 *    the timestamp by 1ms and resets the sequence.
 *
 * Time sources:
 *  - NORMAL mode uses the "normal" time path.
 *  - FAST mode uses a faster time path with resync/reinit if it detects
 *    a large backwards jump.
 *  - In UNSAFE builds, callers may override time via hooks and optionally
 *    enforce monotonicity.
 */

#include "strata_internal.h"
#include <string.h>
#include <stdlib.h>

/**
 * @brief Obtain the current time in milliseconds for a generator instance.
 *
 * Selection rules:
 *  - If unsafe custom time is enabled (via flags/hooks), use the caller-provided
 *    time callback if available; otherwise fall back to the normal time source.
 *    Optional monotonic enforcement clamps the returned time to @c g->last_ms.
 *  - Otherwise, if the generator is in FAST mode, use the fast time source.
 *    If the fast source appears to jump far backwards, reinitialize the fast
 *    timing state and retry once.
 *  - Otherwise use the normal time source.
 *
 * @param g Generator instance.
 * @return Current time in milliseconds since Unix epoch (implementation-defined
 *         but consistent within the library).
 *
 * @note This function is internal and assumes @p g is non-NULL.
 */
static STRATA_FORCEINLINE uint64_t get_time_gen(strata_gen_t* g) {
#if STRATA_ENABLE_UNSAFE
  if (g->unsafe_user && (g->unsafe_flags & STRATA_UNSAFE_CUSTOM_TIME)) {
    const strata_unsafe_hooks_t* h = (const strata_unsafe_hooks_t*)g->unsafe_user;
    uint64_t t = h->time_now_ms ? h->time_now_ms(h->user) : strata__time_now_ms_normal();
    if (g->unsafe_flags & STRATA_UNSAFE_ENFORCE_MONO_TIME) {
      if (t < g->last_ms) t = g->last_ms;
    }
    return t;
  }
#endif

  if (g->mode == STRATA_MODE_FAST) {
    uint64_t t = strata__time_now_ms_fast_id(g);
    /* Detect a "large" backwards jump and reinitialize fast timing state. */
    if (STRATA_UNLIKELY(t + 1 < g->last_ms)) {
      (void)strata__time_fast_init_id(g);
      t = strata__time_now_ms_fast_id(g);
    }
    return t;
  }
  return strata__time_now_ms_normal();
}

/**
 * @brief Close persistence resources and reset generator state to zero.
 *
 * This helper is used by ::strata_destroy and failure paths in ::strata_init.
 *
 * In unsafe builds, if an external distributed lock was acquired, this releases
 * it via the caller hook before closing persistence and clearing memory.
 *
 * @param g Generator instance (may be NULL).
 *
 * @note This function is internal. It is safe to call with NULL.
 */
static void strata_close_gen(strata_gen_t* g) {
  if (!g) return;

#if STRATA_ENABLE_UNSAFE
  if (g->unsafe_user && (g->unsafe_flags & STRATA_UNSAFE_EXTERNAL_LOCK) && g->dist_lock_handle) {
    const strata_unsafe_hooks_t* h = (const strata_unsafe_hooks_t*)g->unsafe_user;
    if (h->dist_lock_release) h->dist_lock_release(h->user, g->dist_lock_handle);
    g->dist_lock_handle = NULL;
  }
#endif

  strata__persist_close_id(g);
  memset(g, 0, sizeof(*g));
}

/**
 * @brief Initialize a single generator instance.
 *
 * This sets up:
 *  - generator fields (node_id, mode, prefix, counters),
 *  - persistence state (boot era / continuity),
 *  - and an inter-process lock via the persistence layer.
 *
 * Validation performed here is the runtime equivalent of the compile-time checks:
 *  - @p g must be non-NULL,
 *  - @p node_id must fit the configured encoding range (currently 24-bit),
 *  - @p mode must be a valid ::strata_mode_t value.
 *
 * @param g         Generator storage provided by the caller.
 * @param node_id   Node identifier (range-limited).
 * @param mode      Operating mode (::STRATA_MODE_NORMAL or ::STRATA_MODE_FAST).
 * @param boot_path Path used by the persistence layer for boot-era/locking.
 * @param gen_id    Generation/epoch identifier (stored in 8-bit space internally).
 *
 * @return ::STRATA_OK on success.
 * @return ::STRATA_ERR_BAD_ARG if @p g is NULL or @p mode is invalid.
 * @return ::STRATA_ERR_NODE_RANGE if @p node_id is out of range.
 * @return A negative ::strata_rc_t code propagated from persistence/time init on failure.
 *
 * @note gen_id is stored internally as 8-bit. The legacy rule applies:
 *       gen_id == 0xFF maps to 1.
 *
 * @see strata_next
 * @see strata_destroy
 */
int strata_init(strata_gen_t* g, uint32_t node_id, strata_mode_t mode,
                const char* boot_path, uint32_t gen_id) {
  if (!g) return STRATA_ERR_BAD_ARG;
  if (node_id > 0xFFFFFFu) return STRATA_ERR_NODE_RANGE;
  if (!((mode == STRATA_MODE_NORMAL) || (mode == STRATA_MODE_FAST))) return STRATA_ERR_BAD_ARG;

  memset(g, 0, sizeof(*g));
#if !defined(_WIN32) && !defined(_WIN64)
  g->lock_handle.fd = -1;
#else
  g->lock_handle.h = NULL;
#endif
#if STRATA_ENABLE_UNSAFE
  g->unsafe_flags = 0;
  g->unsafe_user = NULL;
  g->dist_lock_handle = NULL;
#endif

  g->node_id = node_id;
  g->mode = (uint8_t)mode;
  g->resync_mask = (uint32_t)((1u << STRATA_FAST_RESYNC_POW2) - 1u);

  int pr = strata__persist_init_id(g, boot_path);
  if (pr != STRATA_OK) { strata_close_gen(g); return pr; }

  /* Store gen_id in 8-bit space; keep legacy “0xFF => 1” rule. */
  uint8_t gid8 = (uint8_t)(gen_id & 0xFFu);
  g->gen_id = (gid8 == 0xFFu) ? 1u : gid8;

  pr = strata__persist_lock_id(g, boot_path);
  if (pr != STRATA_OK) { strata_close_gen(g); return pr; }

  /* FAST mode is opportunistic: if fast timing init fails, fall back to NORMAL. */
  if (mode == STRATA_MODE_FAST) {
    if (strata__time_fast_init_id(g) != STRATA_OK) g->mode = STRATA_MODE_NORMAL;
  }

  /* Precompute the constant low-word prefix (node_id, boot_era, gen_id). */
  g->prefix_lo = strata_lo_prefix(g->node_id, g->boot_era, g->gen_id);

  /* Seed the timestamp/sequence state. */
  g->last_ms = strata__time_now_ms_normal();
  g->seq = 0;
  return STRATA_OK;
}

/**
 * @brief Destroy a single generator instance.
 *
 * Releases persistence/locking resources and clears generator memory.
 *
 * @param g Generator to destroy (may be NULL).
 */
void strata_destroy(strata_gen_t* g) {
  strata_close_gen(g);
}

/**
 * @brief Produce the next ID value for a single generator (internal).
 *
 * Algorithm outline:
 *  1) Read current time (ms) using the generator's configured time source.
 *  2) Clamp time to @c g->last_ms if the clock moved backwards.
 *  3) If still within the same millisecond:
 *       - increment 16-bit sequence,
 *       - if it wraps to 0, advance timestamp by 1ms and reset sequence.
 *     Else (millisecond advanced):
 *       - update last_ms and reset sequence to 0.
 *  4) Compose output:
 *       - hi = timestamp (ms)
 *       - lo = prefix (node/boot/gen) OR'ed with sequence
 *
 * @param g Generator instance.
 * @return Newly generated ID.
 *
 * @note Assumes @p g is non-NULL.
 */
static STRATA_FORCEINLINE strata_id_t strata_next_value(strata_gen_t* g) {
  uint64_t now_ms = get_time_gen(g);

  /* Enforce monotonicity against last emitted millisecond. */
  if (STRATA_UNLIKELY(now_ms < g->last_ms)) now_ms = g->last_ms;

  if (STRATA_LIKELY(now_ms == g->last_ms)) {
    /* Same millisecond: bump sequence. */
    uint16_t s = (uint16_t)(g->seq + 1u);
    g->seq = s;
    if (STRATA_UNLIKELY(s == 0)) {
      /* Sequence wrapped: advance time by 1ms and restart sequence at 0. */
      now_ms = g->last_ms + 1u;
      g->last_ms = now_ms;
      g->seq = 0;
    }
  } else {
    /* Millisecond advanced: reset sequence. */
    g->last_ms = now_ms;
    g->seq = 0;
  }

  strata_id_t out;
  out.hi = g->last_ms;
  out.lo = g->prefix_lo | (uint64_t)g->seq;
  return out;
}

/**
 * @brief Generate the next ID from a single generator.
 *
 * @param g   Initialized generator.
 * @param out Output ID.
 *
 * @return ::STRATA_OK on success.
 * @return ::STRATA_ERR_BAD_ARG if @p g or @p out is NULL.
 *
 * @see strata_init
 */
int strata_next(strata_gen_t* g, strata_id_t* out) {
  if (!g || !out) return STRATA_ERR_BAD_ARG;
  *out = strata_next_value(g);
  return STRATA_OK;
}

/* ============================================================================
 * Internal MT wrapper (spinlock-based)
 * ============================================================================
 *
 * This section provides a minimal thread-safe wrapper around a single generator,
 * implemented with a simple test-and-set spinlock. This is intentionally not
 * the recommended high-throughput path (use shared generator + per-thread TLS),
 * but it is useful for tests or environments that prefer a single opaque object.
 */

/**
 * @brief Acquire a simple spinlock (test-and-set).
 *
 * @param l Pointer to an atomic int used as a lock (0 = unlocked, 1 = locked).
 * @note Busy-waits until the lock is acquired; calls ::strata__cpu_relax
 *       to reduce contention impact.
 */
static STRATA_FORCEINLINE void lock_mt(atomic_int* l) {
  while (atomic_exchange_explicit(l, 1, memory_order_acq_rel) != 0) strata__cpu_relax();
}

/**
 * @brief Release a simple spinlock.
 *
 * @param l Pointer to an atomic int used as a lock.
 */
static STRATA_FORCEINLINE void unlock_mt(atomic_int* l) {
  atomic_store_explicit(l, 0, memory_order_release);
}

/**
 * @brief Initialize a spinlock-protected generator wrapper.
 *
 * @param g         MT wrapper storage.
 * @param node_id   Node identifier.
 * @param mode      Generator mode.
 * @param boot_path Path used by persistence layer.
 * @param gen_id    Generation/epoch identifier.
 *
 * @return ::STRATA_OK on success, otherwise a negative ::strata_rc_t code.
 *
 * @note This is an internal API (not part of the public header). Prefer the
 * shared-generator API for scalable multi-threaded use.
 */
int strata_init_mt(strata_id_mt_t* g, uint32_t node_id, strata_mode_t mode,
                   const char* boot_path, uint32_t gen_id) {
  if (!g) return STRATA_ERR_BAD_ARG;
  atomic_store_explicit(&g->lock, 0, memory_order_relaxed);
  return strata_init(&g->inner, node_id, mode, boot_path, gen_id);
}

/**
 * @brief Generate the next ID from the MT wrapper.
 *
 * @param g MT wrapper instance.
 * @return Newly generated ID.
 *
 * @note This function assumes @p g is valid and initialized.
 * It serializes access via a spinlock.
 */
strata_id_t strata_next_mt(strata_id_mt_t* g) {
  lock_mt(&g->lock);
  strata_id_t v = strata_next_value(&g->inner);
  unlock_mt(&g->lock);
  return v;
}
