#ifndef STRATA_ID_STRATA_CTDIAG_H
#define STRATA_ID_STRATA_CTDIAG_H

/**
 * @file strata_ctdiag.h
 * @brief Compile-time diagnostics helpers (errors and warnings).
 *
 * This header provides macros that emit diagnostics only when:
 *  - numeric arguments are compile-time constants, or
 *  - boot_path is a string literal / char array (safe to inspect).
 *
 * @note Design rules:
 *  - Passing NULL / pointers must never trigger indexing or pointer arithmetic.
 *  - Checks are no-ops on non-GCC/Clang compilers (portability-first fallback).
 */

#include <stddef.h>

#include "strata_config.h"

/* -------------------------------------------------------------------------- */
/* Compiler feature shims                                                     */
/* -------------------------------------------------------------------------- */

#if defined(__GNUC__) || defined(__clang__)

/**
 * @def STRATA_CONSTEXPR(x)
 * @brief True if @p x is known to be a compile-time constant.
 */
#define STRATA_CONSTEXPR(x) __builtin_constant_p(x)

/**
 * @def STRATA_CHOOSE(cond, a, b)
 * @brief Compile-time choose-expression that does not instantiate both branches.
 *
 * Only the selected branch is instantiated; this is critical for safety when
 * one branch would be ill-formed (e.g., indexing a pointer).
 *
 * @note `__builtin_choose_expr` requires a constant condition. This wrapper
 * guards with `__builtin_constant_p(cond)` to keep call sites resilient.
 */
#define STRATA_CHOOSE(cond, a, b) \
  __builtin_choose_expr((__builtin_constant_p(cond) ? (cond) : 0), (a), (b))

/**
 * @def STRATA_ATTR_ERROR(msg)
 * @brief Attribute that turns a referenced function into a hard compile error.
 */
#define STRATA_ATTR_ERROR(msg)      __attribute__((error(msg)))

/**
 * @def STRATA_ATTR_DEPRECATED(msg)
 * @brief Attribute used to emit a warning when referencing a symbol.
 *
 * Used to generate warnings for constant strings via deprecated inline functions.
 */
#define STRATA_ATTR_DEPRECATED(msg) __attribute__((deprecated(msg)))

/**
 * @def STRATA_TYPES_COMPAT(a, b)
 * @brief True if type of @p a is compatible with type @p b (GCC/Clang).
 */
#define STRATA_TYPES_COMPAT(a, b) __builtin_types_compatible_p(__typeof__(a), b)

#else

#define STRATA_CONSTEXPR(x) (0)
#define STRATA_CHOOSE(cond, a, b) (b)

#define STRATA_ATTR_ERROR(msg)
#define STRATA_ATTR_DEPRECATED(msg)

#define STRATA_TYPES_COMPAT(a, b) (0)

#endif

/* -------------------------------------------------------------------------- */
/* Hard compile-time errors (declarations only)                               */
/* -------------------------------------------------------------------------- */

/**
 * @brief CT error: block_size must not be 0 (constant argument).
 * @internal
 */
STRATA_ATTR_ERROR("StrataID: block_size must not be 0 when passed as a constant.")
void strata__cterr_block_zero(void);

/**
 * @brief CT error: block_size too large (constant argument).
 * @internal
 */
STRATA_ATTR_ERROR("StrataID: block_size is too large (max 65535) when passed as a constant.")
void strata__cterr_block_too_large(void);

/**
 * @brief CT error: mode out of range (constant argument).
 * @internal
 */
STRATA_ATTR_ERROR("StrataID: mode is out of range when passed as a constant.")
void strata__cterr_mode_range(void);

/**
 * @brief CT error: node_id out of range (constant argument).
 * @internal
 */
STRATA_ATTR_ERROR("StrataID: node_id is out of range when passed as a constant.")
void strata__cterr_node_id_range(void);

/**
 * @brief CT error: gen_id out of range (constant argument).
 * @internal
 */
STRATA_ATTR_ERROR("StrataID: gen_id is out of range when passed as a constant.")
void strata__cterr_gen_id_range(void);

/* -------------------------------------------------------------------------- */
/* Soft compile-time warnings (inline bodies required)                         */
/* -------------------------------------------------------------------------- */

/**
 * @brief CT warning: boot_path long for Windows portability.
 * @internal
 */
STRATA_ATTR_DEPRECATED(
  "boot_path is long for Windows portability; consider a shorter path or an extended-path prefix."
)
static inline void strata__ctwarn_boot_path_long_win(void) { }

/**
 * @brief CT warning: boot_path long for POSIX portability.
 * @internal
 */
STRATA_ATTR_DEPRECATED(
  "boot_path is long for POSIX portability; consider a shorter path."
)
static inline void strata__ctwarn_boot_path_long_posix(void) { }

/**
 * @brief CT warning: boot_path looks POSIX-absolute on Windows.
 * @internal
 */
STRATA_ATTR_DEPRECATED(
  "boot_path looks like a POSIX absolute path on Windows (starts with '/'); consider using a Windows-style path."
)
static inline void strata__ctwarn_boot_path_posix_abs_on_win(void) { }

/* -------------------------------------------------------------------------- */
/* Range constraints (override as needed)                                     */
/* -------------------------------------------------------------------------- */

/**
 * @def STRATA_NODE_ID_MAX
 * @brief Maximum allowed node_id for constant checks (inclusive).
 */
#ifndef STRATA_NODE_ID_MAX
  #define STRATA_NODE_ID_MAX 0xFFFFFFu
#endif

/**
 * @def STRATA_GEN_ID_MAX
 * @brief Maximum allowed gen_id for constant checks (inclusive).
 */
#ifndef STRATA_GEN_ID_MAX
  #define STRATA_GEN_ID_MAX 0xFFu
#endif

/* -------------------------------------------------------------------------- */
/* Constant-only numeric checks                                               */
/* -------------------------------------------------------------------------- */

/**
 * @def STRATA_CT_CHECK_NODE_ID(node_id)
 * @brief Emit a hard error if constant @p node_id exceeds STRATA_NODE_ID_MAX.
 *
 * If @p node_id is not a compile-time constant, this macro evaluates to 0 and
 * emits no diagnostics.
 */
#if STRATA_UNSAFE_CT_DISABLE_NODE_ID
  #define STRATA_CT_CHECK_NODE_ID(node_id) 0
#else
  #define STRATA_CT_CHECK_NODE_ID(node_id) \
    STRATA_CHOOSE( \
      STRATA_CONSTEXPR(node_id), \
        STRATA_CHOOSE( \
          ((unsigned long long)(node_id) > (unsigned long long)STRATA_NODE_ID_MAX), \
          (strata__cterr_node_id_range(), 0), \
          0), \
      0)
#endif

/**
 * @def STRATA_CT_CHECK_GEN_ID(gen_id)
 * @brief Emit a hard error if constant @p gen_id exceeds STRATA_GEN_ID_MAX.
 *
 * If @p gen_id is not a compile-time constant, this macro evaluates to 0 and
 * emits no diagnostics.
 */
#if STRATA_UNSAFE_CT_DISABLE_GEN_ID
  #define STRATA_CT_CHECK_GEN_ID(gen_id) 0
#else
  #define STRATA_CT_CHECK_GEN_ID(gen_id) \
    STRATA_CHOOSE( \
      STRATA_CONSTEXPR(gen_id), \
        STRATA_CHOOSE( \
          ((unsigned long long)(gen_id) > (unsigned long long)STRATA_GEN_ID_MAX), \
          (strata__cterr_gen_id_range(), 0), \
          0), \
      0)
#endif

/**
 * @def STRATA_CT_CHECK_MODE(mode)
 * @brief Emit a hard error if constant @p mode is not 0 or 1.
 *
 * Policy: only {0,1} are accepted in constant form (NORMAL/FAST).
 */
#if STRATA_UNSAFE_CT_DISABLE_MODE
  #define STRATA_CT_CHECK_MODE(mode) 0
#else
  #define STRATA_CT_CHECK_MODE(mode) \
    STRATA_CHOOSE( \
      STRATA_CONSTEXPR(mode), \
        STRATA_CHOOSE( \
          (((int)(mode) != 0) && ((int)(mode) != 1)), \
          (strata__cterr_mode_range(), 0), \
          0), \
      0)
#endif

/**
 * @def STRATA_CT_CHECK_BLOCK_ZERO(block_size)
 * @brief Emit a hard error if constant @p block_size is 0.
 * @internal
 */
#if STRATA_UNSAFE_CT_DISABLE_BLOCK_ZERO
  #define STRATA_CT_CHECK_BLOCK_ZERO(block_size) 0
#else
  #define STRATA_CT_CHECK_BLOCK_ZERO(block_size) \
    STRATA_CHOOSE( \
      ((unsigned long long)(block_size) == 0ull), \
      (strata__cterr_block_zero(), 0), \
      0)
#endif

/**
 * @def STRATA_CT_CHECK_BLOCK_TOO_LARGE(block_size)
 * @brief Emit a hard error if constant @p block_size exceeds 65535.
 * @internal
 */
#if STRATA_UNSAFE_CT_DISABLE_BLOCK_TOO_LARGE
  #define STRATA_CT_CHECK_BLOCK_TOO_LARGE(block_size) 0
#else
  #define STRATA_CT_CHECK_BLOCK_TOO_LARGE(block_size) \
    STRATA_CHOOSE( \
      ((unsigned long long)(block_size) > 65535ull), \
      (strata__cterr_block_too_large(), 0), \
      0)
#endif

/**
 * @def STRATA_CT_CHECK_BLOCK_SIZE(block_size)
 * @brief Validate block_size only when @p block_size is a compile-time constant.
 *
 * Combines:
 *  - block_size != 0
 *  - block_size <= 65535
 *
 * Evaluates to 0 in all cases (safe in comma expressions).
 */
#define STRATA_CT_CHECK_BLOCK_SIZE(block_size) \
  STRATA_CHOOSE( \
    STRATA_CONSTEXPR(block_size), \
    (STRATA_CT_CHECK_BLOCK_ZERO(block_size) + STRATA_CT_CHECK_BLOCK_TOO_LARGE(block_size)), \
    0)

/* -------------------------------------------------------------------------- */
/* boot_path warnings: only for string literals / char arrays                 */
/* -------------------------------------------------------------------------- */

/**
 * @def STRATA_CT_ON_WINDOWS
 * @brief 1 if compiling for Windows, otherwise 0.
 */
#if defined(_WIN32) || defined(_WIN64)
  #define STRATA_CT_ON_WINDOWS 1
#else
  #define STRATA_CT_ON_WINDOWS 0
#endif

/**
 * @def STRATA_CT_WIN_PATH_WARN_LEN
 * @brief Windows warning threshold for literal boot_path length (bytes, incl. NUL).
 */
#ifndef STRATA_CT_WIN_PATH_WARN_LEN
  #ifdef STRATA_BOOT_PATH_WARN_MAX_WIN
    #define STRATA_CT_WIN_PATH_WARN_LEN STRATA_BOOT_PATH_WARN_MAX_WIN
  #else
    #define STRATA_CT_WIN_PATH_WARN_LEN 240u
  #endif
#endif

/**
 * @def STRATA_CT_POSIX_PATH_WARN_LEN
 * @brief POSIX warning threshold for literal boot_path length (bytes, incl. NUL).
 */
#ifndef STRATA_CT_POSIX_PATH_WARN_LEN
  #ifdef STRATA_BOOT_PATH_WARN_MAX_POSIX
    #define STRATA_CT_POSIX_PATH_WARN_LEN STRATA_BOOT_PATH_WARN_MAX_POSIX
  #else
    #define STRATA_CT_POSIX_PATH_WARN_LEN 1024u
  #endif
#endif

/**
 * @def STRATA_CT_IS_CHAR_ARRAY(x)
 * @brief True if @p x is a string literal / char array (not a pointer).
 *
 * This gate is critical: only when true is it safe to use sizeof(x) as the
 * array length and to read x[0].
 */
#define STRATA_CT_IS_CHAR_ARRAY(x) \
  (STRATA_TYPES_COMPAT((x), char[sizeof(x)]) || STRATA_TYPES_COMPAT((x), const char[sizeof(x)]))

#if STRATA_BOOT_PATH_WARNINGS

  /**
   * @def STRATA_CT_WARN_BOOT_PATH_LONG_WIN(path)
   * @brief Warn if Windows build sees a long boot_path literal.
   * @internal
   */
  #if STRATA_UNSAFE_CT_DISABLE_BOOT_PATH_LONG_WIN
    #define STRATA_CT_WARN_BOOT_PATH_LONG_WIN(path) 0
  #else
    #define STRATA_CT_WARN_BOOT_PATH_LONG_WIN(path) \
      STRATA_CHOOSE( \
        (STRATA_CT_ON_WINDOWS && ((sizeof(path) - 1u) > (size_t)STRATA_CT_WIN_PATH_WARN_LEN)), \
        (strata__ctwarn_boot_path_long_win(), 0), \
        0)
  #endif

  /**
   * @def STRATA_CT_WARN_BOOT_PATH_LONG_POSIX(path)
   * @brief Warn if POSIX build sees a long boot_path literal.
   * @internal
   */
  #if STRATA_UNSAFE_CT_DISABLE_BOOT_PATH_LONG_POSIX
    #define STRATA_CT_WARN_BOOT_PATH_LONG_POSIX(path) 0
  #else
    #define STRATA_CT_WARN_BOOT_PATH_LONG_POSIX(path) \
      STRATA_CHOOSE( \
        (!STRATA_CT_ON_WINDOWS && ((sizeof(path) - 1u) > (size_t)STRATA_CT_POSIX_PATH_WARN_LEN)), \
        (strata__ctwarn_boot_path_long_posix(), 0), \
        0)
  #endif

  /**
   * @def STRATA_CT_WARN_BOOT_PATH_POSIX_ABS_ON_WIN(path)
   * @brief Warn if Windows build sees a POSIX absolute path literal (starts with '/').
   * @internal
   *
   * @note This macro must only be used when STRATA_CT_IS_CHAR_ARRAY(path) is true,
   * ensuring it is safe to read path[0].
   */
  #if STRATA_UNSAFE_CT_DISABLE_BOOT_PATH_POSIX_ABS_ON_WIN
    #define STRATA_CT_WARN_BOOT_PATH_POSIX_ABS_ON_WIN(path) 0
  #else
    #define STRATA_CT_WARN_BOOT_PATH_POSIX_ABS_ON_WIN(path) \
      STRATA_CHOOSE( \
        (STRATA_CT_ON_WINDOWS && (((const char*)(path))[0] == '/')), \
        (strata__ctwarn_boot_path_posix_abs_on_win(), 0), \
        0)
  #endif

  /**
   * @def STRATA_CT_WARN_BOOT_PATH_IMPL(path)
   * @brief Apply all literal boot_path warnings (internal).
   * @internal
   */
  #define STRATA_CT_WARN_BOOT_PATH_IMPL(path) \
    ( \
      STRATA_CT_WARN_BOOT_PATH_LONG_WIN(path) \
      + \
      STRATA_CT_WARN_BOOT_PATH_LONG_POSIX(path) \
      + \
      STRATA_CT_WARN_BOOT_PATH_POSIX_ABS_ON_WIN(path) \
    )

  /**
   * @def STRATA_CT_WARN_BOOT_PATH(path)
   * @brief Public boot_path warning entry point.
   *
   * If @p path is a string literal / char array, applies portability warnings.
   * Otherwise does nothing (and never touches path[0]).
   */
  #define STRATA_CT_WARN_BOOT_PATH(path) \
    STRATA_CHOOSE( \
      STRATA_CT_IS_CHAR_ARRAY(path), \
      (STRATA_CT_WARN_BOOT_PATH_IMPL(path) + 0), \
      0)

#else

  /** @def STRATA_CT_WARN_BOOT_PATH(path) @brief boot_path warnings disabled. */
  #define STRATA_CT_WARN_BOOT_PATH(path) 0

#endif

#endif /* STRATA_ID_STRATA_CTDIAG_H */
