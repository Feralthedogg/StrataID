/**
 * @file strata_pack.c
 * @brief Pack/unpack helpers for Strata IDs.
 *
 * This module provides small utilities to convert between:
 *  - the raw 128-bit ID representation (::strata_u128_t / ::strata_id_t),
 *  - and the logical field view (::strata_fields_t).
 *
 * Layout convention:
 *  - High 64 bits: time_ms
 *  - Low  64 bits:
 *      [63:40] node_id  (24 bits)
 *      [39:24] boot_era (16 bits)
 *      [23:16] gen_id   (8 bits)
 *      [15:0 ] seq      (16 bits)
 */

#include "strata_internal.h"

/**
 * @brief Unpack a 128-bit Strata ID into its logical fields.
 *
 * @param v Input ID value.
 * @return A ::strata_fields_t struct containing the decoded components.
 *
 * @note This function performs a pure bit extraction and does not validate
 * ranges beyond what the layout implies.
 *
 * @see strata_pack_checked
 */
strata_fields_t strata_unpack(strata_u128_t v) {
  strata_fields_t f;
  f.time_ms = v.hi;
  f.node_id = (uint32_t)((v.lo >> 40) & 0xFFFFFFu);
  f.boot_era = (uint16_t)((v.lo >> 24) & 0xFFFFu);
  f.gen_id = (uint8_t)((v.lo >> 16) & 0xFFu);
  f.seq = (uint16_t)(v.lo & 0xFFFFu);
  return f;
}

/**
 * @brief Pack logical fields into a 128-bit Strata ID with validation.
 *
 * Validates the subset of constraints that can be checked without global state:
 *  - @p f and @p out must be non-NULL
 *  - node_id must fit in the 24-bit encoding range
 *
 * The caller is responsible for ensuring that other invariants hold
 * (e.g., seq usage policy, boot_era/gen_id semantics, and time monotonicity),
 * depending on how the ID is being constructed.
 *
 * @param f   Input field set to pack.
 * @param out Output ID value.
 *
 * @return ::STRATA_OK on success.
 * @return ::STRATA_ERR_BAD_ARG if @p f or @p out is NULL.
 * @return ::STRATA_ERR_NODE_RANGE if @p f->node_id is out of range.
 *
 * @see strata_unpack
 */
int strata_pack_checked(const strata_fields_t* f, strata_u128_t* out) {
  if (!f || !out) return STRATA_ERR_BAD_ARG;
  if (f->node_id > 0xFFFFFFu) return STRATA_ERR_NODE_RANGE;

  strata_u128_t v;
  v.hi = f->time_ms;
  v.lo = strata_lo_prefix(f->node_id, f->boot_era, f->gen_id) | (uint64_t)f->seq;
  *out = v;
  return STRATA_OK;
}
