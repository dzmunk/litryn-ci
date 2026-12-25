#ifndef LITRYN_PACKET_BINDING_CHECKS_H
#define LITRYN_PACKET_BINDING_CHECKS_H
#include "native_packet_bindings.h"
#include "test_inspection_read.h"

/* Try a reading-order break at every line, including through the middle
 * of a held segment. Read every record independently for the expected bases. */
static bool packet_binding_checks(const litryn_native_inspection *inspection,
                                  const litryn_inspection_view *v, const litryn_native_edit *edit,
                                  const litryn_native_edit_view *e, bool several_lines)
{
    bool split_regions = false;
    bool split_cells = false;
    for (size_t cut = 0; cut <= v->lines; ++cut)
    {
        litryn_packet_binding_cursor c = {.inspection = inspection,
                                          .edit = edit,
                                          .regions_left = v->segment_count,
                                          .cells_left = e->segment_count};
        size_t region = 0;
        size_t cell = 0;
        for (size_t part = 0; part < 2; ++part)
        {
            const size_t stop = part ? v->lines : cut;
            litryn_u64 expected[BASES];
            litryn_u64 actual[BASES];
            for (size_t i = 0; i < BASES; ++i)
            {
                expected[i] = UINT64_MAX;
            }
            while (region < v->region_count)
            {
                const litryn_inspection_region r = test_region(inspection, region);
                if (r.line >= stop)
                {
                    break;
                }
                if (r.cluster != SIZE_MAX)
                {
                    lowest(&expected[BASE_CLUSTER], r.cluster);
                }
                if (r.edit_state == LITRYN_INSPECTION_EDIT_TARGET)
                {
                    lowest(&expected[BASE_TARGET], r.edit_target);
                }
                for (size_t i = 0; i < r.contributor_count; ++i)
                {
                    lowest(&expected[BASE_COMPONENT],
                           test_contributor(inspection, r.first_contributor + i));
                }
                ++region;
            }
            while (cell < e->count)
            {
                const litryn_native_edit_cell k = test_cell(edit, cell);
                if (k.line >= stop)
                {
                    break;
                }
                if (k.cluster != SIZE_MAX)
                {
                    lowest(&expected[BASE_CLUSTER], k.cluster);
                }
                lowest(&expected[BASE_TARGET], k.target);
                lowest(&expected[BASE_GROUP], k.navigation_group);
                lowest(&expected[BASE_LOGICAL], k.start);
                ++cell;
            }
            CHECK(litryn_packet_binding_read(&c, stop, actual) == LITRYN_OK);
            CHECK(!memcmp(expected, actual, sizeof(expected)));
            split_regions |= c.region != 0;
            split_cells |= c.cell != 0;
        }
        CHECK(!c.regions_left && !c.cells_left && region == v->region_count && cell == e->count);
    }
    CHECK(!several_lines || (split_regions && split_cells));
    return true;
}
#endif
