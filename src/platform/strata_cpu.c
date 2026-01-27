/**
 * @file strata_cpu.c
 * @brief Architecture-specific CPU relax hints for spin-wait loops.
 *
 * Spin-wait loops (CAS retry loops, short critical contention windows, etc.)
 * benefit from a "relax" instruction that:
 *  - reduces power consumption,
 *  - improves hyperthread/SMT fairness,
 *  - and can reduce pipeline pressure while waiting.
 *
 * This module provides ::strata__cpu_relax(), an internal helper that emits an
 * appropriate instruction on supported architectures/toolchains.
 *
 * Current mappings:
 *  - x86/x86_64 (GCC/Clang): PAUSE
 *  - ARM/AArch64 (GCC/Clang): YIELD
 *  - other targets: compiler barrier (empty asm with "memory" clobber)
 *  - non-GCC/Clang: best-effort no-op
 */

#include "strata_internal.h"

/**
 * @brief Issue a CPU "relax" hint suitable for tight spin-wait loops.
 *
 * This function is intended for very short waits where blocking/sleeping would
 * be too expensive. It should typically be called inside retry loops to reduce
 * contention impact.
 *
 * @note This is an internal helper (not part of the public API surface).
 * The exact instruction used is platform/compiler dependent:
 *  - On x86/x86_64 under GCC/Clang: emits @c pause.
 *  - On ARM/AArch64 under GCC/Clang: emits @c yield.
 *  - Otherwise: emits an empty inline-asm with a @c "memory" clobber to prevent
 *    the compiler from aggressively reordering memory operations around the loop.
 */
void strata__cpu_relax(void) {
#if defined(__GNUC__) || defined(__clang__)
  #if defined(__x86_64__) || defined(__i386__)
    __asm__ __volatile__("pause" ::: "memory");
  #elif defined(__aarch64__) || defined(__arm__)
    __asm__ __volatile__("yield" ::: "memory");
  #else
    __asm__ __volatile__("" ::: "memory");
  #endif
#else
  /* Best-effort portability: no-op on unsupported compilers. */
#endif
}
