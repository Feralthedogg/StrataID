#ifndef STRATA_INTERNAL_H
#define STRATA_INTERNAL_H

/**
 * @file strata_internal.h
 * @brief Internal declarations and private struct definitions.
 *
 * This header is NOT part of the installed/public API. It completes the opaque
 * types declared in @c include/strata_id/strata_id.h so that implementation
 * files (.c) can access struct fields and sizeof() the internal types.
 *
 * Public consumers must include only the public headers and treat these types
 * as opaque.
 */

#include <stdint.h>
#include <stddef.h>
#include <stdatomic.h>
#include <limits.h>

#include "strata_id/strata_id.h"

#if defined(__cplusplus)
  #define STRATA_STATIC_ASSERT(cond, msg) static_assert((cond), msg)
#else
  #define STRATA_STATIC_ASSERT(cond, msg) _Static_assert((cond), msg)
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * Defaults / build helpers
 * ============================================================================ */

/**
 * @def STRATA_ENABLE_UNSAFE
 * @brief Internal fallback for unsafe feature flag.
 *
 * The public configuration header defines this. This fallback exists to avoid
 * compilation breakage if internal files are built in unusual include orders.
 */
#ifndef STRATA_ENABLE_UNSAFE
  #define STRATA_ENABLE_UNSAFE 0
#endif

#if defined(__GNUC__) || defined(__clang__)

/**
 * @def STRATA_FORCEINLINE
 * @brief Force inline hint for hot-path helpers.
 */
#define STRATA_FORCEINLINE inline __attribute__((always_inline))

/**
 * @def STRATA_LIKELY(x)
 * @brief Branch prediction hint: expression @p x is likely true.
 */
#define STRATA_LIKELY(x)   __builtin_expect(!!(x), 1)

/**
 * @def STRATA_UNLIKELY(x)
 * @brief Branch prediction hint: expression @p x is unlikely true.
 */
#define STRATA_UNLIKELY(x) __builtin_expect(!!(x), 0)

/**
 * @def STRATA_BSWAP64(x)
 * @brief 64-bit byte-swap.
 */
#define STRATA_BSWAP64(x)  __builtin_bswap64((uint64_t)(x))

#else

#define STRATA_FORCEINLINE inline
#define STRATA_LIKELY(x)   (x)
#define STRATA_UNLIKELY(x) (x)

/**
 * @brief Portable 64-bit byte-swap fallback.
 *
 * @param v Input value.
 * @return Byte-swapped value.
 */
static STRATA_FORCEINLINE uint64_t STRATA_BSWAP64(uint64_t v) {
  return ((v & 0x00000000000000FFULL) << 56) |
         ((v & 0x000000000000FF00ULL) << 40) |
         ((v & 0x0000000000FF0000ULL) << 24) |
         ((v & 0x00000000FF000000ULL) <<  8) |
         ((v & 0x000000FF00000000ULL) >>  8) |
         ((v & 0x0000FF0000000000ULL) >> 24) |
         ((v & 0x00FF000000000000ULL) >> 40) |
         ((v & 0xFF00000000000000ULL) >> 56);
}
#endif

/**
 * @def STRATA_BASE32_LEN
 * @brief Internal legacy alias for the Base32 output buffer size.
 *
 * This project historically uses a 27-byte buffer (26 chars + NUL).
 * Public API exposes ::STRATA_ID_BASE32_BUFSZ; internal code may refer to
 * ::STRATA_BASE32_LEN.
 */
#ifndef STRATA_BASE32_LEN
  #define STRATA_BASE32_LEN STRATA_ID_BASE32_BUFSZ
#endif

/**
 * @def STRATA_ERR_BAD_ARG
 * @brief Internal alias for "bad argument" error code.
 */
#ifndef STRATA_ERR_BAD_ARG
  #define STRATA_ERR_BAD_ARG STRATA_ERR_ARG
#endif

/**
 * @def STRATA_FAST_RESYNC_POW2
 * @brief FAST timing resync period exponent (power-of-two).
 *
 * The resync mask is typically computed as: (1u << POW2) - 1u.
 */
#ifndef STRATA_FAST_RESYNC_POW2
  #define STRATA_FAST_RESYNC_POW2 10u /* 1024 */
#endif

/**
 * @def STRATA_SHARED_DELTA_MAX
 * @brief Maximum delta (ms) representable in the packed shared state.
 *
 * Shared state packs:
 *  - delta in the upper 48 bits
 *  - seq   in the lower 16 bits
 */
#ifndef STRATA_SHARED_DELTA_MAX
  #define STRATA_SHARED_DELTA_MAX ((1ULL << 48) - 1ULL)
#endif

/* ============================================================================
 * Compile-time requirements
 * ============================================================================ */

#if STRATA_REQUIRE_LOCKFREE64
  #if defined(ATOMIC_LLONG_LOCK_FREE)
    STRATA_STATIC_ASSERT(ATOMIC_LLONG_LOCK_FREE == 2,
                         "StrataID: 64-bit atomics must be lock-free.");
  #elif defined(ATOMIC_LONG_LOCK_FREE)
    STRATA_STATIC_ASSERT(ATOMIC_LONG_LOCK_FREE == 2,
                         "StrataID: 64-bit atomics must be lock-free.");
  #else
    STRATA_STATIC_ASSERT(0,
                         "StrataID: cannot verify lock-free 64-bit atomics on this compiler.");
  #endif
#endif

#if STRATA_REQUIRE_CACHELINE_SANITY
  STRATA_STATIC_ASSERT((STRATA_CACHELINE_BYTES >= 32u) && (STRATA_CACHELINE_BYTES <= 256u),
                       "StrataID: STRATA_CACHELINE_BYTES must be 32..256.");
  STRATA_STATIC_ASSERT((STRATA_CACHELINE_BYTES & (STRATA_CACHELINE_BYTES - 1u)) == 0u,
                       "StrataID: STRATA_CACHELINE_BYTES must be a power of two.");
#endif

#if STRATA_REQUIRE_FAST_RESYNC_RANGE
  STRATA_STATIC_ASSERT(STRATA_FAST_RESYNC_POW2 < 32u,
                       "StrataID: STRATA_FAST_RESYNC_POW2 must be < 32.");
#endif

#if STRATA_STRICT
  STRATA_STATIC_ASSERT(CHAR_BIT == 8, "StrataID: CHAR_BIT must be 8.");
  STRATA_STATIC_ASSERT(sizeof(uint8_t) == 1, "StrataID: uint8_t must be 1 byte.");
  STRATA_STATIC_ASSERT(sizeof(uint16_t) == 2, "StrataID: uint16_t must be 2 bytes.");
  STRATA_STATIC_ASSERT(sizeof(uint32_t) == 4, "StrataID: uint32_t must be 4 bytes.");
  STRATA_STATIC_ASSERT(sizeof(uint64_t) == 8, "StrataID: uint64_t must be 8 bytes.");
  STRATA_STATIC_ASSERT(sizeof(strata_id_t) == 16, "StrataID: strata_id_t must be 16 bytes.");
  STRATA_STATIC_ASSERT(sizeof(strata_u128_t) == 16, "StrataID: strata_u128_t must be 16 bytes.");
#endif

/* ============================================================================
 * Internal helper types
 * ============================================================================ */

/**
 * @struct strata_lock_handle
 * @brief Platform-specific lock handle used by the persistence layer.
 *
 * Windows: opaque handle pointer.
 * POSIX: file descriptor.
 */
typedef struct strata_lock_handle {
#if defined(_WIN32) || defined(_WIN64)
  void *h; /**< Windows handle (opaque). */
#else
  int fd;  /**< POSIX file descriptor. */
#endif
} strata_lock_handle_t;

/**
 * @struct strata_fast_calib
 * @brief Calibration state for the FAST time source.
 *
 * This struct stores:
 *  - a base Unix time in ms,
 *  - a base counter value (TSC/perf counter/etc.),
 *  - scaling parameters (mul/shift),
 *  - and an indicator of counter kind.
 *
 * The exact semantics depend on the platform-specific FAST time backend.
 */
typedef struct strata_fast_calib {
  uint64_t base_unix_ms; /**< Base wall-clock time in ms. */
  uint64_t base_counter; /**< Base hardware counter value. */
  uint64_t mul_q;        /**< Fixed-point multiplier (Q format). */
  uint8_t  shift;        /**< Shift for fixed-point scaling. */
  uint8_t  counter_kind; /**< Identifies which counter backend is in use. */
  uint8_t  _pad8[6];     /**< Padding/reserved for future use. */
} strata_fast_calib_t;

/**
 * @struct strata_observer
 * @brief Observer callbacks for internal time "rebase" events.
 *
 * Rebase events occur when the generator adjusts its base time reference.
 */
typedef struct strata_observer {
  const void *user; /**< User pointer passed to callbacks. */

  /**
   * @brief Called when the generator rebases its base time.
   *
   * @param user            User pointer associated with the observer.
   * @param old_base_unix_ms Previous base time in ms since Unix epoch.
   * @param new_base_unix_ms New base time in ms since Unix epoch.
   * @param shifted_ms      Amount of shift applied (implementation-defined).
   */
  void (*on_rebase)(const void *user,
                    uint64_t old_base_unix_ms,
                    uint64_t new_base_unix_ms,
                    uint64_t shifted_ms);
} strata_observer_t;

/**
 * @struct strata_rebase_policy
 * @brief Policy thresholds for rebasing behavior.
 */
typedef struct strata_rebase_policy {
  uint64_t rebase_at_delta_ms; /**< Rebase when delta reaches this threshold. */
} strata_rebase_policy_t;

/**
 * @struct strata_fields
 * @brief Logical components that compose a 128-bit Strata ID.
 *
 * This is used by pack/unpack helpers.
 */
typedef struct strata_fields {
  uint64_t time_ms;  /**< Milliseconds since Unix epoch (or equivalent internal base). */
  uint32_t node_id;  /**< Node identifier (typically 24-bit used). */
  uint16_t boot_era; /**< Boot era value from persistence. */
  uint8_t  gen_id;   /**< Generator identifier (8-bit space). */
  uint16_t seq;      /**< Per-millisecond sequence counter. */
} strata_fields_t;

/* -------------------------------------------------------------------------- */
/* Packing helpers                                                            */
/* -------------------------------------------------------------------------- */

/**
 * @brief Compute the constant low-word prefix for an ID.
 *
 * Layout (low 64 bits):
 *  - [63:40] node_id (24 bits)
 *  - [39:24] boot_era
 *  - [23:16] gen_id
 *  - [15:0 ] seq (filled later)
 *
 * @param node_id  Node identifier (only low 24 bits are used).
 * @param boot_era Boot era.
 * @param gen_id   Generator identifier.
 * @return 64-bit prefix to be OR'ed with a 16-bit sequence number.
 */
static STRATA_FORCEINLINE uint64_t strata_lo_prefix(uint32_t node_id, uint16_t boot_era, uint8_t gen_id) {
  return ((uint64_t)(node_id & 0xFFFFFFu) << 40) |
         ((uint64_t)boot_era << 24) |
         ((uint64_t)gen_id << 16);
}

/* ============================================================================
 * Complete opaque structs
 * ============================================================================ */

/**
 * @struct strata_gen
 * @brief Single-generator internal state (publicly opaque as ::strata_gen_t).
 */
struct strata_gen {
  uint32_t node_id;  /**< Node identifier. */
  uint16_t boot_era; /**< Boot era read from persistence. */
  uint8_t  gen_id;   /**< Generator identifier (8-bit). */
  uint8_t  mode;     /**< ::strata_mode_t stored as byte. */

  uint16_t seq;      /**< Per-millisecond sequence number. */
  uint16_t _pad16;   /**< Padding/alignment. */

  uint32_t resync_mask; /**< FAST resync mask. */

  uint64_t prefix_lo; /**< Precomputed low-word prefix (node/era/gen). */
  uint64_t last_ms;   /**< Last emitted millisecond timestamp. */

  strata_fast_calib_t fast;        /**< FAST timing calibration. */
  strata_lock_handle_t lock_handle;/**< Persistence lock handle. */

  strata_observer_t obs; /**< Optional rebase observer. */

#if STRATA_ENABLE_UNSAFE
  uint32_t unsafe_flags;    /**< Unsafe mode feature flags. */
  void    *unsafe_user;     /**< Points to strata_unsafe_hooks_t (and associated user data). */
  void    *dist_lock_handle;/**< External/distributed lock handle. */
#else
  uint32_t _u32_pad;
  void    *_p_pad1;
  void    *_p_pad2;
#endif
};

/**
 * @struct strata_shared
 * @brief Shared-generator internal state (publicly opaque as ::strata_shared_t).
 *
 * Shared mode supports concurrent generation with per-thread ::strata_tls_t
 * caches, using atomic state to reserve sequence blocks.
 */
struct strata_shared {
  uint32_t node_id;  /**< Node identifier. */
  uint16_t boot_era; /**< Boot era read from persistence. */
  uint8_t  gen_id;   /**< Generator identifier (8-bit). */
  uint8_t  mode;     /**< ::strata_mode_t stored as byte. */

  uint32_t resync_mask; /**< FAST resync mask. */

  uint64_t prefix_lo; /**< Precomputed low-word prefix (node/era/gen). */

  strata_fast_calib_t fast;         /**< FAST timing calibration. */
  strata_lock_handle_t lock_handle; /**< Persistence lock handle. */

  atomic_uint_fast64_t base_unix_ms;       /**< Shared base time in ms since Unix epoch. */
  atomic_uint_fast64_t packed;             /**< Packed state: (delta<<16) | seq. */
  atomic_uint_fast64_t rebase_at_delta_ms; /**< Threshold for triggering rebase. */

  atomic_uint call_counter; /**< Debug/telemetry counter (implementation-defined). */

  strata_observer_t obs; /**< Optional rebase observer. */

#if STRATA_ENABLE_UNSAFE
  uint32_t unsafe_flags;     /**< Unsafe mode feature flags. */
  void    *unsafe_user;      /**< Points to strata_unsafe_hooks_t. */
  void    *dist_lock_handle; /**< External/distributed lock handle. */
#else
  uint32_t _u32_pad;
  void    *_p_pad1;
  void    *_p_pad2;
#endif
};

/**
 * @struct strata_id_mt
 * @brief Internal spinlock-protected wrapper around a single generator.
 *
 * This is an internal convenience wrapper; shared mode is the preferred
 * scalable multi-thread option.
 */
typedef struct strata_id_mt {
  atomic_int   lock;  /**< Spinlock (0 = unlocked, 1 = locked). */
  strata_gen_t inner; /**< Wrapped single-generator instance. */
} strata_id_mt_t;

/* ============================================================================
 * Internal API between .c files
 * ============================================================================ */

/**
 * @brief Issue a CPU relax hint for spin-wait loops (internal).
 */
void     strata__cpu_relax(void);

/**
 * @brief Read current time in milliseconds from the normal time source (internal).
 * @return Milliseconds since Unix epoch (or equivalent internal base).
 */
uint64_t strata__time_now_ms_normal(void);

/**
 * @brief Initialize FAST timing calibration for a single generator (internal).
 * @param g Generator instance.
 * @return ::STRATA_OK on success, otherwise negative ::strata_rc_t.
 */
int      strata__time_fast_init_id(strata_gen_t *g);

/**
 * @brief Read current time in milliseconds using FAST timing for a single generator (internal).
 * @param g Generator instance.
 * @return Current time in milliseconds.
 */
uint64_t strata__time_now_ms_fast_id(strata_gen_t *g);

/**
 * @brief Initialize FAST timing calibration for a shared generator (internal).
 * @param s Shared generator instance.
 * @return ::STRATA_OK on success, otherwise negative ::strata_rc_t.
 */
int      strata__time_fast_init_shared(strata_shared_t *s);

/**
 * @brief Read current time in milliseconds using FAST timing for a shared generator (internal).
 * @param s Shared generator instance.
 * @return Current time in milliseconds.
 */
uint64_t strata__time_now_ms_fast_shared(strata_shared_t *s);

/**
 * @brief Initialize persistence state for a single generator (internal).
 * @param g Generator instance.
 * @param boot_path Persistence path.
 * @return ::STRATA_OK on success, otherwise negative ::strata_rc_t.
 */
int      strata__persist_init_id(strata_gen_t *g, const char *boot_path);

/**
 * @brief Initialize persistence state for a shared generator (internal).
 * @param s Shared generator instance.
 * @param boot_path Persistence path.
 * @return ::STRATA_OK on success, otherwise negative ::strata_rc_t.
 */
int      strata__persist_init_shared(strata_shared_t *s, const char *boot_path);

/**
 * @brief Acquire persistence lock for a single generator (internal).
 * @param g Generator instance.
 * @param boot_path Persistence path.
 * @return ::STRATA_OK on success, otherwise negative ::strata_rc_t.
 */
int      strata__persist_lock_id(strata_gen_t *g, const char *boot_path);

/**
 * @brief Acquire persistence lock for a shared generator (internal).
 * @param s Shared generator instance.
 * @param boot_path Persistence path.
 * @return ::STRATA_OK on success, otherwise negative ::strata_rc_t.
 */
int      strata__persist_lock_shared(strata_shared_t *s, const char *boot_path);

/**
 * @brief Close persistence resources for a single generator (internal).
 * @param g Generator instance.
 */
void     strata__persist_close_id(strata_gen_t *g);

/**
 * @brief Close persistence resources for a shared generator (internal).
 * @param s Shared generator instance.
 */
void     strata__persist_close_shared(strata_shared_t *s);

/**
 * @brief Decode a 128-bit value from a 16-byte big-endian buffer (internal).
 * @param in16 Input buffer.
 * @return Decoded value.
 */
strata_u128_t strata_from_bytes_be(const uint8_t in16[16]);

/**
 * @brief Encode a 128-bit value into a 16-byte big-endian buffer (internal).
 * @param v Input value.
 * @param out16 Output buffer.
 */
void          strata_to_bytes_be(strata_u128_t v, uint8_t out16[16]);

/**
 * @brief Encode a 128-bit value as fixed-width Base32Hex (internal).
 * @param v Input value.
 * @param out27 Output buffer (26 chars + NUL).
 */
void strata_to_base32hex_be(strata_u128_t v, char out27[STRATA_BASE32_LEN]);

/**
 * @brief Decode a fixed-width Base32Hex string into a 128-bit value (internal).
 * @param in26 Input string (26 chars).
 * @param out Output value.
 * @return ::STRATA_OK on success, otherwise negative error code.
 */
int  strata_from_base32hex_be(const char in26[26], strata_u128_t* out);

/**
 * @brief Unpack an ID into its logical fields (internal).
 * @param v Input value.
 * @return Unpacked fields.
 */
strata_fields_t strata_unpack(strata_u128_t v);

/**
 * @brief Pack fields into an ID with validation (internal).
 * @param f Input fields.
 * @param out Output value.
 * @return ::STRATA_OK on success, otherwise negative error code.
 */
int             strata_pack_checked(const strata_fields_t* f, strata_u128_t* out);

/**
 * @brief Initialize internal MT wrapper (spinlock-protected) (internal).
 * @param g MT wrapper instance.
 * @param node_id Node identifier.
 * @param mode Generator mode.
 * @param boot_path Persistence path.
 * @param gen_id Generation/epoch identifier.
 * @return ::STRATA_OK on success, otherwise negative error code.
 */
int         strata_init_mt(strata_id_mt_t* g, uint32_t node_id, strata_mode_t mode,
                           const char* boot_path, uint32_t gen_id);

/**
 * @brief Generate next ID from internal MT wrapper (internal).
 * @param g MT wrapper instance.
 * @return Newly generated ID.
 */
strata_id_t strata_next_mt(strata_id_mt_t* g);

#ifdef __cplusplus
}
#endif

#endif /* STRATA_INTERNAL_H */
