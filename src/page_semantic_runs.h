#ifndef LITRYN_PAGE_SEMANTIC_RUNS_H
#define LITRYN_PAGE_SEMANTIC_RUNS_H
#include "text_display.h"

/* A page's lines' logical extents and flows (LITRYN_PAGE_FLOWS), in order (sorting them, and the
 * runs they make). */
typedef struct litryn_page_extent
{
    size_t start, end, line;
    unsigned flow;
} litryn_page_extent;

/* Where the run of a page's lines starting at sorted extent l ends (*next; its extents' end in
 * *to): lines of one flow whose extents no other page's line starts between. Another page's line
 * between two extents is found in the display's composition, whose lines are in logical order and
 * of which it places the first line_count. */
void litryn_page_run_end(const litryn_text_display_view *d, const litryn_page_extent *extents,
                         size_t n, size_t l, size_t *next, size_t *to);

#endif
