#ifndef STRATA_CONFIG_H
#define STRATA_CONFIG_H

/**
 * @file strata_config.h
 * @brief Build-time configuration knobs.
 *
 * This header defines compile-time switches that control strictness, portability
 * requirements, and library-generated diagnostics.
 *
 * Override defaults via compiler definitions, e.g.:
 * @code
 *   -DSTRATA_STRICT=0
 *   -DSTRATA_REQUIRE_LOCKFREE64=0
 *   -DSTRATA_CACHELINE_BYTES=64
 *   -DSTRATA_BOOT_PATH_WARNINGS=0
 * @endcode
 *
 * @note These are build-time knobs, not runtime configuration.
 */

/* -------------------------------------------------------------------------- */
/* Global strictness / safety posture                                          */
/* -------------------------------------------------------------------------- */

/**
 * @def STRATA_STRICT
 * @brief Master strictness switch.
 *
 * When enabled, the library prefers "fail fast" at build-time and applies
 * stronger portability/sanity requirements.
 *
 * @note STRATA_STRICT controls the default values of STRATA_REQUIRE_* and
 *       STRATA_BOOT_PATH_WARNINGS (you can still override them explicitly).
 */
#ifndef STRATA_STRICT
#define STRATA_STRICT 1
#endif

/**
 * @def STRATA_ENABLE_UNSAFE
 * @brief Enables compilation of unsafe APIs/paths.
 *
 * Unsafe APIs generally require callers to maintain additional invariants
 * (custom persistence hooks, reentrancy constraints, etc.).
 */
#ifndef STRATA_ENABLE_UNSAFE
#define STRATA_ENABLE_UNSAFE 0
#endif

/* -------------------------------------------------------------------------- */
/* Portability / correctness requirements                                      */
/* -------------------------------------------------------------------------- */

/**
 * @def STRATA_REQUIRE_LOCKFREE64
 * @brief Require that 64-bit atomics are lock-free on this platform.
 *
 * If enabled, building on targets where 64-bit atomics are not lock-free may
 * fail (or produce strong diagnostics), depending on implementation.
 */
#ifndef STRATA_REQUIRE_LOCKFREE64
  #if STRATA_STRICT
    #define STRATA_REQUIRE_LOCKFREE64 1
  #else
    #define STRATA_REQUIRE_LOCKFREE64 0
  #endif
#endif

/**
 * @def STRATA_REQUIRE_CACHELINE_SANITY
 * @brief Require cacheline assumptions to be sane.
 *
 * Used to prevent pathological cacheline values from silently degrading layout
 * and performance expectations.
 */
#ifndef STRATA_REQUIRE_CACHELINE_SANITY
  #if STRATA_STRICT
    #define STRATA_REQUIRE_CACHELINE_SANITY 1
  #else
    #define STRATA_REQUIRE_CACHELINE_SANITY 0
  #endif
#endif

/**
 * @def STRATA_CACHELINE_BYTES
 * @brief Assumed cacheline size used for sanity checks (bytes).
 *
 * Only used when STRATA_REQUIRE_CACHELINE_SANITY=1.
 */
#ifndef STRATA_CACHELINE_BYTES
#define STRATA_CACHELINE_BYTES 64u
#endif

/**
 * @def STRATA_REQUIRE_FAST_RESYNC_RANGE
 * @brief Require fast-resync ranges/configuration to be within safe limits.
 *
 * If enabled, compilation enforces constraints needed for "fast resync"
 * behavior to remain safe/efficient on the target.
 */
#ifndef STRATA_REQUIRE_FAST_RESYNC_RANGE
  #if STRATA_STRICT
    #define STRATA_REQUIRE_FAST_RESYNC_RANGE 1
  #else
    #define STRATA_REQUIRE_FAST_RESYNC_RANGE 0
  #endif
#endif

/**
 * @def STRATA_EMIT_UNSAFE_NOTES
 * @brief Emit build notes when unsafe features are enabled.
 *
 * Useful for CI visibility without failing the build.
 */
#ifndef STRATA_EMIT_UNSAFE_NOTES
#define STRATA_EMIT_UNSAFE_NOTES 1
#endif

/* -------------------------------------------------------------------------- */
/* Compile-time diagnostic toggles (library-generated warnings/errors only)    */
/* -------------------------------------------------------------------------- */

/**
 * @def STRATA_UNSAFE_CT_DISABLE_NODE_ID
 * @brief Disable compile-time diagnostics for constant node_id validation.
 */
#ifndef STRATA_UNSAFE_CT_DISABLE_NODE_ID
#define STRATA_UNSAFE_CT_DISABLE_NODE_ID 0
#endif

/**
 * @def STRATA_UNSAFE_CT_DISABLE_GEN_ID
 * @brief Disable compile-time diagnostics for constant gen_id validation.
 */
#ifndef STRATA_UNSAFE_CT_DISABLE_GEN_ID
#define STRATA_UNSAFE_CT_DISABLE_GEN_ID 0
#endif

/**
 * @def STRATA_UNSAFE_CT_DISABLE_MODE
 * @brief Disable compile-time diagnostics for constant mode validation.
 */
#ifndef STRATA_UNSAFE_CT_DISABLE_MODE
#define STRATA_UNSAFE_CT_DISABLE_MODE 0
#endif

/**
 * @def STRATA_UNSAFE_CT_DISABLE_BLOCK_ZERO
 * @brief Disable compile-time diagnostics for constant block_size == 0.
 */
#ifndef STRATA_UNSAFE_CT_DISABLE_BLOCK_ZERO
#define STRATA_UNSAFE_CT_DISABLE_BLOCK_ZERO 0
#endif

/**
 * @def STRATA_UNSAFE_CT_DISABLE_BLOCK_TOO_LARGE
 * @brief Disable compile-time diagnostics for constant block_size too large.
 */
#ifndef STRATA_UNSAFE_CT_DISABLE_BLOCK_TOO_LARGE
#define STRATA_UNSAFE_CT_DISABLE_BLOCK_TOO_LARGE 0
#endif

/**
 * @def STRATA_UNSAFE_CT_DISABLE_BOOT_PATH_LONG_WIN
 * @brief Disable compile-time warnings for long Windows boot_path literals.
 */
#ifndef STRATA_UNSAFE_CT_DISABLE_BOOT_PATH_LONG_WIN
#define STRATA_UNSAFE_CT_DISABLE_BOOT_PATH_LONG_WIN 0
#endif

/**
 * @def STRATA_UNSAFE_CT_DISABLE_BOOT_PATH_LONG_POSIX
 * @brief Disable compile-time warnings for long POSIX boot_path literals.
 */
#ifndef STRATA_UNSAFE_CT_DISABLE_BOOT_PATH_LONG_POSIX
#define STRATA_UNSAFE_CT_DISABLE_BOOT_PATH_LONG_POSIX 0
#endif

/**
 * @def STRATA_UNSAFE_CT_DISABLE_BOOT_PATH_POSIX_ABS_ON_WIN
 * @brief Disable compile-time warnings for POSIX-absolute boot_path on Windows.
 */
#ifndef STRATA_UNSAFE_CT_DISABLE_BOOT_PATH_POSIX_ABS_ON_WIN
#define STRATA_UNSAFE_CT_DISABLE_BOOT_PATH_POSIX_ABS_ON_WIN 0
#endif

/* -------------------------------------------------------------------------- */
/* boot_path constant-string warnings                                          */
/* -------------------------------------------------------------------------- */

/**
 * @def STRATA_BOOT_PATH_WARNINGS
 * @brief Enable compile-time warnings for constant boot_path strings.
 *
 * @note Requires -Wdeprecated-declarations to be enabled (project enables it by default).
 */
#ifndef STRATA_BOOT_PATH_WARNINGS
  #if STRATA_STRICT
    #define STRATA_BOOT_PATH_WARNINGS 1
  #else
    #define STRATA_BOOT_PATH_WARNINGS 0
  #endif
#endif

/**
 * @def STRATA_BOOT_PATH_WARN_MAX_WIN
 * @brief Windows boot_path warning threshold (bytes including NUL).
 *
 * Conservative portability-oriented limit used for warnings (not hard errors).
 */
#ifndef STRATA_BOOT_PATH_WARN_MAX_WIN
#define STRATA_BOOT_PATH_WARN_MAX_WIN 240u
#endif

/**
 * @def STRATA_BOOT_PATH_WARN_MAX_POSIX
 * @brief POSIX boot_path warning threshold (bytes including NUL).
 *
 * Conservative portability-oriented limit used for warnings (not hard errors).
 */
#ifndef STRATA_BOOT_PATH_WARN_MAX_POSIX
#define STRATA_BOOT_PATH_WARN_MAX_POSIX 1024u
#endif

#endif /* STRATA_CONFIG_H */
