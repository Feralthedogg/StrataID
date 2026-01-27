/**
 * @file strata_codec.c
 * @brief Byte and hex conversions for 128-bit Strata IDs.
 *
 * This module provides utility conversions between:
 *  - a 128-bit ID representation (::strata_u128_t / ::strata_id_t),
 *  - big-endian byte arrays (16 bytes),
 *  - and lowercase hexadecimal strings (32 chars + NUL).
 *
 * All byte-oriented conversions use big-endian ordering to ensure the textual/
 * serialized form is stable across host endianness.
 */

#include "strata_internal.h"
#include <string.h>

/**
 * @brief Construct a 128-bit value from a 16-byte big-endian buffer.
 *
 * The input is interpreted as a big-endian 128-bit integer:
 *  - bytes [0..7]  form the high 64 bits
 *  - bytes [8..15] form the low  64 bits
 *
 * @param in16 Input buffer (16 bytes, big-endian).
 * @return The decoded 128-bit value.
 *
 * @note Uses memcpy to avoid alignment/aliasing issues.
 *
 * @see strata_to_bytes_be
 */
strata_u128_t strata_from_bytes_be(const uint8_t in16[16]) {
  strata_u128_t v;
  uint64_t hi, lo;
  memcpy(&hi, in16 + 0, 8);
  memcpy(&lo, in16 + 8, 8);
  v.hi = STRATA_BSWAP64(hi);
  v.lo = STRATA_BSWAP64(lo);
  return v;
}

/**
 * @brief Write a 128-bit value into a 16-byte big-endian buffer.
 *
 * The output buffer is filled as:
 *  - out16[0..7]  = high 64 bits (big-endian)
 *  - out16[8..15] = low  64 bits (big-endian)
 *
 * @param v     Input 128-bit value.
 * @param out16 Output buffer (16 bytes, big-endian).
 *
 * @note Uses memcpy to avoid alignment/aliasing issues.
 *
 * @see strata_from_bytes_be
 */
void strata_to_bytes_be(strata_u128_t v, uint8_t out16[16]) {
  uint64_t hi = STRATA_BSWAP64(v.hi);
  uint64_t lo = STRATA_BSWAP64(v.lo);
  memcpy(out16 + 0, &hi, 8);
  memcpy(out16 + 8, &lo, 8);
}

/**
 * @brief Convert a 128-bit value to a lowercase hexadecimal string.
 *
 * Writes exactly 32 lowercase hex digits plus a terminating NUL into @p out33.
 *
 * @param v     Input 128-bit value.
 * @param out33 Output buffer (33 bytes): 32 hex chars + NUL.
 *
 * @note This function is intended as a debugging/test helper and is not
 * optimized for hot-path performance.
 */
void strata_u128_to_hex(strata_u128_t v, char out33[33]) {
  static const char* H = "0123456789abcdef";
  uint8_t b[16];
  strata_to_bytes_be(v, b);
  for (int i = 0; i < 16; i++) {
    out33[i*2+0] = H[(b[i] >> 4) & 0xF];
    out33[i*2+1] = H[(b[i] >> 0) & 0xF];
  }
  out33[32] = '\0';
}
