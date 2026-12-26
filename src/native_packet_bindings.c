#include "native_packet_bindings.h"

/* A whole segment contributes its extent directly. When a run cuts the segment, the two index
 * owners give the slice its own extent from their line tables. */
litryn_result litryn_packet_binding_read(litryn_packet_binding_cursor *c, size_t stop,
                                         litryn_u64 b[BASES])
{
    for (size_t k = 0; k < BASES; ++k)
    {
        b[k] = UINT64_MAX;
    }
    while (c->regions_left)
    {
        litryn_inspection_segment g;
        const litryn_result r =
            litryn_native_inspection_segment(c->inspection, c->region_segment, &g);
        if (r != LITRYN_OK)
        {
            return r;
        }
        const size_t end = litryn_inspection_segment_before(&g, c->region, stop);
        if (end == c->region)
        {
            break;
        }
        const litryn_inspection_chunk_extent x =
            !c->region && end == g.region_count
                ? g.extent
                : litryn_inspection_segment_range(&g, c->region, end).extent;
        if (x.has_clusters)
        {
            lowest(&b[BASE_CLUSTER], g.cluster + x.first_cluster);
        }
        if (x.has_targets)
        {
            lowest(&b[BASE_TARGET], g.target + x.min_target);
        }
        if (x.has_components)
        {
            lowest(&b[BASE_COMPONENT], g.component + x.min_component);
        }
        if (end < g.region_count)
        {
            c->region = end;
            break;
        }
        c->region = 0;
        ++c->region_segment;
        --c->regions_left;
    }
    while (c->cells_left)
    {
        litryn_native_edit_segment g;
        const litryn_result r = litryn_native_edit_segment_get(c->edit, c->cell_segment, &g);
        if (r != LITRYN_OK)
        {
            return r;
        }
        const size_t end = litryn_native_edit_segment_before(&g, c->cell, stop);
        if (end == c->cell)
        {
            break;
        }
        const litryn_native_edit_extent x =
            !c->cell && end == g.count ? g.extent
                                       : litryn_native_edit_segment_range(&g, c->cell, end).extent;
        if (x.has_clusters)
        {
            lowest(&b[BASE_CLUSTER], g.cluster + x.first_cluster);
        }
        lowest(&b[BASE_TARGET], g.target + x.min_target);
        lowest(&b[BASE_GROUP], g.navigation_group + x.min_group);
        lowest(&b[BASE_LOGICAL], g.start + x.min_start);
        if (end < g.count)
        {
            c->cell = end;
            break;
        }
        c->cell = 0;
        ++c->cell_segment;
        --c->cells_left;
    }
    return LITRYN_OK;
}
