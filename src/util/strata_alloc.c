#include <stdlib.h>
#include "strata_internal.h"

/**
 * @file strata_alloc.c
 * @brief Allocate a zero-initialized shared generator object.
 *
 * This is a convenience helper primarily intended for tests/benchmarks and
 * simple integrations that prefer heap allocation over stack/static storage.
 *
 * The returned object is zero-initialized via @c calloc, which matches the
 * expectation that internal fields start in a known "not initialized" state.
 *
 * @return Pointer to a newly allocated shared generator object on success,
 *         or @c NULL if allocation fails.
 *
 * @note The concrete type is private (opaque) in the public API; this helper
 * allocates the internal implementation struct.
 *
 * @see strata_shared_free
 */
strata_shared_t *strata_shared_new(void) {
  return (strata_shared_t*)calloc(1, sizeof(struct strata_shared));
}

/**
 * @brief Free a shared generator object allocated by ::strata_shared_new.
 *
 * @param p Pointer returned by ::strata_shared_new. May be @c NULL.
 *
 * @note This function does not call ::strata_shared_destroy. If the generator
 * was initialized, you should call ::strata_shared_destroy first to release
 * OS resources (locks, files, mappings, etc.) owned by the generator, then
 * call this to free memory.
 *
 * @see strata_shared_new
 * @see strata_shared_destroy
 */
void strata_shared_free(strata_shared_t *p) {
  free(p);
}

/**
 * @brief Allocate a zero-initialized single-generator object.
 *
 * Convenience helper primarily intended for tests/benchmarks and integrations
 * that prefer heap allocation.
 *
 * @return Pointer to a newly allocated generator object on success,
 *         or @c NULL if allocation fails.
 *
 * @note The concrete type is private (opaque) in the public API; this helper
 * allocates the internal implementation struct.
 *
 * @see strata_gen_free
 */
strata_gen_t *strata_gen_new(void) {
  return (strata_gen_t*)calloc(1, sizeof(struct strata_gen));
}

/**
 * @brief Free a generator object allocated by ::strata_gen_new.
 *
 * @param p Pointer returned by ::strata_gen_new. May be @c NULL.
 *
 * @note This function does not call ::strata_destroy. If the generator was
 * initialized, call ::strata_destroy first to release any owned resources,
 * then call this to free memory.
 *
 * @see strata_gen_new
 * @see strata_destroy
 */
void strata_gen_free(strata_gen_t *p) {
  free(p);
}
