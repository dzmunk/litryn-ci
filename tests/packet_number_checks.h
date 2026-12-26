#ifndef LITRYN_PACKET_NUMBER_CHECKS_H
#define LITRYN_PACKET_NUMBER_CHECKS_H
#include "native_packet_numbers.h"
#include "test_inspection_read.h"

static void number_seen(litryn_packet_numbers *n, size_t k, size_t value)
{
    litryn_packet_numbers_add(n, k, value, value);
}

/* The smallest and largest numbers of a page's runs are read from the segments' extents: with a run
 * ending at every line, through the middle of a held segment too, they are those of its records,
 * each read by itself. */
static bool packet_number_checks(const litryn_native_inspection *inspection,
                                 const litryn_inspection_view *v, const litryn_native_edit *edit,
                                 const litryn_native_edit_view *e, bool several_lines)
{
    bool split_regions = false;
    bool split_cells = false;
    for (size_t cut = 0; cut <= v->lines; ++cut)
    {
        litryn_packet_number_cursor c = {.inspection = inspection,
                                         .edit = edit,
                                         .regions_left = v->segment_count,
                                         .cells_left = e->segment_count};
        size_t region = 0;
        size_t cell = 0;
        for (size_t part = 0; part < 2; ++part)
        {
            const size_t stop = part ? v->lines : cut;
            litryn_packet_numbers expected;
            litryn_packet_numbers actual;
            litryn_packet_numbers_clear(&expected);
            while (region < v->region_count)
            {
                const litryn_inspection_region r = test_region(inspection, region);
                if (r.line >= stop)
                {
                    break;
                }
                if (r.cluster != SIZE_MAX)
                {
                    number_seen(&expected, NUMBER_CLUSTER, r.cluster);
                }
                if (r.edit_state == LITRYN_INSPECTION_EDIT_TARGET)
                {
                    number_seen(&expected, NUMBER_TARGET, r.edit_target);
                }
                for (size_t i = 0; i < r.contributor_count; ++i)
                {
                    number_seen(&expected, NUMBER_COMPONENT,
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
                    number_seen(&expected, NUMBER_CLUSTER, k.cluster);
                }
                number_seen(&expected, NUMBER_TARGET, k.target);
                number_seen(&expected, NUMBER_GROUP, k.navigation_group);
                number_seen(&expected, NUMBER_PLACE, k.start);
                ++cell;
            }
            CHECK(litryn_packet_numbers_read(&c, stop, &actual) == LITRYN_OK);
            CHECK(!memcmp(&expected, &actual, sizeof(expected)));
            split_regions |= c.region != 0;
            split_cells |= c.cell != 0;
        }
        CHECK(!c.regions_left && !c.cells_left && region == v->region_count && cell == e->count);
    }
    CHECK(!several_lines || (split_regions && split_cells));
    return true;
}
#endif
