#include "typesetting_shape.h"

#include "typesetting_joining.h"

enum
{
    TRANSPARENT = 6
};

/* A provider may observe joining classes in context. The first
 * nontransparent neighbour ends the search on that side. */
static unsigned joining(litryn_u32 value)
{
    if (value < joining_ranges[0].first)
    {
        return 0;
    }
    size_t lo = 0;
    size_t hi = sizeof(joining_ranges) / sizeof(*joining_ranges);
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (value > joining_ranges[mid].last)
        {
            lo = mid + 1;
        }
        else if (value < joining_ranges[mid].first)
        {
            hi = mid;
        }
        else
        {
            return joining_ranges[mid].kind;
        }
    }
    return 0;
}

static litryn_typesetting_scalar scalar(litryn_typesetting_reader *r, size_t i)
{
    return litryn_typesetting_scalar_in(litryn_typesetting_reader_piece(r, i), i);
}

/* Compare outward in lockstep. A provider with bounded context may see
 * fewer characters, so transparent characters count even when skipped. */
static bool same_neighbour(litryn_typesetting_reader *reader, size_t i, size_t old_limit,
                           const litryn_typesetting_scalar *scalars, size_t j, size_t limit,
                           bool reverse)
{
    while (i != old_limit && j != limit)
    {
        const litryn_typesetting_scalar x = scalar(reader, reverse ? --i : i++);
        const litryn_typesetting_scalar y = scalars[reverse ? --j : j++];
        const unsigned a = joining(x.value);
        if (x.kind == LITRYN_TEXT_ITEM_OBJECT || y.kind == LITRYN_TEXT_ITEM_OBJECT ||
            a != joining(y.value))
        {
            return false;
        }
        if (a != TRANSPARENT)
        {
            return true;
        }
    }
    return i == old_limit && j == limit;
}

/* Find unchanged text at each end of the paragraph. When the neighbour
 * changed, exclude text up through the nearest stopping character too.
 * The old result owns the scalars even after its itemization is gone. */
litryn_shape_context litryn_shape_context_of(const litryn_typesetting_view *view, size_t previous,
                                             const litryn_typesetting_paragraph *now,
                                             const litryn_typesetting_scalar *scalars)
{
    if (!view || previous >= view->paragraph_count || !now->scalar_count)
    {
        return (litryn_shape_context){0};
    }
    const litryn_typesetting_paragraph was_shaped = litryn_typesetting_paragraph_at(view, previous);
    const litryn_typesetting_paragraph *was = &was_shaped;
    if (!was->run_count || was->has_cap || was->first_line != LITRYN_TYPESETTING_FIRST_LINE_NONE)
    {
        return (litryn_shape_context){0};
    }
    litryn_shape_context c = {.was = *was,
                              .next = was->first_run,
                              .start = now->logical_start,
                              .length = now->logical_length};
    litryn_typesetting_reader reader = litryn_typesetting_read(view, LITRYN_TYPESETTING_SCALARS);
    const size_t old_end = was->first_scalar + was->scalar_count;
    const size_t new_end = now->first_scalar + now->scalar_count;
    size_t i = was->first_scalar;
    size_t j = now->first_scalar;
    while (i < old_end && j < new_end)
    {
        const litryn_typesetting_scalar x = scalar(&reader, i);
        const litryn_typesetting_scalar y = scalars[j];
        if (x.kind != y.kind || x.value != y.value || x.kind == LITRYN_TEXT_ITEM_OBJECT)
        {
            break;
        }
        ++i;
        ++j;
    }
    c.changed = j == new_end ? c.start + c.length : scalars[j].logical_start;
    if (j != now->first_scalar && !same_neighbour(&reader, i, old_end, scalars, j, new_end, false))
    {
        /* Only the common text at a mismatched edge needs class
         * lookups. Keep the stopping character in the reshaped part. */
        for (size_t k = j; k > now->first_scalar;)
        {
            const litryn_typesetting_scalar *edge = &scalars[--k];
            c.changed = edge->logical_start;
            if (joining(edge->value) != TRANSPARENT)
            {
                break;
            }
        }
    }
    size_t a = old_end;
    size_t z = new_end;
    while (a > i && z > j)
    {
        const litryn_typesetting_scalar x = scalar(&reader, a - 1);
        const litryn_typesetting_scalar y = scalars[z - 1];
        if (x.kind != y.kind || x.value != y.value || x.kind == LITRYN_TEXT_ITEM_OBJECT)
        {
            break;
        }
        --a;
        --z;
    }
    c.end = z == new_end ? c.start + c.length : scalars[z].logical_start;
    if (z != new_end &&
        !same_neighbour(&reader, a, was->first_scalar, scalars, z, now->first_scalar, true))
    {
        for (size_t k = z; k < new_end; ++k)
        {
            const litryn_typesetting_scalar *edge = &scalars[k];
            c.end = edge->logical_start + edge->logical_length;
            if (joining(edge->value) != TRANSPARENT)
            {
                break;
            }
        }
    }
    c.view = view;
    return c;
}

/* Match by relative byte range in order. The caller also checks the key
 * against the same string pool and excludes transformed requests. */
litryn_typesetting_run_view litryn_shape_context_run(litryn_shape_context *c,
                                                     const litryn_typesetting_shape_request *q)
{
    if (!c->view ||
        (q->logical_start < c->end && q->logical_start + q->logical_length > c->changed))
    {
        return (litryn_typesetting_run_view){0};
    }
    /* Require the full paragraph as context on both sides. A hard
     * break or a transformed request needs its own context proof. */
    if (q->context_start != c->start || q->context_length != c->length || q->pre_context_count ||
        q->post_context_count)
    {
        return (litryn_typesetting_run_view){0};
    }
    const size_t offset = q->logical_start - c->start;
    const size_t start =
        q->logical_start < c->end ? offset : c->was.logical_length - (c->length - offset);
    const size_t stop = c->was.first_run + c->was.run_count;
    while (c->next < stop)
    {
        const litryn_typesetting_run_view r_at = litryn_typesetting_run_at(c->view, c->next);
        const litryn_typesetting_run_view *r = &r_at;
        const size_t at = r->logical_start - c->was.logical_start;
        if (at > start)
        {
            break;
        }
        ++c->next;
        if (at == start && q->logical_length == r->record->logical_length &&
            r->context_start == c->was.logical_start &&
            r->record->context_length == c->was.logical_length &&
            q->face.value == r->record->face.value && q->level == r->record->level &&
            q->direction == r->record->direction && !r->record->drop_cap && !r->record->object &&
            !r->record->joins_next &&
            (c->next == c->was.first_run + 1 ||
             !litryn_typesetting_run_at(c->view, c->next - 2).record->joins_next) &&
            q->beginning == (at == 0) &&
            q->ending == (at + q->logical_length == c->was.logical_length))
        {
            return *r;
        }
    }
    return (litryn_typesetting_run_view){0};
}

/* Restore the shaper's output in glyph order, including RTL, then publish
 * it through the ordinary cluster builder with the new run's coordinates. */
litryn_result litryn_shape_replay(const litryn_typesetting_view *view,
                                  const litryn_typesetting_run_view *run, litryn_shape_output *out)
{
    litryn_result status = litryn_vector_reserve(&out->wire, run->record->glyph_count);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_typesetting_reader glyphs = litryn_typesetting_read(view, LITRYN_TYPESETTING_GLYPHS);
    litryn_typesetting_reader clusters = litryn_typesetting_read(view, LITRYN_TYPESETTING_CLUSTERS);
    litryn_typesetting_shaper_glyph *wire = out->wire.data;
    for (size_t i = 0; i < run->record->glyph_count; ++i)
    {
        const size_t j = run->first_glyph + i;
        const litryn_typesetting_glyph g =
            litryn_typesetting_glyph_in(litryn_typesetting_reader_piece(&glyphs, j), j);
        const litryn_typesetting_cluster c = litryn_typesetting_cluster_in(
            litryn_typesetting_reader_piece(&clusters, g.cluster), g.cluster);
        wire[i] =
            (litryn_typesetting_shaper_glyph){.glyph = g.glyph,
                                              .x_advance = g.x_advance,
                                              .y_advance = g.y_advance,
                                              .x_offset = g.x_offset,
                                              .y_offset = g.y_offset,
                                              .cluster_start = c.logical_start - run->logical_start,
                                              .flags = g.flags};
    }
    out->wire.length = run->record->glyph_count;
    out->units_per_em = run->record->units_per_em;
    out->capabilities = run->record->capabilities;
    return LITRYN_OK;
}
