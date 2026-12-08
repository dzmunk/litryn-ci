#ifndef LITRYN_COMPOSITION_DIAGNOSTICS_H
#define LITRYN_COMPOSITION_DIAGNOSTICS_H
#include "litryn/types.h"
/* Bounded copied native facts, no source positions or borrowed lower owners.
 * Values are Q31.32 inches. Origin is content-local; paper translation is separate.
 * Residual is fitting target minus final logical advance, including ragged lines.
 * flags: bit0 soft justified, bit1 optically fitted, bit2 both optical edges,
 * bit3 overfull. This private app summary is not an inspection packet contract. */
#define LITRYN_COMPOSITION_DIAGNOSTIC_LINES 16u

typedef struct litryn_composition_line_usage
{
    size_t line, page;
    litryn_i64 body, target, logical, optical, residual, origin, left, right;
    unsigned flags;
} litryn_composition_line_usage;
#endif
