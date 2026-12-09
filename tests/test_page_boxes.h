#ifndef LITRYN_TEST_PAGE_BOXES_H
#define LITRYN_TEST_PAGE_BOXES_H
#include "page_box.h"
#include <stddef.h>

/* Explicit synthetic legacy panels, independent of tested cells/owner indexes.
 * Text overhang is intentionally allowed by the detached contract. */
static inline void test_page_boxes(litryn_page_box *pages, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        pages[i] = (litryn_page_box){.paper_width = 100,
                                     .paper_height = 100,
                                     .body_right = 100,
                                     .body_bottom = 100,
                                     .consumed_flow_extent = 100};
    }
}
#endif
