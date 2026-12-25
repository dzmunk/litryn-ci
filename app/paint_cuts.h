#ifndef LITRYN_PAINT_CUTS_H
#define LITRYN_PAINT_CUTS_H

#include "litryn/vector.h"

/* A page's paint split at its lines. The pairs are relative byte ranges
 * in paint order. ends counts pairs through each page. line_cuts gives
 * each line's index within its page, SIZE_MAX for a retained or uncut
 * line. Only newly painted pages need order, scratch for one page. */
typedef struct litryn_paint_cuts
{
    litryn_vector cuts, ends, line_cuts, order;
} litryn_paint_cuts;

/* Append one page at a time. Destroy the builder on any failure. */
bool litryn_paint_cuts_init(litryn_paint_cuts *out, litryn_allocator a, size_t pages, size_t lines);
bool litryn_paint_cuts_take(litryn_paint_cuts *out, const size_t *pairs, size_t count);
bool litryn_paint_cuts_page(litryn_paint_cuts *out, size_t first_line, size_t count,
                            const size_t *line_texts, size_t origin, size_t end);
void litryn_paint_cuts_destroy(litryn_paint_cuts *out);
#endif
