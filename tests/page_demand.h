/* A publication asked for some of its pages. */
#ifndef LITRYN_TEST_PAGE_DEMAND_H
#define LITRYN_TEST_PAGE_DEMAND_H
#include "text_display.h"

/* Pages up to `end` of the first span are built, zero for every page there is; whatever other page
 * costs nothing is kept. */
static inline void some_pages(litryn_page_demand *demand, size_t end)
{
    demand->some = end != 0;
    demand->built[0].end = end;
    demand->kept[0] = (litryn_page_span){0, SIZE_MAX};
}
#endif
