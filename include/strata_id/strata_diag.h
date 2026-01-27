#ifndef STRATA_ID_STRATA_DIAG_H
#define STRATA_ID_STRATA_DIAG_H

/**
 * @file strata_diag.h
 * @brief Build-time note emission utilities.
 *
 * Provides STRATA_DIAG_NOTE("...") which:
 *  - emits a compiler "message" pragma,
 *  - and also emits a unique typedef so it is valid at file scope.
 *
 * Example:
 * @code
 *   STRATA_DIAG_NOTE("StrataID: UNSAFE APIs enabled");
 * @endcode
 */

/* -------------------------------------------------------------------------- */
/* Stringify helpers                                                          */
/* -------------------------------------------------------------------------- */

/**
 * @def STRATA_STR_IMPL(x)
 * @brief Stringify tokens without expanding macros.
 */
#define STRATA_STR_IMPL(x) #x

/**
 * @def STRATA_STR(x)
 * @brief Stringify tokens after expanding macros.
 */
#define STRATA_STR(x)      STRATA_STR_IMPL(x)

/* -------------------------------------------------------------------------- */
/* Token pasting                                                              */
/* -------------------------------------------------------------------------- */

/**
 * @def STRATA_CAT2(a, b)
 * @brief Token paste without extra expansion step.
 */
#define STRATA_CAT2(a, b) a##b

/**
 * @def STRATA_CAT(a, b)
 * @brief Token paste with expansion (two-step pattern).
 */
#define STRATA_CAT(a, b)  STRATA_CAT2(a, b)

/* -------------------------------------------------------------------------- */
/* Unique name helper                                                         */
/* -------------------------------------------------------------------------- */

/**
 * @def STRATA_UNIQ(name)
 * @brief Create a translation-unit-unique identifier.
 *
 * Uses __COUNTER__ when available, otherwise falls back to __LINE__.
 */
#if defined(__COUNTER__)
  #define STRATA_UNIQ(name) STRATA_CAT(name, __COUNTER__)
#else
  #define STRATA_UNIQ(name) STRATA_CAT(name, __LINE__)
#endif

/* -------------------------------------------------------------------------- */
/* Pragma wrapper                                                             */
/* -------------------------------------------------------------------------- */

/**
 * @def STRATA_DIAG_PRAGMA(x)
 * @brief Portable pragma wrapper for macros.
 *
 * MSVC uses __pragma(x). Others use _Pragma("...") with a string argument.
 */
#if defined(_MSC_VER)
  #define STRATA_DIAG_PRAGMA(x) __pragma(x)
#else
  #define STRATA_DIAG_PRAGMA(x) _Pragma(STRATA_STR(x))
#endif

/* -------------------------------------------------------------------------- */
/* Public macro                                                               */
/* -------------------------------------------------------------------------- */

/**
 * @def STRATA_DIAG_NOTE(msg)
 * @brief Emit a build-time informational note.
 *
 * This macro is usable at file scope and inside functions. A trailing semicolon
 * is allowed because the expansion includes a typedef declaration:
 * @code
 *   STRATA_DIAG_NOTE("hello");  // OK at file scope
 * @endcode
 *
 * Internals:
 *  - pragma message emits the note in compiler output.
 *  - typedef ensures the line remains a valid declaration at file scope.
 */
#define STRATA_DIAG_NOTE(msg)                      \
  STRATA_DIAG_PRAGMA(message(msg))                 \
  typedef int STRATA_UNIQ(strata__diag_note_t_)

#endif /* STRATA_ID_STRATA_DIAG_H */
