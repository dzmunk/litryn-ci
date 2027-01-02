#ifndef LITRYN_LAYOUT_UNIT_H
#define LITRYN_LAYOUT_UNIT_H

#include "quantity.h"

typedef int64_t litryn_layout_unit;
#define LITRYN_LAYOUT_ONE_INCH INT64_C(4294967296)

/* Exact length arithmetic before conversion. Map arithmetic overflow to the
 * layout limit. Coordinates may be signed. A box has positive dimensions,
 * a line a signed displacement. Sum each far coordinate before rounding.
 * The caller decides which collapsed boxes or lines are allowed. */
litryn_result litryn_layout_exact(litryn_quantity left, litryn_quantity right,
                                  litryn_authored_operator op, litryn_quantity *out);
litryn_result litryn_layout_coordinate(litryn_quantity q, litryn_layout_unit *out);
litryn_result litryn_layout_endpoints(const litryn_quantity_length lengths[4], bool line,
                                      litryn_layout_unit out[4]);

/* Private Q31.32 inches. Nearest, ties-even; no saturation. A valid
 * positive absolute semantic size may round to zero. Invalid encodings return
 * INVALID_ARGUMENT, representational overflow LIMIT; outputs are untouched. */
litryn_result litryn_layout_from_length(litryn_quantity_length length, litryn_layout_unit *out);
/* A length of text set at `size`, its em part of that size, signed, materialized once. */
litryn_result litryn_layout_text_length(litryn_quantity_length size, litryn_quantity_length length,
                                        litryn_layout_unit *out);
/* How far a run's glyphs stand above its baseline, positive up (litryn_typesetting_key): a
 * synthesized prose script's `shift` (LANGUAGE §12) plus its `baseline-shift` (LANGUAGE §6),
 * each materialized once. */
litryn_result litryn_layout_raise(litryn_quantity_length size, litryn_quantity_rational shift,
                                  litryn_quantity_length baseline_shift, litryn_layout_unit *out);
/* A piece cut from an exact whole (an inline formula's, litryn_typesetting_run.math_start and
 * math_end): *advance its end less its start, each materialized once (zero for a zero length), so
 * pieces side by side advance exactly as the whole materialized once does. */
litryn_result litryn_layout_from_span(litryn_quantity_length start, litryn_quantity_length end,
                                      litryn_layout_unit *advance);
/* Scale any signed design metric using nearest/ties-even integer arithmetic. */
litryn_result litryn_layout_scale_design(int64_t metric, litryn_layout_unit size,
                                         litryn_u32 units_per_em, litryn_layout_unit *out);
/* Scale one checked signed design-advance total, not individual glyphs. Size is
 * already materialized and nonnegative; UPEM must be positive. */
litryn_result litryn_layout_scale_advance(int64_t advance, litryn_layout_unit size,
                                          litryn_u32 units_per_em, litryn_layout_unit *out);

/* Signed rational transform, nearest/ties-even; positive denominator. */
litryn_result litryn_layout_scale_ratio(litryn_layout_unit value, litryn_u64 numerator,
                                        litryn_u64 denominator, litryn_layout_unit *out);

/* `value` layout units, at least zero, as an exact length. */
litryn_quantity_length litryn_layout_length(litryn_layout_unit value);

/* The size, width then height, of a picture `natural` in size: that size itself without a `share`
 * (a denominator of 0) or a measure above zero, else the share of `measure` wide and as high as its
 * proportions make it, each at least one unit. */
litryn_result litryn_layout_share(litryn_quantity_rational share, litryn_layout_unit measure,
                                  const litryn_quantity_length natural[2],
                                  litryn_quantity_length size[2]);

/* A line's height by its leading (LANGUAGE §6): `leading`, whose em is that of text of size
 * `size` (read only for an em), materialized once, ten thirteenths of it above the baseline and
 * the rest below; both zero where it rounds to nothing. LITRYN_ERROR_LIMIT where it is not above
 * zero or leaves the range. */
litryn_result litryn_layout_leading(litryn_quantity_length leading, litryn_quantity_length size,
                                    litryn_layout_unit *above, litryn_layout_unit *below);

/* The baseline grid (\document(baseline-grid:, baseline-grid-start:), LANGUAGE §4): grid lines
 * stand at start + k * increment (k >= 0) below a region's grid origin, `origin` above the region's
 * top. A line whose top would be at `used` in the region, its baseline `above` below that, moves
 * down until its baseline is on the first grid line at most `tolerance` above where it would
 * stand, never above the region's top; *out is its top. The tolerance absorbs the rounding of a
 * leading and an increment, each rounded once: a 12pt line on a 6pt grid is one unit taller than
 * two increments. Text layout's is LITRYN_LAYOUT_GRID_TOLERANCE, 2^-16 inch. Nondecreasing in
 * `used`. increment > 0; start, origin, used, tolerance >= 0. */
#define LITRYN_LAYOUT_GRID_TOLERANCE INT64_C(65536)
litryn_result litryn_layout_grid_place(litryn_layout_unit increment, litryn_layout_unit start,
                                       litryn_layout_unit tolerance, litryn_layout_unit origin,
                                       litryn_layout_unit used, litryn_layout_unit above,
                                       litryn_layout_unit *out);

#endif
