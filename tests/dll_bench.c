/**
 * @file dll_bench.c
 * @brief Dynamically load the StrataID shared library and measure throughput + uniqueness.
 *
 * This benchmark loads the StrataID shared library (DLL/.so) at runtime, resolves
 * the required exported symbols, then:
 *  - generates @p count IDs using the shared generator API, and
 *  - validates that no duplicates were produced by sorting and scanning.
 *
 * Usage:
 * @code
 *   dll_bench [count] [block_size] [dll_path]
 * @endcode
 *
 * Arguments:
 *  - @p count      Number of IDs to generate (default: 1,000,000).
 *  - @p block_size Reservation size used by strata_shared_next_checked
 *                 (default: 1024). Valid range: 1..65535.
 *  - @p dll_path   Path to the shared library. If omitted, defaults to:
 *                  - Windows: "build/strata_id.dll"
 *                  - macOS  : "build/libstrata_id.dylib"
 *                  - POSIX  : "build/libstrata_id.so"
 *
 * Benchmark method:
 *  - Uses a monotonic, high-resolution timer for elapsed seconds:
 *      - Windows: QueryPerformanceCounter
 *      - POSIX  : clock_gettime(CLOCK_MONOTONIC)
 *  - Computes IDs/sec as: count / elapsed_seconds
 *
 * Uniqueness check:
 *  - Stores all generated IDs into a heap buffer.
 *  - Sorts them using qsort with a (hi, lo) lexicographic comparator.
 *  - Scans adjacent pairs for equality and reports the first duplicate if any.
 *
 * Notes:
 *  - This is a single-thread benchmark. It uses the shared-generator API and
 *    TLS cache (::strata_tls_t) as intended; each thread would need its own TLS
 *    instance in a multi-thread benchmark.
 *  - The generator is initialized in ::STRATA_MODE_FAST and with boot_path = NULL
 *    (library selects a platform default persistence path).
 */

#include "strata_id/strata_id.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32) || defined(_WIN64)
#include <windows.h>

/** @brief Platform-specific dynamic library handle type (Windows). */
typedef HMODULE dll_handle_t;

/**
 * @brief Open a DLL.
 * @param path DLL path.
 * @return Handle on success, NULL on failure.
 */
static dll_handle_t dll_open(const char *path) { return LoadLibraryA(path); }

/**
 * @brief Close a DLL handle.
 * @param h DLL handle (may be NULL).
 */
static void dll_close(dll_handle_t h) { if (h) FreeLibrary(h); }

/**
 * @brief Lookup an exported symbol from a DLL.
 * @param h DLL handle.
 * @param name Exported symbol name.
 * @return Function pointer address on success, NULL on failure.
 */
static FARPROC dll_sym(dll_handle_t h, const char *name) { return GetProcAddress(h, name); }

/**
 * @brief Return a monotonic timestamp in seconds (Windows).
 *
 * Uses QueryPerformanceCounter/QueryPerformanceFrequency.
 *
 * @return Seconds, or 0.0 if the platform counter is unavailable.
 */
static double now_seconds(void) {
  static double inv_freq = 0.0;
  LARGE_INTEGER freq;
  LARGE_INTEGER counter;
  if (inv_freq == 0.0) {
    if (!QueryPerformanceFrequency(&freq) || freq.QuadPart == 0) return 0.0;
    inv_freq = 1.0 / (double)freq.QuadPart;
  }
  QueryPerformanceCounter(&counter);
  return (double)counter.QuadPart * inv_freq;
}

/** @brief Default DLL path used when no path is provided on Windows. */
#define STRATA_DEFAULT_DLL "build/strata_id.dll"

#else
#include <dlfcn.h>
#include <time.h>

/** @brief Platform-specific dynamic library handle type (POSIX). */
typedef void *dll_handle_t;

/**
 * @brief Open a shared object (.so).
 * @param path Library path.
 * @return Handle on success, NULL on failure.
 */
static dll_handle_t dll_open(const char *path) { return dlopen(path, RTLD_NOW); }

/**
 * @brief Close a shared object handle.
 * @param h Library handle (may be NULL).
 */
static void dll_close(dll_handle_t h) { if (h) dlclose(h); }

/**
 * @brief Lookup an exported symbol from a shared object.
 * @param h Library handle.
 * @param name Exported symbol name.
 * @return Symbol address on success, NULL on failure.
 */
static void *dll_sym(dll_handle_t h, const char *name) { return dlsym(h, name); }

/**
 * @brief Return a monotonic timestamp in seconds (POSIX).
 *
 * Uses clock_gettime(CLOCK_MONOTONIC).
 *
 * @return Seconds, or 0.0 if clock_gettime fails.
 */
static double now_seconds(void) {
  struct timespec ts;
  if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0.0;
  return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

/** @brief Default shared object path used when no path is provided on POSIX. */
#if defined(__APPLE__) && defined(__MACH__)
#define STRATA_DEFAULT_DLL "build/libstrata_id.dylib"
#else
#define STRATA_DEFAULT_DLL "build/libstrata_id.so"
#endif
#endif

/* ============================================================================
 * StrataID API surface resolved via dynamic loading
 * ============================================================================ */

/** @brief Signature of strata_shared_new (opaque allocator helper). */
typedef strata_shared_t *(*strata_shared_new_fn)(void);
/** @brief Signature of strata_shared_free (opaque free helper). */
typedef void (*strata_shared_free_fn)(strata_shared_t *);
/** @brief Signature of strata_shared_init. */
typedef int (*strata_shared_init_fn)(strata_shared_t *, uint32_t, strata_mode_t, const char *, uint32_t);
/** @brief Signature of strata_shared_next_checked. */
typedef int (*strata_shared_next_checked_fn)(strata_shared_t *, strata_tls_t *, uint32_t, strata_id_t *);
/** @brief Signature of strata_shared_destroy. */
typedef void (*strata_shared_destroy_fn)(strata_shared_t *);
/** @brief Signature of strata_last_os_error (thread-local last OS error from persist layer). */
typedef uint32_t (*strata_last_os_error_fn)(void);
/** @brief Signature of strata_u128_to_hex (debug helper). */
typedef void (*strata_u128_to_hex_fn)(strata_u128_t, char out33[33]);

/**
 * @brief Aggregated resolved API function pointers.
 *
 * Keeping the function pointers in a single struct:
 *  - makes symbol resolution centralized,
 *  - keeps call sites tidy, and
 *  - ensures we can cleanly reset on failure paths.
 */
typedef struct strata_api {
  dll_handle_t lib;                         /**< Dynamic library handle. */
  strata_shared_new_fn shared_new;          /**< ::strata_shared_new */
  strata_shared_free_fn shared_free;        /**< ::strata_shared_free */
  strata_shared_init_fn shared_init;        /**< ::strata_shared_init */
  strata_shared_next_checked_fn shared_next_checked; /**< ::strata_shared_next_checked */
  strata_shared_destroy_fn shared_destroy;  /**< ::strata_shared_destroy */
  strata_last_os_error_fn last_os_error;    /**< ::strata_last_os_error */
  strata_u128_to_hex_fn u128_to_hex;        /**< ::strata_u128_to_hex */
} strata_api_t;

/**
 * @brief Load StrataID shared library and resolve required symbols.
 *
 * On any missing symbol, this function prints an error, unloads the library,
 * and resets @p api to zero.
 *
 * @param api  Output API table (must not be NULL).
 * @param path Library path (must not be NULL).
 * @return 0 on success, -1 on failure.
 */
static int load_api(strata_api_t *api, const char *path) {
  if (!api || !path) return -1;
  memset(api, 0, sizeof(*api));
  api->lib = dll_open(path);
  if (!api->lib) {
    fprintf(stderr, "failed to load dll: %s\n", path);
    return -1;
  }

#if defined(_WIN32) || defined(_WIN64)
  /**
   * @def STRATA_LOAD
   * @brief Resolve a Windows DLL symbol into @p api->member.
   *
   * Uses FARPROC and memcpy to avoid direct casts between data and function
   * pointers (common portability/pedantic warning source).
   */
  #define STRATA_LOAD(member, type, name) \
    do { \
      FARPROC proc = dll_sym(api->lib, name); \
      if (!proc) { \
        fprintf(stderr, "missing symbol: %s\n", name); \
        dll_close(api->lib); \
        memset(api, 0, sizeof(*api)); \
        return -1; \
      } \
      memcpy(&api->member, &proc, sizeof(proc)); \
    } while (0)
#else
  /**
   * @def STRATA_LOAD
   * @brief Resolve a POSIX .so symbol into @p api->member.
   *
   * Uses memcpy to avoid UB from casting between void* and function pointers on
   * strict platforms (even though many platforms tolerate it).
   */
  #define STRATA_LOAD(member, type, name) \
    do { \
      void *sym = dll_sym(api->lib, name); \
      if (!sym) { \
        fprintf(stderr, "missing symbol: %s\n", name); \
        dll_close(api->lib); \
        memset(api, 0, sizeof(*api)); \
        return -1; \
      } \
      memcpy(&api->member, &sym, sizeof(sym)); \
    } while (0)
#endif

  STRATA_LOAD(shared_new, strata_shared_new_fn, "strata_shared_new");
  STRATA_LOAD(shared_free, strata_shared_free_fn, "strata_shared_free");
  STRATA_LOAD(shared_init, strata_shared_init_fn, "strata_shared_init");
  STRATA_LOAD(shared_next_checked, strata_shared_next_checked_fn, "strata_shared_next_checked");
  STRATA_LOAD(shared_destroy, strata_shared_destroy_fn, "strata_shared_destroy");
  STRATA_LOAD(last_os_error, strata_last_os_error_fn, "strata_last_os_error");
  STRATA_LOAD(u128_to_hex, strata_u128_to_hex_fn, "strata_u128_to_hex");

  #undef STRATA_LOAD
  return 0;
}

/* ============================================================================
 * Duplicate detection helpers
 * ============================================================================ */

/**
 * @brief Compare two 128-bit IDs for qsort (lexicographic by hi then lo).
 *
 * @param a Pointer to ::strata_u128_t.
 * @param b Pointer to ::strata_u128_t.
 * @return -1 if a<b, +1 if a>b, 0 if equal.
 */
static int cmp_u128(const void *a, const void *b) {
  const strata_u128_t *x = (const strata_u128_t *)a;
  const strata_u128_t *y = (const strata_u128_t *)b;
  if (x->hi < y->hi) return -1;
  if (x->hi > y->hi) return 1;
  if (x->lo < y->lo) return -1;
  if (x->lo > y->lo) return 1;
  return 0;
}

/* ============================================================================
 * Main benchmark
 * ============================================================================ */

/**
 * @brief Program entry point.
 *
 * Steps:
 *  1) Parse arguments (count, block_size, dll_path).
 *  2) Load library and resolve symbols into ::strata_api_t.
 *  3) Allocate an array of IDs and generate @p count IDs.
 *  4) Report throughput (IDs/sec).
 *  5) Sort IDs and verify no duplicates (adjacent scan).
 *
 * @param argc Argument count.
 * @param argv Argument vector.
 * @return 0 on success, non-zero on failure.
 */
int main(int argc, char **argv) {
  uint64_t n = (argc > 1) ? (uint64_t)strtoull(argv[1], NULL, 10) : 1000000ULL;
  uint32_t block = (argc > 2) ? (uint32_t)strtoul(argv[2], NULL, 10) : 1024u;
  const char *dll_path = (argc > 3) ? argv[3] : STRATA_DEFAULT_DLL;

  if (block == 0 || block > 65535u) {
    fprintf(stderr, "invalid block_size (1..65535)\n");
    return 1;
  }

  strata_api_t api;
  if (load_api(&api, dll_path) != 0) return 2;

  /* Store all generated IDs to enable duplicate detection. */
  strata_u128_t *ids = (strata_u128_t *)malloc(n * sizeof(*ids));
  if (!ids) {
    fprintf(stderr, "alloc failed\n");
    dll_close(api.lib);
    return 3;
  }

  /* Create and initialize generator instance through the loaded API. */
  strata_shared_t *s = api.shared_new();
  if (!s) {
    fprintf(stderr, "shared_new failed\n");
    free(ids);
    dll_close(api.lib);
    return 4;
  }

  int rc = api.shared_init(s, 0x123456u, STRATA_MODE_FAST, NULL, 0xFFu);
  if (rc != STRATA_OK) {
    fprintf(stderr, "init rc=%d os_err=%u\n", rc, api.last_os_error());
    api.shared_free(s);
    free(ids);
    dll_close(api.lib);
    return 5;
  }

  /* Per-thread cache: must be distinct per thread in multi-thread benchmarks. */
  strata_tls_t tls = (strata_tls_t){0};

  /* Generation loop timing. */
  double t0 = now_seconds();
  for (uint64_t i = 0; i < n; ++i) {
    rc = api.shared_next_checked(s, &tls, block, &ids[i]);
    if (rc != STRATA_OK) {
      fprintf(stderr, "next rc=%d at i=%" PRIu64 "\n", rc, i);
      api.shared_destroy(s);
      api.shared_free(s);
      free(ids);
      dll_close(api.lib);
      return 6;
    }
  }
  double t1 = now_seconds();

  /* Report throughput. */
  double elapsed = (t1 >= t0) ? (t1 - t0) : 0.0;
  double rate = (elapsed > 0.0) ? ((double)n / elapsed) : 0.0;
  printf("generated=%" PRIu64 " elapsed=%.6f s rate=%.0f ids/s\n", n, elapsed, rate);

  /* Duplicate detection: sort and scan adjacent IDs. */
  qsort(ids, n, sizeof(*ids), cmp_u128);
  for (uint64_t i = 1; i < n; ++i) {
    if (ids[i].hi == ids[i - 1].hi && ids[i].lo == ids[i - 1].lo) {
      char h1[33];
      char h2[33];
      api.u128_to_hex(ids[i - 1], h1);
      api.u128_to_hex(ids[i], h2);
      fprintf(stderr, "DUP at i=%" PRIu64 ": %s == %s\n", i, h1, h2);
      api.shared_destroy(s);
      api.shared_free(s);
      free(ids);
      dll_close(api.lib);
      return 7;
    }
  }

  printf("OK no duplicates\n");

  /* Cleanup. */
  api.shared_destroy(s);
  api.shared_free(s);
  free(ids);
  dll_close(api.lib);
  return 0;
}
