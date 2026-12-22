#ifndef LITRYN_EDIT_REGION_CHECKS_H
#define LITRYN_EDIT_REGION_CHECKS_H
#include "native_edit_regions.h"
#include "test_inspection_read.h"

/* Compare the cell builder's ordered cursor with full, independent reads
 * of a multi-page inspection. A lookahead may cross a page boundary. */
static bool edit_region_checks(const litryn_native_inspection *inspection, size_t count)
{
    CHECK(count > 1);
    litryn_native_edit_regions cursor = {.reader = {.inspection = inspection}, .count = count};
    size_t visits = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_inspection_region r = test_region(inspection, i);
        if (i && cursor.first.line == r.line && cursor.first.cluster == r.cluster)
        {
            continue;
        }
        CHECK(litryn_native_edit_regions_seek(&cursor, r.line, r.cluster, &visits, count) ==
              LITRYN_OK);
        CHECK(cursor.have_first && cursor.index == i && visits == i &&
              cursor.first.line == r.line && cursor.first.cluster == r.cluster &&
              cursor.first.layout_generated == r.layout_generated &&
              cursor.first.edit_state == r.edit_state && cursor.first.edit_target == r.edit_target);
        bool expected = false;
        if (i + 1 < count)
        {
            const litryn_inspection_region next = test_region(inspection, i + 1);
            expected = next.line == r.line && next.cluster == r.cluster &&
                       next.edit_state == LITRYN_INSPECTION_EDIT_TARGET &&
                       next.edit_target != r.edit_target;
        }
        bool split = false;
        CHECK(litryn_native_edit_regions_split(&cursor, r.line, r.cluster, r.edit_target, &split) ==
                  LITRYN_OK &&
              split == expected);
    }
    /* Passing whole segments charges the same visits, including the last. */
    for (size_t n = count - 1; n <= count; ++n)
    {
        cursor = (litryn_native_edit_regions){.reader = {.inspection = inspection}, .count = count};
        visits = 0;
        CHECK(litryn_native_edit_regions_seek(&cursor, SIZE_MAX, SIZE_MAX, &visits, n) ==
              (n == count ? LITRYN_OK : LITRYN_ERROR_LIMIT));
    }
    CHECK(visits == count && cursor.index == count && !cursor.have_first);
    return true;
}
#endif
