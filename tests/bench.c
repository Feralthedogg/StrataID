/**
 * @file bench.c
 * @brief Minimal throughput/validation benchmark for the shared StrataID generator.
 *
 * This program exercises the shared generator hot path by generating a large
 * number of IDs using a per-thread TLS cache (::strata_tls_t).
 *
 * Usage:
 * @code
 *   bench [count] [block_size]
 * @endcode
 *
 * Arguments:
 *  - @p count      Number of IDs to generate (default: 1,000,000).
 *  - @p block_size TLS reservation size passed to ::STRATA_SHARED_NEXT_CHECKED
 *                  (default: 256). Valid range is 1..65535.
 *
 * Notes:
 *  - The generator is initialized in ::STRATA_MODE_FAST.
 *  - boot_path is NULL, so the library chooses a platform default persistence path.
 *  - The program computes a simple XOR accumulator over all generated IDs to
 *    prevent the loop from being optimized away.
 *
 * Threading:
 *  - This benchmark is single-threaded, but it uses the shared-generator API
 *    and TLS cache as intended. For multi-thread throughput testing, each
 *    thread must use its own ::strata_tls_t instance.
 */

#include <stdio.h>
#include <stdlib.h>
#include <inttypes.h>

#include "strata_id/strata_id.h"

/**
 * @brief Entry point for the shared generator benchmark.
 *
 * @param argc Argument count.
 * @param argv Argument vector.
 * @return 0 on success, non-zero on failure.
 */
int main(int argc, char** argv) {
  /**
   * Allocate the shared generator as an opaque handle.
   *
   * @note ::strata_shared_new zero-initializes the object via calloc.
   */
  strata_shared_t *s = strata_shared_new();
  if (!s) {
    fprintf(stderr, "alloc failed\n");
    return 1;
  }

  /**
   * Per-thread cache (TLS) for shared mode.
   *
   * This cache is required for the fast path: it stores a reserved block of
   * sequence numbers so most calls avoid atomic contention.
   *
   * @note In a multi-thread benchmark, each thread must have its own tls.
   */
  strata_tls_t tls = (strata_tls_t){0};

  /**
   * Initialize the shared generator with compile-time checked wrapper.
   *
   * Parameters:
   *  - node_id: 0x123456 (24-bit range)
   *  - mode   : FAST mode (uses monotonic-derived time approximation)
   *  - boot_path: NULL -> library chooses default persistence path
   *  - gen_id : 0xFF (library maps 0xFF -> 1 for legacy compatibility)
   */
  int rc = STRATA_SHARED_INIT(s, 0x123456u, STRATA_MODE_FAST, NULL, 0xFFu);
  if (rc != 0) {
    fprintf(stderr, "init rc=%d\n", rc);
    strata_shared_free(s);
    return 1;
  }

  /**
   * Accumulator used to keep the compiler from removing the loop as dead code.
   */
  uint64_t acc = 0;

  /**
   * Parse optional CLI arguments.
   *
   * @note Inputs are parsed as unsigned integers with base 10.
   */
  uint64_t n = (argc > 1) ? (uint64_t)strtoull(argv[1], NULL, 10) : 1000001ULL;
  uint32_t block = (argc > 2) ? (uint32_t)strtoul(argv[2], NULL, 10) : 256u;

  /**
   * Validate block_size range expected by the shared checked API.
   */
  if (block == 0 || block > 65535u) {
    fprintf(stderr, "invalid block_size (1..65535)\n");
    strata_shared_destroy(s);
    strata_shared_free(s);
    return 1;
  }

  /**
   * Generate @p n IDs, reserving @p block sequence values per refill.
   *
   * The checked API performs runtime validation of block_size (and the build
   * wrapper can emit compile-time errors if block_size is constant and invalid).
   */
  for (uint64_t i = 0; i < n; ++i) {
    strata_id_t id;
    rc = STRATA_SHARED_NEXT_CHECKED(s, &tls, block, &id);
    if (rc != 0) {
      fprintf(stderr, "next rc=%d at i=%" PRIu64 "\n", rc, i);
      strata_shared_destroy(s);
      strata_shared_free(s);
      return 1;
    }

    /* Mix both halves into accumulator (order-insensitive XOR fold). */
    acc ^= (id.hi ^ id.lo);
  }

  /**
   * Print the accumulator so runs are observable and not optimized away.
   */
  printf("acc=%" PRIu64 "\n", acc);

  /**
   * Release generator resources (locks/persistence) and free storage.
   */
  strata_shared_destroy(s);
  strata_shared_free(s);
  return 0;
}
