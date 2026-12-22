#ifndef LITRYN_PAGE_RUN_CHECKS_H
#define LITRYN_PAGE_RUN_CHECKS_H
#include "page_semantic_runs.h"

/* Try all gaps against every placed line, including equal starts across pages,
 * overlapping flows, a reversed run and a merged view without flow records. */
static bool page_run_checks(void)
{
    const litryn_page_flow_view runs[2] = {{.line = 0, .count = 2, .flow = LITRYN_PAGE_FLOW_TEXT},
                                           {.line = 2, .count = 2, .flow = LITRYN_PAGE_FLOW_NOTES}};
    litryn_glyph_geometry_line lines[4] = {
        {.logical_start = 0}, {.logical_start = 3}, {.logical_start = 10}, {.logical_start = 12}};
    litryn_text_display_line_chunk chunk = {
        .count = 4, .ordered_starts = true, .lines = lines, .flows = runs, .flow_count = 2};
    litryn_text_display_page_lines placed[2] = {{.chunk = &chunk, .logical = 1},
                                                {.chunk = &chunk, .logical = 4, .first_line = 4}};
    const litryn_text_display_view view = {.page_count = 2, .page_lines = placed, .line_count = 8};
    for (size_t trial = 0; trial < 4; ++trial)
    {
        placed[1].logical = trial == 1 ? 9 : 4;
        lines[2].logical_start = trial == 2 ? 14 : 10;
        chunk.ordered_starts = trial != 2;
        chunk.flow_count = trial == 3 ? 0 : 2;
        litryn_line_starts starts = {.allocator = litryn_allocator_system(), .display = &view};
        for (size_t low = 0; low <= 23; ++low)
        {
            for (size_t high = low; high <= 24; ++high)
            {
                bool split = false;
                for (size_t i = 0; i < 8; ++i)
                {
                    const size_t at = placed[i / 4].logical + lines[i % 4].logical_start;
                    split |= low <= at && at < high;
                }
                const litryn_page_extent extents[2] = {{0, low, 0}, {high, 25, 1}};
                size_t next = 0;
                size_t to = 0;
                CHECK(litryn_page_run_end(&starts, extents, 2, 0, &next, &to) == LITRYN_OK);
                CHECK(next == (split ? 1u : 2u) && to == (split ? low : 25u));
            }
        }
        CHECK((starts.runs != NULL) == (trial == 0));
        litryn_line_starts_destroy(&starts);
    }
    return true;
}
#endif
