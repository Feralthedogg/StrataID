/**
 * @file verify.c
 * @brief Duplicate-detection verification for the shared StrataID generator.
 *
 * This test generates a large number of IDs using the shared generator API,
 * then checks for duplicates by sorting the full set and scanning adjacent
 * elements.
 *
 * Usage:
 * @code
 *   verify [count] [block_size]
 * @endcode
 *
 * Arguments:
 *  - @p count      Number of IDs to generate (default: 2,000,000).
 *  - @p block_size Reservation size used by ::STRATA_SHARED_NEXT_CHECKED
 *                 (default: 1024). Valid range: 1..65535.
 *
 * Notes:
 *  - This is a single-thread test. It still uses a ::strata_tls_t instance
 *    because the shared generator API is designed to amortize atomics by
 *    reserving blocks into a per-thread cache.
 *  - boot_path is NULL, so the library selects a platform default persistence path.
 *  - The test prints the first duplicate found (if any) in hex form.
 */

#include "strata_id/strata_id.h"
#include <stdio.h>
#include <stdlib.h>
#include <inttypes.h>

/**
 * @brief qsort comparator for Strata 128-bit IDs.
 *
 * Compares lexicographically by (hi, lo).
 *
 * @param a Pointer to ::strata_u128_t.
 * @param b Pointer to ::strata_u128_t.
 * @return -1 if a<b, +1 if a>b, 0 if equal.
 */
static int cmp_u128(const void* a, const void* b) {
  const strata_u128_t* x = (const strata_u128_t*)a;
  const strata_u128_t* y = (const strata_u128_t*)b;
  if (x->hi < y->hi) return -1;
  if (x->hi > y->hi) return 1;
  if (x->lo < y->lo) return -1;
  if (x->lo > y->lo) return 1;
  return 0;
}

/**
 * @brief Program entry point for duplicate detection verification.
 *
 * Steps:
 *  1) Allocate an array of @p n IDs.
 *  2) Initialize a shared generator instance in FAST mode.
 *  3) Generate @p n IDs into memory.
 *  4) Sort the array and scan for adjacent duplicates.
 *
 * @param argc Argument count.
 * @param argv Argument vector.
 * @return 0 on success (no duplicates), non-zero on failure or duplicate found.
 */
int main(int argc, char** argv) {
  /**
   * Total number of IDs to generate.
   *
   * @note Parsed in base-10; large values require enough RAM for n * sizeof(id).
   */
  size_t n = (argc > 1) ? (size_t)strtoull(argv[1], NULL, 10) : (size_t)2000000ULL;

  /**
   * Block size used by the shared generator's checked API.
   *
   * A larger block reduces atomic contention but increases the amount of work
   * "held" in the thread-local cache before the next refill.
   */
  uint16_t block = (argc > 2) ? (uint16_t)strtoul(argv[2], NULL, 10) : 1024;

  /* Allocate the ID buffer (stores all generated IDs for post-check). */
  strata_u128_t* ids = (strata_u128_t*)malloc(n * sizeof(*ids));
  if (!ids) { printf("alloc failed\n"); return 1; }

  /**
   * Create shared generator (opaque handle helper).
   *
   * @note Allocation is performed by the library helper; the object is typically
   *       zero-initialized.
   */
  strata_shared_t *s = strata_shared_new();
  if (!s) { printf("shared_new failed\n"); free(ids); return 1; }

  /**
   * Initialize using the compile-time checked wrapper macro.
   *
   * - node_id: 24-bit ID (0x123456)
   * - mode   : FAST mode
   * - boot_path: NULL -> platform default persistence path
   * - gen_id : 0xFF -> library applies legacy mapping (0xFF => 1)
   */
  int rc = STRATA_SHARED_INIT(s, 0x123456u, STRATA_MODE_FAST, NULL, 0xFFu);
  if (rc != STRATA_OK) {
    printf("init rc=%d os_err=%u\n", rc, strata_last_os_error());
    strata_shared_free(s);
    free(ids);
    return 2;
  }

  /**
   * Per-thread cache for shared mode.
   *
   * @note Must be unique per thread in multi-threaded use.
   */
  strata_tls_t tls = (strata_tls_t){0};

  /**
   * Generate @p n IDs and store them into the array.
   *
   * Any generation error aborts the test and cleans up.
   */
  for (size_t i = 0; i < n; i++) {
    rc = STRATA_SHARED_NEXT_CHECKED(s, &tls, block, &ids[i]);
    if (rc != STRATA_OK) {
      printf("next rc=%d at i=%zu\n", rc, i);
      strata_shared_destroy(s);
      strata_shared_free(s);
      free(ids);
      return 3;
    }
  }

  /* Sort IDs to make duplicate detection a linear scan. */
  qsort(ids, n, sizeof(*ids), cmp_u128);

  /**
   * Scan adjacent elements; any duplicate will be adjacent after sorting.
   *
   * On duplicate, print both values in hex and return a non-zero code.
   */
  for (size_t i = 1; i < n; i++) {
    if (ids[i].hi == ids[i-1].hi && ids[i].lo == ids[i-1].lo) {
      char h1[33], h2[33];
      strata_u128_to_hex(ids[i-1], h1);
      strata_u128_to_hex(ids[i], h2);
      printf("DUP at i=%zu: %s == %s\n", i, h1, h2);
      strata_shared_destroy(s);
      strata_shared_free(s);
      free(ids);
      return 4;
    }
  }

  printf("OK no duplicates: n=%zu\n", n);

  /* Release resources and exit. */
  strata_shared_destroy(s);
  strata_shared_free(s);
  free(ids);
  return 0;
}
