/**
 * @file strata_shared.c
 * @brief Shared generator implementation.
 *
 * The shared generator is designed for high-throughput multi-threaded use.
 * It uses:
 *  - a shared atomic state to reserve blocks of sequence numbers, and
 *  - a per-thread cache (::strata_tls_t) to amortize atomic operations.
 *
 * Design summary:
 *  - A shared "base time" (Unix ms) is stored in ::strata_shared::base_unix_ms.
 *  - A packed atomic word (::strata_shared::packed) stores:
 *      - delta_ms (upper 48 bits): current_time_ms - base_unix_ms
 *      - seq      (lower 16 bits): sequence within the delta millisecond
 *  - Threads reserve a contiguous range of seq values (a "block") for a chosen
 *    delta_ms, then serve IDs from TLS without touching atomics until the block
 *    is exhausted.
 *
 * Rebasing:
 *  - When delta_ms grows too large (approaching 48-bit limit), the generator
 *    "rebases" by adding the current delta to base_unix_ms and resetting
 *    packed.delta to 0.
 *  - An optional observer callback may be notified of the rebase.
 *
 * Reentrancy note:
 *  - The observer callback is guarded against nested invocations (suppressed),
 *    but user code should avoid calling back into the same generator instance
 *    from within the callback.
 */

#include "strata_internal.h"
#include <string.h>
#include <stdlib.h>

#if defined(__GNUC__) || defined(__clang__)
  /** @def STRATA_UNUSED @brief Mark a symbol as intentionally unused. */
  #define STRATA_UNUSED __attribute__((unused))
#else
  #define STRATA_UNUSED
#endif

/**
 * @brief Thread-local guard against re-entrant observer callbacks.
 *
 * When non-zero, ::maybe_notify_rebase suppresses callback invocation.
 */
static _Thread_local int strata__in_rebase_cb = 0;

static void strata_shared_close(strata_shared_t* s);

#if STRATA_ENABLE_UNSAFE

/**
 * @brief Obtain time from unsafe hooks if provided, otherwise fall back to normal time.
 * @param s Shared generator.
 * @return Current time in milliseconds.
 */
static STRATA_FORCEINLINE uint64_t unsafe_time_now(const strata_shared_t* s) {
  const strata_unsafe_hooks_t* h = (const strata_unsafe_hooks_t*)s->unsafe_user;
  return (h && h->time_now_ms) ? h->time_now_ms(h->user) : strata__time_now_ms_normal();
}

/**
 * @brief Relax/spin hint using unsafe hooks if provided, otherwise ::strata__cpu_relax.
 * @param s Shared generator.
 */
static STRATA_FORCEINLINE void unsafe_relax(const strata_shared_t* s) {
  const strata_unsafe_hooks_t* h = (const strata_unsafe_hooks_t*)s->unsafe_user;
  if (h && h->cpu_relax) h->cpu_relax(h->user);
  else strata__cpu_relax();
}

#else

/** @brief Non-unsafe build: always use normal time. */
static STRATA_UNUSED STRATA_FORCEINLINE uint64_t unsafe_time_now(const strata_shared_t* s) { (void)s; return strata__time_now_ms_normal(); }
/** @brief Non-unsafe build: always use ::strata__cpu_relax. */
static STRATA_FORCEINLINE void unsafe_relax(const strata_shared_t* s) { (void)s; strata__cpu_relax(); }

#endif

/* ============================================================================
 * Packed state helpers
 * ============================================================================ */

/**
 * @brief Extract delta_ms from packed state.
 * @param p Packed word.
 * @return Delta in ms (upper 48 bits).
 */
static STRATA_FORCEINLINE uint64_t packed_delta(uint64_t p) { return p >> 16; }

/**
 * @brief Extract seq from packed state.
 * @param p Packed word.
 * @return Sequence (lower 16 bits).
 */
static STRATA_FORCEINLINE uint16_t packed_seq(uint64_t p) { return (uint16_t)(p & 0xFFFFu); }

/**
 * @brief Construct a packed state from delta and seq.
 * @param delta Delta ms (48-bit max).
 * @param seq   Sequence (16-bit).
 * @return Packed word.
 */
static STRATA_FORCEINLINE uint64_t make_packed(uint64_t delta, uint16_t seq) { return (delta << 16) | (uint64_t)seq; }

/**
 * @brief Pack an absolute ID from base/delta/seq components.
 *
 * @param base_snapshot Snapshot of base_unix_ms.
 * @param prefix_lo     Precomputed low-word prefix (node/boot/gen).
 * @param delta_ms      Delta from base (ms).
 * @param seq           Sequence number (low 16 bits).
 * @return Packed 128-bit ID.
 */
static STRATA_FORCEINLINE strata_u128_t pack_shared_abs(uint64_t base_snapshot, uint64_t prefix_lo, uint64_t delta_ms, uint16_t seq) {
  strata_u128_t out;
  out.hi = base_snapshot + delta_ms;
  out.lo = prefix_lo | (uint64_t)seq;
  return out;
}

/* ============================================================================
 * Optional configuration hooks (currently unused in installed API)
 * ============================================================================ */

/**
 * @brief Set the shared generator observer callback (optional/internal).
 *
 * @param s   Shared generator.
 * @param obs Observer descriptor (NULL clears observer).
 */
static STRATA_UNUSED void strata_shared_set_observer(strata_shared_t* s, const strata_observer_t* obs) {
  if (!s) return;
  if (!obs) { s->obs.user = NULL; s->obs.on_rebase = NULL; return; }
  s->obs = *obs;
}

/**
 * @brief Set the rebase policy threshold (optional/internal).
 *
 * @param s      Shared generator.
 * @param policy Policy containing rebase threshold in delta ms.
 */
static STRATA_UNUSED void strata_shared_set_rebase_policy(strata_shared_t* s, const strata_rebase_policy_t* policy) {
  if (!s || !policy) return;
  atomic_store_explicit(&s->rebase_at_delta_ms, policy->rebase_at_delta_ms, memory_order_relaxed);
}

/**
 * @brief Configure rebase threshold by specifying headroom to the maximum delta.
 *
 * @param s          Shared generator.
 * @param headroom_ms Desired headroom from ::STRATA_SHARED_DELTA_MAX.
 *
 * If headroom is too large, threshold becomes 0 (rebase immediately when used).
 */
static STRATA_UNUSED void strata_shared_set_rebase_headroom_ms(strata_shared_t* s, uint64_t headroom_ms) {
  if (!s) return;
  uint64_t thr = (headroom_ms >= STRATA_SHARED_DELTA_MAX) ? 0 : (STRATA_SHARED_DELTA_MAX - headroom_ms);
  atomic_store_explicit(&s->rebase_at_delta_ms, thr, memory_order_relaxed);
}

/* ============================================================================
 * Base time maintenance / rebase notification
 * ============================================================================ */

/**
 * @brief Add @p add_ms to base_unix_ms monotonically (saturating).
 *
 * Uses CAS to ensure base_unix_ms only moves forward. If overflow would occur,
 * saturates to UINT64_MAX.
 *
 * @param s      Shared generator.
 * @param add_ms Amount to add in milliseconds.
 */
static void base_add_monotonic(strata_shared_t* s, uint64_t add_ms) {
  if (add_ms == 0) return;

  uint64_t cur = atomic_load_explicit(&s->base_unix_ms, memory_order_relaxed);
  for (;;) {
    uint64_t next = cur + add_ms;
    if (next < cur) next = UINT64_MAX;

    uint64_t expected = cur;
    if (atomic_compare_exchange_weak_explicit(&s->base_unix_ms, &expected, next,
                                             memory_order_acq_rel, memory_order_relaxed)) {
      return;
    }
    cur = expected;
  }
}

/**
 * @brief Notify observer of a rebase event, suppressing re-entrancy.
 *
 * @param s        Shared generator.
 * @param old_base Previous base time.
 * @param new_base Updated base time.
 * @param shifted  Delta that was shifted into base (ms).
 */
static STRATA_FORCEINLINE void maybe_notify_rebase(strata_shared_t* s, uint64_t old_base, uint64_t new_base, uint64_t shifted) {
  if (!s->obs.on_rebase) return;
  if (strata__in_rebase_cb) return;

  strata__in_rebase_cb = 1;
  s->obs.on_rebase(s->obs.user, old_base, new_base, shifted);
  strata__in_rebase_cb = 0;
}

/**
 * @brief Attempt to rebase if the packed delta exceeds the configured threshold.
 *
 * Rebase procedure:
 *  - CAS packed.delta to 0 (preserving current seq),
 *  - add the previous delta to base_unix_ms,
 *  - notify observer (best-effort).
 *
 * @param s          Shared generator.
 * @param cur_packed Current packed word observed by the caller.
 */
static void try_rebase(strata_shared_t* s, uint64_t cur_packed) {
  const uint64_t threshold = atomic_load_explicit(&s->rebase_at_delta_ms, memory_order_relaxed);
  if (threshold == UINT64_MAX) return;

  uint64_t cur_delta = packed_delta(cur_packed);
  uint16_t cur_seq   = packed_seq(cur_packed);
  if (cur_delta < threshold) return;

  uint64_t desired = make_packed(0u, cur_seq);
  uint64_t expected = cur_packed;

  if (atomic_compare_exchange_strong_explicit(&s->packed, &expected, desired,
                                             memory_order_acq_rel, memory_order_relaxed)) {
    uint64_t old_base = atomic_load_explicit(&s->base_unix_ms, memory_order_relaxed);
    base_add_monotonic(s, cur_delta);
    uint64_t new_base = atomic_load_explicit(&s->base_unix_ms, memory_order_relaxed);
    maybe_notify_rebase(s, old_base, new_base, cur_delta);
  }
}

/* ============================================================================
 * Block reservation
 * ============================================================================ */

/**
 * @brief Reserve a contiguous sequence block for a chosen delta.
 *
 * This is the core shared-mode allocator. It selects an effective delta_ms
 * that is >= current packed delta and >= want_delta, then reserves @p block
 * sequence values by CAS updating the packed word.
 *
 * Sequence overflow handling:
 *  - If the reservation crosses 0xFFFF, the reservation may advance delta by 1
 *    and wrap seq to 0.
 *
 * @param s                Shared generator.
 * @param want_delta       Desired delta (now_ms - base_ms), clamped by current state.
 * @param block            Block size in sequences (1..65535).
 * @param out_base_snapshot Snapshot of base_unix_ms for this reservation.
 * @param out_delta        Delta assigned to this reservation.
 * @param out_begin        First seq reserved (inclusive).
 * @param out_end          Last seq reserved (inclusive).
 *
 * @return ::STRATA_OK on success.
 * @return ::STRATA_ERR_BLOCK_TOO_LARGE if block is 0 or does not fit 16-bit seq space.
 * @return ::STRATA_ERR_DELTA_RANGE if delta would exceed ::STRATA_SHARED_DELTA_MAX.
 */
static int reserve_block(strata_shared_t* s,
                         uint64_t want_delta,
                         uint16_t block,
                         uint64_t* out_base_snapshot,
                         uint64_t* out_delta,
                         uint16_t* out_begin,
                         uint16_t* out_end) {
  if (block == 0) return STRATA_ERR_BLOCK_TOO_LARGE;
  if (want_delta > STRATA_SHARED_DELTA_MAX) return STRATA_ERR_DELTA_RANGE;

  for (;;) {
    uint64_t cur = atomic_load_explicit(&s->packed, memory_order_relaxed);
    try_rebase(s, cur);

    uint64_t base_snapshot = atomic_load_explicit(&s->base_unix_ms, memory_order_relaxed);

    uint64_t cur2 = atomic_load_explicit(&s->packed, memory_order_relaxed);
    uint64_t cur_delta = packed_delta(cur2);
    uint16_t cur_seq   = packed_seq(cur2);

    uint64_t delta = (want_delta >= cur_delta) ? want_delta : cur_delta;
    if (delta > STRATA_SHARED_DELTA_MAX) return STRATA_ERR_DELTA_RANGE;

    uint32_t begin = cur_seq;
    uint32_t end   = begin + (uint32_t)block - 1u;

    uint64_t next_delta = delta;
    uint16_t next_seq;

    if (end < 0xFFFFu) {
      next_seq = (uint16_t)(end + 1u);
    } else if (end == 0xFFFFu) {
      if (delta == STRATA_SHARED_DELTA_MAX) return STRATA_ERR_DELTA_RANGE;
      next_delta = delta + 1u;
      next_seq = 0u;
    } else {
      /* Reservation would cross the seq wrap; advance delta and wrap seq. */
      if (delta == STRATA_SHARED_DELTA_MAX) return STRATA_ERR_DELTA_RANGE;
      delta += 1u;
      next_delta = delta;
      begin = 0u;
      end   = (uint32_t)block - 1u;
      if (end > 0xFFFFu) return STRATA_ERR_BLOCK_TOO_LARGE;
      next_seq = (uint16_t)(end + 1u);
    }

    uint64_t desired = make_packed(next_delta, next_seq);
    uint64_t expected2 = cur2;

    if (atomic_compare_exchange_weak_explicit(&s->packed, &expected2, desired,
                                             memory_order_acq_rel, memory_order_relaxed)) {
      *out_base_snapshot = base_snapshot;
      *out_delta = delta;
      *out_begin = (uint16_t)begin;
      *out_end   = (uint16_t)end;
      return STRATA_OK;
    }

    unsafe_relax(s);
  }
}

/* ============================================================================
 * Public shared generator API
 * ============================================================================ */

/**
 * @brief Initialize a shared generator instance.
 *
 * Initializes persistence (boot era) and acquires a local lock, then seeds the
 * shared atomic state.
 *
 * @param s         Shared generator storage provided by the caller.
 * @param node_id   Node identifier (24-bit range).
 * @param mode      ::STRATA_MODE_NORMAL or ::STRATA_MODE_FAST.
 * @param boot_path Persistence path (NULL/empty uses defaults).
 * @param gen_id    Generator identifier (stored in 8-bit space; 0xFF maps to 1).
 *
 * @return ::STRATA_OK on success.
 * @return ::STRATA_ERR_BAD_ARG if @p s is NULL or @p mode is invalid.
 * @return ::STRATA_ERR_NODE_RANGE if @p node_id is out of range.
 * @return Negative ::strata_rc_t code on persistence/lock/time init failure.
 */
int strata_shared_init(strata_shared_t* s, uint32_t node_id, strata_mode_t mode,
                      const char* boot_path, uint32_t gen_id) {
  if (!s) return STRATA_ERR_BAD_ARG;
  if (node_id > 0xFFFFFFu) return STRATA_ERR_NODE_RANGE;
  if (!((mode == STRATA_MODE_NORMAL) || (mode == STRATA_MODE_FAST))) return STRATA_ERR_BAD_ARG;

  memset(s, 0, sizeof(*s));
#if !defined(_WIN32)
  s->lock_handle.fd = -1;
#else
  s->lock_handle.h = NULL;
#endif
#if STRATA_ENABLE_UNSAFE
  s->unsafe_flags = 0;
  s->unsafe_user  = NULL;
  s->dist_lock_handle = NULL;
#endif

  s->node_id = node_id;
  s->mode = (uint8_t)mode;
  uint8_t gid8 = (uint8_t)(gen_id & 0xFFu);
  s->gen_id = (gid8 == 0xFFu) ? 1u : gid8;

  int pr = strata__persist_init_shared(s, boot_path);
  if (pr != STRATA_OK) { strata_shared_close(s); return pr; }

  pr = strata__persist_lock_shared(s, boot_path);
  if (pr != STRATA_OK) { strata_shared_close(s); return pr; }

  s->resync_mask = (uint32_t)((1u << STRATA_FAST_RESYNC_POW2) - 1u);
  atomic_store_explicit(&s->call_counter, 0u, memory_order_relaxed);

  atomic_store_explicit(&s->base_unix_ms, strata__time_now_ms_normal(), memory_order_relaxed);
  atomic_store_explicit(&s->packed, make_packed(0u, 0u), memory_order_relaxed);

  /* Default rebase threshold: keep ~1Mi ms of headroom by default (tunable). */
  atomic_store_explicit(&s->rebase_at_delta_ms, (STRATA_SHARED_DELTA_MAX - (1ULL << 20)), memory_order_relaxed);

  /* FAST mode is opportunistic: fall back to NORMAL if calibration fails. */
  if (mode == STRATA_MODE_FAST) {
    if (strata__time_fast_init_shared(s) != STRATA_OK) s->mode = STRATA_MODE_NORMAL;
  }

  s->prefix_lo = strata_lo_prefix(s->node_id, s->boot_era, s->gen_id);
  return STRATA_OK;
}

#if STRATA_ENABLE_UNSAFE
/**
 * @brief Initialize a shared generator using unsafe hooks/policy overrides.
 *
 * This variant supports:
 *  - external boot era persistence (distributed / custom store),
 *  - disabling persistence/lock (caller-managed safety),
 *  - external/distributed lock acquire/release,
 *  - custom time source and cpu_relax hook,
 *  - monotonic enforcement for custom time.
 *
 * @param s     Shared generator storage.
 * @param node_id Node identifier.
 * @param mode  Generator mode.
 * @param hooks Unsafe hooks configuration.
 * @param user  User pointer (currently unused here; hooks->user is used).
 * @param gen_id Generator identifier.
 *
 * @return ::STRATA_OK on success, otherwise negative ::strata_rc_t code.
 *
 * @warning Unsafe APIs require the caller to maintain invariants:
 *          uniqueness, mutual exclusion, and time monotonicity as configured.
 */
int strata_shared_init_unsafe(strata_shared_t* s, uint32_t node_id, strata_mode_t mode,
                              const strata_unsafe_hooks_t* hooks, const void* user, uint32_t gen_id) {
  if (!s || !hooks) return STRATA_ERR_BAD_ARG;
  (void)user;
  if (node_id > 0xFFFFFFu) return STRATA_ERR_NODE_RANGE;
  if (!((mode == STRATA_MODE_NORMAL) || (mode == STRATA_MODE_FAST))) return STRATA_ERR_BAD_ARG;

  memset(s, 0, sizeof(*s));
#if !defined(_WIN32)
  s->lock_handle.fd = -1;
#else
  s->lock_handle.h = NULL;
#endif

  s->node_id = node_id;
  s->mode = (uint8_t)mode;
  s->unsafe_flags = hooks->flags;
  s->unsafe_user  = (void*)hooks;
  s->dist_lock_handle = NULL;

  uint8_t gid8 = (uint8_t)(gen_id & 0xFFu);
  s->gen_id = (gid8 == 0xFFu) ? 1u : gid8;

  if (hooks->flags & STRATA_UNSAFE_EXTERNAL_BOOT_ERA) {
    if (!hooks->boot_era_bump) { strata_shared_close(s); return STRATA_ERR_BAD_ARG; }
    uint16_t era = 0;
    if (hooks->boot_era_bump(hooks->user, node_id, s->gen_id, &era) != 0) {
      strata_shared_close(s);
      return STRATA_ERR_BOOT_ERA_PERSIST;
    }
    s->boot_era = era;
  } else if (hooks->flags & STRATA_UNSAFE_NO_PERSIST) {
    s->boot_era = hooks->boot_era_override;
  } else {
    int pr = strata__persist_init_shared(s, NULL);
    if (pr != STRATA_OK) { strata_shared_close(s); return pr; }
  }

  if (hooks->flags & STRATA_UNSAFE_EXTERNAL_LOCK) {
    if (!hooks->dist_lock_acquire || !hooks->dist_lock_release) { strata_shared_close(s); return STRATA_ERR_BAD_ARG; }
    void* h = NULL;
    if (hooks->dist_lock_acquire(hooks->user, node_id, s->gen_id, &h) != 0) {
      strata_shared_close(s);
      return STRATA_ERR_LOCK_CONFLICT;
    }
    s->dist_lock_handle = h;
  } else if (!(hooks->flags & STRATA_UNSAFE_NO_LOCK)) {
    int pr = strata__persist_lock_shared(s, NULL);
    if (pr != STRATA_OK) { strata_shared_close(s); return pr; }
  }

  s->resync_mask = (uint32_t)((1u << STRATA_FAST_RESYNC_POW2) - 1u);
  atomic_store_explicit(&s->call_counter, 0u, memory_order_relaxed);

  uint64_t base = (hooks->flags & STRATA_UNSAFE_CUSTOM_TIME) ? unsafe_time_now(s) : strata__time_now_ms_normal();
  if (hooks->flags & STRATA_UNSAFE_ENFORCE_MONO_TIME) {
    uint64_t prev = atomic_load_explicit(&s->base_unix_ms, memory_order_relaxed);
    if (base < prev) base = prev;
  }

  atomic_store_explicit(&s->base_unix_ms, base, memory_order_relaxed);
  atomic_store_explicit(&s->packed, make_packed(0u, 0u), memory_order_relaxed);
  atomic_store_explicit(&s->rebase_at_delta_ms, (STRATA_SHARED_DELTA_MAX - (1ULL << 20)), memory_order_relaxed);

  if (mode == STRATA_MODE_FAST) {
    if (strata__time_fast_init_shared(s) != STRATA_OK) s->mode = STRATA_MODE_NORMAL;
  }

  s->prefix_lo = strata_lo_prefix(s->node_id, s->boot_era, s->gen_id);
  return STRATA_OK;
}
#endif /* STRATA_ENABLE_UNSAFE */

/**
 * @brief Close and reset a shared generator instance (internal).
 *
 * Releases persistence/locking resources (and unsafe external locks if used),
 * then clears the struct to zero.
 *
 * @param s Shared generator (may be NULL).
 */
static void strata_shared_close(strata_shared_t* s) {
  if (!s) return;

#if STRATA_ENABLE_UNSAFE
  if (s->unsafe_user && (s->unsafe_flags & STRATA_UNSAFE_EXTERNAL_LOCK) && s->dist_lock_handle) {
    const strata_unsafe_hooks_t* h = (const strata_unsafe_hooks_t*)s->unsafe_user;
    if (h->dist_lock_release) h->dist_lock_release(h->user, s->dist_lock_handle);
    s->dist_lock_handle = NULL;
  }
#endif

  strata__persist_close_shared(s);
  memset(s, 0, sizeof(*s));
}

/**
 * @brief Destroy a shared generator instance.
 *
 * @param s Shared generator (may be NULL).
 */
void strata_shared_destroy(strata_shared_t* s) {
  strata_shared_close(s);
}

/**
 * @brief Generate an ID from the shared generator, reserving blocks into TLS.
 *
 * Fast path:
 *  - If the TLS cache is initialized and has remaining sequences, consume one
 *    and return immediately with no atomics.
 *
 * Slow path:
 *  - Reserve a block of sequences from shared state via ::reserve_block.
 *  - Populate TLS cache with (base snapshot, delta, seq range).
 *  - Optionally resync FAST timing calibration periodically.
 *
 * @param s          Shared generator instance.
 * @param tls        Per-thread cache (must be distinct per thread).
 * @param block_size Number of IDs to reserve per slow-path refill (1..65535).
 * @param out        Output ID.
 *
 * @return ::STRATA_OK on success.
 * @return ::STRATA_ERR_BAD_ARG if any pointer argument is NULL.
 * @return ::STRATA_ERR_BLOCK_TOO_LARGE if block_size is 0 or > 65535.
 * @return ::STRATA_ERR_DELTA_RANGE if delta would exceed representable bounds.
 */
int strata_shared_next_checked(strata_shared_t* s, strata_tls_t* tls,
                               uint32_t block_size, strata_u128_t* out) {
  if (!s || !tls || !out) return STRATA_ERR_BAD_ARG;

  /* TLS fast path: serve from previously reserved block. */
  if (STRATA_LIKELY(tls->inited && tls->_pad32 != 0u)) {
    uint16_t seq = tls->next_seq++;
    tls->_pad32--;
    *out = pack_shared_abs(tls->base_unix_ms_snapshot, s->prefix_lo, tls->delta_ms, seq);
    return STRATA_OK;
  }

  if (block_size == 0 || block_size > 65535u) return STRATA_ERR_BLOCK_TOO_LARGE;
  uint16_t block = (uint16_t)block_size;

  uint64_t base = atomic_load_explicit(&s->base_unix_ms, memory_order_relaxed);

  /* Compute desired delta based on current time source. */
  uint64_t now_ms;
#if STRATA_ENABLE_UNSAFE
  if (s->unsafe_user && (s->unsafe_flags & STRATA_UNSAFE_CUSTOM_TIME)) {
    now_ms = unsafe_time_now(s);
    if (s->unsafe_flags & STRATA_UNSAFE_ENFORCE_MONO_TIME) {
      if (now_ms < base) now_ms = base;
    }
  } else
#endif
  {
    now_ms = (s->mode == STRATA_MODE_FAST) ? strata__time_now_ms_fast_shared(s) : strata__time_now_ms_normal();
  }

  uint64_t want_delta = (now_ms >= base) ? (now_ms - base) : 0;

  /* Reserve a new block and install it into TLS. */
  uint64_t base_snap, d;
  uint16_t b, e;
  int rr = reserve_block(s, want_delta, block, &base_snap, &d, &b, &e);
  if (rr != STRATA_OK) return rr;

  tls->base_unix_ms_snapshot = base_snap;
  tls->delta_ms = d;
  tls->next_seq = b;
  tls->end_seq  = e;
  tls->_pad32   = (uint32_t)((uint32_t)e - (uint32_t)b + 1u);
  tls->inited   = 1;

  /* Periodic FAST time resync (best-effort). */
  uint32_t c = atomic_fetch_add_explicit(&s->call_counter, 1u, memory_order_relaxed);
  if (s->mode == STRATA_MODE_FAST && ((c & s->resync_mask) == 0u)) {
    (void)strata__time_fast_init_shared(s);
  }

  /* Emit the first ID from the newly reserved block. */
  uint16_t seq = tls->next_seq++;
  if (tls->_pad32 != 0u) tls->_pad32--;
  *out = pack_shared_abs(tls->base_unix_ms_snapshot, s->prefix_lo, tls->delta_ms, seq);
  return STRATA_OK;
}

/**
 * @brief Convenience wrapper: shared-next with block_size = 1.
 *
 * @param s   Shared generator.
 * @param tls Per-thread cache.
 * @param out Output ID.
 * @return ::STRATA_OK on success, otherwise error code from ::strata_shared_next_checked.
 */
int strata_shared_next(strata_shared_t* s, strata_tls_t* tls, strata_u128_t* out) {
  return strata_shared_next_checked(s, tls, 1u, out);
}

/**
 * @brief Internal convenience: return ID as big-endian bytes.
 *
 * This helper is unused in the installed surface but is useful for tests or
 * alternate encodings. On failure, writes 16 zero bytes.
 *
 * @param s          Shared generator.
 * @param tls        Per-thread cache.
 * @param block_size Block reservation size.
 * @param out16      Output buffer (16 bytes).
 */
static STRATA_UNUSED void strata_shared_next_bytes_be(strata_shared_t* s, strata_tls_t* tls,
                                                      uint32_t block_size, uint8_t out16[16]) {
  strata_u128_t v = (strata_u128_t){0, 0};
  if (strata_shared_next_checked(s, tls, block_size, &v) != STRATA_OK) {
    memset(out16, 0, 16);
    return;
  }
  uint64_t hi = STRATA_BSWAP64(v.hi);
  uint64_t lo = STRATA_BSWAP64(v.lo);
  memcpy(out16 + 0, &hi, 8);
  memcpy(out16 + 8, &lo, 8);
}
