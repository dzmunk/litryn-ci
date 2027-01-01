#ifndef LITRYN_GLYPH_INPUTS_H
#define LITRYN_GLYPH_INPUTS_H

#include "margin_protrusion.h"

/* Where a line's ranges start: its runs and its clusters (its visual clusters' too); and in a walk
 * over all lines, how many glyphs and spacing, expansion and tracking adjustments those before it
 * have. */
typedef struct litryn_glyph_starts
{
    size_t runs, clusters, glyphs, spacing, expansion, tracking;
} litryn_glyph_starts;

/* One immutable set of upstream results per reader. A sequential read can
 * use the end of the last verified line. A jump reads its predecessor. */
typedef struct litryn_glyph_inputs
{
    litryn_line_compose_line_reader composition;
    litryn_justification_reader spacing;
    litryn_font_expansion_reader expansion;
    litryn_tracking_reader tracking;
    litryn_margin_protrusion_reader protrusion;
    litryn_glyph_starts at;
    size_t next;
    bool checked;
} litryn_glyph_inputs;

typedef struct litryn_glyph_line_input
{
    litryn_line_compose_line line;
    litryn_justification_line fit;
    litryn_margin_protrusion_line margin;
} litryn_glyph_line_input;

/* Check all ranges, or their totals before checking just the lines read. */
litryn_result litryn_glyph_inputs_check(litryn_glyph_inputs *inputs, bool all);

/* Return the validated records used in placement. A null output checks only. */
litryn_result litryn_glyph_inputs_read(litryn_glyph_inputs *inputs, size_t line,
                                       litryn_glyph_line_input *out);
#endif
