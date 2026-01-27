/**
 * @file strata_base32.c
 * @brief Base32Hex encoding/decoding for 128-bit Strata IDs.
 *
 * This module implements a fixed-width Base32Hex representation for 128-bit IDs.
 *
 * Encoding properties:
 *  - Alphabet: "0-9" + "a-v" (case-insensitive on decode).
 *  - Width: 26 characters for 128 bits (since 26 * 5 = 130 bits).
 *  - The top 2 bits of the first Base32 digit are padding and must be zero.
 *
 * The API exposed to users is:
 *  - ::strata_id_to_base32
 *  - ::strata_id_from_base32
 *
 * Internal helpers operate on big-endian byte order to ensure a stable textual
 * representation independent of host endianness.
 */

#include "strata_internal.h"
#include <string.h>

/**
 * @brief Base32Hex alphabet (RFC 4648 "base32hex"-style ordering).
 *
 * Note: Encoding uses lowercase. Decoding accepts both lowercase and uppercase.
 */
static const char B32[] = "0123456789abcdefghijklmnopqrstuv";

/**
 * @brief Convert a single Base32Hex character to its 5-bit value.
 *
 * Accepts:
 *  - '0'..'9' -> 0..9
 *  - 'a'..'v' -> 10..31
 *  - 'A'..'V' -> 10..31
 *
 * @param c Input character.
 * @return 0..31 on success, or -1 if the character is not in the Base32Hex set.
 */
static int b32_val(char c) {
  if (c >= '0' && c <= '9') return (int)(c - '0');
  if (c >= 'a' && c <= 'v') return 10 + (int)(c - 'a');
  if (c >= 'A' && c <= 'V') return 10 + (int)(c - 'A');
  return -1;
}

/**
 * @brief Encode a 128-bit value into fixed-width Base32Hex (big-endian).
 *
 * The output is always 26 characters plus a NUL terminator (total 27 bytes).
 *
 * Implementation detail:
 *  - The 128-bit value is first converted to a big-endian 16-byte array.
 *  - Bits are streamed into a shift accumulator and emitted in 5-bit chunks.
 *  - Because 128 is not a multiple of 5, the final output includes 2 padding
 *    bits which must be zero. Those are implicitly produced by left-padding the
 *    remaining bits when emitting the last digit.
 *
 * @param v      128-bit input value.
 * @param out27  Output buffer of size ::STRATA_BASE32_LEN (expected 27 bytes),
 *               where out27[26] is set to '\\0'.
 *
 * @note The parameter name @p out27 indicates that the buffer holds 26 chars
 * plus NUL; the declared bound matches your project macro usage.
 *
 * @see strata_from_base32hex_be
 */
void strata_to_base32hex_be(strata_u128_t v, char out27[STRATA_BASE32_LEN]) {
  uint8_t b[16];
  strata_to_bytes_be(v, b);

  uint32_t acc = 0;
  int acc_bits = 0;
  int o = 0;

  /* Start with 2 "virtual" zero bits so the first 5-bit symbol aligns. */
  acc = 0;
  acc_bits = 2;

  for (int i = 0; i < 16; i++) {
    acc = (acc << 8) | b[i];
    acc_bits += 8;
    while (acc_bits >= 5) {
      int shift = acc_bits - 5;
      uint32_t idx = (acc >> shift) & 31u;
      out27[o++] = B32[idx];
      acc_bits -= 5;
      acc &= (shift == 0) ? 0u : ((1u << shift) - 1u);
    }
  }

  /* Emit any remaining bits (should be <= 4 bits) as the final Base32 digit. */
  if (acc_bits > 0) {
    uint32_t idx = (acc << (5 - acc_bits)) & 31u;
    out27[o++] = B32[idx];
  }

  /* Fixed-width output: 26 chars + NUL. */
  out27[26] = '\0';
}

/**
 * @brief Decode a fixed-width Base32Hex string into a 128-bit value (big-endian).
 *
 * The input must be exactly 26 characters long. Decoding is case-insensitive
 * for the alphabetic digits.
 *
 * Validation:
 *  - Rejects characters outside the Base32Hex alphabet.
 *  - Verifies that the top 2 bits (padding) are zero, by checking the first
 *    8-bit chunk emitted from the first 10 bits of input (i == 0 && acc_bits == 10).
 *
 * @param in26 Input pointer to 26 Base32Hex characters.
 * @param out  Output 128-bit value.
 *
 * @return ::STRATA_OK on success.
 * @return ::STRATA_ERR_BAD_ARG if @p in26 or @p out is NULL.
 * @return ::STRATA_ERR_BASE32 if the string contains invalid characters, has
 *         non-zero padding bits, or does not decode to exactly 16 bytes.
 *
 * @see strata_to_base32hex_be
 */
int strata_from_base32hex_be(const char in26[26], strata_u128_t* out) {
  if (!in26 || !out) return STRATA_ERR_BAD_ARG;

  uint8_t b[16] = {0};
  uint32_t acc = 0;
  int acc_bits = 0;
  int bi = 0;

  for (int i = 0; i < 26; i++) {
    int v = b32_val(in26[i]);
    if (v < 0) return STRATA_ERR_BASE32;
    acc = (acc << 5) | (uint32_t)v;
    acc_bits += 5;

    while (acc_bits >= 8) {
      int shift = acc_bits - 8;
      uint32_t byte = (acc >> shift) & 0xFFu;

      /* After reading 2 Base32 chars (10 bits), the top 2 bits must be zero. */
      if (i == 0 && acc_bits == 10) {
        if ((byte & 0xC0u) != 0) return STRATA_ERR_BASE32;
      }

      if (bi < 16) b[bi++] = (uint8_t)byte;
      acc_bits -= 8;
      acc &= (shift == 0) ? 0u : ((1u << shift) - 1u);
    }
  }

  if (bi != 16) return STRATA_ERR_BASE32;
  *out = strata_from_bytes_be(b);
  return STRATA_OK;
}

/**
 * @brief Encode a StrataID to fixed-width Base32Hex.
 *
 * @param id   Input ID.
 * @param out  Output buffer of size ::STRATA_ID_BASE32_BUFSZ (26 + NUL).
 *
 * @return @p out on success.
 * @return NULL if @p id or @p out is NULL.
 *
 * @see strata_to_base32hex_be
 */
char *strata_id_to_base32(const strata_id_t *id, char out[STRATA_ID_BASE32_BUFSZ]) {
  if (!id || !out) return NULL;
  strata_to_base32hex_be(*id, out);
  return out;
}

/**
 * @brief Decode a StrataID from fixed-width Base32Hex.
 *
 * The input string must be exactly ::STRATA_ID_BASE32_LEN characters long.
 * No leading/trailing whitespace is accepted by this API.
 *
 * @param s    Input string (expected length 26).
 * @param out  Output ID.
 *
 * @return ::STRATA_OK on success.
 * @return ::STRATA_ERR_BAD_ARG if @p s or @p out is NULL.
 * @return ::STRATA_ERR_BASE32 if the input length is not exactly 26 or if the
 *         string fails Base32Hex validation/decoding.
 *
 * @see strata_from_base32hex_be
 */
int strata_id_from_base32(const char *s, strata_id_t *out) {
  if (!s || !out) return STRATA_ERR_BAD_ARG;
  if (strlen(s) != STRATA_ID_BASE32_LEN) return STRATA_ERR_BASE32;
  return strata_from_base32hex_be(s, out);
}
