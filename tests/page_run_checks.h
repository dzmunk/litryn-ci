#ifndef LITRYN_PAGE_RUN_CHECKS_H
#define LITRYN_PAGE_RUN_CHECKS_H
#include "page_semantic_runs.h"

/* Every gap against every placed line, equal starts and a line left overset among them. */
static bool page_run_checks(void)
{
    const litryn_line_compose_line lines[] = {{.logical_start = 1},  {.logical_start = 4},
                                              {.logical_start = 4},  {.logical_start = 7},
                                              {.logical_start = 11}, {.logical_start = 16}};
    const litryn_line_compose_view composition = {.line_array = lines, .line_count = 6};
    for (size_t placed = 0; placed <= 6; ++placed)
    {
        const litryn_text_display_view view = {.composition = &composition, .line_count = placed};
        for (size_t low = 0; low <= 18; ++low)
        {
            for (size_t high = low; high <= 19; ++high)
            {
                bool split = false;
                for (size_t i = 0; i < placed; ++i)
                {
                    split |= low <= lines[i].logical_start && lines[i].logical_start < high;
                }
                const litryn_page_extent extents[2] = {{0, low, 0}, {high, 25, 1}};
                size_t next = 0;
                size_t to = 0;
                litryn_page_run_end(&view, extents, 2, 0, &next, &to);
                CHECK(next == (split ? 1u : 2u) && to == (split ? low : 25u));
            }
        }
    }
    return true;
}
#endif
