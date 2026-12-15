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

/* Matching immutable default instances, design-unit outline control hulls. Provider
 * allocations are separate from caller storage. Each unique face/glyph is
 * queried once; no shaping or font selection occurs. Outward integer rounding. */
litryn_result litryn_font_outline_bounds(litryn_allocator, const litryn_text_display *,
                                         litryn_font_outline_limits, litryn_vector *,
                                         litryn_font_outline_work *);
/* The same, but a page with skip[page], and a display line with skip_lines[line], costs no glyph
 * query and its outlines are left unwritten: for a caller that never reads them (an inspection
 * capture taking the page's or the line's regions from its last capture). NULL skips nothing.
 * With `lines`, only the outlines of the lines visited are held, in draw order, and lines holds a
 * litryn_u32 per exact display line: where its outlines start, UINT32_MAX for a line not visited
 * (litryn_inspection_capture_bands's outline_lines). Without it every draw has its place. */
litryn_result litryn_font_outline_bounds_pages(litryn_allocator, const litryn_text_display *,
                                               const bool *skip, const bool *skip_lines,
                                               litryn_font_outline_limits, litryn_vector *,
                                               litryn_vector *lines, litryn_font_outline_work *);
#endif
