#include "native_packet_numbers.h"

/* A whole segment gives its extent. Where a run ends within one, the two indexes give the part its
 * own extent from their line tables. */
litryn_result litryn_packet_numbers_read(litryn_packet_number_cursor *c, size_t stop,
                                         litryn_packet_numbers *n)
{
    litryn_packet_numbers_clear(n);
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
            litryn_packet_numbers_add(n, NUMBER_CLUSTER, g.cluster + x.first_cluster,
                                      g.cluster + x.last_cluster);
        }
        if (x.has_targets)
        {
            litryn_packet_numbers_add(n, NUMBER_TARGET, g.target + x.min_target,
                                      g.target + x.max_target);
        }
        if (x.has_components)
        {
            litryn_packet_numbers_add(n, NUMBER_COMPONENT, g.component + x.min_component,
                                      g.component + x.max_component);
        }
        if (c->parts)
        {
            litryn_packet_part p = {.count = end - c->region,
                                    .x = g.x,
                                    .y = g.y,
                                    .line = g.line,
                                    .has = (x.has_clusters ? 1u << NUMBER_CLUSTER : 0u) |
                                           (x.has_targets ? 1u << NUMBER_TARGET : 0u) |
                                           (x.has_components ? 1u << NUMBER_COMPONENT : 0u)};
            p.chunk = litryn_inspection_segment_place(&g, &p.first);
            p.first += c->region;
            p.base[NUMBER_CLUSTER] = x.has_clusters ? g.cluster : 0;
            p.base[NUMBER_TARGET] = x.has_targets ? g.target : 0;
            p.base[NUMBER_COMPONENT] = x.has_components ? g.component : 0;
            const litryn_result added = litryn_vector_append(c->parts, &p, 1);
            if (added != LITRYN_OK)
            {
                return added;
            }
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
        const litryn_native_edit_segment read = litryn_native_edit_segment_range(&g, c->cell, end);
        litryn_native_edit_extent room;
        const litryn_native_edit_extent x = *litryn_native_edit_segment_extent(&read, &room);
        if (x.has_clusters)
        {
            litryn_packet_numbers_add(n, NUMBER_CLUSTER, g.cluster + x.first_cluster,
                                      g.cluster + x.last_cluster);
        }
        litryn_packet_numbers_add(n, NUMBER_TARGET, g.target + x.min_target,
                                  g.target + x.max_target);
        litryn_packet_numbers_add(n, NUMBER_GROUP, g.navigation_group + x.min_group,
                                  g.navigation_group + x.max_group);
        litryn_packet_numbers_add(n, NUMBER_PLACE, g.start + x.min_start, g.start + x.max_start);
        if (c->parts)
        {
            litryn_packet_part p = {.count = end - c->cell,
                                    .x = g.x,
                                    .y = g.y,
                                    .line = g.line,
                                    .has = (x.has_clusters ? 1u << NUMBER_CLUSTER : 0u) |
                                           1u << NUMBER_TARGET | 1u << NUMBER_GROUP |
                                           1u << NUMBER_PLACE,
                                    .cells = true};
            p.chunk = g.chunk->number;
            p.first = read.first;
            p.base[NUMBER_CLUSTER] = x.has_clusters ? g.cluster : 0;
            p.base[NUMBER_TARGET] = g.target;
            p.base[NUMBER_GROUP] = g.navigation_group;
            p.base[NUMBER_PLACE] = g.start;
            const litryn_result added = litryn_vector_append(c->parts, &p, 1);
            if (added != LITRYN_OK)
            {
                return added;
            }
        }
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
