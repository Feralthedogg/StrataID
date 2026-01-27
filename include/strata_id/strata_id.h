#ifndef STRATA_ID_STRATA_ID_H
#define STRATA_ID_STRATA_ID_H

/**
 * @file strata_id.h
 * @brief StrataID public API.
 *
 * This header defines the public C API for generating 128-bit IDs and
 * converting them to/from fixed-width Base32 strings.
 *
 * It also provides compile-time checked wrapper macros (STRATA_INIT, etc.)
 * that emit diagnostics when arguments are compile-time constants.
 */

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stddef.h>

#include "strata_config.h"
#include "strata_diag.h"
#include "strata_ctdiag.h"

/* ============================================================================
 * Build-time configuration
 * ============================================================================ */

#if STRATA_ENABLE_UNSAFE && STRATA_EMIT_UNSAFE_NOTES
/** @note No trailing semicolon here (file-scope pedantic). */
STRATA_DIAG_NOTE("StrataID note: UNSAFE APIs are enabled (caller must maintain invariants).")
#endif

/** @def STRATA_ID_BASE32_LEN @brief Fixed Base32 length (excluding NUL). */
#define STRATA_ID_BASE32_LEN 26u
/** @def STRATA_ID_BASE32_BUFSZ @brief Output buffer size for Base32 (including NUL). */
#define STRATA_ID_BASE32_BUFSZ (STRATA_ID_BASE32_LEN + 1u)

/* ============================================================================
 * Basic types
 * ============================================================================ */

/**
 * @struct strata_id
 * @brief 128-bit identifier represented as two 64-bit words.
 *
 * Treat this as an opaque value type; do not assume bit layout externally.
 */
typedef struct strata_id {
  uint64_t hi;
  uint64_t lo;
} strata_id_t;

/** @typedef strata_u128_t @brief Back-compat alias used by tests/internal code. */
typedef strata_id_t strata_u128_t;

/**
 * @brief Get the last OS error recorded by the persistence layer.
 * @return Platform-specific OS error code (e.g., errno / GetLastError()).
 */
uint32_t strata_last_os_error(void);

/**
 * @brief Debug helper: convert a 128-bit value to hex.
 *
 * Writes a NUL-terminated 32-hex-digit string into @p out33.
 *
 * @param v      Value to format.
 * @param out33  Output buffer (33 bytes): 32 hex digits + NUL.
 */
void strata_u128_to_hex(strata_u128_t v, char out33[33]);

/**
 * @enum strata_mode
 * @brief Generator operating mode.
 */
typedef enum strata_mode {
  /** Normal mode (robustness-focused). */
  STRATA_MODE_NORMAL = 0,
  /** Fast mode (throughput-focused). */
  STRATA_MODE_FAST   = 1
} strata_mode_t;

/**
 * @enum strata_rc
 * @brief Return codes for StrataID APIs.
 *
 * Non-negative indicates success (STRATA_OK == 0).
 * Negative values indicate failure.
 */
typedef enum strata_rc {
  /** Success. */
  STRATA_OK = 0,
  /** Invalid argument. */
  STRATA_ERR_ARG = -1,
  /** I/O failure. */
  STRATA_ERR_IO  = -2,
  /** Out of memory. */
  STRATA_ERR_OOM = -3,

  /** Clock-related failure. */
  STRATA_ERR_CLOCK = -10,
  /** Persistence layer failure. */
  STRATA_ERR_PERSIST = -11,

  /** node_id out of range at runtime. */
  STRATA_ERR_NODE_RANGE     = -12,
  /** Lock/CAS contention or conflict beyond retry policy. */
  STRATA_ERR_LOCK_CONFLICT  = -13,
  /** Time subsystem initialization failed. */
  STRATA_ERR_TIME_INIT = -14,
  /** Delta/time range invalid (implementation-defined). */
  STRATA_ERR_DELTA_RANGE = -15,
  /** Base32 parse/format error. */
  STRATA_ERR_BASE32 = -16,
  /** Boot-era persistence failed. */
  STRATA_ERR_BOOT_ERA_PERSIST = -17,

  /** block_size too large (checked API). */
  STRATA_ERR_BLOCK_TOO_LARGE = -20,

  /** Internal unexpected invariant violation. */
  STRATA_ERR_INTERNAL = -100
} strata_rc_t;

/* Opaque handles (definitions are private to the implementation). */
typedef struct strata_gen    strata_gen_t;    /**< Single-generator state (opaque). */
typedef struct strata_shared strata_shared_t; /**< Shared-generator state (opaque). */

/**
 * @struct strata_tls
 * @brief Per-thread cache for shared mode.
 *
 * Each thread must use a distinct instance of this struct.
 */
typedef struct strata_tls {
  uint64_t base_unix_ms_snapshot; /**< Cached base time snapshot (ms since Unix epoch). */
  uint64_t delta_ms;              /**< Cached delta (ms) applied to base snapshot. */
  uint16_t next_seq;              /**< Next sequence number to emit. */
  uint16_t end_seq;               /**< End of reserved sequence range. */
  uint32_t inited;                /**< Nonzero once initialized by shared generator. */
  uint32_t _pad32;                /**< Padding / reserved for alignment/future use. */
} strata_tls_t;

/* ============================================================================
 * Single-generator API
 * ============================================================================ */

/**
 * @brief Initialize a single generator instance.
 *
 * @param g         Generator storage provided by the caller.
 * @param node_id   Node identifier.
 * @param mode      Generator mode.
 * @param boot_path Path used by persistence layer (may be NULL if supported by impl).
 * @param gen_id    Generation/epoch identifier.
 *
 * @return STRATA_OK on success, otherwise a negative STRATA_ERR_* code.
 */
int  strata_init(strata_gen_t *g,
                 uint32_t node_id,
                 strata_mode_t mode,
                 const char *boot_path,
                 uint32_t gen_id);

/**
 * @brief Generate the next ID from a single generator.
 *
 * @param g   Initialized generator.
 * @param out Output ID.
 * @return STRATA_OK on success, otherwise a negative STRATA_ERR_* code.
 */
int  strata_next(strata_gen_t *g, strata_id_t *out);

/**
 * @brief Destroy a generator initialized by strata_init/strata_init_unsafe.
 * @param g Generator to destroy.
 */
void strata_destroy(strata_gen_t *g);

#if STRATA_ENABLE_UNSAFE

/**
 * @struct strata_unsafe_hooks
 * @brief Caller-provided hooks for unsafe initialization.
 *
 * Unsafe init allows custom boot-era persistence and a rebase notification hook.
 * The caller must maintain invariants expected by the generator.
 */
typedef struct strata_unsafe_hooks {
  /**
   * @brief Load boot-era value from caller storage.
   * @param user    User pointer passed at init time.
   * @param out_era Output boot-era value.
   * @return STRATA_OK on success, otherwise negative STRATA_ERR_*.
   */
  int  (*load_boot_era)(const void *user, uint64_t *out_era);

  /**
   * @brief Store boot-era value to caller storage.
   * @param user User pointer passed at init time.
   * @param era  Boot-era value to store.
   * @return STRATA_OK on success, otherwise negative STRATA_ERR_*.
   */
  int  (*store_boot_era)(const void *user, uint64_t era);

  /**
   * @warning Reentrancy
   * Do not call generator APIs from within this callback unless you provide
   * external exclusion and fully understand the shared-mode CAS interactions.
   *
   * @brief Notification that generator rebased its base time.
   * @param user            User pointer passed at init time.
   * @param new_base_unix_ms New base time (ms since Unix epoch).
   */
  void (*on_rebase)(const void *user, uint64_t new_base_unix_ms);
} strata_unsafe_hooks_t;

/**
 * @brief Initialize a generator using caller-provided persistence hooks.
 *
 * @param g       Generator storage.
 * @param node_id Node identifier.
 * @param mode    Generator mode.
 * @param hooks   Hook table (must remain valid for generator lifetime).
 * @param user    Opaque user pointer passed to hooks.
 * @param gen_id  Generation/epoch identifier.
 *
 * @return STRATA_OK on success, otherwise a negative STRATA_ERR_* code.
 */
int strata_init_unsafe(strata_gen_t *g,
                       uint32_t node_id,
                       strata_mode_t mode,
                       const strata_unsafe_hooks_t *hooks,
                       const void *user,
                       uint32_t gen_id);

#endif /* STRATA_ENABLE_UNSAFE */

/* ============================================================================
 * Shared-generator API
 * ============================================================================ */

/**
 * @brief Initialize a shared generator instance (multi-thread capable).
 *
 * @param s         Shared generator storage.
 * @param node_id   Node identifier.
 * @param mode      Generator mode.
 * @param boot_path Path used by persistence layer.
 * @param gen_id    Generation/epoch identifier.
 *
 * @return STRATA_OK on success, otherwise a negative STRATA_ERR_* code.
 */
int  strata_shared_init(strata_shared_t *s,
                        uint32_t node_id,
                        strata_mode_t mode,
                        const char *boot_path,
                        uint32_t gen_id);

/**
 * @brief Generate the next ID from a shared generator.
 *
 * @param s   Shared generator.
 * @param tls Per-thread cache state (distinct per thread).
 * @param out Output ID.
 * @return STRATA_OK on success, otherwise a negative STRATA_ERR_* code.
 */
int  strata_shared_next(strata_shared_t *s, strata_tls_t *tls, strata_id_t *out);

/**
 * @brief Generate the next ID with block reservation check.
 *
 * @param s          Shared generator.
 * @param tls        Per-thread cache state.
 * @param block_size Requested block reservation size.
 * @param out        Output ID.
 * @return STRATA_OK on success, otherwise a negative STRATA_ERR_* code.
 */
int  strata_shared_next_checked(strata_shared_t *s,
                                strata_tls_t *tls,
                                uint32_t block_size,
                                strata_id_t *out);

/**
 * @brief Destroy a shared generator initialized by strata_shared_init/_unsafe.
 * @param s Shared generator to destroy.
 */
void strata_shared_destroy(strata_shared_t *s);

#if STRATA_ENABLE_UNSAFE

/**
 * @brief Initialize a shared generator using caller-provided persistence hooks.
 *
 * @param s       Shared generator storage.
 * @param node_id Node identifier.
 * @param mode    Generator mode.
 * @param hooks   Hook table.
 * @param user    User pointer passed to hooks.
 * @param gen_id  Generation/epoch identifier.
 *
 * @return STRATA_OK on success, otherwise a negative STRATA_ERR_* code.
 */
int strata_shared_init_unsafe(strata_shared_t *s,
                              uint32_t node_id,
                              strata_mode_t mode,
                              const strata_unsafe_hooks_t *hooks,
                              const void *user,
                              uint32_t gen_id);

#endif /* STRATA_ENABLE_UNSAFE */

/* ============================================================================
 * Encoding / decoding
 * ============================================================================ */

/**
 * @brief Encode an ID into fixed-width Base32.
 *
 * @param id   Input ID.
 * @param out  Output buffer (STRATA_ID_BASE32_BUFSZ bytes; NUL-terminated).
 * @return Pointer to @p out on success.
 */
char *strata_id_to_base32(const strata_id_t *id, char out[STRATA_ID_BASE32_BUFSZ]);

/**
 * @brief Decode an ID from fixed-width Base32.
 *
 * @param s   Input string.
 * @param out Output ID.
 * @return STRATA_OK on success, otherwise STRATA_ERR_BASE32 (or STRATA_ERR_ARG).
 */
int   strata_id_from_base32(const char *s, strata_id_t *out);

/* ============================================================================
 * Compile-time checked wrappers
 * ============================================================================ */

/**
 * @def STRATA_INIT(g, node_id, mode, boot_path, gen_id)
 * @brief Wrapper for strata_init with compile-time checks for constant args.
 */
#define STRATA_INIT(g, node_id, mode, boot_path, gen_id) \
  ((void)STRATA_CT_CHECK_NODE_ID(node_id), \
   (void)STRATA_CT_CHECK_GEN_ID(gen_id), \
   (void)STRATA_CT_CHECK_MODE(mode), \
   (void)STRATA_CT_WARN_BOOT_PATH(boot_path), \
   strata_init((g), (node_id), (strata_mode_t)(mode), (boot_path), (gen_id)))

/**
 * @def STRATA_SHARED_INIT(s, node_id, mode, boot_path, gen_id)
 * @brief Wrapper for strata_shared_init with compile-time checks for constant args.
 */
#define STRATA_SHARED_INIT(s, node_id, mode, boot_path, gen_id) \
  ((void)STRATA_CT_CHECK_NODE_ID(node_id), \
   (void)STRATA_CT_CHECK_GEN_ID(gen_id), \
   (void)STRATA_CT_CHECK_MODE(mode), \
   (void)STRATA_CT_WARN_BOOT_PATH(boot_path), \
   strata_shared_init((s), (node_id), (strata_mode_t)(mode), (boot_path), (gen_id)))

/**
 * @def STRATA_SHARED_NEXT_CHECKED(s, tls, block_size, out)
 * @brief Wrapper for strata_shared_next_checked with constant-only block_size checks.
 */
#define STRATA_SHARED_NEXT_CHECKED(s, tls, block_size, out) \
  ((void)STRATA_CT_CHECK_BLOCK_SIZE(block_size), \
   strata_shared_next_checked((s), (tls), (uint32_t)(block_size), (out)))

#if STRATA_ENABLE_UNSAFE

/**
 * @def STRATA_INIT_UNSAFE(g, node_id, mode, hooks, user, gen_id)
 * @brief Wrapper for strata_init_unsafe with compile-time checks for constant args.
 */
#define STRATA_INIT_UNSAFE(g, node_id, mode, hooks, user, gen_id) \
  ((void)STRATA_CT_CHECK_NODE_ID(node_id), \
   (void)STRATA_CT_CHECK_GEN_ID(gen_id), \
   (void)STRATA_CT_CHECK_MODE(mode), \
   strata_init_unsafe((g), (node_id), (strata_mode_t)(mode), (hooks), (user), (gen_id)))

/**
 * @def STRATA_SHARED_INIT_UNSAFE(s, node_id, mode, hooks, user, gen_id)
 * @brief Wrapper for strata_shared_init_unsafe with compile-time checks for constant args.
 */
#define STRATA_SHARED_INIT_UNSAFE(s, node_id, mode, hooks, user, gen_id) \
  ((void)STRATA_CT_CHECK_NODE_ID(node_id), \
   (void)STRATA_CT_CHECK_GEN_ID(gen_id), \
   (void)STRATA_CT_CHECK_MODE(mode), \
   strata_shared_init_unsafe((s), (node_id), (strata_mode_t)(mode), (hooks), (user), (gen_id)))

#endif /* STRATA_ENABLE_UNSAFE */

/* ============================================================================
 * Optional allocation helpers (tests/bench convenience)
 * ============================================================================ */

/**
 * @brief Allocate a shared generator object (opaque).
 * @return Newly allocated shared generator, or NULL on allocation failure.
 */
strata_shared_t *strata_shared_new(void);

/**
 * @brief Free a shared generator allocated by strata_shared_new.
 * @param p Pointer to shared generator (may be NULL).
 */
void strata_shared_free(strata_shared_t *p);

/**
 * @brief Allocate a single generator object (opaque).
 * @return Newly allocated generator, or NULL on allocation failure.
 */
strata_gen_t *strata_gen_new(void);

/**
 * @brief Free a generator allocated by strata_gen_new.
 * @param p Pointer to generator (may be NULL).
 */
void strata_gen_free(strata_gen_t *p);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* STRATA_ID_STRATA_ID_H */
