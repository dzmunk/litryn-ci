#include "snapshot_source.h"
#include "content_range.h"
#include "evaluated_html.h"

/* Only a complete change in the owner's revision space identifies
 * unchanged bytes. Check the two lengths before using any interval. */
static bool source_index(litryn_edit_map *map, const litryn_document_change *change,
                         const litryn_snapshot_source *last, litryn_u64 revision, size_t length,
                         litryn_edit_index *index)
{
    if (!last || !last->count || !change || !change->stated || change->since != last->revision ||
        change->revision != revision ||
        (change->splice_count ? !change->splices || change->since >= revision
                              : change->since != revision))
    {
        return false;
    }
    if (litryn_content_source_map(map, change->splices, change->splice_count) != LITRYN_OK)
    {
        return false;
    }
    const litryn_edit_runs *ranges = &map->space[LITRYN_EDIT_SOURCE];
    size_t kept = 0;
    return ranges->count == change->splice_count &&
           litryn_edit_index_build(ranges->range, ranges->count, last->cuts[last->count], length,
                                   ranges->moved, index, &kept) == LITRYN_OK;
}

litryn_result litryn_snapshot_source_cuts(const litryn_snapshot_source *last,
                                          const litryn_document_change *change, litryn_u64 revision,
                                          const unsigned char *source, size_t length,
                                          litryn_vector *cuts, litryn_vector *units)
{
    litryn_edit_map map;
    litryn_edit_map_init(&map, cuts->allocator);
    litryn_edit_index index = {0};
    const size_t count =
        source_index(&map, change, last, revision, length, &index) ? last->count : 0;
    size_t k = 0;
    size_t moved = 0;
    bool candidate = false;
    litryn_result result = LITRYN_OK;
    for (size_t at = 0; result == LITRYN_OK && at < length;)
    {
        /* Recut until a new boundary meets an intact old interval.
         * A later edit can end this run and start another one. */
        while (!candidate && k < count)
        {
            const size_t start = last->cuts[k];
            const size_t size = last->cuts[k + 1] - start;
            if (litryn_edit_index_interval(&index, start, size, &moved) != LITRYN_EDIT_INSIDE &&
                moved >= at && (k + 1 < count || moved + size == length))
            {
                candidate = true;
            }
            else
            {
                ++k;
            }
        }
        litryn_section_unit *unit = NULL;
        size_t end = 0;
        if (candidate && moved == at)
        {
            /* The cut depends solely on this chunk's bytes, except for
             * the old final chunk which may have stopped only at EOF. */
            unit = last->units[k];
            end = at + (last->cuts[k + 1] - last->cuts[k]);
            ++k;
            candidate = false;
        }
        else
        {
            end = litryn_source_chunk_end(source, length, at);
            if (candidate && moved < end)
            {
                ++k;
                candidate = false;
            }
        }
        result = litryn_vector_append(cuts, &at, 1);
        if (result == LITRYN_OK)
        {
            result = litryn_vector_append(units, &unit, 1);
        }
        at = end;
    }
    litryn_edit_map_destroy(&map);
    return result == LITRYN_OK ? litryn_vector_append(cuts, &length, 1) : result;
}

void litryn_snapshot_source_drop(litryn_allocator a, litryn_snapshot_source *source)
{
    if (source->units)
    {
        for (size_t i = 0; i < source->count; ++i)
        {
            litryn_section_unit_drop(source->units[i]);
        }
        litryn_deallocate(a, source->units, source->count * sizeof(*source->units),
                          _Alignof(litryn_section_unit *));
    }
    if (source->cuts)
    {
        litryn_deallocate(a, source->cuts, (source->count + 1) * sizeof(size_t), _Alignof(size_t));
    }
    *source = (litryn_snapshot_source){0};
}

void litryn_snapshot_source_keep(litryn_allocator a, litryn_snapshot_source *last,
                                 litryn_u64 revision, const size_t *cuts,
                                 litryn_section_unit *const *kept, size_t count,
                                 const litryn_vector *fresh, const litryn_vector *html,
                                 litryn_vector *made)
{
    if (!count)
    {
        litryn_snapshot_source_drop(a, last);
        return;
    }
    /* The caller already owns arrays of these two sizes. Commit only
     * after the new state holds every reference and every fresh unit. */
    litryn_snapshot_source next = {.revision = revision, .count = count};
    if (litryn_allocate(a, (count + 1) * sizeof(size_t), _Alignof(size_t), (void **)&next.cuts) !=
        LITRYN_OK)
    {
        return;
    }
    if (litryn_allocate(a, count * sizeof(*next.units), _Alignof(litryn_section_unit *),
                        (void **)&next.units) != LITRYN_OK)
    {
        litryn_snapshot_source_drop(a, &next);
        return;
    }
    memset(next.units, 0, count * sizeof(*next.units));
    const size_t prior = made->length;
    const size_t *range = fresh->data;
    size_t read = 0;
    size_t k = 0;
    for (; k < count; ++k)
    {
        if (kept[k])
        {
            /* The writer took this unit individually or inside a run.
             * No individual output piece need exist. */
            litryn_section_unit_hold(kept[k]);
            next.units[k] = kept[k];
            continue;
        }
        if (fresh->length - read < 3)
        {
            break;
        }
        const size_t from = range[read + 1];
        const size_t end = range[read + 2];
        if (end <= from || end > html->length ||
            litryn_section_unit_create(a, (const unsigned char *)html->data + from, end - from,
                                       &next.units[k]) != LITRYN_OK)
        {
            break;
        }
        const litryn_snapshot_made entry = {range[read], next.units[k]};
        if (litryn_vector_append(made, &entry, 1) != LITRYN_OK)
        {
            break;
        }
        read += 3;
    }
    if (k == count && read == fresh->length)
    {
        memcpy(next.cuts, cuts, (count + 1) * sizeof(size_t));
        litryn_snapshot_source_drop(a, last);
        *last = next;
        return;
    }
    made->length = prior;
    litryn_snapshot_source_drop(a, &next);
}
