#ifndef LITRYN_FONT_OUTLINE_H
#define LITRYN_FONT_OUTLINE_H
#include "inspection_capture.h"
#include "litryn/vector.h"

typedef struct litryn_font_outline_limits
{
    size_t unique_glyphs, segments, storage_bytes;
    litryn_i64 provider_work;
} litryn_font_outline_limits;

typedef struct litryn_font_outline_work
{
    size_t calls, segments, storage_bytes;
    litryn_i64 provider_work;
} litryn_font_outline_work;

/* Exact outward rounding of design * size * numerator / (denominator * upem),
 * followed by origin translation. No intermediate scale rounding. Checked
 * representational limits preserve the output on failure. */
litryn_result litryn_font_outline_coordinate(litryn_i64 design, litryn_i64 size,
                                             litryn_u64 numerator, litryn_u64 denominator,
                                             litryn_u32 upem, bool ceiling, litryn_i64 origin,
                                             litryn_i64 *out);

/* The outlines of the draws of `lines` (litryn_inspection_line, each telling where its own start in
 * *out), those a capture builds (litryn_inspection_lines_built): the control hulls of matching
 * immutable default instances, in design units, rounded outward to integers. Provider allocations
 * are separate from caller storage. Each unique face/glyph is queried once; no shaping or font
 * selection occurs. */
litryn_result litryn_font_outline_bounds(litryn_allocator, const litryn_text_display *,
                                         const litryn_vector *lines, litryn_font_outline_limits,
                                         litryn_vector *out, litryn_font_outline_work *);
#endif
