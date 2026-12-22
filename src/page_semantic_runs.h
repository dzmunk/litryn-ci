#ifndef LITRYN_PAGE_SEMANTIC_RUNS_H
#define LITRYN_PAGE_SEMANTIC_RUNS_H
#include "text_display.h"

/* A page's lines' logical extents, in order (sorting them, and the runs they make). */
typedef struct litryn_page_extent
{
    size_t start, end, line;
} litryn_page_extent;

/* Only a gap in a page's logical extents needs the index. Its display
 * outlives the search. A run references the display's immutable lines. */
typedef struct litryn_line_starts
{
    litryn_allocator allocator;
    const litryn_text_display_view *display;
    struct litryn_start_run *runs;
    size_t count;
    size_t *starts;
} litryn_line_starts;

void litryn_line_starts_destroy(litryn_line_starts *);
/* Where the run of a page's lines starting at sorted extent l ends (*next; its extents' end in
 * *to): lines whose extents no other page's line starts between. */
litryn_result litryn_page_run_end(litryn_line_starts *starts, const litryn_page_extent *extents,
                                  size_t n, size_t l, size_t *next, size_t *to);

#endif
